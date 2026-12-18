#include "pch.h"

#include "Foundation/Network/Transport/INetTransport.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/NetProtocol.h"

#include <chrono>
#include <thread>

namespace sw
{
    namespace
    {
        struct INetTransportInternal
        {
            /** @brief 기다릴 시간을 `Futex::waitFor` 의 밀리초로 바꿉니다. 밀리초 아래는 올림한다 — 기한 전에 깨어 다시 도는 일이 없게. */
            static uint32 toWaitMilliseconds( Duration timeout )
            {
                constexpr int64 kMaxWaitMilliseconds = 0x7fffffff;
                const int64     milliseconds         = timeout.toMilliseconds() + 1;
                return static_cast<uint32>( milliseconds < kMaxWaitMilliseconds ? milliseconds : kMaxWaitMilliseconds );
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // INetTransport
    // ------------------------------------------------------------------------------
    bool INetTransport::waitForReceive( Duration timeout )
    {
        // 받을 것을 알릴 수단이 없는 전송이다 — `wake` 가 올리는 워드에서 기한까지 잠든다. 잠들기 전의 `wake` 는 워드를 올려 둬 바로 돌아온다.
        if ( timeout > Duration::zero() )
            (void)Futex::waitFor( _wakeWord, 0, INetTransportInternal::toWaitMilliseconds( timeout ) );
        _wakeWord.store( 0, std::memory_order_release );
        return false;
    }

    void INetTransport::wake()
    {
        _wakeWord.store( 1, std::memory_order_release );
        Futex::wakeAll( _wakeWord );
    }

    void INetTransport::update( MonotonicNanoseconds now )
    {
        (void)now; // UDP 처럼 시간이 흘러도 할 일이 없는 전송의 기본
    }

    int32 INetTransport::sendBatch( const NetDatagramView* pViews, int32 count )
    {
        int32 sentCount = 0;
        for ( int32 index = 0; index < count; ++index )
        {
            if ( send( pViews[index]._to, pViews[index]._pData, pViews[index]._size ) )
                ++sentCount;
        }
        return sentCount;
    }

    int32 INetTransport::receiveBatch( NetReceivedDatagram* pOut, int32 maxCount )
    {
        int32 receivedCount = 0;
        while ( receivedCount < maxCount && receive( pOut[receivedCount]._from, pOut[receivedCount]._buffer ) )
        {
            ++receivedCount;
        }
        return receivedCount;
    }

    // ------------------------------------------------------------------------------
    // LoopbackNetwork
    // ------------------------------------------------------------------------------
    LoopbackNetwork::LoopbackNetwork()
        : _mutex{}
        , _listEndpoint{}
        , _listInFlight{}
        , _droppedCount{ 0 }
        , _deliveredCount{ 0 }
    {
    }

    uint64 LoopbackNetwork::getDroppedCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _droppedCount;
    }

    uint64 LoopbackNetwork::getDeliveredCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _deliveredCount;
    }

    LoopbackTransport* LoopbackNetwork::createEndpoint( uint16 port )
    {
        ScopedLock<mutex> lock{ _mutex };
        const NetAddress  address = NetAddress::makeLoopback( port );
        if ( VectorUtil::containsBy<&LoopbackTransport::getLocalAddress>( _listEndpoint, address ) )
            return nullptr;
        _listEndpoint.emplace_back( this, address );
        return &_listEndpoint.back();
    }

    void LoopbackNetwork::enqueue( const NetAddress& from, const NetAddress& to, const uint8* pData, int32 size )
    {
        LoopbackTransport* pReceiver = nullptr;
        {
            ScopedLock<mutex> lock{ _mutex };
            InFlight          packet;
            packet._buffer.assign( pData, static_cast<size_t>( size ) );
            packet._from = from;
            packet._to   = to;
            _listInFlight.push_back( std::move( packet ) );
            for ( LoopbackTransport& endpoint : _listEndpoint )
            {
                if ( endpoint.getLocalAddress() == to )
                {
                    pReceiver = &endpoint;
                    break;
                }
            }
        }
        // 받는 엔드포인트가 `waitForReceive` 에서 자고 있으면 깨워 배달하게 한다. 엔드포인트는 망이 사는 동안 자리를 옮기지 않아 잠금 밖에서 불러도 된다.
        if ( pReceiver != nullptr )
            pReceiver->notifyActivity();
    }

    void LoopbackNetwork::deliverInFlight()
    {
        ScopedLock<mutex> lock{ _mutex };
        // 보낸 순서대로 — 한 엔드포인트가 보낸 것은 순서가 지켜진다.
        for ( InFlight& packet : _listInFlight )
        {
            bool bDelivered = false;
            for ( LoopbackTransport& endpoint : _listEndpoint )
            {
                if ( endpoint.getLocalAddress() == packet._to )
                {
                    endpoint.deliver( packet._from, std::move( packet._buffer ) );
                    bDelivered = true;
                    break;
                }
            }
            // 받을 엔드포인트가 없으면(닫힌 포트) 버린다 — UDP 와 같다.
            _deliveredCount += bDelivered ? 1u : 0u;
            _droppedCount += bDelivered ? 0u : 1u;
        }
        _listInFlight.clear();
    }

    bool LoopbackNetwork::takeDatagram( LoopbackTransport* pEndpoint, NetAddress& outFrom, SecretBuffer& outBuffer )
    {
        ScopedLock<mutex> lock{ _mutex };
        return pEndpoint->popInbox( outFrom, outBuffer );
    }

    bool LoopbackNetwork::hasDatagram( const LoopbackTransport* pEndpoint ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        return pEndpoint->hasInbox();
    }

    // ------------------------------------------------------------------------------
    // LoopbackTransport
    // ------------------------------------------------------------------------------
    LoopbackTransport::LoopbackTransport( LoopbackNetwork* pNetwork, const NetAddress& address )
        : _pNetwork{ pNetwork }
        , _listInbox{}
        , _address{ address }
        , _bWakeRequested{ false }
        , _activityEpoch{ 0 }
    {
    }

    bool LoopbackTransport::send( const NetAddress& to, const uint8* pData, int32 size )
    {
        const bool bInvalidPacket = size <= 0 || size > kNetMaxPacketSize || pData == nullptr;
        if ( bInvalidPacket )
            return false;
        _pNetwork->enqueue( _address, to, pData, size );
        return true;
    }

    bool LoopbackTransport::receive( NetAddress& outFrom, SecretBuffer& outBuffer )
    {
        return _pNetwork->takeDatagram( this, outFrom, outBuffer );
    }

    bool LoopbackTransport::waitForReceive( Duration timeout )
    {
        // 날아가는 것을 여기서도 배달한다 — 엔드포인트 스레드는 다음 기한까지 자므로 다른 엔드포인트의 `update` 가 배달해 주기를 기다리면 그 기한만큼 늦는다.
        // 세대를 먼저 읽고 편지함 · 깨움을 본다. 그 뒤에 이 주소로 보낸 패킷(`LoopbackNetwork::enqueue`)과 `wake` 는 세대를 올려 아래 대기가 바로 돌아온다.
        const Deadline deadline = Deadline::after( SystemMonotonicClock::get(), timeout );
        for ( ;; )
        {
            const uint32 epoch = _activityEpoch.load( std::memory_order_acquire );
            _pNetwork->deliverInFlight();
            if ( _pNetwork->hasDatagram( this ) )
                return true;
            const Duration remaining = deadline.getRemaining();
            if ( _bWakeRequested.exchange( false, std::memory_order_acq_rel ) || remaining <= Duration::zero() )
                return false;
            (void)Futex::waitFor( _activityEpoch, epoch, INetTransportInternal::toWaitMilliseconds( remaining ) );
        }
    }

    void LoopbackTransport::wake()
    {
        _bWakeRequested.store( true, std::memory_order_release );
        notifyActivity();
    }

    void LoopbackTransport::notifyActivity()
    {
        _activityEpoch.fetch_add( 1, std::memory_order_release );
        Futex::wakeAll( _activityEpoch );
    }

    bool LoopbackTransport::popInbox( NetAddress& outFrom, SecretBuffer& outBuffer )
    {
        if ( _listInbox.empty() )
            return false;
        outFrom   = _listInbox.front()._from;
        outBuffer = std::move( _listInbox.front()._buffer );
        _listInbox.pop_front();
        return true;
    }

    void LoopbackTransport::update( MonotonicNanoseconds now )
    {
        (void)now; // 루프백은 시각을 쓰지 않는다 — 날아가는 것을 모두 배달한다
        _pNetwork->deliverInFlight();
    }

    void LoopbackTransport::deliver( const NetAddress& from, SecretBuffer&& buffer )
    {
        _listInbox.push_back( NetReceivedDatagram{ std::move( buffer ), from } );
    }
} // namespace sw

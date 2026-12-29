#include "pch.h"

#include "Foundation/Network/Transport/Datagram/INetTransport.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/NetProtocol.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // INetTransport
    // ------------------------------------------------------------------------------
    bool INetTransport::waitForReceive( Duration timeout )
    {
        // 받을 것을 알릴 수단이 없는 전송이다 — `wake` 가 올리는 워드에서 기한까지 잠든다. 잠들기 전의 `wake` 는 워드를 올려 둬 바로 돌아온다.
        if ( timeout > Duration::zero() )
            (void)Futex::waitFor( _wakeWord, 0, static_cast<uint32>( timeout.toWaitMilliseconds() ) );
        _wakeWord.store( 0, std::memory_order_release );
        return false;
    }

    void INetTransport::wake()
    {
        _wakeWord.store( 1, std::memory_order_release );
        Futex::wakeAll( _wakeWord );
    }

    void INetTransport::update( MonotonicNanoseconds /*now*/ )
    {
        // UDP 처럼 시간이 흘러도 할 일이 없는 전송의 기본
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
    {
    }

    LoopbackNetwork::Transport* LoopbackNetwork::createEndpoint( uint16 port )
    {
        scoped_lock<mutex> lock{ _mutex };
        const NetAddress   address = NetAddress::makeLoopback( port );
        if ( VectorUtil::containsBy<&Transport::getLocalAddress>( _listEndpoint, address ) )
            return nullptr;
        _listEndpoint.emplace_back( this, address );
        return &_listEndpoint.back();
    }

    void LoopbackNetwork::enqueue( const NetAddress& from, const NetAddress& to, const uint8* pData, int32 size )
    {
        Transport* pReceiver = nullptr;
        {
            scoped_lock<mutex> lock{ _mutex };
            InFlight           packet;
            packet._buffer.assign( pData, static_cast<size_t>( size ) );
            packet._from = from;
            packet._to   = to;
            _listInFlight.push_back( std::move( packet ) );
            pReceiver = findEndpointLocked( to );
        }
        // 받는 엔드포인트가 `waitForReceive` 에서 자고 있으면 깨워 배달하게 한다. 엔드포인트는 망이 사는 동안 자리를 옮기지 않아 잠금 밖에서 불러도 된다.
        if ( pReceiver != nullptr )
            pReceiver->notifyActivity();
    }

    void LoopbackNetwork::deliverInFlight()
    {
        scoped_lock<mutex> lock{ _mutex };
        // 보낸 순서대로 — 한 엔드포인트가 보낸 것은 순서가 지켜진다.
        for ( InFlight& packet : _listInFlight )
        {
            Transport* const pReceiver = findEndpointLocked( packet._to );
            if ( pReceiver != nullptr )
                pReceiver->deliver( packet._from, std::move( packet._buffer ) );
            // 받을 엔드포인트가 없으면(닫힌 포트) 버린다 — UDP 와 같다.
        }
        _listInFlight.clear();
    }

    LoopbackNetwork::Transport* LoopbackNetwork::findEndpointLocked( const NetAddress& address )
    {
        for ( Transport& endpoint : _listEndpoint )
        {
            if ( endpoint.getLocalAddress() == address )
                return &endpoint;
        }
        return nullptr;
    }

    bool LoopbackNetwork::takeDatagram( Transport* pEndpoint, NetAddress& outFrom, SecretBuffer& outBuffer )
    {
        scoped_lock<mutex> lock{ _mutex };
        return pEndpoint->popInbox( outFrom, outBuffer );
    }

    bool LoopbackNetwork::hasDatagram( const Transport* pEndpoint ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return pEndpoint->hasInbox();
    }

    // ------------------------------------------------------------------------------
    // LoopbackNetwork::Transport
    // ------------------------------------------------------------------------------
    LoopbackNetwork::Transport::Transport( LoopbackNetwork* pNetwork, const NetAddress& address )
        : _pNetwork{ pNetwork }
        , _listInbox{}
        , _address{ address }
        , _bWakeRequested{ false }
        , _activityEpoch{ 0 }
    {
    }

    bool LoopbackNetwork::Transport::send( const NetAddress& to, const uint8* pData, int32 size )
    {
        const bool bInvalidPacket = size <= 0 || size > kNetMaxPacketSize || pData == nullptr;
        if ( bInvalidPacket )
            return false;
        _pNetwork->enqueue( _address, to, pData, size );
        return true;
    }

    bool LoopbackNetwork::Transport::receive( NetAddress& outFrom, SecretBuffer& outBuffer )
    {
        return _pNetwork->takeDatagram( this, outFrom, outBuffer );
    }

    bool LoopbackNetwork::Transport::waitForReceive( Duration timeout )
    {
        // 날아가는 것을 여기서도 배달한다 — 엔드포인트 스레드는 다음 기한까지 자므로 다른 엔드포인트의 `update` 가 배달해 주기를 기다리면 그 기한만큼 늦는다.
        // 세대를 먼저 읽고 편지함 · 깨움을 본다. 그 뒤에 이 주소로 보낸 패킷(`LoopbackNetwork::enqueue`)과 `wake` 는 세대를 올려 아래 대기가 바로 돌아온다.
        const Deadline deadline = Deadline::after( ClockReference::realTime(), timeout );
        for ( ;; )
        {
            const uint32 epoch = _activityEpoch.load( std::memory_order_acquire );
            _pNetwork->deliverInFlight();
            if ( _pNetwork->hasDatagram( this ) )
                return true;
            const Duration remaining = deadline.getRemaining();
            if ( _bWakeRequested.exchange( false, std::memory_order_acq_rel ) || remaining <= Duration::zero() )
                return false;
            (void)Futex::waitFor( _activityEpoch, epoch, static_cast<uint32>( remaining.toWaitMilliseconds() ) );
        }
    }

    void LoopbackNetwork::Transport::wake()
    {
        _bWakeRequested.store( true, std::memory_order_release );
        notifyActivity();
    }

    void LoopbackNetwork::Transport::notifyActivity()
    {
        _activityEpoch.fetch_add( 1, std::memory_order_release );
        Futex::wakeAll( _activityEpoch );
    }

    bool LoopbackNetwork::Transport::popInbox( NetAddress& outFrom, SecretBuffer& outBuffer )
    {
        if ( _listInbox.empty() )
            return false;
        outFrom   = _listInbox.front()._from;
        outBuffer = std::move( _listInbox.front()._buffer );
        _listInbox.pop_front();
        return true;
    }

    void LoopbackNetwork::Transport::update( MonotonicNanoseconds /*now*/ )
    {
        // 루프백은 시각을 쓰지 않는다 — 날아가는 것을 모두 배달한다
        _pNetwork->deliverInFlight();
    }

    void LoopbackNetwork::Transport::deliver( const NetAddress& from, SecretBuffer&& buffer )
    {
        _listInbox.push_back( NetReceivedDatagram{ std::move( buffer ), from } );
    }
} // namespace sw

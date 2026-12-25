#include "pch.h"

#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"

#include "Core/Base/Constants.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Network/Transport/StreamConnectionState.h"

#include <mutex>

namespace sw
{
    namespace
    {
        class LoopbackStreamTransport;

        enum class LoopbackEventKind : uint8
        {
            Opened = 0,
            Received,
            Writable,
            Closed
        };

        struct LoopbackEvent
        {
            vector<uint8>          _bytes{};
            NetAddress             _remote{};
            StreamConnectionHandle _handle{};
            StreamCloseReason      _reason{ StreamCloseReason::None };
            LoopbackEventKind      _kind{ LoopbackEventKind::Opened };
            StreamOpenOrigin       _origin{ StreamOpenOrigin::Connected };
        };

        /** @brief 연결 하나의 두 쪽 — 쪽 i 의 보낼 줄 `_arrQueue[i]` 는 쪽 1−i 가 아직 넘겨받지 않은 바이트다. */
        struct LoopbackLink
        {
            StreamSendQueue          _arrQueue[2]{};
            LoopbackStreamTransport* _arrSide[2]{ nullptr, nullptr };
            StreamConnectionHandle   _arrHandle[2]{};
            StreamCloseReason        _arrCloseReason[2]{ StreamCloseReason::None, StreamCloseReason::None };
            uint8                    _arrPaused[2]{ SW_FALSE, SW_FALSE };
            uint8                    _arrFinRequested[2]{ SW_FALSE, SW_FALSE }; ///< 이 쪽이 더 보내지 않는다(우아한 종료 — 줄이 비면 저쪽에 EOF)
            uint8                    _arrFinDelivered[2]{ SW_FALSE, SW_FALSE }; ///< 이 쪽의 EOF 를 저쪽이 넘겨받았다
            uint8                    _arrClosed[2]{ SW_FALSE, SW_FALSE };
            uint8                    _bUsed{ SW_FALSE };
        };

        /** @brief 이 전송 쪽 연결 하나 — 어느 링크의 어느 쪽인지(칸 번호 + 세대는 `SlotHandleTable` 이 든다). */
        struct LoopbackHandleSlot
        {
            int32 _linkIndex{ constant::invalid_index::kInt32 };
            uint8 _side{ 0 };
        };

        struct LoopbackStreamNetworkTestInternal
        {
            static constexpr uint16 kFirstEphemeralPort = 40000;
        };

        /** @brief 망 전체 — 잠금 하나가 링크 · 전송의 슬롯 테이블 · 이벤트 큐 · 난수를 지킨다. 콜백은 잠금 밖에서. */
        struct LoopbackNetworkState
        {
            mutable mutex                                   _mutex;
            vector<LoopbackLink>                            _listLink;
            IDAllocator<uint32, IDPolicy::Reuse>            _freeLink;
            unordered_map<uint16, LoopbackStreamTransport*> _mapListener;
            LoopbackStreamConditions                        _conditions;
            DeterministicRandom32                           _random;
            uint16                                          _nextEphemeralPort;

            int32 nextRandomInRange( int32 maxValue ) { return _random.nextInt( 1, maxValue ); } // 1..maxValue
        };

        class LoopbackStreamTransport final : public IStreamTransport
        {
        public:
            explicit LoopbackStreamTransport( LoopbackNetworkState* pState )
                : _slotTable{}
                , _listPending{}
                , _listDispatch{}
                , _settings{}
                , _stats{}
                , _pState{ pState }
                , _pHandler{}
                , _localPort{ 0 }
                , _listenPort{ 0 }
                , _bInitialized{ SW_FALSE }
            {
                ScopedLock<mutex> lock{ _pState->_mutex };
                _localPort = _pState->_nextEphemeralPort++;
            }

            ~LoopbackStreamTransport() override { shutdown(); }

            [[nodiscard]] bool initialize( IStreamHandler* pHandler, const StreamTransportDesc& settings ) override
            {
                if ( pHandler == nullptr || settings._ioThreadCount != 0 )
                {
                    SW_LOG_ERROR_ID( "LoopbackStreamTransport.LoopbackStreamTransportNeedsHandlerIoThreadCount", "LoopbackStreamTransport: needs a handler and _ioThreadCount == 0 (it is driven by pollIO)" );
                    return false;
                }
                _pHandler.set( pHandler );
                _settings.set( settings );
                _bInitialized = SW_TRUE;
                return true;
            }

            void shutdown() override
            {
                if ( _bInitialized == SW_FALSE )
                    return;
                {
                    ScopedLock<mutex> lock{ _pState->_mutex };
                    if ( _listenPort != 0 )
                        _pState->_mapListener.erase( _listenPort );
                    _listenPort = 0;
                    _slotTable.forEach( [this]( const LoopbackHandleSlot& slot )
                    { abortLinkLocked( slot._linkIndex, slot._side, StreamCloseReason::Shutdown ); } );
                }
                (void)pollIO( 0 ); // 닫힘 사건을 지금 넘긴다 — 돌아온 뒤에는 콜백이 없다
                {
                    // 저쪽이 아직 자리를 풀지 않은 링크는 이 전송을 가리킨 채 남는다 — 이 전송이 먼저 없어지면 저쪽의 자리 풀기가 없어진 전송을 읽는다.
                    // 두 쪽 모두 닫혔으므로 이 쪽 자리는 더 쓰이지 않는다(자리 풀기는 nullptr 을 "이미 풀렸다" 로 본다).
                    ScopedLock<mutex> lock{ _pState->_mutex };
                    for ( LoopbackLink& link : _pState->_listLink )
                    {
                        for ( LoopbackStreamTransport*& pSide : link._arrSide )
                        {
                            if ( pSide == this )
                                pSide = nullptr;
                        }
                    }
                }
                _bInitialized = SW_FALSE;
                // 링크 · 리슨 표에서 모두 빠졌으므로 저쪽이 더 읽지 않는다 — 다시 initialize 할 수 있게 비운다.
                _settings.reset();
                _pHandler.reset();
            }

            bool listen( const NetAddress& bindAddress ) override
            {
                ScopedLock<mutex> lock{ _pState->_mutex };
                const uint16      listenPort = bindAddress._port != 0 ? bindAddress._port : _localPort;
                if ( _pState->_mapListener.find( listenPort ) != _pState->_mapListener.end() )
                    return false;
                _pState->_mapListener[listenPort] = this;
                _listenPort                       = listenPort;
                return true;
            }

            uint16 getListenPort() const override { return _listenPort; }

            StreamConnectionHandle connect( const NetAddress& remote ) override
            {
                ScopedLock<mutex>              lock{ _pState->_mutex };
                const StreamConnectionHandle   handle          = allocateSlotLocked();
                const auto                     found           = _pState->_mapListener.find( remote._port );
                LoopbackStreamTransport* const pPeer           = found != _pState->_mapListener.end() ? found->second : nullptr;
                const bool                     bPeerListening  = pPeer != nullptr && pPeer->_bInitialized == SW_TRUE;
                const bool                     bPeerFull       = bPeerListening && pPeer->countOpenLocked() >= pPeer->_settings->_maxConnections;
                const bool                     bConnectRefused = bPeerListening == false || bPeerFull;
                if ( bPeerFull )
                    ++pPeer->_stats._arrTotal[StreamTransportStat::RejectedAtCapacityCount]; // 실제 전송의 슬롯 표와 같은 칸에 센다
                if ( bConnectRefused )
                {
                    // 실제 전송처럼 핸들은 주고 다음 pollIO 에 ConnectFailed 로 닫는다(칸은 링크 없이 섰다).
                    pushEventLocked( LoopbackEvent{ {}, remote, handle, StreamCloseReason::ConnectFailed, LoopbackEventKind::Closed } );
                    return handle;
                }
                const int32                  linkIndex  = allocateLinkLocked();
                LoopbackLink&                link       = _pState->_listLink[static_cast<size_t>( linkIndex )];
                const StreamConnectionHandle peerHandle = pPeer->allocateSlotLocked();
                link._arrSide[0]                        = this;
                link._arrSide[1]                        = pPeer;
                link._arrHandle[0]                      = handle;
                link._arrHandle[1]                      = peerHandle;
                for ( int32 side = 0; side < 2; ++side )
                {
                    const StreamTransportDesc& sideSettings = link._arrSide[side]->_settings.get();
                    // 멈춤 시한 · 빈 덩이 놓기는 흉내 내지 않는다(주기 점검이 없다 — 플랫폼 전송의 `StreamConnectionState::sweepLocked` 가 잰다)
                    link._arrQueue[side].configure( sideSettings._sendHighWatermarkBytes, sideSettings._sendLowWatermarkBytes, sideSettings._maxQueuedSendBytes, Duration::zero() );
                }
                *_slotTable.find( handle )            = LoopbackHandleSlot{ linkIndex, 0 };
                *pPeer->_slotTable.find( peerHandle ) = LoopbackHandleSlot{ linkIndex, 1 };
                pushEventLocked( LoopbackEvent{ {}, remote, handle, StreamCloseReason::None, LoopbackEventKind::Opened, StreamOpenOrigin::Connected } );
                pPeer->pushEventLocked( LoopbackEvent{ {}, NetAddress::makeLoopback( _localPort ), peerHandle, StreamCloseReason::None, LoopbackEventKind::Opened, StreamOpenOrigin::Accepted } );
                ++_stats._arrTotal[StreamTransportStat::ConnectedCount];
                ++pPeer->_stats._arrTotal[StreamTransportStat::AcceptedCount];
                return handle;
            }

            StreamSendResult send( StreamConnectionHandle handle, const uint8* pData, int32 size ) override
            {
                ScopedLock<mutex> lock{ _pState->_mutex };
                LoopbackLink*     pLink                   = findLinkLocked( handle );
                const uint8       side                    = pLink != nullptr ? _slotTable.find( handle )->_side : 0;
                const bool        bLinkUnavailableForSend = pLink == nullptr || pLink->_arrFinRequested[side] == SW_TRUE || pLink->_arrClosed[side] == SW_TRUE;
                if ( bLinkUnavailableForSend )
                    return StreamSendResult::Closed;
                const StreamSendResult result = pLink->_arrQueue[side].append( pData, size );
                if ( result != StreamSendResult::QueueFull )
                    _stats._arrTotal[StreamTransportStat::SentBytes] += static_cast<uint64>( size );
                return result;
            }

            void close( StreamConnectionHandle handle, StreamCloseMode mode ) override
            {
                ScopedLock<mutex> lock{ _pState->_mutex };
                LoopbackLink*     pLink = findLinkLocked( handle );
                if ( pLink == nullptr )
                    return;
                const LoopbackHandleSlot& slot = *_slotTable.find( handle ); // 링크를 찾았으면 칸이 산다
                const uint8               side = slot._side;
                if ( mode == StreamCloseMode::Abort )
                {
                    abortLinkLocked( slot._linkIndex, side, StreamCloseReason::LocalClose );
                    return;
                }
                if ( pLink->_arrFinRequested[side] == SW_FALSE )
                {
                    pLink->_arrFinRequested[side] = SW_TRUE;
                    pLink->_arrCloseReason[side]  = StreamCloseReason::LocalClose;
                }
            }

            void setReceivePaused( StreamConnectionHandle handle, bool bPaused ) override
            {
                ScopedLock<mutex> lock{ _pState->_mutex };
                LoopbackLink*     pLink = findLinkLocked( handle );
                if ( pLink != nullptr )
                    pLink->_arrPaused[_slotTable.find( handle )->_side] = bPaused ? SW_TRUE : SW_FALSE;
            }

            // 핸드셰이크 기한 · 주소당 상한은 흉내 내지 않는다(플랫폼 전송의 슬롯 표가 잰다 — TestStreamTransport).
            void               markHandshakeComplete( StreamConnectionHandle handle ) override { (void)handle; }
            [[nodiscard]] bool setRemoteAddress( StreamConnectionHandle handle, const NetAddress& remote ) override
            {
                (void)remote;
                ScopedLock<mutex> lock{ _pState->_mutex };
                return findLinkLocked( handle ) != nullptr;
            }

            int32 pollIO( int32 timeoutMilli ) override
            {
                (void)timeoutMilli; // 루프백은 기다릴 것이 없다 — 저쪽이 쓴 것은 이미 망에 있다
                {
                    ScopedLock<mutex> lock{ _pState->_mutex };
                    transferLocked();
                    _listDispatch.clear();
                    _listDispatch.swap( _listPending );
                }
                for ( LoopbackEvent& event : _listDispatch )
                {
                    switch ( event._kind )
                    {
                        case LoopbackEventKind::Opened:
                        {
                            _pHandler->onStreamOpened( event._handle, event._remote, event._origin );
                            break;
                        }
                        case LoopbackEventKind::Received:
                        {
                            _pHandler->onStreamReceived( event._handle, event._bytes.data(), static_cast<int32>( event._bytes.size() ) );
                            break;
                        }
                        case LoopbackEventKind::Writable:
                        {
                            _pHandler->onStreamWritable( event._handle );
                            break;
                        }
                        case LoopbackEventKind::Closed:
                        {
                            _pHandler->onStreamClosed( event._handle, event._reason );
                            ScopedLock<mutex> lock{ _pState->_mutex };
                            freeSlotLocked( event._handle );
                            break;
                        }
                    }
                }
                return static_cast<int32>( _listDispatch.size() );
            }

            NetAddress getRemoteAddress( StreamConnectionHandle handle ) const override
            {
                ScopedLock<mutex>   lock{ _pState->_mutex };
                const LoopbackLink* pLink = const_cast<LoopbackStreamTransport*>( this )->findLinkLocked( handle );
                if ( pLink == nullptr )
                    return NetAddress{};
                const uint8                    peerSide = static_cast<uint8>( 1 - _slotTable.find( handle )->_side );
                const LoopbackStreamTransport* pPeer    = pLink->_arrSide[peerSide];
                if ( pPeer == nullptr )
                    return NetAddress{}; // 저쪽 전송을 이미 내렸다
                return NetAddress::makeLoopback( peerSide == 1 ? pPeer->_listenPort : pPeer->_localPort );
            }

            StreamTransportStats getStats() const override
            {
                ScopedLock<mutex>    lock{ _pState->_mutex };
                StreamTransportStats stats = _stats;
                stats._openCount           = countOpenLocked();
                return stats;
            }

            void pushEventLocked( LoopbackEvent&& event ) { _listPending.push_back( std::move( event ) ); }

        private:
            StreamConnectionHandle allocateSlotLocked() { return _slotTable.insert( LoopbackHandleSlot{} ); }

            void freeSlotLocked( StreamConnectionHandle handle )
            {
                LoopbackHandleSlot slot{};
                if ( _slotTable.take( handle, slot ) == false )
                    return;
                const int32 linkIndex = slot._linkIndex;
                ++_stats._arrTotal[StreamTransportStat::ClosedCount];
                if ( linkIndex >= 0 )
                {
                    LoopbackLink& link             = _pState->_listLink[static_cast<size_t>( linkIndex )];
                    const bool    bLinkFullyClosed = link._arrClosed[0] == SW_TRUE && link._arrClosed[1] == SW_TRUE && link._bUsed == SW_TRUE;
                    if ( bLinkFullyClosed )
                    {
                        // 두 쪽이 모두 닫힘을 넘겨받았는지는 두 번째 free 가 본다 — 처음 free 에서 링크를 지우면 저쪽 자리가 지운 링크를 가리킨다.
                        const uint8                  otherSide   = static_cast<uint8>( 1 - slot._side );
                        LoopbackStreamTransport*     pOther      = link._arrSide[otherSide];
                        const StreamConnectionHandle otherHandle = link._arrHandle[otherSide];
                        const bool                   bOtherFreed = pOther == nullptr || pOther->_slotTable.find( otherHandle ) == nullptr;
                        if ( bOtherFreed )
                        {
                            link = LoopbackLink{};
                            _pState->_freeLink.push( static_cast<uint32>( linkIndex ) );
                        }
                    }
                }
            }

            int32 allocateLinkLocked()
            {
                const uint32 linkIndex = _pState->_freeLink.reserve( _pState->_listLink );
                if ( linkIndex == _pState->_listLink.size() )
                    _pState->_listLink.emplace_back();
                _pState->_listLink[linkIndex]._bUsed = SW_TRUE;
                return static_cast<int32>( linkIndex );
            }

            LoopbackLink* findLinkLocked( StreamConnectionHandle handle )
            {
                const LoopbackHandleSlot* const pSlot = _slotTable.find( handle );
                if ( pSlot == nullptr || pSlot->_linkIndex < 0 )
                    return nullptr; // 낡은 핸들이거나 연결하지 못한 칸
                return &_pState->_listLink[static_cast<size_t>( pSlot->_linkIndex )];
            }

            int32 countOpenLocked() const { return static_cast<int32>( _slotTable.size() ); }

            void abortLinkLocked( int32 linkIndex, uint8 side, StreamCloseReason reason )
            {
                if ( linkIndex < 0 )
                    return;
                LoopbackLink& link = _pState->_listLink[static_cast<size_t>( linkIndex )];
                for ( uint8 index = 0; index < 2; ++index )
                {
                    link._arrQueue[index].clear();
                    if ( link._arrClosed[index] == SW_TRUE )
                        continue;
                    link._arrClosed[index]             = SW_TRUE;
                    const StreamCloseReason sideReason = index == side ? reason : StreamCloseReason::Reset;
                    link._arrSide[index]->pushEventLocked( LoopbackEvent{ {}, {}, link._arrHandle[index], sideReason, LoopbackEventKind::Closed } );
                }
            }

            /** @brief 이 전송이 받는 쪽인 링크마다 저쪽 보낼 줄에서 바이트를 넘겨받고, EOF · 닫힘을 정합니다. */
            void transferLocked()
            {
                int32 budget = _pState->_conditions._maxBytesPerPoll > 0 ? _pState->_conditions._maxBytesPerPoll : 0x7FFFFFFF;
                // 칸 표는 도는 동안 바뀌지 않는다 — 사건만 쌓고 칸을 놓는 일(`freeSlotLocked`)은 넘긴 뒤 pollIO 가 한다.
                _slotTable.forEach( [this, &budget]( const LoopbackHandleSlot& slot )
                {
                    if ( slot._linkIndex < 0 )
                        return;
                    LoopbackLink& link     = _pState->_listLink[static_cast<size_t>( slot._linkIndex )];
                    const uint8   side     = slot._side;
                    const uint8   peerSide = static_cast<uint8>( 1 - side );
                    if ( link._arrClosed[side] == SW_TRUE )
                        return;
                    StreamSendQueue& queue = link._arrQueue[peerSide];
                    while ( true )
                    {
                        const bool bCanDeliver = link._arrPaused[side] == SW_FALSE && queue.isEmpty() == false && budget > 0;
                        if ( bCanDeliver == false )
                            break;
                        int32 take = queue.getQueuedBytes();
                        if ( _pState->_conditions._maxChunkBytes > 0 )
                            take = MathUtil::min( take, _pState->nextRandomInRange( _pState->_conditions._maxChunkBytes ) );
                        take = MathUtil::min( take, budget );
                        LoopbackEvent  event{ {}, {}, link._arrHandle[side], StreamCloseReason::None, LoopbackEventKind::Received };
                        StreamSendSpan arrSpan[8];
                        const int32    spanCount = queue.collectSpans( arrSpan, 8, take );
                        for ( int32 index = 0; index < spanCount; ++index )
                        {
                            event._bytes.insert( event._bytes.end(), arrSpan[index]._pData, arrSpan[index]._pData + arrSpan[index]._size );
                        }
                        const int32 moved = static_cast<int32>( event._bytes.size() );
                        budget -= moved;
                        _stats._arrTotal[StreamTransportStat::ReceivedBytes] += static_cast<uint64>( moved );
                        ++_stats._arrTotal[StreamTransportStat::ReceiveCallCount];
                        pushEventLocked( std::move( event ) );
                        if ( queue.consume( moved ) && link._arrSide[peerSide] != nullptr ) // 먼저 내린 저쪽은 nullptr
                            link._arrSide[peerSide]->pushEventLocked( LoopbackEvent{ {}, {}, link._arrHandle[peerSide], StreamCloseReason::None, LoopbackEventKind::Writable } );
                    }
                    // 저쪽의 EOF — 저쪽 줄을 다 넘겨받은 뒤. 이쪽이 아직 닫지 않았으면 실제 전송처럼 이쪽도 우아하게 닫는다(반쯤 열린 연결은 두지 않는다).
                    const bool bPeerFinPending = link._arrFinRequested[peerSide] == SW_TRUE && queue.isEmpty() && link._arrFinDelivered[peerSide] == SW_FALSE;
                    if ( bPeerFinPending )
                    {
                        link._arrFinDelivered[peerSide] = SW_TRUE;
                        if ( link._arrFinRequested[side] == SW_FALSE )
                        {
                            link._arrFinRequested[side] = SW_TRUE;
                            link._arrCloseReason[side]  = StreamCloseReason::RemoteClose;
                        }
                    }
                    completeLinkLocked( link );
                } );
            }

            /** @brief 두 쪽 EOF 가 모두 넘어갔으면 각 쪽에 닫힘을 한 번 냅니다. */
            static void completeLinkLocked( LoopbackLink& link )
            {
                if ( link._arrFinDelivered[0] == SW_FALSE || link._arrFinDelivered[1] == SW_FALSE )
                    return;
                for ( uint8 index = 0; index < 2; ++index )
                {
                    if ( link._arrClosed[index] == SW_TRUE )
                        continue;
                    link._arrClosed[index] = SW_TRUE;
                    link._arrSide[index]->pushEventLocked( LoopbackEvent{ {}, {}, link._arrHandle[index], link._arrCloseReason[index], LoopbackEventKind::Closed } );
                }
            }

        private:
            SlotHandleTable<LoopbackHandleSlot, SlotTableSync::External> _slotTable;    ///< 이 전송 쪽 연결(칸 번호 + 세대) — 망 잠금이 지킨다
            vector<LoopbackEvent>                                        _listPending;  ///< 망 잠금 안에서 쌓인 사건
            vector<LoopbackEvent>                                        _listDispatch; ///< pollIO 스레드 전용 — 잠금 밖에서 넘긴다
            OnceInit<StreamTransportDesc>                                _settings;     ///< initialize 가 한 번 정한다 — 저쪽 전송이 망 잠금 아래에서 읽는다.
            StreamTransportStats                                         _stats;
            LoopbackNetworkState* const                                  _pState; ///< 생성자에서 받는다(망이 전송보다 오래 산다).
            OnceInit<IStreamHandler*>                                    _pHandler;
            uint16                                                       _localPort; ///< 이 전송이 건 연결의 "보낸 쪽 포트"(저쪽의 getRemoteAddress)
            uint16                                                       _listenPort;
            uint8                                                        _bInitialized;
        };
    } // namespace

    struct LoopbackStreamNetwork::State : LoopbackNetworkState
    {
    };

    LoopbackStreamNetwork::LoopbackStreamNetwork( uint32 seed )
        : _state{ make_unique<State>() }
    {
        _state->_random.setSeed( seed );
        _state->_nextEphemeralPort = LoopbackStreamNetworkTestInternal::kFirstEphemeralPort;
    }

    LoopbackStreamNetwork::~LoopbackStreamNetwork() = default;

    unique_ptr<IStreamTransport> LoopbackStreamNetwork::createTransport()
    {
        return make_unique<LoopbackStreamTransport>( _state.get() );
    }

    void LoopbackStreamNetwork::setConditions( const LoopbackStreamConditions& conditions )
    {
        ScopedLock<mutex> lock{ _state->_mutex };
        _state->_conditions = conditions;
    }
} // namespace sw

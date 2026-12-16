#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Concurrency/ThreadName.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Base/FoundationThreadAccess.h"
#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Network/Transport/NativeSocketAddress.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"
#include "Foundation/Network/Transport/StreamConnectionState.h"
#include "Foundation/Network/Transport/StreamConnectionTable.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <thread>
#include <unistd.h>

namespace sw
{
    /**
     * @brief 리눅스 epoll 스트림 전송 — I/O 스레드마다 epoll 하나(에지 트리거)와 eventfd 하나, 연결은 돌림차례로 한 루프가 소유합니다.
     * @details `StreamTransportFactory::createPlatformTransport` 는 이 파일 끝에 있다(플랫폼 폴더라 이 플랫폼에서만 지어진다). OS 타입은 .cpp 의 `State` 에만 있다.
     */
    class EpollStreamTransport final : public IStreamTransport
    {
    public:
        EpollStreamTransport();
        ~EpollStreamTransport() override;

        [[nodiscard]] bool     initialize( IStreamHandler* pHandler, const StreamTransportDesc& settings ) override;
        void                   shutdown() override;
        [[nodiscard]] bool     listen( const NetAddress& bindAddress ) override;
        uint16                 getListenPort() const override;
        StreamConnectionHandle connect( const NetAddress& remote ) override;
        StreamSendResult       send( StreamConnectionHandle handle, const uint8* pData, int32 size ) override;
        void                   close( StreamConnectionHandle handle, StreamCloseMode mode ) override;
        void                   setReceivePaused( StreamConnectionHandle handle, bool bPaused ) override;
        void                   markHandshakeComplete( StreamConnectionHandle handle ) override;
        [[nodiscard]] bool     setRemoteAddress( StreamConnectionHandle handle, const NetAddress& remote ) override;
        int32                  pollIO( int32 timeoutMilli ) override;
        NetAddress             getRemoteAddress( StreamConnectionHandle handle ) const override;
        StreamTransportStats   getStats() const override;

        struct State;

    private:
        unique_ptr<State> _state;
    };
} // namespace sw

namespace sw
{
    namespace
    {

        struct EpollStreamTransportInternal
        {
            static constexpr int32 kEventBatch    = 64;
            static constexpr int32 kLoopWaitMilli = 100;
            /// 루프 차례 한 번에 받는 연결 수 상한(Netty `maxMessagesPerRead` 16 의 받기 자리). 수락 폭주가 루프 0 의 연결 읽기 · 명령을 굶기지 않게 하고, 남은 것은 다음 차례가 잇는다.
            static constexpr int32  kMaxAcceptsPerTurn = 64;
            static constexpr uint64 kListenTag         = ~0ull;      ///< epoll 데이터. 리슨 소켓이다(연결은 핸들 packed 값이며, 세대가 0xFFFFFFFF 에 닿기 전에는 겹치지 않는다).
            static constexpr uint64 kWakeTag           = ~0ull - 1u; ///< epoll 데이터. eventfd 이다.

            /** @brief accept4 가 fd · 메모리 한도에 닿았는가입니다. 백로그는 그대로 남고, 에지 트리거라 다음 연결이 오기 전에는 다시 알리지 않는다. */
            static bool isAcceptLimitError( int32 error ) { return error == EMFILE || error == ENFILE || error == ENOBUFS || error == ENOMEM; }
            static bool isWouldBlock( int32 error ) { return error == EAGAIN || error == EWOULDBLOCK; }
        };

        /** @brief 읽기 차례가 어디서 왔는지입니다. 준비 목록에 오른 연결은 그 차례에만 읽어 한 루프 차례에 예산을 한 번만 쓴다. */
        enum class EpollReadTurn : uint8
        {
            Event, ///< epoll 사건 · 맡긴 할 일 · 연결 완료
            Ready  ///< 앞 차례에 예산을 다 써 준비 목록에 올랐다
        };

        /**
         * @class EpollConnection
         * @brief 연결 슬롯 하나의 epoll 몫입니다(fd · 루프 번호 · 읽기 차례 · 보내기 비우기 · 다른 스레드가 맡긴 할 일). 상태 전이 규칙은 `StreamConnectionState` 가 정한다.
         * @details `…Locked` 멤버는 부르는 쪽이 `getMutex()` 를 잡은 채로 부른다 — 수송 객체가 콜백 · recv 를 잠금 밖에서 하도록 잠금 범위를 직접 정한다.
         *          루프 번호는 열 때 정하고 슬롯이 비기 전에는 바뀌지 않아 잠금 없이 읽는다(`getLoopIndex`). 준비 통지라 걸린 작업이 없어 `Retiring` 을 거치지 않는다.
         */
        class EpollConnection final : public StreamConnectionState
        {
        public:
            /** @brief 보내기를 비운 결과입니다. 통계는 수송 객체가 더한다. */
            struct FlushResult
            {
                uint64 _sentBytes{ 0 };
                uint64 _sendCallCount{ 0 };
                uint8  _bWritable{ SW_FALSE }; ///< 높은 워터마크를 넘었던 큐가 내려왔고 연결이 열려 있다 — 쓰기 가능을 알릴 차례다
            };

            EpollConnection()
                : StreamConnectionState{}
                , _fd{ -1 }
                , _releaseFd{ -1 }
                , _loopIndex{ 0 }
                , _bReadPending{ SW_FALSE }
                , _bAbortRequested{ SW_FALSE }
                , _bOpenPending{ SW_FALSE }
                , _bAbortiveRelease{ SW_FALSE }
                , _bReadyQueued{ SW_FALSE }
            {
            }

            /** @brief 이 슬롯을 가진 루프입니다. 잠금 없이 읽는 값은 거르기용이고, 주인 판정은 잠금 안에서 다시 읽는다(열 때만 바뀐다). */
            int32 getLoopIndex() const { return _loopIndex.load( std::memory_order_relaxed ); }
            bool  hasSocketLocked() const { return _fd >= 0; }
            bool  isClosedLocked() const { return getPhaseLocked() == StreamConnectionPhase::Closed; }
            bool  isConnectingLocked() const { return getPhaseLocked() == StreamConnectionPhase::Connecting; }

            /** @brief 사건 @p eventHandle 이 지금 이 슬롯(같은 세대 · 같은 루프)의 것인지입니다 — 같은 배치의 앞에서 닫혀 슬롯이 다른 연결로 다시 쓰였으면 옛 fd 의 사건이다. */
            bool isEventCurrentLocked( StreamConnectionHandle eventHandle, int32 loopIndex ) const { return isCurrentGenerationLocked( eventHandle ) && getLoopIndex() == loopIndex; }

            /** @brief 빈 슬롯을 fd @p fd 의 연결로 엽니다(잠금 안). */
            void openLocked( int32 fd, const NetAddress& remote, StreamConnectionPhase phase, int32 loopIndex, const StreamTransportDesc& settings )
            {
                openStateLocked( remote, phase, settings );
                _fd = fd;
                _loopIndex.store( loopIndex, std::memory_order_relaxed );
                _bReadPending    = SW_FALSE;
                _bAbortRequested = SW_FALSE;
                _bOpenPending    = SW_FALSE;
                _bReadyQueued    = SW_FALSE;
            }

            /** @brief 읽기 예산을 다 써 루프의 준비 목록에 올렸음을 적습니다(잠금 안). 이미 올라 있으면 false 다. */
            bool markReadyQueuedLocked()
            {
                if ( _bReadyQueued == SW_TRUE )
                    return false;
                _bReadyQueued = SW_TRUE;
                return true;
            }

            /** @brief 바로 연결됐음을 적습니다(잠금 안). 열림은 루프에서 처리한다. */
            void markOpenPendingLocked() { _bOpenPending = SW_TRUE; }

            /**
             * @brief 연결을 닫힘으로 둡니다(잠금 안, 어느 스레드든). fd 번호는 루프 스레드가 슬롯을 비울 때 놓는다(`freeOnLoopLocked`).
             * @details 여기서 close 하면 루프 스레드가 잠금 밖에서 recv 하는 사이 그 번호가 다른 소켓 · 파일로 다시 쓰여 남의 바이트를 읽는다.
             *          닫힌 연결은 읽기 차례가 오지 않으므로(`beginReadLocked`) 번호만 쥐고 있어도 더 읽지 않는다.
             */
            void closeFdLocked( StreamCloseReason reason, bool bAbortive )
            {
                if ( _fd < 0 )
                    return;
                _releaseFd        = _fd;
                _bAbortiveRelease = bAbortive ? SW_TRUE : SW_FALSE;
                _fd               = -1;
                markClosedLocked( reason );
            }

            /** @brief 닫힘으로 둔 fd 를 실제로 닫습니다. 루프 스레드(또는 루프가 모두 멈춘 뒤의 shutdown)만 부른다 — 그 스레드만 잠금 밖에서 fd 를 쓴다. */
            void releaseFdOnLoopLocked()
            {
                if ( _releaseFd < 0 )
                    return;
                if ( _bAbortiveRelease == SW_TRUE )
                    PlatformSocketUtil::closeAbortive( static_cast<uint64>( _releaseFd ) ); // close 가 epoll 등록도 지운다(dup 하지 않았다).
                else
                    ::close( _releaseFd );
                _releaseFd = -1;
            }

            /** @brief 슬롯을 비웁니다(잠금 안, 루프 스레드만). 닫힘으로 둔 fd 를 놓고 상태를 빈 슬롯으로 돌린다(`StreamConnectionState::freeLocked`). */
            void freeOnLoopLocked()
            {
                releaseFdOnLoopLocked();
                freeLocked();
            }

            /** @brief 큐를 EAGAIN 까지 보냅니다(잠금 안). 닫는 중이고 큐가 비면 FIN 을 보내고, 상대의 FIN 도 받았으면 닫는다. */
            FlushResult flushLocked()
            {
                FlushResult result{};
                bool        bWritable = false;
                while ( _fd >= 0 && _sendQueue.isEmpty() == false )
                {
                    StreamSendSpan arrSpan[kMaxSendSpans];
                    iovec          arrVector[kMaxSendSpans];
                    const int32    spanCount = _sendQueue.collectSpans( arrSpan, kMaxSendSpans, kMaxSendBytes );
                    for ( int32 index = 0; index < spanCount; ++index )
                    {
                        arrVector[index].iov_base = const_cast<uint8*>( arrSpan[index]._pData );
                        arrVector[index].iov_len  = static_cast<size_t>( arrSpan[index]._size );
                    }
                    msghdr message{};
                    message.msg_iov    = arrVector;
                    message.msg_iovlen = static_cast<size_t>( spanCount );
                    const ssize_t sent = sendmsg( _fd, &message, MSG_NOSIGNAL );
                    if ( sent < 0 )
                    {
                        if ( EpollStreamTransportInternal::isWouldBlock( errno ) == false && errno != EINTR )
                            closeFdLocked( StreamCloseReason::Reset, true );
                        break; // EAGAIN 이다. EPOLLOUT 이 이어서 보낸다.
                    }
                    bWritable = _sendQueue.consume( static_cast<int32>( sent ) ) || bWritable;
                    result._sentBytes += static_cast<uint64>( sent );
                    ++result._sendCallCount;
                }
                if ( _fd >= 0 )
                {
                    SendFlushedStep step = takeSendFlushedStepLocked();
                    if ( step == SendFlushedStep::ShutdownSend )
                    {
                        (void)::shutdown( _fd, SHUT_WR );
                        step = takeSendFlushedStepLocked();
                    }
                    if ( step == SendFlushedStep::CloseGraceful )
                        closeFdLocked( getCloseReasonLocked(), false );
                }
                result._bWritable = ( bWritable && getPhaseLocked() == StreamConnectionPhase::Open ) ? SW_TRUE : SW_FALSE;
                return result;
            }

            /** @brief 닫혔으면 정리할 핸들 · 이유를 담고 true 입니다(잠금 안). 부르는 쪽이 잠금을 푼 뒤 닫힘을 알리고 `freeLocked` 한다. */
            bool findClosedLocked( uint32 index, StreamConnectionHandle& outHandle, StreamCloseReason& outReason ) const
            {
                if ( isClosedLocked() == false )
                    return false;
                outHandle = makeHandle( index );
                outReason = getCloseReasonLocked();
                return true;
            }

            /**
             * @brief 읽을 차례인지 봅니다(잠금 안). 읽을 차례면 fd · 핸들을 담고 true 다. 멈춰 있으면 다음 재개 때 읽도록 적어 둔다.
             * @details 준비 목록에 오른 연결은 그 차례(@p turn == Ready)에만 읽는다. 사건 차례가 또 읽으면 한 루프 차례에 예산을 두 번 쓴다.
             */
            bool beginReadLocked( uint32 index, EpollReadTurn turn, int32& outFd, StreamConnectionHandle& outHandle )
            {
                if ( turn == EpollReadTurn::Ready )
                    _bReadyQueued = SW_FALSE;
                else if ( _bReadyQueued == SW_TRUE )
                    return false;
                if ( canReceiveLocked() == false )
                    return false;
                if ( isReceivePausedLocked() )
                {
                    _bReadPending = SW_TRUE;
                    return false;
                }
                outFd     = _fd;
                outHandle = makeHandle( index );
                return true;
            }

            /**
             * @brief 받은 바이트가 없던 recv 의 결과를 반영합니다(잠금 안). 다시 읽어야 하면(EINTR) true 다.
             * @details 0 은 상대의 FIN 이다(`markRemoteFinishedLocked`). EAGAIN 이면 다음 에지를 기다린다. 그 밖의 오류는 끊는다.
             */
            bool finishReadLocked( ssize_t received, int32 error, Duration closeLinger, FlushResult& outFlush )
            {
                if ( received == 0 )
                {
                    markRemoteFinishedLocked( closeLinger );
                    outFlush = flushLocked();
                    return false;
                }
                if ( EpollStreamTransportInternal::isWouldBlock( error ) )
                    return false;
                if ( error != EINTR )
                {
                    closeFdLocked( StreamCloseReason::Reset, true );
                    return false;
                }
                return true;
            }

            /** @brief 연결 중이던 fd 의 결과를 반영합니다(잠금 안). 열렸으면 핸들 · 상대 주소를 담고 true, 실패면 닫는다. */
            bool completeConnectLocked( uint32 index, bool bTCPNoDelay, StreamConnectionHandle& outHandle, NetAddress& outRemote )
            {
                if ( isConnectingLocked() == false )
                    return false;
                int32     error  = 0;
                socklen_t length = sizeof( error );
                (void)getsockopt( _fd, SOL_SOCKET, SO_ERROR, &error, &length );
                if ( error != 0 )
                {
                    closeFdLocked( StreamCloseReason::ConnectFailed, true );
                    return false;
                }
                PlatformSocketUtil::setNoDelay( static_cast<uint64>( _fd ), bTCPNoDelay );
                (void)markConnectedLocked(); // 위에서 연결 중임을 봤다
                outHandle = makeHandle( index );
                outRemote = _remote;
                return true;
            }

            /** @brief 다른 스레드가 맡긴 할 일을 반영합니다(잠금 안). 열기 · 읽기가 남았으면 @p outbOpen · @p outbRead 를 켠다. */
            FlushResult applyCommandLocked( bool& outbOpen, bool& outbRead )
            {
                FlushResult flush{};
                if ( _bAbortRequested == SW_TRUE )
                {
                    _bAbortRequested = SW_FALSE;
                    closeFdLocked( StreamCloseReason::LocalClose, true );
                }
                else if ( getPhaseLocked() == StreamConnectionPhase::Closing )
                {
                    flush = flushLocked();
                }
                outbOpen      = _bOpenPending == SW_TRUE;
                _bOpenPending = SW_FALSE;
                outbRead      = _bReadPending == SW_TRUE && isReceivePausedLocked() == false;
                if ( outbRead )
                    _bReadPending = SW_FALSE;
                return flush;
            }

            /** @brief 받기 쉼 · 연결 시한 · 우아한 종료 상한을 넘었으면 닫습니다(잠금 안, 주기 점검). 멈추는 중이면 살아 있는 연결을 닫는다(shutdown 이 테이블을 훑은 뒤에 받은 연결이다). */
            void closeIfExpiredLocked( MonotonicNanoseconds now, Duration idleTimeout, bool bStopping )
            {
                const bool bLive = getPhaseLocked() != StreamConnectionPhase::Free && isClosedLocked() == false;
                if ( bStopping && bLive )
                    closeFdLocked( StreamCloseReason::Shutdown, true );
                {
                    const optional<StreamCloseReason> reason = findExpiredCloseLocked( now, idleTimeout );
                    if ( reason.has_value() )
                        closeFdLocked( *reason, true );
                }
            }

            /** @brief 수송을 닫을 때 살아 있는 연결을 끊습니다(잠금 안). 끊었으면 루프가 닫힘을 내도록 true 다. */
            bool closeForShutdownLocked()
            {
                if ( getPhaseLocked() == StreamConnectionPhase::Free )
                    return false;
                closeFdLocked( StreamCloseReason::Shutdown, true );
                return true;
            }

            /**
             * @brief 보낼 바이트를 큐에 넣습니다(잠금 안). 큐가 비어 있었고 열려 있으면 바로 보낸다(쓰기 가능 알림은 큐가 넘친 적이 없으면 오지 않는다).
             * @return 살아 있는 열린 · 연결 중 연결이 아니면 닫힘이다.
             */
            StreamSendResult appendSendLocked( StreamConnectionHandle handle, const uint8* pData, int32 size, FlushResult& outFlush )
            {
                if ( canQueueSendLocked( handle ) == false )
                    return StreamSendResult::Closed;
                const bool             bWasEmpty       = _sendQueue.isEmpty();
                const StreamSendResult result          = _sendQueue.append( pData, size );
                const bool             bShouldFlushNow = result != StreamSendResult::QueueFull && bWasEmpty && getPhaseLocked() == StreamConnectionPhase::Open;
                if ( bShouldFlushNow )
                    outFlush = flushLocked();
                return result;
            }

            /** @brief 닫기를 요청합니다(잠금 안). 루프에 맡길 일이 생겼으면 true 다 — 끊기는 루프가, 우아한 종료는 큐를 비운 뒤 상대의 FIN 을 읽어 끝낸다. */
            bool requestCloseLocked( StreamConnectionHandle handle, StreamCloseMode mode, Duration closeLinger )
            {
                const CloseRequest request = StreamConnectionState::requestCloseLocked( handle, mode, closeLinger );
                if ( request == CloseRequest::Abort )
                    _bAbortRequested = SW_TRUE;
                else if ( request == CloseRequest::Graceful )
                    _bReadPending = SW_TRUE; // 상대의 FIN 을 읽어야 끝난다.
                // 이미 우아한 종료 중이면 할 일은 없지만 루프가 큐를 한 번 더 비운다.
                return request != CloseRequest::Ignore || ( isLiveLocked( handle ) && getPhaseLocked() == StreamConnectionPhase::Closing );
            }

        private:
            int32         _fd;
            int32         _releaseFd;            ///< 닫힘으로 뒀지만 아직 놓지 않은 fd 번호 — 루프 스레드만 놓는다(`releaseFdOnLoopLocked`)
            atomic<int32> _loopIndex;            ///< 쓰기는 열 때(잠금 안)뿐이다. 훑기가 잠금 없이 걸러 읽으므로 원자 값이다
            uint8         _bReadPending     : 1; ///< 멈춘 동안 에지를 받았다. 다시 읽을 때 EAGAIN 까지 읽는다.
            uint8         _bAbortRequested  : 1;
            uint8         _bOpenPending     : 1; ///< 연결이 즉시 성공했다. 루프가 연다.
            uint8         _bAbortiveRelease : 1; ///< `_releaseFd` 를 놓을 때 RST 로 끊는다
            uint8         _bReadyQueued     : 1; ///< 읽기 예산을 다 써 준비 목록에 올랐다. 에지 트리거라 새 에지 없이도 다음 루프 차례가 이어 읽는다
        };

        struct EpollLoop
        {
            mutex                          _commandMutex;
            vector<uint32>                 _listCommandIndex; ///< 다른 스레드가 맡긴 할 일(닫기, 읽기 재개, 열기).
            vector<uint32>                 _listJobIndex;     ///< 루프 스레드 전용. 할 일을 맞바꿔서 꺼낸다.
            vector<StreamConnectionHandle> _listReadyHandle;  ///< 루프 스레드 전용. 읽기 예산을 다 써 다음 차례에 이어 읽을 연결(epoll(7) 의 준비 목록)
            vector<StreamConnectionHandle> _listReadyJob;     ///< 루프 스레드 전용. 이번 차례에 읽을 준비 목록(맞바꿔서 꺼낸다)
            StreamReceiveScratch           _receiveScratch;   ///< 루프 스레드 전용 읽기 버퍼(`_receiveChunkBytes`). 넘긴 바이트를 지운다
            sw::thread                     _thread;
            int32                          _epollFd{ -1 };
            int32                          _wakeFd{ -1 };
        };
    } // namespace
} // namespace sw

namespace sw
{
    struct EpollStreamTransport::State
    {
        using Internal = EpollStreamTransportInternal;

        StreamConnectionTable<EpollConnection> _table;
        vector<unique_ptr<EpollLoop>>          _listLoop;
        int32                                  _loopCount{ 0 };
        OnceInit<StreamTransportDesc>          _settings;          ///< initialize 가 I/O 스레드를 띄우기 전에 한 번 정한다(shutdown 이 비운다).
        OnceInit<IStreamHandler*>              _pHandler;          ///< 위와 같다.
        MonotonicNanoseconds                   _manualNextSweep{}; ///< `pollIO` 로 도는 루프 0 의 다음 시한 점검 시각.
        int32                                  _listenFd{ -1 };
        atomic<uint32>                         _nextLoop{ 0 };
        atomic<bool>                           _bAcceptRetryDue{ false };    ///< accept4 가 자원 한도로 멈췄다. 루프 0 의 다음 쓸기가 다시 받는다
        atomic<bool>                           _bAcceptContinue{ false };    ///< 차례 상한(`kMaxAcceptsPerTurn`)에서 멈췄다 — 백로그가 남았다. 루프 0 의 다음 차례가 기다리지 않고 잇는다(에지 트리거라 새 알림이 없다)
        atomic<bool>                           _bAcceptLimitWarned{ false }; ///< 한도 경고를 냈다. 받기가 한 번 성공하면 내린다
        StopSource                             _stop;
        uint16                                 _listenPort{ 0 };
        uint8                                  _bThreaded{ SW_FALSE };
        uint8                                  _bInitialized{ SW_FALSE };

        /**
         * @brief 루프 하나를 반환합니다. 루프 테이블(`_listLoop`)은 initialize 뒤 바뀌지 않으므로 const 로 읽습니다.
         * @note 비 const `operator[]` 는 경합 검출기에 쓰기로 잡힌다. 루프 스레드 여럿과 부르는 스레드가 함께 읽으면 경합 보고가 난다.
         */
        EpollLoop& getLoop( int32 loopIndex ) const { return *_listLoop[static_cast<size_t>( loopIndex )]; }

        /** @brief 새 연결 슬롯을 엽니다. 표가 가득 찼거나 받은 연결이 주소당 상한을 넘으면 nullptr 이다(부르는 쪽이 fd 를 닫는다). */
        EpollConnection* allocateConnection( int32 fd, const NetAddress& remote, StreamConnectionPhase phase, StreamConnectionHandle& outHandle )
        {
            const int32 loopIndex = static_cast<int32>( _nextLoop.fetch_add( 1, std::memory_order_relaxed ) % static_cast<uint32>( _loopCount ) );
            auto        fnOpen    = [&]( EpollConnection& connection, uint32 )
            { connection.openLocked( fd, remote, phase, loopIndex, _settings.get() ); };
            if ( phase == StreamConnectionPhase::Open )
                return _table.allocateAccepted( remote, _settings.get(), fnOpen, outHandle ); // 바로 열리는 것은 받은 연결뿐이다
            return _table.allocate( fnOpen, outHandle );
        }

        bool registerFd( int32 loopIndex, int32 fd, uint64 tag )
        {
            epoll_event event{};
            event.events   = EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLET;
            event.data.u64 = tag;
            return epoll_ctl( getLoop( loopIndex )._epollFd, EPOLL_CTL_ADD, fd, &event ) == 0;
        }

        void wakeLoop( int32 loopIndex )
        {
            const uint64 value = 1;
            (void)::write( getLoop( loopIndex )._wakeFd, &value, sizeof( value ) );
        }

        void scheduleCommand( int32 loopIndex, uint32 index )
        {
            {
                EpollLoop&        loop = getLoop( loopIndex );
                ScopedLock<mutex> lock{ loop._commandMutex };
                loop._listCommandIndex.push_back( index );
            }
            wakeLoop( loopIndex );
        }

        /** @brief 보내기를 비운 결과의 통계를 더하고 쓰기 가능 여부를 돌려줍니다. */
        bool addFlushStats( const EpollConnection::FlushResult& flush )
        {
            if ( flush._sendCallCount > 0 )
                _table.getCounters().addSent( flush._sentBytes, flush._sendCallCount );
            return flush._bWritable == SW_TRUE;
        }

        // ---- 루프 스레드 ----

        /** @brief 닫혔으면 콜백을 내고 슬롯을 반환합니다(루프 스레드만 호출합니다. 연결의 소유자이기 때문입니다). */
        void retireIfClosed( EpollConnection& connection, uint32 index )
        {
            StreamConnectionHandle handle{};
            StreamCloseReason      reason = StreamCloseReason::None;
            {
                ScopedLock<mutex> lock{ connection.getMutex() };
                if ( connection.findClosedLocked( index, handle, reason ) == false )
                    return;
            }
            _pHandler->onStreamClosed( handle, reason );
            _table.release( connection, index, []( EpollConnection& freed )
            { freed.freeOnLoopLocked(); } );
        }

        /**
         * @brief 연결 하나를 읽기 예산(`_maxReadsPerEvent` 번 · `_maxReadBytesPerEvent` 바이트)까지 읽습니다. 예산을 다 쓰면 루프의 준비 목록에 올려 다음 차례에 잇는다.
         * @details 에지 트리거는 EAGAIN 전에 멈춘 fd 를 다시 알리지 않는다. 그래서 남은 연결을 직접 기억해 돌아가며 읽는다(epoll(7) "possible pitfalls" 의 준비 목록).
         */
        void readAvailable( EpollConnection& connection, uint32 index, int32 loopIndex, EpollReadTurn turn )
        {
            EpollLoop& loop      = getLoop( loopIndex );
            uint8*     pScratch  = loop._receiveScratch.data();
            int32      readCount = 0;
            int32      readBytes = 0;
            for ( ;; )
            {
                StreamConnectionHandle handle{};
                int32                  fd = -1;
                {
                    ScopedLock<mutex> lock{ connection.getMutex() };
                    if ( connection.beginReadLocked( index, turn, fd, handle ) == false )
                        return;
                    if ( readCount >= _settings->_maxReadsPerEvent || readBytes >= _settings->_maxReadBytesPerEvent )
                    {
                        if ( connection.markReadyQueuedLocked() )
                            loop._listReadyHandle.push_back( handle );
                        return;
                    }
                }
                const int32   wantBytes = MathUtil::min( _settings->_receiveChunkBytes, _settings->_maxReadBytesPerEvent - readBytes );
                const ssize_t received  = ::recv( fd, pScratch, static_cast<size_t>( wantBytes ), 0 );
                if ( received > 0 )
                {
                    {
                        ScopedLock<mutex> lock{ connection.getMutex() };
                        connection.markReceivedLocked();
                    }
                    ++readCount;
                    readBytes += static_cast<int32>( received );
                    _table.getCounters().addReceived( static_cast<uint64>( received ) );
                    loop._receiveScratch.deliver( *_pHandler.get(), handle, static_cast<int32>( received ) );
                    continue;
                }
                const int32                  error = errno;
                EpollConnection::FlushResult flush{};
                bool                         bRetry = false;
                {
                    ScopedLock<mutex> lock{ connection.getMutex() };
                    bRetry = connection.finishReadLocked( received, error, _settings->_closeLinger, flush );
                }
                (void)addFlushStats( flush );
                if ( bRetry == false )
                    return;
            }
        }

        void openConnection( EpollConnection& connection, uint32 index, int32 loopIndex )
        {
            StreamConnectionHandle handle{};
            NetAddress             remote{};
            {
                ScopedLock<mutex> lock{ connection.getMutex() };
                if ( connection.completeConnectLocked( index, _settings->_bTCPNoDelay == SW_TRUE, handle, remote ) == false )
                    return;
            }
            _table.getCounters()._connectedCount.fetch_add( 1, std::memory_order_relaxed );
            _pHandler->onStreamOpened( handle, remote, StreamOpenOrigin::Connected );
            EpollConnection::FlushResult flush{};
            {
                ScopedLock<mutex> lock{ connection.getMutex() };
                flush = connection.flushLocked(); // 연결 중에 쌓인 것을 보낸다.
            }
            if ( addFlushStats( flush ) )
                _pHandler->onStreamWritable( handle );
            readAvailable( connection, index, loopIndex, EpollReadTurn::Event );
        }

        /** @brief 앞 차례에 예산을 다 쓴 연결을 이어 읽습니다. 그 사이 닫혀 슬롯이 다시 쓰였으면 옛 연결이라 건너뛴다. */
        void handleReadyTurn( StreamConnectionHandle readyHandle, int32 loopIndex )
        {
            const uint32     index      = readyHandle.index();
            EpollConnection& connection = _table.get( index );
            {
                ScopedLock<mutex> lock{ connection.getMutex() };
                if ( connection.isEventCurrentLocked( readyHandle, loopIndex ) == false )
                    return;
            }
            readAvailable( connection, index, loopIndex, EpollReadTurn::Ready );
            retireIfClosed( connection, index );
        }

        void handleConnectionEvent( StreamConnectionHandle eventHandle, uint32 events, int32 loopIndex )
        {
            const uint32     index       = eventHandle.index();
            EpollConnection& connection  = _table.get( index );
            bool             bConnecting = false;
            {
                ScopedLock<mutex> lock{ connection.getMutex() };
                if ( connection.isEventCurrentLocked( eventHandle, loopIndex ) == false )
                    return;
                bConnecting = connection.isConnectingLocked();
            }
            if ( bConnecting )
            {
                if ( ( events & ( EPOLLOUT | EPOLLERR | EPOLLHUP ) ) != 0 )
                    openConnection( connection, index, loopIndex );
            }
            else
            {
                if ( ( events & EPOLLERR ) != 0 )
                {
                    ScopedLock<mutex> lock{ connection.getMutex() };
                    connection.closeFdLocked( StreamCloseReason::Reset, true );
                }
                if ( ( events & ( EPOLLIN | EPOLLRDHUP | EPOLLHUP ) ) != 0 )
                    readAvailable( connection, index, loopIndex, EpollReadTurn::Event );
                if ( ( events & EPOLLOUT ) != 0 )
                {
                    StreamConnectionHandle       handle{};
                    EpollConnection::FlushResult flush{};
                    {
                        ScopedLock<mutex> lock{ connection.getMutex() };
                        flush  = connection.flushLocked();
                        handle = connection.makeHandle( index );
                    }
                    if ( addFlushStats( flush ) )
                        _pHandler->onStreamWritable( handle );
                }
            }
            retireIfClosed( connection, index );
        }

        void handleCommand( uint32 index, int32 loopIndex )
        {
            EpollConnection&             connection = _table.get( index );
            bool                         bOpen      = false;
            bool                         bRead      = false;
            EpollConnection::FlushResult flush{};
            {
                ScopedLock<mutex> lock{ connection.getMutex() };
                flush = connection.applyCommandLocked( bOpen, bRead );
            }
            (void)addFlushStats( flush );
            if ( bOpen )
                openConnection( connection, index, loopIndex );
            if ( bRead )
                readAvailable( connection, index, loopIndex, EpollReadTurn::Event );
            retireIfClosed( connection, index );
        }

        void acceptAvailable()
        {
            for ( int32 acceptCount = 0;; ++acceptCount )
            {
                if ( acceptCount >= Internal::kMaxAcceptsPerTurn )
                {
                    _bAcceptContinue.store( true, std::memory_order_release ); // EAGAIN 까지 받지 않았다 — 다음 차례가 잇는다
                    return;
                }
                sockaddr_storage remote{};
                socklen_t        length = sizeof( remote );
                const int32      fd     = accept4( _listenFd, reinterpret_cast<sockaddr*>( &remote ), &length, SOCK_NONBLOCK | SOCK_CLOEXEC );
                if ( fd < 0 )
                {
                    const int32 error = errno;
                    if ( error == EINTR || error == ECONNABORTED )
                        continue;
                    if ( Internal::isAcceptLimitError( error ) )
                    {
                        // 백로그에 남은 연결은 다음 쓸기가 다시 받는다(`sweepLoop`). 한도에 닿을 때마다가 아니라 풀릴 때까지 한 번만 알린다.
                        if ( _bAcceptLimitWarned.exchange( true, std::memory_order_relaxed ) == false )
                            SW_LOG_WARNING_ID( "EpollStreamTransport.AcceptResourceLimit", "accept4 hit a resource limit (errno %#) - pending connections wait for the next sweep", error );
                        _bAcceptRetryDue.store( true, std::memory_order_release );
                    }
                    return; // EAGAIN 이면 다음 에지를 기다린다
                }
                _bAcceptLimitWarned.store( false, std::memory_order_relaxed );
                if ( _stop.isStopRequested() || _table.getOpenCount() >= _settings->_maxConnections )
                {
                    PlatformSocketUtil::closeAbortive( static_cast<uint64>( fd ) );
                    continue;
                }
                PlatformSocketUtil::setNoDelay( static_cast<uint64>( fd ), _settings->_bTCPNoDelay == SW_TRUE );
                const NetAddress       address = NativeSocketAddress::fromNative( remote );
                StreamConnectionHandle handle{};
                EpollConnection*       pConnection = allocateConnection( fd, address, StreamConnectionPhase::Open, handle );
                if ( pConnection == nullptr )
                {
                    PlatformSocketUtil::closeAbortive( static_cast<uint64>( fd ) ); // 슬롯 표가 가득 찼다
                    continue;
                }
                _table.getCounters()._acceptedCount.fetch_add( 1, std::memory_order_relaxed );
                _pHandler->onStreamOpened( handle, address, StreamOpenOrigin::Accepted ); // 등록 전이다. 열림이 첫 콜백이어야 한다.
                if ( registerFd( pConnection->getLoopIndex(), fd, handle.packed() ) == false )
                {
                    ScopedLock<mutex> lock{ pConnection->getMutex() };
                    pConnection->closeFdLocked( StreamCloseReason::Reset, true );
                }
                // 열림 콜백 안에서 쌓인 보내기와 등록 실패에 따른 닫힘은 그 루프가 처리한다.
                scheduleCommand( pConnection->getLoopIndex(), handle.index() );
            }
        }

        void sweepLoop( int32 loopIndex, MonotonicNanoseconds now )
        {
            // 리슨 소켓은 루프 0 에 있다. 자원 한도로 멈춘 받기를 여기서 다시 한다(에지 트리거라 새 연결이 오기 전에는 알림이 없다).
            const bool bListenLoop = loopIndex == 0 && _listenFd >= 0;
            if ( bListenLoop && _bAcceptRetryDue.exchange( false, std::memory_order_acq_rel ) )
                acceptAvailable();
            const Duration idleTimeout = _settings->_idleTimeout;
            const bool     bStopping   = _stop.isStopRequested();
            _table.forEachSlot( [&]( EpollConnection& connection, uint32 index )
            {
                if ( connection.getLoopIndex() != loopIndex )
                    return; // 다른 루프의 슬롯(잠금 없이 거른다)
                {
                    ScopedLock<mutex> lock{ connection.getMutex() };
                    if ( connection.getLoopIndex() != loopIndex )
                        return; // 거른 뒤 다시 열렸다. 슬롯은 주인 루프만 거두고 열므로 잠금 안에서 본 주인은 이 차례 동안 그대로다
                    connection.closeIfExpiredLocked( now, idleTimeout, bStopping );
                }
                retireIfClosed( connection, index );
            } );
        }

        int32 runOnce( int32 loopIndex, int32 timeoutMilli, MonotonicNanoseconds& inoutNextSweep )
        {
            EpollLoop& loop = getLoop( loopIndex );
            // 앞 차례에 예산을 다 쓴 연결이 있으면 기다리지 않는다. 이번 차례 사건이 예산을 다 쓴 연결은 다음 차례 목록으로 간다.
            loop._listReadyJob.clear();
            loop._listReadyJob.swap( loop._listReadyHandle );
            const bool  bAcceptContinue = loopIndex == 0 && _bAcceptContinue.exchange( false, std::memory_order_acq_rel );
            const bool  bHasReadyJob    = loop._listReadyJob.empty() == false || bAcceptContinue;
            epoll_event arrEvent[Internal::kEventBatch];
            const int32 count   = epoll_wait( loop._epollFd, arrEvent, Internal::kEventBatch, bHasReadyJob ? 0 : timeoutMilli );
            int32       handled = 0;
            if ( bAcceptContinue && _listenFd >= 0 )
            {
                acceptAvailable(); // 앞 차례가 상한에서 멈춘 백로그
                ++handled;
            }
            for ( int32 index = 0; index < count; ++index )
            {
                const uint64 tag = arrEvent[index].data.u64;
                if ( tag == Internal::kWakeTag )
                {
                    uint64 value = 0;
                    (void)::read( loop._wakeFd, &value, sizeof( value ) );
                    continue;
                }
                ++handled;
                if ( tag == Internal::kListenTag )
                    acceptAvailable();
                else
                    handleConnectionEvent( StreamConnectionHandle::fromPacked( tag ), arrEvent[index].events, loopIndex );
            }
            {
                ScopedLock<mutex> lock{ loop._commandMutex };
                loop._listJobIndex.clear();
                loop._listJobIndex.swap( loop._listCommandIndex );
            }
            for ( const uint32 index : loop._listJobIndex )
            {
                handleCommand( index, loopIndex );
            }
            handled += static_cast<int32>( loop._listJobIndex.size() );
            for ( const StreamConnectionHandle readyHandle : loop._listReadyJob )
            {
                handleReadyTurn( readyHandle, loopIndex );
            }
            handled += static_cast<int32>( loop._listReadyJob.size() );
            const MonotonicNanoseconds now = MonotonicClock::now();
            if ( now >= inoutNextSweep )
            {
                inoutNextSweep = now + StreamConnectionState::kSweepInterval;
                sweepLoop( loopIndex, now );
            }
            return handled;
        }

        void runThread( int32 loopIndex )
        {
            ThreadName::setCurrentThreadName( "StreamIO" );
            MonotonicNanoseconds nextSweep{};
            while ( _stop.isStopRequested() == false || _table.getOpenCount() > 0 )
            {
                (void)runOnce( loopIndex, Internal::kLoopWaitMilli, nextSweep );
            }
        }
    };
} // namespace sw

namespace sw
{
    EpollStreamTransport::EpollStreamTransport()
        : _state{ make_unique<State>() }
    {
    }

    EpollStreamTransport::~EpollStreamTransport()
    {
        shutdown();
    }

    bool EpollStreamTransport::initialize( IStreamHandler* pHandler, const StreamTransportDesc& settings )
    {
        State&     state          = *_state;
        const bool bCanInitialize = pHandler != nullptr && state._bInitialized != SW_TRUE;
        if ( bCanInitialize == false || settings.validate() == false )
            return false;
        state._settings.set( settings );
        state._pHandler.set( pHandler );
        state._loopCount = settings._ioThreadCount > 0 ? settings._ioThreadCount : 1;
        state._bThreaded = settings._ioThreadCount > 0 ? SW_TRUE : SW_FALSE;
        for ( int32 index = 0; index < state._loopCount; ++index )
        {
            state._listLoop.push_back( make_unique<EpollLoop>() );
        }
        for ( int32 index = 0; index < state._loopCount; ++index )
        {
            EpollLoop& loop = state.getLoop( index );
            loop._receiveScratch.resize( settings._receiveChunkBytes );
            loop._epollFd                    = epoll_create1( EPOLL_CLOEXEC );
            loop._wakeFd                     = eventfd( 0, EFD_NONBLOCK | EFD_CLOEXEC );
            const bool bEventLoopSetupFailed = loop._epollFd < 0 || loop._wakeFd < 0 || state.registerFd( index, loop._wakeFd, EpollStreamTransportInternal::kWakeTag ) == false;
            if ( bEventLoopSetupFailed )
            {
                SW_LOG_ERROR_ID( "EpollStreamTransport.EpollCreate1EventfdFailed", "epoll_create1 / eventfd failed (%#)", errno );
                return false; // shutdown 이 연 것을 닫는다.
            }
        }
        state._stop         = StopSource{};
        state._bInitialized = SW_TRUE;
        if ( state._bThreaded == SW_TRUE )
        {
            for ( int32 index = 0; index < state._loopCount; ++index )
            {
                state.getLoop( index )._thread = sw::thread( FoundationThreadAccess::getKey(), &State::runThread, &state, index );
            }
        }
        return true;
    }

    void EpollStreamTransport::shutdown()
    {
        State& state = *_state;
        if ( state._listLoop.empty() )
            return;
        // 리슨 소켓은 루프를 모두 멈춘 뒤에 닫는다. 루프 0 이 acceptAvailable 에서 `_listenFd` 를 읽고 있기 때문이다. 멈추는 동안 받은 연결은 acceptAvailable 이 바로 끊는다.
        state._stop.requestStop();
        // 훑는 사이 붙은 연결은 루프의 쓸기가 닫는다(`closeIfExpiredLocked` 의 멈춤 판정).
        state._table.forEachSlot( [&state]( EpollConnection& connection, uint32 index )
        {
            bool bSchedule = false;
            {
                ScopedLock<mutex> connectionLock{ connection.getMutex() };
                bSchedule = connection.closeForShutdownLocked();
            }
            if ( bSchedule )
            {
                EpollLoop&        loop = state.getLoop( connection.getLoopIndex() );
                ScopedLock<mutex> commandLock{ loop._commandMutex };
                loop._listCommandIndex.push_back( index );
            }
        } );
        for ( int32 index = 0; index < state._loopCount; ++index )
        {
            state.wakeLoop( index );
        }
        if ( state._bThreaded == SW_TRUE )
        {
            for ( int32 index = 0; index < state._loopCount; ++index )
            {
                EpollLoop& loop = state.getLoop( index );
                if ( loop._thread.joinable() )
                    loop._thread.join(); // 루프는 열린 연결이 0이 될 때까지 돈다.
            }
        }
        else
        {
            const Deadline deadline = Deadline::after( SystemMonotonicClock::get(), Duration::fromMilliseconds( 5000 ) );
            while ( state._table.getOpenCount() > 0 && deadline.isExpired() == false )
            {
                (void)state.runOnce( 0, 10, state._manualNextSweep );
            }
        }
        // 루프가 모두 멈췄다 — 이제 이 스레드가 연결의 주인이다. 시한 안에 거두지 못한 연결(멈추는 사이 붙은 것 포함)도 닫고 닫힘을 알린 뒤 슬롯을 돌린다.
        // 맡은 연결을 모두 끝낸 뒤에야 나간다(IOCP 전송의 `failPort` 와 같은 규칙). 닫힘 알림을 빠뜨리면 주인이 그 연결을 영영 열린 것으로 둔다.
        state._table.forEachSlot( [&state]( EpollConnection& connection, uint32 index )
        {
            {
                ScopedLock<mutex> connectionLock{ connection.getMutex() };
                (void)connection.closeForShutdownLocked(); // 이미 닫혔으면 할 일이 없다
            }
            state.retireIfClosed( connection, index );
        } );
        // 거두는 동안 놓지 못한 fd 가 남았으면 여기서 놓는다(이제 fd 를 쓰는 스레드가 없다).
        state._table.forEachSlot( []( EpollConnection& connection, uint32 )
        {
            ScopedLock<mutex> connectionLock{ connection.getMutex() };
            connection.releaseFdOnLoopLocked();
        } );
        if ( state._listenFd >= 0 )
        {
            ::close( state._listenFd );
            state._listenFd = -1;
        }
        for ( int32 index = 0; index < state._loopCount; ++index )
        {
            const EpollLoop& loop = state.getLoop( index );
            if ( loop._epollFd >= 0 )
                ::close( loop._epollFd );
            if ( loop._wakeFd >= 0 )
                ::close( loop._wakeFd );
        }
        state._listLoop.clear();
        state._listenPort   = 0;
        state._bInitialized = SW_FALSE;
        state._settings.reset(); // I/O 스레드를 모두 합류한 뒤 — 다시 initialize 할 수 있게 비운다
        state._pHandler.reset();
    }

    bool EpollStreamTransport::listen( const NetAddress& bindAddress )
    {
        State& state = *_state;
        if ( state._bInitialized == SW_FALSE || state._listenFd >= 0 )
            return false;
        const int32 fd = socket( NativeSocketAddress::toNativeFamily( bindAddress._family ), SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP );
        if ( fd < 0 )
            return false;
        const int32 reuse = 1; // TIME_WAIT 에 남은 이전 서버의 포트를 바로 다시 연다(SO_REUSEPORT 가 아니므로 다른 프로세스와 포트를 나누지 않는다).
        (void)setsockopt( fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof( reuse ) );
        const int32               v6Only           = 0; // IPv6 리슨은 이중 스택이다(UDP 와 같다 — `PlatformSocketUtil::openUDPSocket`)
        const bool                bDualStackFailed = bindAddress.isIpv6() && setsockopt( fd, IPPROTO_IPV6, IPV6_V6ONLY, &v6Only, sizeof( v6Only ) ) != 0;
        const NativeSocketAddress local            = NativeSocketAddress::toNative( bindAddress );
        sockaddr_storage          bound{};
        socklen_t                 length             = sizeof( bound );
        const bool                bListenSetupFailed = bDualStackFailed || bind( fd, local.get(), static_cast<socklen_t>( local._length ) ) != 0 ||
                                        ::listen( fd, state._settings->_listenBacklog ) != 0 || getsockname( fd, reinterpret_cast<sockaddr*>( &bound ), &length ) != 0;
        if ( bListenSetupFailed )
        {
            SW_LOG_ERROR_ID( "EpollStreamTransport.CouldNotListenStream", "Could not listen on stream address %# (%#)", bindAddress.toString().c_str(), errno );
            ::close( fd );
            return false;
        }
        // 등록하기 전에 적는다. 등록하는 순간 루프 0 이 받기 사건으로 `_listenFd` 를 읽는다(epoll_ctl 이 그 순서를 보장한다).
        state._listenFd   = fd;
        state._listenPort = NativeSocketAddress::fromNative( bound )._port;
        if ( state.registerFd( 0, fd, EpollStreamTransportInternal::kListenTag ) == false )
        {
            SW_LOG_ERROR_ID( "EpollStreamTransport.CouldNotListenStream", "Could not listen on stream address %# (%#)", bindAddress.toString().c_str(), errno );
            state._listenFd   = -1;
            state._listenPort = 0;
            ::close( fd );
            return false;
        }
        return true;
    }

    uint16 EpollStreamTransport::getListenPort() const
    {
        return _state->_listenPort;
    }

    StreamConnectionHandle EpollStreamTransport::connect( const NetAddress& remote )
    {
        State& state = *_state;
        if ( state._bInitialized == SW_FALSE || state._stop.isStopRequested() )
            return StreamConnectionHandle{};
        const int32 fd = socket( NativeSocketAddress::toNativeFamily( remote._family ), SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP );
        if ( fd < 0 )
            return StreamConnectionHandle{};
        StreamConnectionHandle handle{};
        EpollConnection*       pConnection = state.allocateConnection( fd, remote, StreamConnectionPhase::Connecting, handle );
        if ( pConnection == nullptr )
        {
            ::close( fd ); // 슬롯 표가 가득 찼다
            return StreamConnectionHandle{};
        }
        const NativeSocketAddress native     = NativeSocketAddress::toNative( remote );
        const int32               result     = ::connect( fd, native.get(), static_cast<socklen_t>( native._length ) );
        const int32               error      = errno;
        bool                      bHasSocket = false;
        {
            ScopedLock<mutex> lock{ pConnection->getMutex() };
            if ( result == 0 )
                pConnection->markOpenPendingLocked(); // 바로 연결됐다. 열림은 루프에서 처리한다.
            else if ( error != EINPROGRESS )
                pConnection->closeFdLocked( StreamCloseReason::ConnectFailed, true );
            bHasSocket = pConnection->hasSocketLocked();
        }
        if ( bHasSocket && state.registerFd( pConnection->getLoopIndex(), fd, handle.packed() ) == false )
        {
            ScopedLock<mutex> lock{ pConnection->getMutex() };
            pConnection->closeFdLocked( StreamCloseReason::ConnectFailed, true );
        }
        state.scheduleCommand( pConnection->getLoopIndex(), handle.index() ); // 즉시 성공이나 즉시 실패를 루프가 처리한다(콜백은 루프 스레드에서 나간다).
        return handle;
    }

    StreamSendResult EpollStreamTransport::send( StreamConnectionHandle handle, const uint8* pData, int32 size )
    {
        EpollConnection* pConnection = _state->_table.find( handle );
        if ( pConnection == nullptr )
            return StreamSendResult::Closed;
        EpollConnection::FlushResult flush{};
        StreamSendResult             result  = StreamSendResult::Closed;
        bool                         bClosed = false;
        {
            ScopedLock<mutex> lock{ pConnection->getMutex() };
            result  = pConnection->appendSendLocked( handle, pData, size, flush );
            bClosed = result != StreamSendResult::Closed && pConnection->isClosedLocked();
        }
        (void)_state->addFlushStats( flush ); // 바로 보낸 것의 쓰기 가능은 알리지 않는다(큐가 넘친 적이 없다)
        if ( bClosed )
            _state->scheduleCommand( pConnection->getLoopIndex(), handle.index() ); // 보내다가 RST 가 났다. 닫힘은 루프가 낸다.
        return result;
    }

    void EpollStreamTransport::close( StreamConnectionHandle handle, StreamCloseMode mode )
    {
        EpollConnection* pConnection = _state->_table.find( handle );
        if ( pConnection == nullptr )
            return;
        {
            ScopedLock<mutex> lock{ pConnection->getMutex() };
            if ( pConnection->requestCloseLocked( handle, mode, _state->_settings->_closeLinger ) == false )
                return;
        }
        _state->scheduleCommand( pConnection->getLoopIndex(), handle.index() );
    }

    void EpollStreamTransport::setReceivePaused( StreamConnectionHandle handle, bool bPaused )
    {
        EpollConnection* pConnection = _state->_table.find( handle );
        if ( pConnection == nullptr )
            return;
        {
            ScopedLock<mutex> lock{ pConnection->getMutex() };
            if ( pConnection->setReceivePausedLocked( handle, bPaused ) == false )
                return;
        }
        if ( bPaused == false )
            _state->scheduleCommand( pConnection->getLoopIndex(), handle.index() ); // 에지 트리거라 멈춘 동안 온 것은 다시 알리지 않으므로 루프가 읽는다.
    }

    void EpollStreamTransport::markHandshakeComplete( StreamConnectionHandle handle )
    {
        EpollConnection* pConnection = _state->_table.find( handle );
        if ( pConnection == nullptr )
            return;
        ScopedLock<mutex> lock{ pConnection->getMutex() };
        pConnection->markHandshakeCompleteLocked( handle );
    }

    bool EpollStreamTransport::setRemoteAddress( StreamConnectionHandle handle, const NetAddress& remote )
    {
        EpollConnection* pConnection = _state->_table.find( handle );
        return pConnection != nullptr && _state->_table.rebindRemote( *pConnection, handle, remote, _state->_settings->_maxConnectionsPerRemote );
    }

    int32 EpollStreamTransport::pollIO( int32 timeoutMilli )
    {
        if ( _state->_bInitialized == SW_FALSE || _state->_bThreaded == SW_TRUE )
            return 0;
        return _state->runOnce( 0, timeoutMilli, _state->_manualNextSweep );
    }

    NetAddress EpollStreamTransport::getRemoteAddress( StreamConnectionHandle handle ) const
    {
        EpollConnection* pConnection = _state->_table.find( handle );
        if ( pConnection == nullptr )
            return NetAddress{};
        ScopedLock<mutex> lock{ pConnection->getMutex() };
        return pConnection->findRemoteLocked( handle );
    }

    StreamTransportStats EpollStreamTransport::getStats() const
    {
        return _state->_table.getStats();
    }
} // namespace sw

namespace sw
{
    unique_ptr<IStreamTransport> StreamTransportFactory::createPlatformTransport()
    {
        return make_unique<EpollStreamTransport>();
    }
} // namespace sw

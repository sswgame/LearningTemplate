/**
 * @file StreamConnectionState.h
 * @brief 스트림 연결 슬롯 하나의 플랫폼 공통 상태기계입니다(열림 · 연결 중 · 우아한 종료 · 닫힘 · 정리, 세대, 시한, 닫기 사유, 보내기 큐, 받기 쉼).
 * @details IOCP(완료 통지)와 epoll(준비 통지)은 입출력을 거는 방식만 다르고 연결이 어느 상태에서 무엇을 받아들이는지는 같다. 상태 전이를 플랫폼 파일마다 두면
 *          한쪽만 고쳐 어긋난다(정리 주기 상수도 따로였다). 그래서 전이 규칙은 이 형식 하나에 두고, 플랫폼 연결 형식은 소켓 열기 · 닫기 · 받기/보내기 제출 · 완료 반영만 맡는다.
 *          ASIO 의 `basic_stream_socket` 위 프로토콜 상태와 플랫폼 reactor/proactor 를 나누는 모양이고, 언리얼 `FSocket` 위의 연결 상태를 하위 소켓 구현과 나누는 것과 같다.
 *          `…Locked` 멤버는 부르는 쪽이 그 연결의 잠금을 잡은 채로 부른다. 소켓을 쥐지 않으므로 닫기 결정만 돌려주고 실제 닫기는 플랫폼 형식이 한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Container/deque.h"
#include "Core/Container/vector.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Network/Transport/StreamTransportDesc.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

/*
 * StreamSendQueue: 스트림 연결 하나의 보낼 줄 — 덩어리(64 KB) 목록에 복사해 쌓고, 앞에서부터 연속 구간을 꺼내 OS 쓰기(WSASend · sendmsg)에 그대로 건다.
 * @details 높은 물금 · 낮은 물금 · 상한 · 보내기 멈춤 시한을 한 곳에서 판정한다 — 세 전송(IOCP · epoll · 루프백)이 같은 배압 규칙을 쓴다. 잠금은 소유자(연결)가 잡는다.
 *          다 보낸 덩이는 줄이 도는 동안만 다시 쓰려고 든다. 줄이 주기 점검 두 번에 걸쳐 비어 있으면 놓는다(`releaseIdleBuffers`) — 한 번이라도 보낸 연결마다
 *          64 KB 를 영영 쥐면 메모리가 보내는 연결 수가 아니라 연결 수에 비례한다(Kestrel · Netty 의 풀 블록은 데이터가 줄에 있는 동안만 연결에 붙는다).
 */
namespace sw
{
    /** @brief 보낼 줄의 연속 구간 하나 — 다음 `consume` · `append` 까지 유효합니다. */
    struct StreamSendSpan
    {
        const uint8* _pData{ nullptr };
        int32        _size{ 0 };
    };

    REFLECT( DevOnly )
    class SW_API StreamSendQueue
    {
    public:
        REFLECT_BODY( DevOnly );
        static constexpr int32 kChunkBytes = 64 * 1024;

        StreamSendQueue();
        // 덩이는 지우는 버퍼라 복사하지 않는다. SW_API 형은 암시 복사 생성자까지 내보내므로 막아 두지 않으면 `vector<SecretBuffer>` 의 복사가 인스턴스화된다
        StreamSendQueue( const StreamSendQueue& )            = delete;
        StreamSendQueue& operator=( const StreamSendQueue& ) = delete;
        StreamSendQueue( StreamSendQueue&& )                 = default;
        StreamSendQueue& operator=( StreamSendQueue&& )      = default;

        /** @param stallTimeout 줄이 남은 채 한 바이트도 나가지 않고 버티는 상한(`StreamTransportDesc::_sendStallTimeout`). 0 = 끈다 */
        void configure( int32 highWatermarkBytes, int32 lowWatermarkBytes, int32 maxQueuedBytes, Duration stallTimeout );

        /** @brief 복사해 쌓습니다. 상한을 넘으면 쌓지 않고 `QueueFull` 입니다. */
        StreamSendResult append( const uint8* pData, int32 size );
        /** @brief 앞에서부터 구간을 @p pOutSpan 에 최대 @p maxSpanCount 개(합 @p maxBytes 이하) 채웁니다. 채운 수입니다. */
        int32 collectSpans( StreamSendSpan* pOutSpan, int32 maxSpanCount, int32 maxBytes ) const;
        /** @brief 앞에서 @p byteCount 를 지웁니다. 높은 물금을 넘었던 줄이 낮은 물금 아래로 내려가면 true(쓰기 가능을 알린다). */
        [[nodiscard]] bool consume( int32 byteCount );
        void               clear();

        /**
         * @brief 줄이 남았는데 @p now 까지 멈춤 시한 넘게 한 바이트도 나가지 않았으면 true 입니다(시한 0 이면 늘 false).
         * @details 기준 시각은 빈 줄에 처음 쌓은 때와 마지막으로 바이트가 나간 때(`consume`)다 — 쌓고 지우는 길이 스스로 적어 플랫폼 전송이 따로 알리지 않는다.
         */
        bool isStalled( MonotonicNanoseconds now ) const;
        /** @brief 멈춤을 재는 기준 시각을 @p now 로 되돌립니다(연결이 막 열렸을 때 — 연결 중에 쌓은 바이트는 그동안 나갈 수 없었다). */
        void restartStallClock( MonotonicNanoseconds now ) { _lastProgress = now; }
        /** @brief 주기 점검이 부릅니다. 지난 점검부터 줄이 내내 비어 있었으면 다시 쓰려고 든 빈 덩이를 놓습니다. */
        void releaseIdleBuffers();

        int32 getQueuedBytes() const { return _queuedBytes; }
        bool  isEmpty() const { return _queuedBytes == 0; }
        bool  isAboveHighWatermark() const { return _bAboveHighWatermark == SW_TRUE; }

    private:
        /** @brief 덩이 하나입니다. 위 층의 StreamFrame(로그인 비밀번호 · 세션 토큰)이 실리므로 지우는 버퍼다 — 돌려놓기 · 놓기 · 비우기가 쓴 바이트를 지운다. */
        struct Chunk
        {
            SecretBuffer _bytes{};
            int32        _readOffset{ 0 };
        };

        deque<Chunk> _listChunk;
        PROPERTY( Transient )
        vector<SecretBuffer> _listFreeBuffer; ///< 다 보낸 덩어리의 버퍼(최대 4 개, 지운 채) — 줄이 도는 동안 할당이 끓지 않게. 빈 줄이 이어지면 놓는다(`releaseIdleBuffers`)
        MonotonicNanoseconds _lastProgress;   ///< 빈 줄에 처음 쌓은 때 · 마지막으로 바이트가 나간 때(`isStalled` 의 기준)
        Duration             _stallTimeout;   ///< 0 = 멈춤을 재지 않는다
        int32                _queuedBytes;
        int32                _highWatermarkBytes;
        int32                _lowWatermarkBytes;
        int32                _maxQueuedBytes;
        uint8                _bAboveHighWatermark : 1;
        uint8                _bIdleSinceSweep     : 1; ///< 지난 주기 점검 때 줄이 비어 있었고 그 뒤로 쌓지 않았다
    };

    /**
     * @class StreamReceiveScratch
     * @brief OS 받기(WSARecv · recv)가 쓰는 자리입니다. 받은 바이트는 `deliver` 로만 위에 넘기고, 콜백이 돌아오면 넘긴 만큼 지웁니다.
     * @details 위 층의 StreamFrame(로그인 비밀번호 · 세션 토큰)이 지나간다. 지우지 않으면 다음 받기가 덮을 때까지(연결이 닫힌 뒤에도) 남는다.
     *          지우는 범위는 받은 바이트뿐이다 — 받기마다 덩이 전체를 지우지 않는다.
     */
    class StreamReceiveScratch
    {
    public:
        /** @brief 크기를 @p size 로 맞춥니다. 같으면 그대로 둔다(슬롯을 다시 열 때마다 잡지 않는다). */
        void resize( int32 size )
        {
            if ( static_cast<size_t>( size ) != _bytes.size() )
                (void)_bytes.resetForWrite( static_cast<size_t>( size ) );
        }
        uint8* data() { return _bytes.data(); }
        int32  size() const { return static_cast<int32>( _bytes.size() ); }

        /** @brief 앞 @p receivedBytes 를 @p handler 에 넘기고 지웁니다. */
        void deliver( IStreamHandler& handler, StreamConnectionHandle handle, int32 receivedBytes )
        {
            handler.onStreamReceived( handle, _bytes.data(), receivedBytes );
            discard( receivedBytes );
        }
        /** @brief 앞 @p receivedBytes 를 크기 안에서 지웁니다. 넘긴 뒤와, 넘기지 않는 실패한 받기(바이트를 썼을 수 있다)가 부른다. */
        void discard( int32 receivedBytes )
        {
            const size_t count = static_cast<size_t>( receivedBytes > 0 ? receivedBytes : 0 );
            Memory::secureZero( _bytes.data(), count < _bytes.size() ? count : _bytes.size() );
        }

    private:
        SecretBuffer _bytes{};
    };

    /** @brief 연결 슬롯의 상태입니다. */
    ENUM()
    enum class StreamConnectionPhase : uint8
    {
        Free = 0,
        Connecting,
        Open,
        Closing,  ///< 우아한 종료 중이다. 큐를 비우고 FIN 을 보낸 뒤 상대의 FIN 을 기다린다.
        Closed,   ///< 소켓을 닫았다. 완료 통지 플랫폼은 걸린 작업이 돌아오기를 기다린다.
        Retiring, ///< 닫힘 콜백을 내는 중이다(한 번만 낸다). 걸린 작업 수를 세는 플랫폼만 거친다.
    };

    /**
     * @class StreamConnectionState
     * @brief 연결 슬롯 하나의 플랫폼 공통 상태입니다. 플랫폼 연결 형식이 이것을 상속해 소켓 칸과 입출력 제출을 더한다. 슬롯 객체는 지워지지 않고 세대 번호로 다시 쓴다.
     */
    class StreamConnectionState
    {
    public:
        /** @brief 한 번의 보내기 제출이 모으는 조각 수 상한입니다. */
        static constexpr int32 kMaxSendSpans = 16;
        /** @brief 한 번의 보내기 호출이 모으는 바이트 상한입니다. 쓴 만큼 바로 돌아오는 `sendmsg` 의 값이고, 다 가져가야 끝나는 IOCP 는 더 작게 건다. */
        static constexpr int32 kMaxSendBytes = 256 * 1024;
        /** @brief 시한 점검(`findExpiredCloseLocked`) 주기입니다. */
        static constexpr Duration kSweepInterval = Duration::fromMilliseconds( 100 );

        StreamConnectionState()
            : _sendQueue{}
            , _remote{}
            , _mutex{}
            , _lastReceive{}
            , _deadline{}
            , _limitKey{ 0 }
            , _generation{ 1 }
            , _closeReason{ StreamCloseReason::None }
            , _phase{ StreamConnectionPhase::Free }
            , _bReceivePaused{ SW_FALSE }
            , _bShutdownSent{ SW_FALSE }
            , _bRemoteFinished{ SW_FALSE }
            , _bAwaitingHandshake{ SW_FALSE }
        {
        }

        /** @brief 이 연결의 잠금입니다. `…Locked` 멤버는 이것을 잡은 채로 부른다(슬롯 표 `StreamConnectionTable` 도 열고 비울 때 잡는다). */
        mutex& getMutex() SW_RETURNS_LOCK( _mutex ) { return _mutex; }

        StreamConnectionHandle makeHandle( uint32 index ) const { return StreamConnectionHandle::make( index, _generation ); }

        /** @brief 핸들이 지금 이 슬롯의 살아 있는 연결을 가리키는지입니다. 비었거나 닫힘을 내는 중이면 아니다. */
        bool isLiveLocked( StreamConnectionHandle handle ) const SW_REQUIRES_LOCK( _mutex )
        {
            return _generation == handle.generation() && _phase != StreamConnectionPhase::Free && _phase != StreamConnectionPhase::Retiring;
        }
        /** @brief @p handle 이 이 슬롯의 지금 세대인지입니다(살아 있는지는 보지 않는다 — 통지가 옛 연결의 것인지 가를 때 쓴다). */
        bool                  isCurrentGenerationLocked( StreamConnectionHandle handle ) const SW_REQUIRES_LOCK( _mutex ) { return _generation == handle.generation(); }
        StreamConnectionPhase getPhaseLocked() const SW_REQUIRES_LOCK( _mutex ) { return _phase; }
        NetAddress            findRemoteLocked( StreamConnectionHandle handle ) const SW_REQUIRES_LOCK( _mutex ) { return isLiveLocked( handle ) ? _remote : NetAddress{}; }

        /** @brief 받기를 걸거나 읽을 수 있는 상태입니다(열림 · 우아한 종료 중이고 상대의 FIN 을 아직 받지 않았다). 받기 쉼은 따로 본다. */
        bool canReceiveLocked() const SW_REQUIRES_LOCK( _mutex ) { return ( _phase == StreamConnectionPhase::Open || _phase == StreamConnectionPhase::Closing ) && _bRemoteFinished == SW_FALSE; }
        /** @brief 보내기를 걸 수 있는 상태입니다(열림 · 우아한 종료 중). */
        bool canSendLocked() const SW_REQUIRES_LOCK( _mutex ) { return _phase == StreamConnectionPhase::Open || _phase == StreamConnectionPhase::Closing; }
        bool isReceivePausedLocked() const SW_REQUIRES_LOCK( _mutex ) { return _bReceivePaused == SW_TRUE; }

        /** @brief 받은 바이트가 왔음을 적습니다(받기 쉼 시한의 기준). */
        void markReceivedLocked() SW_REQUIRES_LOCK( _mutex ) { _lastReceive = MonotonicClock::now(); }

        /** @brief 연결이 열렸음을 적습니다. 연결 중이 아니었으면 false 입니다(그 사이 닫혔다). */
        bool markConnectedLocked() SW_REQUIRES_LOCK( _mutex )
        {
            if ( _phase != StreamConnectionPhase::Connecting )
                return false;
            _phase = StreamConnectionPhase::Open;
            markReceivedLocked();
            _sendQueue.restartStallClock( _lastReceive ); // 연결 중에 쌓은 바이트는 이제부터 나갈 수 있다
            return true;
        }

        /**
         * @brief 상대의 FIN(0 바이트 받기)을 반영합니다. 이쪽이 닫는 중이 아니었으면 이쪽도 우아하게 닫는다(반쯤 열린 연결은 두지 않는다).
         * @details 뒤이어 플랫폼이 보내기를 비워야 한다 — 큐가 비었으면 FIN 을 보내고 닫는다(`takeSendFlushedStepLocked`).
         */
        void markRemoteFinishedLocked( Duration closeLinger ) SW_REQUIRES_LOCK( _mutex )
        {
            _bRemoteFinished = SW_TRUE;
            if ( _phase == StreamConnectionPhase::Open )
                beginGracefulCloseLocked( StreamCloseReason::RemoteClose, closeLinger );
        }

        /** @brief 보내기 큐가 빈 뒤의 우아한 종료 단계입니다. */
        ENUM()
        enum class SendFlushedStep : uint8
        {
            None,          ///< 할 일이 없다(우아한 종료 중이 아니거나 이미 FIN 을 보냈고 상대 FIN 을 기다린다)
            ShutdownSend,  ///< 이쪽 FIN 을 보낼 차례다(한 번만 돌려준다)
            CloseGraceful, ///< 양쪽 FIN 이 끝나 소켓을 닫을 차례다
        };
        /**
         * @brief 보내기 큐가 비었을 때 다음 단계를 고릅니다. ShutdownSend 를 돌려주면 보냈다고 적으므로 플랫폼은 그 자리에서 쓰기 쪽을 닫는다.
         * @details 상대 FIN 도 받았으면 FIN 을 보낸 뒤 바로 닫아야 하므로, 플랫폼은 ShutdownSend 뒤에 한 번 더 부른다.
         */
        SendFlushedStep takeSendFlushedStepLocked() SW_REQUIRES_LOCK( _mutex )
        {
            if ( _phase != StreamConnectionPhase::Closing || _sendQueue.isEmpty() == false )
                return SendFlushedStep::None;
            if ( _bShutdownSent == SW_FALSE )
            {
                _bShutdownSent = SW_TRUE;
                return SendFlushedStep::ShutdownSend;
            }
            return _bRemoteFinished == SW_TRUE ? SendFlushedStep::CloseGraceful : SendFlushedStep::None;
        }

        /**
         * @brief 주기 점검입니다(잠금 안, `kSweepInterval` 마다 슬롯마다 한 번). 빈 줄이 든 덩이를 놓고, 받기 쉼 · 보내기 멈춤 · 연결 시한 · 우아한 종료 상한을 넘었으면
         *        닫을 사유를 돌려줍니다. 부르는 쪽이 그 사유로 끊는다(abortive).
         * @details 닫는 법(소켓 · 완료 포트 · fd)은 플랫폼 연결이 안다. 빈 슬롯도 지난다 — 닫힌 연결이 남긴 덩이를 여기서 놓는다.
         */
        [[nodiscard]] optional<StreamCloseReason> sweepLocked( MonotonicNanoseconds now, Duration idleTimeout ) SW_REQUIRES_LOCK( _mutex )
        {
            _sendQueue.releaseIdleBuffers();
            return findExpiredCloseLocked( now, idleTimeout );
        }

        /**
         * @brief 받기 쉼 · 보내기 멈춤 · 연결 시한 · 우아한 종료 상한을 넘었으면 닫을 사유를 돌려줍니다(주기 점검). 닫지 않을 때는 빈 값이다.
         */
        optional<StreamCloseReason> findExpiredCloseLocked( MonotonicNanoseconds now, Duration idleTimeout ) const SW_REQUIRES_LOCK( _mutex )
        {
            switch ( _phase )
            {
                case StreamConnectionPhase::Open:
                {
                    if ( _bAwaitingHandshake == SW_TRUE && now > _deadline )
                        return StreamCloseReason::HandshakeTimeout;
                    if ( idleTimeout > Duration::zero() && now - _lastReceive > idleTimeout )
                        return StreamCloseReason::IdleTimeout;
                    if ( _sendQueue.isStalled( now ) )
                        return StreamCloseReason::SendStalled;
                    break;
                }
                case StreamConnectionPhase::Connecting:
                {
                    if ( now > _deadline )
                        return StreamCloseReason::ConnectFailed;
                    break;
                }
                case StreamConnectionPhase::Closing:
                {
                    if ( now > _deadline )
                        return _closeReason;
                    break;
                }
                case StreamConnectionPhase::Free:
                case StreamConnectionPhase::Closed:
                case StreamConnectionPhase::Retiring:
                {
                    break;
                }
            }
            return nullopt;
        }

        /** @brief 보낼 바이트를 받아들일 연결인지입니다(살아 있는 열림 · 연결 중). 연결 중에 넣은 바이트는 열린 뒤에 나간다. */
        bool canQueueSendLocked( StreamConnectionHandle handle ) const SW_REQUIRES_LOCK( _mutex )
        {
            return isLiveLocked( handle ) && ( _phase == StreamConnectionPhase::Open || _phase == StreamConnectionPhase::Connecting );
        }

        /** @brief 닫기 요청의 결정입니다. */
        ENUM()
        enum class CloseRequest : uint8
        {
            Ignore,   ///< 살아 있는 연결이 아니거나 이미 닫는 중 · 닫혔다
            Abort,    ///< 바로 끊는다(끊기 요청이거나 아직 연결 중)
            Graceful, ///< 우아한 종료로 들어갔다 — 받기 쉼을 풀었으니 플랫폼은 상대 FIN 을 읽고 큐를 비운다
        };
        /** @brief 닫기를 요청합니다. 끊기 · 연결 중이면 Abort, 열려 있으면 우아한 종료로 바꾸고 Graceful 입니다. */
        CloseRequest requestCloseLocked( StreamConnectionHandle handle, StreamCloseMode mode, Duration closeLinger ) SW_REQUIRES_LOCK( _mutex )
        {
            if ( isLiveLocked( handle ) == false || _phase == StreamConnectionPhase::Closed )
                return CloseRequest::Ignore;
            if ( mode == StreamCloseMode::Abort || _phase == StreamConnectionPhase::Connecting )
                return CloseRequest::Abort;
            if ( _phase != StreamConnectionPhase::Open )
                return CloseRequest::Ignore;
            beginGracefulCloseLocked( StreamCloseReason::LocalClose, closeLinger );
            _bReceivePaused = SW_FALSE; // 상대의 FIN 을 받아야 끝난다.
            return CloseRequest::Graceful;
        }

        /** @brief 받기 쉼을 바꿉니다. 살아 있는 연결이 아니거나 우아한 종료 중이면 받아들이지 않고 false 입니다(종료는 상대 FIN 을 읽어야 끝난다). */
        bool setReceivePausedLocked( StreamConnectionHandle handle, bool bPaused ) SW_REQUIRES_LOCK( _mutex )
        {
            if ( isLiveLocked( handle ) == false || _phase == StreamConnectionPhase::Closing )
                return false;
            _bReceivePaused = bPaused ? SW_TRUE : SW_FALSE;
            return true;
        }

        /** @brief 닫혔고(플랫폼이 더 기다릴 것이 없다) 닫힘을 낼 차례면 정리 상태로 바꾸고 핸들 · 사유를 담아 true 입니다. 부르는 쪽이 잠금을 푼 뒤 알리고 `freeLocked` 한다. */
        bool takeRetireLocked( uint32 index, StreamConnectionHandle& outHandle, StreamCloseReason& outReason ) SW_REQUIRES_LOCK( _mutex )
        {
            if ( _phase != StreamConnectionPhase::Closed )
                return false;
            _phase    = StreamConnectionPhase::Retiring;
            outHandle = makeHandle( index );
            outReason = _closeReason;
            return true;
        }

        /** @brief 위 층이 핸드셰이크를 끝냈음을 적습니다. 이 뒤로는 핸드셰이크 기한으로 닫지 않는다. 살아 있는 연결이 아니면 아무것도 하지 않는다. */
        void markHandshakeCompleteLocked( StreamConnectionHandle handle ) SW_REQUIRES_LOCK( _mutex )
        {
            if ( isLiveLocked( handle ) )
                _bAwaitingHandshake = SW_FALSE;
        }

        /** @brief 주소당 상한을 센 키입니다. 0 = 세지 않았다. 슬롯 표가 표 잠금 아래에서만 바꾼다(`StreamConnectionTable`). */
        uint64 getLimitKeyLocked() const SW_REQUIRES_LOCK( _mutex ) { return _limitKey; }
        void   setLimitKeyLocked( uint64 limitKey ) SW_REQUIRES_LOCK( _mutex ) { _limitKey = limitKey; }
        /** @brief 위 층이 알려 준 원래 주소로 바꿉니다(`IStreamTransport::setRemoteAddress`). */
        void setRemoteLocked( const NetAddress& remote ) SW_REQUIRES_LOCK( _mutex ) { _remote = remote; }

        /** @brief 슬롯을 비웁니다. 세대를 올려 옛 핸들이 이 슬롯을 다시 가리키지 않게 한다(0 은 무효 핸들이라 건너뛴다). */
        void freeLocked() SW_REQUIRES_LOCK( _mutex )
        {
            _generation = SlotHandle::nextGeneration( _generation ); // 핸들 표와 같은 세대 규칙(0 은 건너뛴다)
            _phase      = StreamConnectionPhase::Free;
            _sendQueue.clear(); // 걸린 작업이 모두 돌아온 뒤다 — 닫을 때 비우면 OS 가 아직 읽는 보내기 버퍼(IOCP `WSASend`)를 놓는다
        }

    protected:
        /**
         * @brief 빈 슬롯을 새 연결로 엽니다. 플랫폼은 그 앞뒤에 소켓 칸을 채운다.
         * @details 바로 `Open` 으로 여는 것은 받은 연결뿐이다(건 연결은 `Connecting`). 그때 `_deadline` 은 핸드셰이크 기한이다 — 열린 연결은 연결 시한을 쓰지 않는다.
         */
        void openStateLocked( const NetAddress& remote, StreamConnectionPhase phase, const StreamTransportDesc& settings ) SW_REQUIRES_LOCK( _mutex )
        {
            const bool bHandshakeTimed = phase == StreamConnectionPhase::Open && settings._handshakeTimeout > Duration::zero();
            _sendQueue.clear();
            _sendQueue.configure( settings._sendHighWatermarkBytes, settings._sendLowWatermarkBytes, settings._maxQueuedSendBytes, settings._sendStallTimeout );
            _remote             = remote;
            _lastReceive        = MonotonicClock::now();
            _deadline           = _lastReceive + ( bHandshakeTimed ? settings._handshakeTimeout : settings._connectTimeout );
            _limitKey           = 0;
            _closeReason        = StreamCloseReason::None;
            _phase              = phase;
            _bReceivePaused     = SW_FALSE;
            _bShutdownSent      = SW_FALSE;
            _bRemoteFinished    = SW_FALSE;
            _bAwaitingHandshake = bHandshakeTimed ? SW_TRUE : SW_FALSE;
        }

        /**
         * @brief 소켓을 닫았음을 적습니다. 처음 정한 닫기 사유를 지킨다. 플랫폼은 소켓을 닫은 직후 부른다.
         * @details 보낼 줄은 여기서 비우지 않는다. 닫아도 걸린 `WSASend` 는 취소 완료가 돌아올 때까지 OS 가 그 버퍼를 읽을 수 있어, 비우면 놓은 메모리를 읽는다.
         *          닫힌 연결은 더 쌓지 않으므로(`canQueueSendLocked`) 줄은 슬롯을 비울 때(`freeLocked` — 걸린 작업이 0 일 때만) 놓는다.
         */
        void markClosedLocked( StreamCloseReason reason ) SW_REQUIRES_LOCK( _mutex )
        {
            if ( _closeReason == StreamCloseReason::None )
                _closeReason = reason;
            _phase = StreamConnectionPhase::Closed;
        }

        StreamCloseReason getCloseReasonLocked() const SW_REQUIRES_LOCK( _mutex ) { return _closeReason; }

    private:
        void beginGracefulCloseLocked( StreamCloseReason reason, Duration closeLinger ) SW_REQUIRES_LOCK( _mutex )
        {
            _phase       = StreamConnectionPhase::Closing;
            _closeReason = reason;
            _deadline    = MonotonicClock::now() + closeLinger;
        }

    protected:
        StreamSendQueue _sendQueue; ///< 보낼 바이트(플랫폼이 조각을 모아 제출하고 보낸 만큼 소비한다)
        NetAddress      _remote;
        mutex           _mutex; ///< 플랫폼 연결이 제 `…Locked` 멤버의 계약(`SW_REQUIRES_LOCK( _mutex )`)에 적는다. 잡는 쪽은 `getMutex()` 로 잡는다

    private:
        MonotonicNanoseconds  _lastReceive;
        MonotonicNanoseconds  _deadline; ///< 연결 시한 · 핸드셰이크 기한(받은 연결) · 우아한 종료 상한
        uint64                _limitKey; ///< 주소당 상한을 센 키(0 = 세지 않았다)
        uint32                _generation;
        StreamCloseReason     _closeReason;
        StreamConnectionPhase _phase;
        uint8                 _bReceivePaused     : 1;
        uint8                 _bShutdownSent      : 1;
        uint8                 _bRemoteFinished    : 1;
        uint8                 _bAwaitingHandshake : 1; ///< 받은 연결이 아직 `markHandshakeComplete` 를 받지 않았다 — `_deadline` 을 넘기면 닫는다
    };
} // namespace sw

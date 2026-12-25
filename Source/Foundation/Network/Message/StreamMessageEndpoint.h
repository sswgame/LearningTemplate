/**
 * @file StreamMessageEndpoint.h
 * @brief 스트림 전송 위에서 프레임을 주고받는 엔드포인트를 정의합니다. I/O 스레드에서 프레임을 잘라 연결별 수신 큐에 쌓고, 게임(서비스) 스레드의 `poll` 가 한 번의 잠금으로 꺼내 줍니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Compression/CompressionCodecKind.h" // 설정은 코덱 id 만 든다 — 코덱 인터페이스는 .cpp 가 쓴다
#include "Foundation/Network/Message/StreamFrameDecoder.h"
#include "Foundation/Network/Transport/IStreamTransport.h"

/*
 * NetCompressionDesc: 네트워크 압축 봉투 `[u8 코덱 id][varuint 원래 크기][압축 바이트]` — 스트림 프레임 본문이 씁니다(구현은 `StreamMessageEndpoint.cpp`).
 * @details 코덱은 Foundation `CompressionCodecRegistrySubsystem` 의 id 로만 고른다(LZ4 · zstd 는 Engine 이 등록한다 — Core 네트워크는 라이브러리를 모른다).
 *          줄지 않으면 봉투를 쓰지 않는다(부르는 쪽이 원문을 보낸다). 받는 쪽은 원래 크기가 상한을 넘으면 풀기 전에 거절한다(압축 폭탄).
 *          순서는 압축 → 암호화(암호문은 줄지 않는다).
 */
namespace sw
{
    class CompressionCodecRegistrySubsystem;

    /** @brief 압축 설정입니다. 기본은 꺼짐 — 켤지는 측정으로 정한다. */
    struct SW_API NetCompressionDesc
    {
        CompressionCodecKind _codec{ CompressionCodecKind::None }; ///< None = 끈다
        int32                _level{ 0 };                          ///< 코덱 레벨(0 = 코덱 기본)
        int32                _minInputBytes{ 128 };                ///< 이보다 작은 몸은 압축하지 않는다

        static constexpr int32 kMaxEnvelopeHeaderSize = 1 + 5; ///< 코덱 표식 + varuint(32 비트)

        /** @brief 봉투 머리에서 읽은 크기입니다. */
        struct EnvelopeHeader
        {
            int32 _rawSize{ 0 };    ///< 풀면 나올 크기(상한 · 비율을 지난 값)
            int32 _headerSize{ 0 }; ///< 압축 바이트가 시작하는 자리
        };
        /**
         * @brief 풀지 않고 봉투 머리만 읽어 검사합니다. 원래 크기가 0 이거나 @p maxRawSize · 봉투 크기의 @p maxRatio 배를 넘으면, 또는 머리가 깨졌으면 비었습니다(압축 폭탄).
         * @details 받는 쪽은 이 크기로 받은 줄의 몫을 먼저 예약한 뒤 푼다.
         */
        [[nodiscard]] static optional<EnvelopeHeader> readEnvelopeHeader( const uint8* pData, int32 size, int32 maxRawSize, int32 maxRatio );

        /**
         * @brief 압축해 @p outBytes 에 봉투를 씁니다. 줄었으면 true, 코덱이 없거나 줄지 않으면 false(@p outBytes 는 비운다 — 부르는 쪽이 원문을 보낸다).
         * @param pRegistry nullptr 이면 활성 레지스트리(`CompressionCodecRegistrySubsystem::bindActive`).
         */
        [[nodiscard]] static bool compressEnvelope( const NetCompressionDesc& settings, const uint8* pData, int32 size, SecretBuffer& outBytes,
                                                    CompressionCodecRegistrySubsystem* pRegistry = nullptr );
        /**
         * @brief 봉투를 풉니다. 원래 크기가 @p maxRawSize 나 봉투 크기의 @p maxRatio 배를 넘으면 풀기 전에 false(압축 폭탄), 코덱이 없거나 깨졌거나 푼 크기가 다르면 false.
         * @param pRegistry nullptr 이면 활성 레지스트리.
         * @details 두 함수 모두 서비스 메시지(로그인 비밀번호 · 티켓)를 다루므로 지우는 버퍼에만 쓴다.
         *          푸는 도중의 출력은 원래 크기만큼 잡은 버퍼를 넘지 못한다(zstd `ZSTD_decompressDCtx` 의 dstCapacity, zlib `avail_out`, LZ4 `_safe`).
         */
        [[nodiscard]] static bool decompressEnvelope( const uint8* pData, int32 size, int32 maxRawSize, int32 maxRatio, SecretBuffer& outBytes,
                                                      CompressionCodecRegistrySubsystem* pRegistry = nullptr );
    };

    class ITLSContext;

    /** @brief 스트림 엔드포인트의 TLS 설정입니다. 컨텍스트(인증서와 신뢰 목록)는 `INetSecurityProvider::createTLSContext` 로 만들어 엔드포인트보다 오래 두며, 없으면 평문입니다. */
    struct StreamSecurityDesc
    {
        ITLSContext* _pTLSContext{ nullptr };
    };

    struct StreamEndpointDesc
    {
        int32 _maxFrameBodySize{ StreamFrameView::kDefaultMaxFrameSize };
        int32 _maxPendingReceiveBytes{ StreamLimit::kDefaultMaxPendingReceiveBytes }; ///< 연결 하나가 `poll` 를 기다리며 쌓아 둘 수 있는 바이트. 넘으면 읽기를 멈춘다.
        /**
         * @brief 모든 연결이 `poll` 을 기다리며 쌓아 둘 수 있는 바이트의 합(64 MiB)입니다. 연결 상한만 있으면 받은 줄이 연결 수 × 연결 상한까지 자란다(1 만 연결이면 40 GiB, gRPC `ResourceQuota` 자리).
         * @details 프레임마다 본다. 넘는 동안에는 받은 줄에 프레임이 남은 연결의 해독과 읽기를 멈추고, 그 프레임이 `poll` 로 나가면 잇는다. 줄이 빈 연결은 멈추면 풀 계기가 없어 프레임 하나를
         *          더 쌓을 수 있으므로, 합이 이 값의 네 배(프레임 하나가 이 값보다 크면 그 프레임의 네 배)에 닿으면 그 프레임을 쌓지 않고 연결을 `ReceiveOverflow` 로 끊는다(단단한 상한).
         *          아직 프레임이 되지 않았거나 멈춘 동안 해독하지 않은 바이트는 해독기가 들며 이 셈에 들지 않는다(연결마다 프레임 하나와 읽기 한 번 몫까지).
         */
        int32              _maxTotalPendingReceiveBytes{ 16 * StreamLimit::kDefaultMaxPendingReceiveBytes };
        int32              _maxDecompressRatio{ 256 };                       ///< 받은 압축 봉투가 제 크기의 몇 배까지 풀려도 되는가. 넘으면 풀기 전에 끊는다(압축 폭탄)
        int32              _maxPingsPerSecond{ 4 };                          ///< 상대 핑에 1 초 동안 답하는 상한. 넘으면 끊는다(퐁 반사로 대역 · CPU 를 부풀리지 못하게)
        int32              _maxOutstandingPings{ 4 };                        ///< 퐁을 받지 못한 채 보낸 핑 상한. 넘으면 IdleTimeout 으로 끊는다(바이트는 흘리면서 답하지 않는 상대)
        Duration           _pingInterval{ Duration::fromSeconds( 15 ) };     ///< 0이면 끈다. 전송의 유휴 시한보다 짧게 잡는다.
        Duration           _handshakeTimeout{ Duration::fromSeconds( 10 ) }; ///< 열림(TLS 핸드셰이크 끝)까지의 상한. 0이면 끈다 — 1 바이트씩 흘려 유휴 시한을 넘기지 않는 연결이 슬롯을 쥐지 못하게(감사 N-10)
        NetCompressionDesc _compression{};                                   ///< 보내는 프레임 본문의 압축(기본값은 꺼짐). 받는 쪽은 설정과 상관없이 레지스트리에 있는 코덱이면 푼다.
        StreamSecurityDesc _security{};                                      ///< TLS 컨텍스트가 있으면 모든 연결이 TLS 를 쓴다. 열림은 핸드셰이크가 끝난 뒤에 알린다.
    };

    /**
     * @class IStreamEndpointListener
     * @brief `poll` 가 호출하는 리스너입니다. 모두 `poll` 를 부른 스레드에서 호출되며, 연결마다 열림, 프레임, 닫힘 순서입니다.
     * @details 연결 실패처럼 열린 적 없는 연결도 닫힘은 한 번 온다(`connect` 한 쪽이 결과를 알 수 있게).
     */
    class IStreamEndpointListener
    {
    public:
        IStreamEndpointListener()          = default;
        virtual ~IStreamEndpointListener() = default;

        IStreamEndpointListener( const IStreamEndpointListener& )            = default;
        IStreamEndpointListener& operator=( const IStreamEndpointListener& ) = default;

        /** @brief 연결이 열렸습니다(TLS 면 핸드셰이크가 끝난 뒤). */
        virtual void onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) = 0;
        /** @brief 프레임 하나(Message, Request, Response, Cancel)가 도착했습니다. @p pBody 는 콜백이 도는 동안만 유효합니다. */
        virtual void onEndpointFrame( StreamConnectionHandle handle, StreamFrameKind kind, const uint8* pBody, int32 bodySize ) = 0;
        virtual void onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason )                                = 0;
    };

    /**
     * @class StreamMessageEndpoint
     * @brief 스트림 전송 위의 프레임 엔드포인트입니다. 전송의 처리기가 되어 I/O 스레드에서 프레임을 잘라 연결별 수신 큐에 쌓고, `poll` 가 한 번의 잠금으로 꺼내 줍니다.
     * @details 수신 큐가 `_maxPendingReceiveBytes` 를 넘으면 읽기를 멈춘다(TCP 윈도우가 닫혀 상대가 멈춘다). 이미 받은 바이트에 남은 프레임은 `poll` 이 큐를 비우며 이어 쌓는다.
     *          멈춘 채 연결이 끊기면(RST · WebSocket Close) 아직 쌓지 않은 프레임은 버린다. FIN 은 멈춘 동안 읽지 않으므로 그 앞의 프레임을 잃지 않는다.
     *          핑과 퐁은 엔드포인트가 스스로 응답한다.
     *          송신 큐가 넘치면 메시지를 버리지 않고 연결을 끊는다(SendQueueOverflow). 버리면 그 위 계층의 순서가 깨지기 때문이다. 보내기는 어느 스레드에서나 가능하다.
     *          `_security._pTLSContext` 가 있으면 연결마다 TLS 세션을 두고 모든 바이트가 그 세션을 지난다.
     *          열림은 핸드셰이크가 끝난 뒤에 알리고, 핸드셰이크나 레코드 검증에 실패하면 SecurityFailure 로 끊어 열림 없이 닫힘만 알린다.
     *          핸드셰이크 중에 보낸 프레임은 세션이 모았다가 끝나면 보낸다. 위 계층은 TLS 를 모른다.
     * @code
     *     unique_ptr<IStreamTransport> transport = StreamTransportFactory::createPlatformTransport();
     *     StreamMessageEndpoint endpoint;
     *     (void)endpoint.initialize( transport.get(), endpointSettings );   // 전송의 처리기가 된다
     *     (void)transport->initialize( &endpoint, transportSettings );
     *     (void)transport->listen( NetAddress::makeAnyInterface( 7100 ) );
     *     // 게임 스레드 틱:
     *     endpoint.poll( *this );                                           // onEndpointOpened · onEndpointFrame · onEndpointClosed
     *     (void)endpoint.sendMessage( handle, writer.getBytes().data(), writer.getByteCount() );
     * @endcode
     */
    class SW_API StreamMessageEndpoint final : public IStreamHandler
    {
    public:
        StreamMessageEndpoint();
        ~StreamMessageEndpoint() override;

        StreamMessageEndpoint( const StreamMessageEndpoint& )            = delete;
        StreamMessageEndpoint& operator=( const StreamMessageEndpoint& ) = delete;

        [[nodiscard]] bool initialize( IStreamTransport* pTransport, const StreamEndpointDesc& settings );
        /** @brief 소유자가 전송을 먼저 종료한 뒤 `poll` 을 도는 스레드에서 부릅니다. 연결 테이블과 넘기지 못한 사건을 비웁니다. */
        void shutdown();

        /** @brief 쌓인 사건과 프레임을 @p listener 에 넘깁니다. 핑도 여기서 처리합니다. 반환값은 넘긴 프레임 수입니다. */
        int32 poll( IStreamEndpointListener& listener );

        /** @brief Message 프레임을 보냅니다(어느 스레드에서나 가능). */
        StreamSendResult sendMessage( StreamConnectionHandle handle, const uint8* pBody, int32 bodySize );
        /** @brief 종류를 지정해 보냅니다. `NetRequestClient` 와 `NetRequestServer` 가 씁니다. */
        StreamSendResult sendFrame( StreamConnectionHandle handle, StreamFrameKind kind, const uint8* pBody, int32 bodySize );
        /** @brief 클라이언트로서 연결합니다. 결과는 `poll` 의 열림과 닫힘으로 알립니다. */
        StreamConnectionHandle connect( const NetAddress& remote );
        /** @brief 연결을 닫습니다. 우아하게 닫으면 쌓인 것을 다 보낸 뒤 닫습니다. 리스너가 받는 이유는 LocalClose 입니다. */
        void close( StreamConnectionHandle handle, StreamCloseMode mode );

        /** @brief 연결의 RTT(핑으로 측정한 마지막 값, 초)를 반환합니다. 모르면 -1 입니다. */
        float64 getRoundTripSeconds( StreamConnectionHandle handle ) const;

        // IStreamHandler 구현. I/O 스레드에서 호출된다.
        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override;
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override;
        void onStreamWritable( StreamConnectionHandle handle ) override;
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override;

    private:
        struct Connection;
        struct Event;

        shared_ptr<Connection> findConnection( StreamConnectionHandle handle ) const;
        /** @brief 지금 전송입니다(꺼졌으면 nullptr). 표 잠금 아래에서 읽는다 — `shutdown` 이 같은 잠금 아래에서 놓는다. */
        IStreamTransport* findTransport() const;
        /** @brief 받은 바이트를 (TLS 면 복호해서) 디코더에 넣고 프레임을 큐에 쌓습니다(I/O 스레드, 연결 잠금 안). */
        void acceptIncomingLocked( Connection& connection, const uint8* pData, int32 size );
        /**
         * @brief 디코더가 든 바이트를 프레임으로 잘라 큐에 쌓고, 상대의 close_notify 까지 처리했으면 마칩니다(연결 잠금 안). 읽기를 멈춰야 하면 남은 프레임을 디코더에 둔 채 돌아옵니다.
         * @details 받은 I/O 스레드와, 멈춘 연결을 다시 여는 `poll` 이 부른다.
         * @return 디코더를 다 비웠으면 true 다. 멈췄거나 연결을 끊었으면 false 다.
         */
        bool decodeFramesLocked( Connection& connection );
        /** @brief 디코더에서 꺼낸 프레임 하나를 처리합니다(연결 잠금 안). 연결을 끊었거나 이미 닫혔으면 false 를 반환합니다. */
        [[nodiscard]] bool acceptFrameLocked( Connection& connection, const StreamFrameView& frame );
        /** @brief 위 층에 넘길 프레임을 받은 줄에 쌓습니다(연결 잠금 안). 몫을 먼저 예약하고, 단단한 상한을 넘거나 봉투가 깨졌으면 연결을 끊고 false 를 반환합니다. */
        [[nodiscard]] bool queueFrameLocked( Connection& connection, const StreamFrameView& frame );
        /** @brief 프레임 바이트를 (TLS 면 세션을 거쳐) 전송에 넘깁니다(연결 잠금 안). */
        StreamSendResult writeOutgoingLocked( Connection& connection, const SecretBuffer& frameBytes );
        /** @brief TLS 세션이 내놓은 암호문(핸드셰이크, 레코드, 경고)을 전송에 넘깁니다(연결 잠금 안). */
        StreamSendResult flushCiphertextLocked( Connection& connection );
        void             announceOpenLocked( Connection& connection );
        /** @brief 사건을 받은 줄에 쌓습니다. @p pConnection 의 닫힘을 이미 쌓았으면 쌓지 않고 false 를 반환합니다(`poll` 이 이어 해독하는 사이 I/O 스레드가 닫을 수 있다 — 닫힘이 마지막 사건이다). */
        bool pushEvent( Connection* pConnection, Event&& event, const uint8* pBody, int32 bodySize );
        /** @brief 연결을 끊고 까닭을 로그에 남깁니다(연결 잠금 안). 잠금을 잡는 곳은 그 앞에 `ScopedDeferredLog` 를 두어 로그가 잠금을 놓은 뒤에 쓰이게 한다. */
        void closeForError( Connection& connection, StreamCloseReason reason );
        /**
         * @brief 받은 줄이 연결 상한을 넘었거나, 전체 예산이 넘친 동안 이 연결의 프레임이 줄에 남아 있으면 읽기를 멈춥니다(연결 잠금 안). 멈춘 상태면(이미 멈췄어도) true 를 반환합니다.
         * @details 전체 예산은 프레임이 남은 연결만 멈춘다 — 그 프레임이 `poll` 로 나갈 때 다시 읽기를 풀기 때문이다(남은 프레임이 없는 연결을 멈추면 풀 계기가 없다).
         */
        [[nodiscard]] bool pauseReceiveIfOverBudgetLocked( Connection& connection );

    private:
        mutable mutex                                              _tableMutex;
        StreamConnectionMap<Connection> _mapConnection             SW_GUARDED_BY( _tableMutex ); ///< I/O 스레드가 열고 닫는다
        unordered_map<uint64, shared_ptr<Connection>> _mapUnopened SW_GUARDED_BY( _tableMutex ); ///< 열림을 아직 알리지 않은 연결(핸드셰이크 시한이 켜졌을 때만, 키는 핸들). poll 이 알린 것을 빼고 닫힘이 핸들로 뺀다
        mutable mutex                                              _inboxMutex;
        vector<Event> _listInbox                                   SW_GUARDED_BY( _inboxMutex ); ///< I/O 스레드가 쌓는다.
        SecretBuffer _inboxBytes                                   SW_GUARDED_BY( _inboxMutex ); ///< 프레임 본문을 담는 아레나. 로그인 요청 · 토큰 답이 실려 늘리기 · 비우기 때 지운다
        ThreadRole                                                 _pollThread;                  ///< `poll` 를 도는 스레드 역할 — 아래 둘은 그 스레드만 잠금 밖에서 읽는다(잠금이 아니라 분석용 능력)
        vector<Event> _listPolling                                 SW_GUARDED_BY( _pollThread ); ///< poll 스레드 전용. 맞바꿔서 꺼낸다.
        SecretBuffer _pollingBytes                                 SW_GUARDED_BY( _pollThread );
        atomic<int64>                                              _totalPendingBytes; ///< 모든 연결의 받은 줄 몫의 합(아직 `poll` 이 넘기지 않은 프레임). I/O 스레드가 올리고 poll 이 내린다
        unordered_map<uint64, MonotonicNanoseconds>                _mapLastPingTime;   ///< poll 스레드 전용. 열린 연결의 마지막 핑 시각(나노초).
        MonotonicNanoseconds                                       _nextSweepTime;     ///< poll 스레드 전용. 핑 · 핸드셰이크 시한을 다음에 훑는 때
        OnceInit<StreamEndpointDesc>                               _settings;
        OnceInit<IStreamTransport*>                                _pTransport;
    };
} // namespace sw

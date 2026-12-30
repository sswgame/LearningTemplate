/**
 * @file StreamTransportDesc.h
 * @brief 스트림(TCP) 전송의 공통 타입 — 연결 핸들 · 닫힘 까닭 · 보내기 결과 · 설정 · 통계입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Time/Duration.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class SecretBuffer;

    /** @brief 스트림 전송 · 메시지 층이 나눠 쓰는 기본 상한입니다. */
    struct SW_API StreamLimit
    {
        static constexpr int32 kDefaultMaxQueuedSendBytes     = static_cast<int32>( 4 * constant::memory::kBytesPerMegabyte ); ///< 보낼 줄의 기본 상한(4 MiB)
        static constexpr int32 kDefaultMaxPendingReceiveBytes = static_cast<int32>( 4 * constant::memory::kBytesPerMegabyte ); ///< 받아 쌓는 적체의 기본 상한(4 MiB)
        /// 연결마다 다시 쓰는 버퍼(보낼 프레임 · 압축 · 복호 · 암호문)가 쓴 뒤에도 쥐고 있을 용량의 상한(64 KiB). 넘은 블록은 놓는다 —
        /// 큰 메시지 한 번이 연결마다 그 용량을 붙잡으면 메모리가 연결 수 × 가장 큰 메시지가 된다.
        static constexpr int32 kMaxRetainedScratchBytes = static_cast<int32>( 64 * constant::memory::kBytesPerKilobyte );

        /**
         * @brief 연결이 다시 쓰는 버퍼 @p scratch 를 쓴 뒤에 비웁니다. 담긴 바이트를 지우고, 용량이 `kMaxRetainedScratchBytes` 를 넘었으면 블록까지 놓습니다.
         * @details 작은 메시지는 용량을 그대로 다시 써 할당이 끓지 않고, 큰 메시지의 블록은 다음 보내기까지 남지 않는다(프레임 엔드포인트 · WebSocket 장식자가 함께 쓴다).
         */
        static void releaseScratch( SecretBuffer& scratch );
        /** @brief 위와 같되 쥐고 있을 용량의 상한을 @p maxRetainedBytes 로 정합니다(연결마다가 아니라 엔드포인트에 하나뿐인 버퍼는 더 넉넉히 쥔다). */
        static void releaseScratch( SecretBuffer& scratch, size_t maxRetainedBytes );
        /** @brief 지울 것이 없는 목록(암호문 · 사건)의 같은 규칙입니다. 비우고, 용량이 @p maxRetainedBytes 를 넘었으면 블록을 놓습니다. */
        template <typename TElement>
        static void releaseScratch( vector<TElement>& scratch, size_t maxRetainedBytes = static_cast<size_t>( kMaxRetainedScratchBytes ) )
        {
            scratch.clear();
            if ( scratch.capacity() * sizeof( TElement ) > maxRetainedBytes )
                scratch.shrink_to_fit(); // 빈 벡터는 블록을 놓는다
        }
    };

    /**
     * @brief 스트림 연결 하나 — 슬롯 번호 + 세대(`SlotHandle` 한 벌)입니다. 세대 0 은 무효. 닫힌 슬롯을 다시 쓰면 세대가 올라 옛 핸들은 아무것도 가리키지 않습니다.
     * @details 전송 구현은 칸 표를 `SlotHandleTable`(루프백 · 웹) 또는 연결마다의 세대(+ `SlotHandle::nextGeneration`, IOCP · epoll)로 든다.
     */
    using StreamConnectionHandle = SlotHandle;

    /** @brief 스트림 연결이 닫힌 까닭입니다. */
    ENUM()
    enum class StreamCloseReason : uint8
    {
        None,
        LocalClose,        ///< 이쪽이 닫았다(우아한 종료가 끝났거나 끊었다)
        RemoteClose,       ///< 저쪽이 닫았다(FIN)
        Reset,             ///< 저쪽이 끊었다(RST) · 소켓 오류
        IdleTimeout,       ///< `_idleTimeout` 동안 받은 바이트가 없다
        ConnectFailed,     ///< 연결하지 못했다(거절 · 시한 · 주소)
        ProtocolError,     ///< 프레임이 상한을 넘거나 깨졌다(위 층이 닫았다)
        SendQueueOverflow, ///< 보낼 줄이 `_maxQueuedSendBytes` 를 넘었다(느린 상대)
        SecurityFailure,   ///< TLS 핸드셰이크 · 레코드 검증 실패
        Shutdown,          ///< 전송을 내렸다
        HandshakeTimeout,  ///< 받은 연결이 `_handshakeTimeout` 안에 위 층의 핸드셰이크를 끝내지 못했다(`markHandshakeComplete`)
        SendStalled,       ///< 보낼 줄이 남았는데 `_sendStallTimeout` 동안 한 바이트도 나가지 않았다(읽지 않는 상대)
        ReceiveOverflow,   ///< 모든 연결의 받은 줄 합이 단단한 상한에 닿아 이 연결의 프레임을 쌓지 못했다(메시지 층이 닫았다)
        Count,
    };

    /** @brief 연결을 누가 열었는지입니다(`IStreamHandler::onStreamOpened`). */
    ENUM()
    enum class StreamOpenOrigin : uint8
    {
        Connected = 0, ///< 이쪽이 `connect` 로 건 연결
        Accepted,      ///< 리슨 소켓이 받은 연결
    };

    /** @brief 닫는 방식입니다. */
    ENUM()
    enum class StreamCloseMode : uint8
    {
        Graceful = 0, ///< 쌓인 것을 다 보내고 FIN, 저쪽 FIN(또는 `_closeLinger`)을 기다린다
        Abort,        ///< 바로 RST — 쌓인 것은 버린다
    };

    /** @brief `send` 의 결과입니다. */
    ENUM()
    enum class StreamSendResult : uint8
    {
        Queued = 0,               ///< 쌓았다
        QueuedAboveHighWatermark, ///< 쌓았지만 줄이 높은 물금을 넘었다 — `onStreamWritable` 까지 큰 것은 미룬다
        QueueFull,                ///< 쌓지 않았다(`_maxQueuedSendBytes`) — 위 층은 보통 닫는다(SendQueueOverflow)
        TooLarge,                 ///< 프레임 상한을 넘어 보내지 않았다(메시지 층). 연결은 그대로다 — 줄이 찬 것과 달리 닫을 까닭이 아니다
        Closed,                   ///< 없는 · 닫히는 연결
    };

    /** @brief 스트림 전송 설정입니다. 크기는 바이트입니다. */
    struct StreamTransportDesc
    {
        int32    _ioThreadCount{ 1 };                                                 ///< 0 = 전용 스레드 없음 — 부르는 쪽이 `pollIO` 를 돈다
        int32    _maxConnections{ 1024 };                                             ///< 넘는 수락은 바로 닫는다
        int32    _receiveChunkBytes{ 16 * 1024 };                                     ///< 읽기 한 번의 버퍼(연결마다 하나)
        int32    _sendHighWatermarkBytes{ 256 * 1024 };                               ///< 줄이 이것을 넘으면 `QueuedAboveHighWatermark`
        int32    _sendLowWatermarkBytes{ 64 * 1024 };                                 ///< 높은 물금을 넘었던 줄이 이 아래로 내려가면 `onStreamWritable`
        int32    _maxQueuedSendBytes{ StreamLimit::kDefaultMaxQueuedSendBytes };      ///< 넘으면 `QueueFull`
        int32    _maxHeldReceiveBytes{ StreamLimit::kDefaultMaxPendingReceiveBytes }; ///< 읽기를 멈출 수 없는 전송(웹)이 멈춘 동안 들고 있는 바이트 상한 — 넘으면 닫는다
        int32    _listenBacklog{ 512 };
        int32    _maxReadsPerEvent{ 16 };                     ///< 읽기 차례 한 번에 한 연결을 읽는 횟수 상한. 남은 바이트는 다음 루프 차례로 미룬다(Netty `maxMessagesPerRead` 16)
        int32    _maxReadBytesPerEvent{ 256 * 1024 };         ///< 읽기 차례 한 번의 바이트 상한. `_receiveChunkBytes` 이상이어야 한다
        Duration _idleTimeout{ Duration::fromSeconds( 60 ) }; ///< 0 = 끈다. 위 층의 핑 간격보다 길게
        Duration _connectTimeout{ Duration::fromSeconds( 10 ) };
        Duration _closeLinger{ Duration::fromSeconds( 5 ) }; ///< 우아한 종료가 저쪽 FIN 을 기다리는 상한
        /**
         * @brief 보낼 줄이 남은 열린 연결이 한 바이트도 내보내지 못한 채 버티는 상한입니다. 넘으면 `SendStalled` 로 끊는다. 0 = 끈다.
         * @details 쉼 시한은 받은 바이트로만 다시 차서, 읽지는 않고 핑 · 요청만 보내는 상대는 걸리지 않는다. 그 연결의 보낼 줄은 `_maxQueuedSendBytes` 아래에 머무는 한
         *          끝없이 남는다(연결마다 최대 4 MiB). 전체 속도가 아니라 쓰기 사이의 시간만 잰다(Nginx `send_timeout` 60 초 · HAProxy `timeout client` 자리).
         *          나간 바이트는 줄에서 지운 때(`StreamSendQueue::consume`)로 센다 — epoll 은 쓴 만큼마다, IOCP 는 걸어 둔 쓰기 하나(최대 64 KB)가 끝날 때다. 그래서 IOCP 는 시한마다
         *          64 KB 를 못 받는 상대(60 초면 약 1.1 KB/s 아래)를 받고 있어도 끊을 수 있다. 반대로 시한마다 조금씩만 읽는 상대는 끊지 않는다 — 그 몫은 한 주소에
         *          `_maxConnectionsPerRemote` × `_maxQueuedSendBytes` 로 묶인다.
         */
        Duration _sendStallTimeout{ Duration::fromSeconds( 60 ) };
        /**
         * @brief 받은 연결이 위 층의 핸드셰이크(PROXY 머리 · WebSocket 업그레이드 · TLS · 앱 Hello)를 끝낼 때까지 쓸 수 있는 시간입니다. 0 = 끈다.
         * @details 위 층은 끝나면 `IStreamTransport::markHandshakeComplete` 를 부른다. 그 전에 기한을 넘기면 `HandshakeTimeout` 으로 끊는다. 쉼 시한은 바이트마다 다시 차서
         *          머리를 한 바이트씩 보내는 연결(slowloris)을 막지 못한다. 장식자마다 타이머를 두지 않고 슬롯 시한 점검 한 곳에서 잰다
         *          (언리얼 `UNetDriver::InitialConnectTimeout` · Nginx `client_header_timeout` 자리).
         */
        Duration _handshakeTimeout{ Duration::zero() };
        /**
         * @brief 받은 연결의 주소(IPv4 하나 · IPv6 /64, `NetAddress::makeLimitKey`)마다 동시 연결 상한입니다. 0 = 끈다. 넘는 수락은 위로 알리지 않고 닫는다.
         * @details `_maxConnections` 는 전체 상한이라 한 주소가 슬롯을 다 잡을 수 있다(Nginx `limit_conn` 자리). 프록시 뒤에서는 아래 `_bBehindProxy` 로 원래 주소를 센다.
         */
        int32 _maxConnectionsPerRemote{ 0 };
        uint8 _bTCPNoDelay{ SW_TRUE }; ///< TCP_NODELAY — 요청-응답은 지연 확인과 Nagle 이 겹치면 40 ms 씩 늦는다
        /**
         * @brief 받은 연결의 원래 주소는 위 층(`ProxyProtocolAcceptTransport`)이 `setRemoteAddress` 로 알려 준다. 켜면 수락 때(프록시 주소) 세지 않고 그때 센다.
         * @details 프록시 장식자가 안쪽 전송을 띄울 때 켠다. 직접 켜지 않는다.
         */
        uint8 _bBehindProxy{ SW_FALSE };

        /**
         * @brief 플랫폼 전송이 `initialize` 에서 부르는 검사입니다. 틀린 값이면 오류를 남기고 false 다(고쳐 쓰지 않는다).
         * @details 읽기 예산 계약: 한 연결은 읽기 차례 한 번에 `_maxReadsPerEvent` 번 · `_maxReadBytesPerEvent` 바이트까지만 읽는다. epoll 은 에지 트리거라 남긴 연결을 준비 목록에
         *          넣어 돌아가며 읽고(epoll(7) 의 기아 주의), IOCP 는 완료 하나가 읽기 한 번(`_receiveChunkBytes` 이하)이라 같은 계약을 그대로 지킨다.
         */
        [[nodiscard]] bool validate() const;
    };

    /** @brief 전송 누계 칸 하나를 내보내는 지표의 이름과 설명입니다(서비스 호스트가 등록한다). */
    struct StreamTransportStatInfo
    {
        const utf8* _pMetricName{ nullptr };
        const utf8* _pHelp{ nullptr };
    };

    /** @brief 전송 누계 통계의 칸입니다. 지표 이름 · 설명은 열거자 옆에 있어, 세기만 하고 내보내지 않는 칸이 생기지 않는다. 값 사본(`StreamTransportStats`)과 원자 계수(`StreamTransportCounters`)가 같은 칸 목록으로 색인한다. */
    ENUM( Data = "StreamTransportStatInfo" )
    enum class StreamTransportStat : uint8
    {
        AcceptedCount           ENUMERATOR( Data = { "service_stream_accepted_total", "Service stream connections accepted" } ),
        ConnectedCount          ENUMERATOR( Data = { "service_stream_connected_total", "Service stream connections this process opened" } ),
        ClosedCount             ENUMERATOR( Data = { "service_stream_closed_total", "Service stream connections closed" } ),
        ReceivedBytes           ENUMERATOR( Data = { "service_stream_received_bytes_total", "Bytes received on service streams" } ),
        SentBytes               ENUMERATOR( Data = { "service_stream_sent_bytes_total", "Bytes sent on service streams" } ),
        ReceiveCallCount        ENUMERATOR( Data = { "service_stream_receive_calls_total", "Completed reads on service streams" } ),                                                     ///< 완료된 읽기 수(IOCP 완료 · epoll 읽기)
        SendCallCount           ENUMERATOR( Data = { "service_stream_send_calls_total", "Completed writes on service streams" } ),                                                       ///< 완료된 쓰기 수
        RejectedAtCapacityCount ENUMERATOR( Data = { "service_stream_rejected_at_capacity_total", "Accepted sockets closed because the connection limit or the slot table was full" } ), ///< 연결 상한(`_maxConnections`)이나 슬롯 표가 차서 위로 알리지 않고 닫은 수락
        RejectedPerRemoteCount  ENUMERATOR( Data = { "service_stream_rejected_per_remote_total", "Accepted sockets closed because the per-address connection limit was reached" } ),     ///< 주소당 상한(`_maxConnectionsPerRemote`)을 넘어 위로 알리지 않고 닫은 수락
        Count,
    };

    /** @brief 전송 통계(누계)입니다. */
    struct StreamTransportStats
    {
        EnumArray<StreamTransportStat, uint64> _arrTotal{};
        int32                                  _openCount{ 0 }; ///< 지금 열린 연결

        /** @brief 리슨마다 전송을 둔 호스트가 합칠 때 씁니다. */
        StreamTransportStats& operator+=( const StreamTransportStats& other )
        {
            for ( const StreamTransportStat stat : EnumRange<StreamTransportStat>{} )
            {
                _arrTotal[stat] += other._arrTotal[stat];
            }
            _openCount += other._openCount;
            return *this;
        }
    };
} // namespace sw

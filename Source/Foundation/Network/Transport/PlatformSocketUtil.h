/**
 * @file PlatformSocketUtil.h
 * @brief UDP · TCP 소켓 원시 연산 — 이름만 다른 플랫폼 함수(WSAStartup · closesocket · ioctlsocket ↔ close · fcntl)를 이 한 곳에서 가립니다.
 * @details Core README 의 규칙("함수 이름만 다르면 *Util 한 곳")을 따릅니다. 소켓 핸들은 `uint64` 로 들고 다닙니다(Windows SOCKET 은 포인터 크기).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 수신 결과입니다. */
    ENUM()
    enum class [[nodiscard]] SocketReceiveResult : uint8
    {
        Received = 0,
        WouldBlock, ///< 받을 것이 없다
        Error
    };

    /** @brief 일괄 받기의 한 칸입니다. 부른 쪽이 버퍼를 정하고, 받은 뒤 `_from` 과 `_size` 가 채워진다. */
    struct SocketReceiveEntry
    {
        NetAddress _from{};
        uint8*     _pBuffer{ nullptr };
        int32      _bufferSize{ 0 };
        int32      _size{ 0 };
    };

    /** @brief UDP 포트를 다른 소켓과 나누는가입니다. */
    ENUM()
    enum class UDPPortSharing : uint8
    {
        Exclusive = 0, ///< 이 소켓만 그 포트를 쓴다
        ReusePort      ///< 리눅스 `SO_REUSEPORT` — 같은 포트의 소켓 여럿에 커널이 4-튜플로 나눠 준다(포트 샤딩의 한 포트 판). 다른 플랫폼은 열지 못한다
    };
} // namespace sw

namespace sw
{
    struct SW_API PlatformSocketUtil
    {
        static constexpr uint64 kInvalidSocket = ~0ull;

        /** @brief 이 플랫폼에 UDP 소켓이 있습니다. 브라우저에는 없다 — 게임 세션 클라이언트가 스트림(`StreamNetTransport`)으로 붙는다. */
#if defined( SW_PLATFORM_WEB )
        static constexpr bool kbHasUDP = false;
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        static constexpr bool kbHasUDP = true;
#else
    #error "Unsupported platform"
#endif
        /** @brief 이 플랫폼이 한 UDP 포트를 소켓 여럿에 나눌 수 있습니다(`UDPPortSharing::ReusePort`). 리눅스 `SO_REUSEPORT` 만 커널이 4-튜플로 나눠 준다. */
#if defined( SW_PLATFORM_LINUX )
        static constexpr bool kbCanShareUDPPort = true;
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
        static constexpr bool kbCanShareUDPPort = false;
#else
    #error "Unsupported platform"
#endif

        /** @brief 소켓 라이브러리를 엽니다(Windows 만 실제로 한다). 여러 번 불러도 됩니다. */
        [[nodiscard]] static bool initialize();
        /**
         * @brief 논블로킹 UDP 소켓을 @p port 에 엽니다(0 = 아무 포트). 실패하면 `kInvalidSocket` 입니다.
         * @param bLoopbackOnly true 이면 루프백(127.0.0.1 · `::1`)에만 묶는다 — 모든 인터페이스에 묶으면 Windows 방화벽이 실행 파일마다 허용 창을 띄운다.
         * @param sharing `ReusePort` 는 `kbCanShareUDPPort` 인 플랫폼(리눅스)에서만 열린다. 다른 플랫폼은 `kInvalidSocket` 이다(배타 소켓으로 대신 열지 않는다).
         * @param family IPv6 소켓은 이중 스택(`IPV6_V6ONLY` 끔)이라 IPv4 상대도 받는다 — 보낼 때는 IPv4 상대를 `NetAddress::toIpv4Mapped` 로 바꿔 넘긴다(`UDPNetTransport`).
         *               IPv6 를 끈 기계에서는 열리지 않는다(IPv4 로 대신 열지 않는다).
         */
        static uint64 openUDPSocket( uint16 port, bool bLoopbackOnly, UDPPortSharing sharing, NetAddressFamily family );
        static void   closeSocket( uint64 socketHandle );
        /** @brief RST 로 닫습니다(`SO_LINGER` 0). 연결 끊기 · 시한 초과 · 종료에 씁니다. */
        static void closeAbortive( uint64 socketHandle );
        /** @brief TCP 소켓의 Nagle 묶음을 끄거나(@p bTCPNoDelay true) 켭니다(`TCP_NODELAY`). 실패해도 소켓은 그대로 쓴다. */
        static void setNoDelay( uint64 socketHandle, bool bTCPNoDelay );
        /** @brief 실제로 묶인 포트입니다(0 으로 열었을 때). 주소군과 상관없다. */
        static uint16              getBoundPort( uint64 socketHandle );
        [[nodiscard]] static bool  sendTo( uint64 socketHandle, const NetAddress& to, const uint8* pData, int32 size );
        static SocketReceiveResult receiveFrom( uint64 socketHandle, NetAddress& outFrom, uint8* pBuffer, int32 bufferSize, int32& outSize );
        /** @brief 한 번에 일괄로 다루는 최대 개수입니다(호출부가 스택에 두는 배열 크기). */
        static constexpr int32 kMaxBatch = 64;
        /**
         * @brief @p count 개(최대 `kMaxBatch`)를 보내고 보낸 개수를 반환합니다. 리눅스는 `sendmmsg` 한 번(부분 전송이면 이어서), Windows 는 `sendto` 를 하나씩 부릅니다.
         * @details 실패한 데이터그램에서 멈춘다 — 나머지는 보내지 않은 것으로 세어 손실과 같다.
         */
        static int32 sendBatch( uint64 socketHandle, const NetDatagramView* pViews, int32 count );
        /**
         * @brief 받을 수 있는 데이터그램을 @p count 칸(최대 `kMaxBatch`)까지 받고 받은 개수를 반환합니다(없거나 오류이면 0). 리눅스는 `recvmmsg`(논블로킹) 한 번, Windows 는 `recvfrom` 을 하나씩 부릅니다.
         */
        static int32 receiveBatch( uint64 socketHandle, SocketReceiveEntry* pEntries, int32 count );
        /**
         * @brief 받을 데이터그램이 생기거나 @p timeoutMilli 가 지날 때까지 잠듭니다(POSIX `poll` · Windows `WSAPoll` — `select` 의 FD_SETSIZE 한도가 없다).
         *        받을 것이 있으면 true 입니다. 기다리는 동안 소켓을 닫으면 안 된다(기다리는 스레드를 먼저 멈춘다).
         */
        static bool            waitReadable( uint64 socketHandle, int32 timeoutMilli );
        static constexpr int32 kMaxWaitSockets = 4;
        /** @brief 소켓 @p count 개(최대 `kMaxWaitSockets`) 가운데 하나라도 읽을 것이 생기거나 @p timeoutMilli 가 지날 때까지 기다립니다(받는 소켓 + 깨우기 소켓). */
        static bool waitReadable( const uint64* pSocketHandles, int32 count, int32 timeoutMilli );
        /**
         * @brief "호스트:포트" 를 주소로 풉니다. 호스트가 숫자 주소(IPv4 · `[IPv6]`)면 그대로 읽고, 이름이면 운영체제 해석기(`getaddrinfo`, A · AAAA 의 첫 값 —
         *        순서는 OS 의 RFC 6724 정렬)에 묻습니다.
         *        포트가 없으면 @p defaultPort 입니다. 풀지 못하면 false 이며 다른 주소로 대신하지 않습니다.
         * @details 막는 호출입니다 — 이름 해석은 DNS 왕복(수 ms ~ 해석기 시한 몇 초)이라 기동이나 전용 워커에서만 부르고 틱 · 요청 경로에서 부르지 않습니다.
         *          언리얼 `ISocketSubsystem::GetAddressInfo` 의 블로킹 버전에 해당하고, `localhost` 같은 이름도 hosts 파일을 거쳐 이 경로로 해석합니다.
         */
        [[nodiscard]] static bool resolveAddress( string_view hostAndPort, uint16 defaultPort, NetAddress& outAddress );

        /**
         * @brief @p to 에 TCP 로 잇고 논블로킹 소켓을 돌려줍니다. @p timeoutMilli 안에 잇지 못하면(거절 · 시한) `kInvalidSocket` 입니다.
         * @details 막는 호출이다(논블로킹 connect + 쓰기 가능 기다림 + `SO_ERROR`). 개발 도구의 짧은 요청(`PlainHTTPClient`)용이고, 서버 · 게임 연결은 스트림 전송(`IStreamTransport`)을 쓴다.
         */
        static uint64 connectTCPSocket( const NetAddress& to, int32 timeoutMilli );
        /**
         * @brief 자식 프로세스에 물려주지 않는 TCP 소켓을 엽니다(Windows 는 겹친 I/O 깃발도 함께 — IOCP 전송이 쓴다). 실패하면 `kInvalidSocket` 입니다.
         * @details 막는 모드 그대로다. 소켓 라이브러리(`initialize`)는 부르는 쪽이 먼저 연다.
         */
        static uint64 openStreamSocket( NetAddressFamily family );
        /** @brief IPv6 소켓을 이중 스택으로 둡니다(`IPV6_V6ONLY` 끔 — IPv4 상대도 받는다). 실패하면 false 이고, 부르는 쪽은 IPv4 로 대신 열지 않고 멈춘다. */
        [[nodiscard]] static bool setDualStack( uint64 socketHandle );
        /** @brief `sendStream` 의 오류 반환값입니다. */
        static constexpr int32 kStreamSendFailed = -1;
        /** @brief 이은 TCP 소켓에 보냅니다. 보낸 바이트 수, 지금 못 보내면 0, 오류면 `kStreamSendFailed` 입니다. */
        static int32 sendStream( uint64 socketHandle, const uint8* pData, int32 size );
        /** @brief 이은 TCP 소켓에서 받습니다. `Received` 에 @p outSize 0 은 저쪽이 닫았다는 뜻입니다. */
        static SocketReceiveResult receiveStream( uint64 socketHandle, uint8* pBuffer, int32 bufferSize, int32& outSize );
        /** @brief 보낼 자리가 생기거나 @p timeoutMilli 가 지날 때까지 잠듭니다. 보낼 수 있으면(오류 · 끊김 포함 — 다음 호출이 알린다) true 입니다. */
        static bool waitWritable( uint64 socketHandle, int32 timeoutMilli );
    };
} // namespace sw

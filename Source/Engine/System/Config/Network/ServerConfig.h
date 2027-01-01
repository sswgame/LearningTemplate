/**
 * @file ServerConfig.h
 * @brief 전용 서버의 운영 설정(`Config/Server/<SW_GAME_NAME>.json`, `-server-config=<경로>` 로 바꿈)입니다.
 * @details 실행 파일에 베이크하지 않습니다 — Shipping 서버도 디스크에서 읽고, 없으면 기동하지 않습니다(Dev 는 기본값 + 경고). 운영자가 포트 ·
 *          접속 문자열을 고치는 파일이라서입니다. 비밀번호 · 토큰은 이 파일에 쓰지 않습니다 — 항목의 `_secretEnvironment` 가 가리키는 환경 변수에서
 *          드라이버가 읽습니다(`ServerSecret::read`). 저장소 · 캐시 항목의 드라이버 이름(`postgres` · `sqlite` · `memory` · `resp`)을 해석하는 것은
 *          서버 전용 모듈입니다 — 엔진은 항목을 운반만 합니다.
 *          다른 배치의 파일은 `_base` 로 바탕 파일을 가리키고 다른 칸만 적는다(`PlatformConfigOverride::applyBaseFile`, 예 `Hub.external.json`).
 *          클라이언트 빌드에도 이 타입은 있습니다(리플렉션 등록 한 줄) — 서버 로직이 아니라 설정의 모양이라서입니다(게임 세션의 리슨 값 `NetSessionSubsystem` 도 읽는다).
 *          그래서 `Config/Server/` 가 아니라 여기 둡니다 — 이름이 `Server` 인 폴더는 클라이언트 구성이 짓지도 읽지도 않습니다(`SW_SERVER_ONLY_SOURCE_PATTERNS` · 게이트 `clientbuild`).
 */
#pragma once
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/Duration.h"

#include "Engine/System/Config/Network/NetLimitSettings.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    /**
     * @brief 영속 저장소 하나입니다 — 온라인 설정의 `_storeName` 이 `ServerConfig::_mapStore` 의 키로 하나를 고르고 그 서버의 모든 키트가 나눠 씁니다(키트별 저장소가 아닙니다).
     * @details 드라이버는 필수입니다. 프로세스 안 저장소도 `memory` 라고 적습니다 — 항목을 빠뜨린 운영 서버가 재시작에 데이터를 잃는 저장소로 조용히 뜨지 않게 합니다(Nakama `database.address` 와 같은 자리, 기억에 의존).
     */
    REFLECT()
    struct SW_API ServerStoreEntry
    {
        REFLECT_BODY();

        /** @brief 드라이버 이름(`postgres` · `sqlite` · `memory`)입니다. 해석은 서버 전용 모듈이 합니다. */
        PROPERTY( Required )
        string _driver{};
        /** @brief 비밀이 빠진 접속 문자열(`host=127.0.0.1 port=5432 dbname=game user=game` · SQLite 파일 경로)입니다. */
        PROPERTY()
        string _connection{};
        /** @brief 비밀번호를 담은 환경 변수 이름(`SW_DB_<이름>_PASSWORD`)입니다. 비면 비밀 없음. */
        PROPERTY()
        string _secretEnvironment{};
    };

    /** @brief 메모리 캐시(RESP — Valkey · Garnet, 또는 프로세스 안) 하나입니다. 온라인 설정의 `_cacheName` 이 `ServerConfig::_mapCache` 의 키로 고르고, 드라이버는 저장소처럼 필수입니다. */
    REFLECT()
    struct SW_API ServerCacheEntry
    {
        REFLECT_BODY();
        /** @brief 드라이버 이름(`resp` · `memory`)입니다. */
        PROPERTY( Required )
        string _driver{};
        /** @brief `host:port`(RESP)입니다. `memory` 는 비웁니다. */
        PROPERTY()
        string _endpoint{};
        /** @brief AUTH 비밀번호를 담은 환경 변수 이름입니다. 비면 AUTH 없음. */
        PROPERTY()
        string _secretEnvironment{};
        /**
         * @brief 개발 · 테스트 전용 링크 지연(밀리초)입니다. 0 보다 크면 이 캐시로 보내는 바이트마다 이만큼 늦춰 한 기계에서 먼 캐시 서버를 흉내 낸다(언리얼 `PktLag` 자리).
         * @details 늦출 링크가 없는 `memory` 드라이버이거나 배포 구성이면서 0 이 아니면 기동을 멈춘다. 언리얼도 망 흉내를 배포에서 뺀다(`DO_ENABLE_NET_TEST`).
         */
        PROPERTY( Min = 0, Max = 10000, Units = ms )
        Duration _linkDelay{};
    };

    /**
     * @brief 운영 HTTP 엔드포인트와 관측(지표 · 프레임 이력 · 생존 검사)의 시한 · 간격입니다.
     * @details 운영자가 조정하는 정책 값이라 코드 상수가 아니라 설정의 필수 칸이다 — 빠지면 서버가 기동하지 않는다(초기값 0 은 형식이지 기본값이 아니다).
     *          언리얼 `DefaultEngine.ini` 의 `[HTTPServer.Listeners]` 시한 · Godot `ProjectSettings` 의 네트워크 시한과 같은 자리다.
     */
    REFLECT()
    struct SW_API ServerOpsPolicy
    {
        REFLECT_BODY();

        /** @brief 운영 HTTP 연결 상한입니다. 스크레이퍼와 감시자 몇 개만 붙으므로 작게 잡는다(예 64). */
        PROPERTY( Required, Min = 1, Max = 4096 )
        int32 _maxConnections{ 0 };
        /** @brief 크래시 문맥 파일 끝에 싣는 최근 틱 수입니다. 문맥 파일 버퍼 8KB 안이어야 한다(한 줄 70 바이트쯤 — 예 40). */
        PROPERTY( Required, Min = 0, Max = 100 )
        int32 _crashTailTicks{ 0 };
        /** @brief 운영 HTTP 연결이 이만큼(초) 말이 없으면 닫습니다(예 10). */
        PROPERTY( Required, Min = 1, Max = 3600, Units = s )
        Duration _idleTimeout{};
        /** @brief 운영 HTTP 요청 하나를 연결부터 머리 끝까지 받는 상한(밀리초)입니다. 넘으면 408 로 닫는다(slowloris, nginx `client_header_timeout` 자리 — 예 5000). */
        PROPERTY( Required, Min = 100, Max = 600000, Units = ms )
        Duration _requestTimeout{};
        /** @brief 프로세스 지표를 다시 읽는 간격(밀리초)입니다. 운영체제에 묻는 비용이 있고 스크레이퍼도 보통 15 초마다 읽는다(예 1000). */
        PROPERTY( Required, Min = 100, Max = 60000, Units = ms )
        Duration _processSampleInterval{};
        /** @brief 느린 틱 덤프(`_slowTickDump`)의 최소 간격(밀리초)입니다. 과부하 서버가 덤프 때문에 더 느려지지 않게 한다(예 10000). */
        PROPERTY( Required, Min = 0, Max = 3600000, Units = ms )
        Duration _minFrameDumpInterval{};
        /** @brief 틱 사용률 경고(`_tickLoadWarnPercent`)의 최소 간격(밀리초)입니다(예 60000 — 1 분에 한 번). */
        PROPERTY( Required, Min = 1000, Max = 3600000, Units = ms )
        Duration _loadWarningInterval{};
        /** @brief 서버 루프가 이만큼(밀리초) 틱을 돌지 못하면 `/healthz` 가 살아 있지 않음으로 답합니다(예 10000). systemd 유닛의 `WatchdogSec`(`Scripts/packaging/server_image.py`)도 이 값에서 나온다. */
        PROPERTY( Required, Min = 100, Max = 600000, Units = ms )
        Duration _livenessTimeout{};
    };

    /** @brief 관리 채널(`_adminChannelPort`)의 시한입니다. 정책 값이라 설정의 필수 칸이다(`ServerOpsPolicy` 와 같은 까닭). */
    REFLECT()
    struct SW_API ServerAdminPolicy
    {
        REFLECT_BODY();

        /** @brief 관리 채널 연결이 이만큼(초) 말이 없으면 닫습니다 — 열어 두고 잊은 연결이 쌓이지 않게 한다(예 300). */
        PROPERTY( Required, Min = 1, Max = 86400, Units = s )
        Duration _idleTimeout{};
    };

    /** @brief 전용 서버의 운영 설정 전체입니다(파일 하나). */
    REFLECT()
    struct SW_API ServerConfig
    {
        REFLECT_BODY();

        /** @brief 받는 주소(`0.0.0.0` 모두 · `127.0.0.1` 이 기계만)입니다. */
        PROPERTY( DefaultName )
        string _listenAddress{ "0.0.0.0" };
        /**
         * @brief 게임(UDP) 포트입니다. 전용 서버의 게임 인스턴스가 늘 이 포트를 엽니다(`NetSessionParams::tryMakeServer`, 받는 주소는 `_listenAddress`).
         * @details 0 이면 운영체제가 고른 포트입니다 — 한 기계에서 서버를 여럿 띄우는 테스트용이고, 연 포트는 로그 `Net session listening on UDP port N` 에 남는다.
         *          개발 빌드에서는 개발 도구의 리슨 덮어쓰기(`-gv_netListenPort`, `NetSessionSubsystem::setLaunchOverride`)가 이 값보다 우선한다.
         */
        PROPERTY( Min = 0, Max = 65535 )
        int32 _gamePort{ 7777 };
        /**
         * @brief 게임 포트 샤드 하나가 받을 연결 상한입니다(`NetEndpointDesc::_maxConnections`). 서버 전체는 이 값 × `_gamePortShardCount` 다.
         * @details 게임 포트는 늘 열리므로 필수다 — 빠지면 기동하지 않는다. 엔드포인트의 기본값(16)이 조용히 쓰이던 때는 디렉터리가 정원(`_capacity`)까지 배정한 손님을
         *          게임 포트가 17 명째부터 거절했다. 배정은 계정 번호로 샤드를 고르므로(`ServerDescriptor::pickPort`) 샤드가 여럿이면 쏠림만큼 여유를 둔다.
         *          언리얼 `AGameSession::MaxPlayers` · 유니티 NGO `MaxConnectedPlayers` 자리다.
         */
        PROPERTY( Required, Min = 1, Max = 4096 )
        int32 _maxGameConnectionsPerShard{ 0 };
        /**
         * @brief 게임 UDP 샤드 수입니다 — 서버는 `_gamePort` 부터 `_gamePort + _gamePortShardCount - 1` 까지 포트마다 소켓 하나(샤드마다 NetEndpoint)를 엽니다.
         * @details 두 플랫폼 공통 받기 분산 계약(포트 샤딩): 서버 배정(`ServerDescriptor::pickPort` — 계정마다 정해진 샤드)이 클라이언트에게 샤드 포트를 알려 줍니다.
         *          리눅스에서 `_bGamePortReuse` 를 켜면 같은 포트 하나에 `SO_REUSEPORT` 소켓 N 개(커널이 4-튜플로 나눔)로 바뀝니다. 1 이면 소켓 하나.
         *          2 이상이면 `_gamePort` 가 0 이 아니어야 합니다(연이은 포트가 배정의 계약이다). 키트는 샤드를 모른다(`NetSessionSubsystem::getPeers`).
         */
        PROPERTY( Min = 1, Max = 64 )
        int32 _gamePortShardCount{ 1 };
        /** @brief 리눅스 전용 — 샤드(2 개 이상)를 포트 여러 개 대신 `SO_REUSEPORT` 한 포트로 엽니다. 다른 플랫폼에서 켜면 게임 포트를 열지 않고 오류입니다. */
        PROPERTY()
        bool _bGamePortReuse{ false };
        /**
         * @brief 게임 포트(UDP)가 계정 키트의 접속 티켓을 요구합니다 — 포트를 암호화하고 연결을 티켓의 세션 비밀에 묶습니다(`NetConnectSecurity`).
         * @details 켜면 온라인 설정에 티켓을 확인하는 조립(계정 키트의 `gameConnect`)이 있어야 합니다. 서버 서비스가 선 뒤 인증기가 묶이지 않았으면 서버는 기동을 멈춥니다.
         *          매칭으로 배정받는 서버는 매칭 키트의 `gameServer` 옵션을 켜 배정받은 계정만 받습니다. Shipping 의 암호화 게임 포트는 이것이 켜져야 엽니다.
         */
        PROPERTY()
        bool _bGameConnectTicket{ false };
        /**
         * @brief 게임 세션의 스트림(TCP · WebSocket) 포트입니다 — UDP 소켓이 없는 브라우저 클라이언트가 붙습니다. 0 이면 열지 않습니다.
         * @details UDP 샤드마다 스트림 샤드 하나가 `_gameStreamPort + 샤드` 에 섭니다(`_bGamePortReuse` 면 하나). 배정(`ServerDescriptor::pickPort`)은 UDP 포트를 알려 주므로
         *          클라이언트가 닿는 바깥 TCP 포트는 UDP 와 같은 번호여야 한다 — 이 값을 `_gamePort` 와 같게 두거나, TLS 종단 프록시가 그 번호로 받아 이 포트로 넘긴다
         *          (https 페이지는 `wss://` 만 연다). 암호화 · 접속 티켓은 UDP 와 같다(`_bGameConnectTicket`).
         */
        PROPERTY( Min = 0, Max = 65535 )
        int32 _gameStreamPort{ 0 };
        /**
         * @brief 스트림 포트에 한 주소(IPv6 는 /64)가 열 수 있는 연결 수입니다. 한 주소가 연결만 열어 자리를 채우지 못하게 한다.
         * @details 스트림 전송이 센다(`StreamTransportDesc::_maxConnectionsPerRemote`). 프록시 뒤면 `_listGameStreamTrustedProxy` 가 있어야 실제 주소로 센다.
         *          `_gameStreamPort` 를 열면 필수다(0 이면 기동 오류, 기본값 없음).
         */
        PROPERTY( Min = 0, Max = 4096 )
        int32 _maxGameStreamConnectionsPerRemote{ 0 };
        /**
         * @brief 받은 스트림 연결이 엔드포인트 접속(챌린지 응답 뒤 수락)을 마쳐야 하는 기한(초)입니다. 넘기면 전송이 끊는다(`StreamTransportDesc::_handshakeTimeout`).
         * @details 바이트를 흘려 유휴 시한을 넘기지 않는 반쯤 연 연결(slowloris)이 자리를 쥐지 못하게 한다. 언리얼 `InitialConnectTimeout` 자리다.
         *          `_gameStreamPort` 를 열면 필수다(0 이면 기동 오류, 기본값 없음).
         */
        PROPERTY( Min = 0, Max = 600, Units = s )
        Duration _gameStreamHandshakeTimeout{};
        /** @brief 스트림 포트 앞의 L4 · TLS 종단 프록시 IPv4 주소 목록입니다. 적으면 이 주소에서 온 연결만 받고 PROXY protocol v2 머리로 실제 주소를 얻습니다. 비면 클라이언트가 바로 붙습니다. */
        PROPERTY()
        vector<string> _listGameStreamTrustedProxy{};
        /**
         * @brief 온라인 서비스(로그인 · 키트)를 띄웁니다. 켜면 옆 온라인 설정(`<이름>.online.json`)과 그것을 세우는 서버 서비스(GameFramework)가 이 서버에 있어야 하고, 없으면 기동을 멈춥니다.
         * @details 끈 서버에 옆 온라인 설정이 있어도 기동을 멈춘다. 파일이 있고 없음으로 켜고 끄면 이름 하나 틀린 설정이 온라인 없이 조용히 뜬다.
         */
        PROPERTY()
        bool _bOnlineServices{ false };
        /** @brief 서비스(TCP — 로그인 · 채팅 · 거래) 포트입니다. 0 이면 서비스 서버를 열지 않습니다. */
        PROPERTY( Min = 0, Max = 65535 )
        int32 _servicePort{ 7780 };
        /** @brief GM 포트가 받을 주소입니다. 기본 `127.0.0.1` 은 이 기계만 받습니다. GM 도구가 다른 기계면 사설 주소를 준다 — 루프백 · 사설 밖(0.0.0.0 · 공용)은 기동이 거절한다(`NetAddress::isLoopbackOrPrivate`). */
        PROPERTY( DefaultName )
        string _adminListenAddress{ "127.0.0.1" };
        /**
         * @brief GM 도구 전용 서비스(TCP) 포트입니다. 0 이면 GM 리슨이 없고, GM 키트를 켠 서버는 기동하지 못합니다(서비스 포트로 받는 폴백 없음).
         * @details GM 서비스(GM 키트)는 이 포트의 연결만, 플레이어 서비스는 `_servicePort` 의 연결만 받습니다. 계정 서비스는 둘 다 받습니다(GM 도 로그인한다).
         *          TLS 는 서비스 포트와 같은 인증서입니다. 받는 주소는 `_adminListenAddress` 입니다.
         */
        PROPERTY( Min = 0, Max = 65535 )
        int32 _adminServicePort{ 0 };
        /**
         * @brief 운영 HTTP 엔드포인트(`/metrics`, `/healthz`, `/readyz`. 평문이고 인증 없음) 포트입니다. 0 이면 열지 않습니다.
         * @details 기본은 끔 — 한 기계에 서버 여럿(테스트 · 개발)이 뜨면 고정 포트가 부딪친다. 운영 설정 파일이 켠다(Prometheus 관례 9100 대).
         */
        PROPERTY( Min = 0, Max = 65535 )
        int32 _opsPort{ 0 };
        /** @brief 운영 엔드포인트가 받을 주소입니다. 기본 `127.0.0.1` 은 이 기계만 받습니다. 스크레이퍼가 다른 기계면 사설 주소를 준다(공용 인터페이스에 열지 말 것). */
        PROPERTY( DefaultName )
        string _opsListenAddress{ "127.0.0.1" };
        /**
         * @brief 운영 엔드포인트의 Bearer 토큰을 담은 환경 변수 이름입니다(토큰 자체는 설정 파일에 쓰지 않는다).
         * @details 변수가 있으면 요청마다 `Authorization: Bearer` 를 요구한다. 루프백 · 사설 주소가 아닌 바인드(0.0.0.0 · 공용 주소)는 변수가 없으면 서버가 기동하지 못한다.
         */
        PROPERTY( DefaultName )
        string _opsTokenEnvironment{ "SW_OPS_TOKEN" };
        /** @brief 관리 채널 토큰을 담은 환경 변수 이름입니다(토큰 자체는 설정 파일에 쓰지 않는다). */
        PROPERTY( DefaultName )
        string _adminChannelTokenEnvironment{ "SW_ADMIN_CHANNEL_TOKEN" };
        /**
         * @brief 관리 채널(점검 모드 · 상태 · 정상 종료를 재시작 없이 부르는 텍스트 TCP 채널) 포트입니다. 0 이면 끔(기본값이며 Shipping 도 같다).
         * @details 켜려면 `_adminChannelTokenEnvironment` 의 환경 변수에 비밀 토큰이 있어야 한다 — 없거나 비면 서버가 기동하지 못한다(토큰 없는 관리 채널로 뜨지 않는다).
         *          루프백에만 묶고(쿠버네티스 `port-forward` · 사이드카 · SSH 터널로 닿는다), 요청 줄마다 토큰을 요구하며 틀리면 끊는다. Dev 의 디버그 채널과 같은 채널 코드(`DebugChannel`)이지만
         *          개발 명령 전체가 아니라 허용 목록(`help`)만 받는다. 언리얼 `Rcon` · 유니티 Multiplay 관리 API 처럼 비밀은 파일이 아니라 환경에서만 읽는다.
         */
        PROPERTY( Min = 0, Max = 65535 )
        int32 _adminChannelPort{ 0 };
        /** @brief 서버 틱 수(초당)입니다. 한 틱이 게임 고정 스텝 하나입니다. */
        PROPERTY( Min = 1, Max = 240 )
        int32 _tickRateHz{ 30 };
        /** @brief 밀렸을 때 잠자지 않고 몰아 도는 틱 상한입니다. 넘으면 밀린 시간을 버리고 경고합니다. */
        PROPERTY( Min = 1, Max = 60 )
        int32 _maxCatchUpTicks{ 5 };
        /** @brief 표준 입력 명령(quit · status …)을 받을지입니다. 서비스 · 컨테이너는 꺼도 된다(EOF 로는 종료하지 않는다). */
        PROPERTY()
        bool _bConsoleInput{ true };
        /** @brief 서버 로그를 줄마다 JSON 한 줄(JSON lines)로 표준 출력에 씁니다(컨테이너 로그 수집기용). 켜면 콘솔 장치는 꺼지고 파일 로그는 그대로입니다. */
        PROPERTY()
        bool _bJSONLogs{ false };
        /** @brief 드레인 뒤 연결 정리 · 저장에 주는 시간(초)입니다. 프로세스 안에서 자르지는 않고, 서비스 관리자에게 알리는 정지 시한(`getStopTimeout`)에 들어간다. */
        PROPERTY( Min = 0, Max = 120, Units = s )
        Duration _shutdownGrace{ Duration::fromSeconds( 10 ) };
        /**
         * @brief 종료 신호(SIGTERM 등)를 받은 뒤 접속자가 모두 나가기를 기다리는 시간(초)입니다(드레인).
         * @details 신호가 오면 먼저 `/readyz` 가 503 이 되고(새 접속을 부하 분산기가 끊는다), 서버는 접속(서비스 연결 수)이 0 이 되거나 이 시간이 지날 때까지 틱을 돌린 뒤
         *          서비스를 멈춘다. 0 이면 기다리지 않고 바로 내린다. 콘솔 `quit` · 틱 상한 종료는 기다리지 않는다(사람이 내린 것이다 — 테스트가 느려지지 않게).
         *          쿠버네티스는 `terminationGracePeriodSeconds` 를 이 값 + `_shutdownGrace` 보다 크게 잡는다.
         */
        PROPERTY( Min = 0, Max = 3600, Units = s )
        Duration _drainWait{};
        /**
         * @brief 틱 본문이 이 시간(밀리초)을 넘으면 프레임 이력(`ServerFrameHistory`)을 `ServerReports/` 에 덤프합니다. 0 이면 끔.
         * @details 덤프는 틱 사이에 최소 10 초 간격을 두며 최근 `_frameHistoryTicks` 틱의 시간 · 접속 수 · 메시지 바이트가 든다. Dev 의 `-gv_traceSlowTickMs`(프로파일러 캡처)와는 따로다.
         */
        PROPERTY( Min = 0, Max = 60000, Units = ms )
        Duration _slowTickDump{};
        /**
         * @brief 크래시 보고 묶음(`Crashes`)을 보낼지입니다: `local` 기계 안에만(기본), `send` 묶자마자 보낼 줄에 세웁니다.
         * @details 서버에는 "보낼까요?" 를 물을 사람이 없어 `ask` 는 받지 않는다(기동 오류). 모르는 값도 오류다 — 보내지 않는 쪽으로 조용히 바꾸지 않는다.
         *          언리얼 서버의 `-NoCrashReport` · 유니티 Cloud Diagnostics 의 서버 켜기 칸과 같은 자리이며 기본은 끔이다(운영자가 동의한 서버만 보낸다).
         */
        PROPERTY( DefaultName )
        string _crashReportConsent{ "local" };
        /** @brief 프레임 이력 링 버퍼가 기억하는 최근 틱 수입니다. 0 이면 이력을 남기지 않습니다. */
        PROPERTY( Min = 0, Max = 36000 )
        int32 _frameHistoryTicks{ 600 };
        /**
         * @brief 틱 사용률(틱 본문 시간 ÷ 틱 주기)이 이 값(퍼센트)을 넘으면 경고합니다. 0 이면 끔.
         * @details 초마다 구간 평균 사용률을 지표 `server_tick_utilization_ratio` 에 적고, 넘으면 로그 경고를 남긴다(경고는 1 분에 한 번). 예 70.
         */
        PROPERTY( Min = 0, Max = 100 )
        int32 _tickLoadWarnPercent{ 0 };
        /** @brief 게임 세션의 방어용 상한입니다. 적지 않은 칸은 `NetLimitSettings` 의 초기값이고, 접속한 클라이언트는 이 서버의 값을 받아 쓴다. */
        PROPERTY()
        NetLimitSettings _netLimit{};
        /** @brief 운영 HTTP · 관측의 시한과 간격입니다(필수). */
        PROPERTY( Required )
        ServerOpsPolicy _ops{};
        /** @brief 관리 채널의 시한입니다(필수 — 채널을 끈 서버도 적는다. 켜고 끌 때마다 칸이 생겼다 없어지지 않게). */
        PROPERTY( Required )
        ServerAdminPolicy _admin{};
        /**
         * @brief 서비스 TLS 1.3 인증서(PEM, 체인 포함) 경로입니다 — 네트워크 보안 제공자의 서버 TLS 문맥에 그대로 넘깁니다.
         * @details 둘 다 비면 Dev 에서만 `build/Cache/Certificates/` 의 개발용 자체 서명 인증서, Shipping 은 서비스 포트를 열 때 오류입니다.
         *          상대 경로는 이 설정 파일이 아니라 프로젝트 루트 기준(`ConfigReader::resolveConfigPath` 와 같다)입니다.
         */
        PROPERTY()
        string _tlsCertificateFile{};
        /**
         * @brief TLS 개인키(PEM) 경로입니다. 키는 파일 권한(리눅스 0600 · Windows ACL)으로 지키고, 이 설정 파일에는 경로만 둡니다 — 키 암호가 있으면
         *        `_tlsPrivateKeySecretEnvironment` 의 환경 변수에서 읽습니다(비밀은 파일에 쓰지 않는다).
         */
        PROPERTY()
        string _tlsPrivateKeyFile{};
        /** @brief 개인키 암호를 담은 환경 변수 이름입니다. 비면 암호 없는 키. */
        PROPERTY()
        string _tlsPrivateKeySecretEnvironment{};
        /**
         * @brief 영속 저장소 표입니다. 키는 온라인 설정의 `_storeName` 이 고르는 이름이다.
         * @details 표인 까닭은 `_base` 위에 덮을 때 항목이 키 단위로 합쳐지게 하려는 것이다(배열은 통째로 바뀌어 바깥 판이 사본이 된다). 옛 배열 꼴(`_listStore`)은 모르는 키로 거절된다.
         */
        PROPERTY()
        map<string, ServerStoreEntry> _mapStore{};
        /** @brief 메모리 캐시 표입니다. 키는 온라인 설정의 `_cacheName` 이 고르는 이름이다(`_mapStore` 와 같은 까닭으로 표다). */
        PROPERTY()
        map<string, ServerCacheEntry> _mapCache{};

        /**
         * @brief 칸 사이 규칙을 봅니다 — 받는 주소, GM 주소, 게임 포트 연결 상한 · 샤드 배치, 스트림 포트 · 한도, 신뢰 프록시 목록.
         * @details 설정 읽기(`ConfigReader::readConfigJSON`)가 부르므로 기동과 `--check-config` 가 같은 검사를 지나고, 게임 세션(`NetSessionParams::tryMakeServer`)도
         *          같은 함수로 본다. 환경 변수 · 공개된 서비스에 달린 규칙(운영 토큰 · 관리 채널 토큰 · 접속 티켓 제공자)은 여기 없다 — 설정 파일만으로 정할 수 없다.
         */
        void validate( ValidationContext& context ) const;
        /**
         * @brief 게임 포트 샤드 배치가 열 수 있는 꼴인지 봅니다. 설정 읽기(`validate`)와 세션 열기(`NetSessionSubsystem`)가 이 함수 하나로 본다.
         * @return 어긴 규칙의 설명(정적 글)이고, 맞으면 nullptr 입니다.
         */
        [[nodiscard]] static const utf8* validateShardLayout( int32 firstPort, int32 shardCount, bool bSharePort, int32 streamPort, int32 maxStreamPerRemote, Duration streamHandshakeTimeout );

        /**
         * @brief 정지 요청부터 프로세스가 끝날 때까지 서비스 관리자에게 알릴 시간입니다. 드레인(`_drainWait`) + 정리 · 저장(`_shutdownGrace`) + 여유 30 초다.
         * @details Windows 서비스의 정지 대기 힌트(`WindowsServiceHost`)와 systemd 유닛의 `TimeoutStopSec`(`Scripts/packaging/server_image.py`)가 같은 셈이다.
         *          이보다 짧게 알리면 관리자가 드레인 중인 서버를 멈춘 서비스로 본다.
         */
        [[nodiscard]] Duration getStopTimeout() const;
    };
} // namespace sw

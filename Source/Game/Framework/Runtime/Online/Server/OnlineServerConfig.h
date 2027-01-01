/**
 * @file OnlineServerConfig.h
 * @brief 전용 서버가 띄우는 온라인 서비스(로그인, 채팅, 디렉터리, 매칭 …)의 운영 설정입니다. 서버 설정 파일 옆의 `<이름>.online.json` 에서 읽습니다.
 * @details - 서버 설정이 `Config/Server/Hub.json` 이면 온라인 설정은 같은 폴더의 `Hub.online.json` 입니다. 파일이 없으면 온라인 서비스를 띄우지 않습니다.
 *            서비스 포트는 서버 설정의 `_servicePort`, 저장소와 캐시 항목은 서버 설정의 `_mapStore` · `_mapCache` 를 이름으로 가리킵니다.
 *          - 키트 표(`_mapKit`)는 키트 이름 → 키트 설정 객체입니다. 띄울 키트는 모두 적어야 합니다(비우면 기동 실패). 칸의 뜻과 범위는 키트의 설정 구조체(`<키트>KitConfig`)의 `PROPERTY` 가 정본입니다.
 *            언리얼 ini 의 서브시스템 섹션, Nakama 설정 파일의 런타임 항목에 해당합니다.
 *          - 다른 배치의 파일은 `_base` 로 바탕 파일을 가리키고 다른 칸만 적습니다(`readFile`, 합치기는 서버 설정과 같은 `PlatformConfigOverride::applyBaseFile` 한 곳, 경로는 이 파일의 폴더 기준). 키트 표가 객체라 키트 설정도 키 단위로 합쳐진다.
 *            바탕의 개발 칸(시드 계정 · 가벼운 해시)은 덮는 파일이 빈 값으로 명시해 끈다. 배포 구성은 그 칸이 남아 있으면 기동을 멈춘다(DevOnline 단위가 없다).
 *          - 비밀(티켓 키, DB 비밀번호)은 이 파일에 쓰지 않습니다. 설정에는 환경 변수 이름만 둡니다(`ServerSecret::read`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimitSettings.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    struct ServiceTTLRule;
    struct TypeInfo;

    /**
     * @brief 표 하나의 TTL 설정입니다. 기간과 예약 쓸기 한 회차의 상한을 함께 적습니다(`ServiceTTLRule`). 세 칸 모두 필수다 — 코드에 기본값을 두지 않는다.
     * @details MongoDB TTL 인덱스의 `expireAfterSeconds`, DynamoDB Time to Live 의 표마다 켜는 설정 자리다. 상한은 표 크기에 맞춘다(채팅 기록은 크고 닫힌 신고는 작다).
     */
    REFLECT()
    struct SW_GAME_API ServiceTTLConfig
    {
        REFLECT_BODY();

        /** @brief 기준 시각 뒤 레코드를 남기는 기간(일)입니다. 0 은 기반 표(감사 · 원장 · 신고 · 보낸 우편)에서만 "지우지 않음"이고, 키트 표는 0 이면 기동 오류입니다. */
        PROPERTY( Required, Min = 0, Max = 36500 )
        int32 _expireAfterDays{ 0 };
        /** @brief 예약 쓸기 한 회차에 훑는 레코드 상한입니다. */
        PROPERTY( Required, Min = 1, Max = 10000000 )
        int32 _maxScanPerSweep{ 0 };
        /** @brief 예약 쓸기 한 회차에 지우는 레코드 상한입니다. 저장소를 오래 잡지 않게 훑기 상한보다 작게 둡니다. */
        PROPERTY( Required, Min = 1, Max = 10000000 )
        int32 _maxDeletePerSweep{ 0 };

        Duration getExpireAfter() const;
        /** @brief 쓸기 상한 둘을 @p inoutRule 에 옮깁니다. */
        void applySweepLimits( ServiceTTLRule& inoutRule ) const;
    };

    /** @brief 띄울 키트 하나입니다. */
    REFLECT()
    struct SW_GAME_API OnlineServerKitEntry
    {
        REFLECT_BODY();

        /** @brief 키트 이름(`account`, `chat`, `directory` …)입니다. 키트가 등록한 이름과 같아야 하며, 모르는 이름이면 기동이 멈춥니다. */
        PROPERTY()
        string _name{};
        /** @brief 키트 설정 객체입니다. 파일에는 JSON 객체(`"_settings": { "_sweepInterval": 60000 }`)로 적고, 읽기가 그 글을 그대로 담아 두면 키트가 자기 형식으로 푼다 — 설정 형식은 키트 모듈에 있어 이 구조체가 모른다. */
        PROPERTY()
        string _settings{};

        /**
         * @brief `_settings` 를 키트의 설정 구조체 @p outSettings 로 읽습니다. 키트의 설정 읽기는 이 호출 하나입니다(`ConfigReader::readConfigJSON`).
         * @details 모르는 키, 읽지 못한 값, 빠진 필수 칸(`PROPERTY( Required )`), 범위 밖 값은 키 이름과 함께 오류 로그를 남기고 대상이 키트 이름인 오류입니다. 설정을 적지 않은 키트는 빈 객체로 읽습니다.
         *          언리얼 `UDeveloperSettings` · Unity ScriptableObject 설정의 자리입니다(기억에 의존).
         */
        template <typename TSettings>
        [[nodiscard]] expected<void> readSettings( TSettings& outSettings ) const
        {
            return readSettingsInto( &outSettings, *TSettings::StaticType() );
        }

        /**
         * @brief 설정의 파일 경로 글 @p text 를 절대 경로로 풉니다(상대면 프로젝트 루트 아래). 빈 글은 "정하지 않음"으로 빈 `optional` 입니다.
         * @details 풀 수 없는 값(드라이브 상대)은 오류입니다 — 못 푼 경로가 "정하지 않음"으로 읽히면 다른 동작(개발 인증서 · 제공자 없음)으로 물러난다.
         * @param pFieldName 오류 글에 쓸 칸 이름
         */
        [[nodiscard]] expected<optional<AbsolutePath>> resolveFile( const string& text, const utf8* pFieldName ) const;

    private:
        [[nodiscard]] expected<void> readSettingsInto( void* pSettings, const TypeInfo& typeInfo ) const;
    };

    /**
     * @brief 이 온라인 서비스를 서버 몇 대가 함께 도는지입니다. 서버끼리 나눠야 하는 기능(접속 상태 · 다른 서버 세션 끊기 · 버스 · 로그인 시도 제한)을 켜는 유일한 값입니다.
     * @details `MultiServer` 에서는 서버끼리 나누지 못하는 구성(프로세스 안 저장소 · 캐시, 표식 있는 인터페이스의 빠짐 — `internal::kIsRequiredInMultiServer`)이 기동 오류다.
     *          포인터가 있는지로 켬을 정하면 설정 실수가 "서버마다 따로 도는 한 대" 로 조용히 선다.
     */
    ENUM()
    enum class OnlineServerTopology : uint8
    {
        SingleServer = 0,
        MultiServer,
    };

    /** @brief 온라인 서비스 설정 전체입니다(파일 하나). */
    REFLECT()
    struct SW_GAME_API OnlineServerConfig
    {
        REFLECT_BODY();

        /** @brief 서버 한 대인지 여러 대인지입니다. 필수다 — 배치를 숨은 기본값으로 정하지 않는다. */
        PROPERTY( Required )
        OnlineServerTopology _topology{ OnlineServerTopology::SingleServer };
        /** @brief 받은 압축 프레임이 제 크기의 몇 배까지 풀려도 되는지입니다. 넘으면 풀기 전에 연결을 끊습니다(압축 폭탄, `StreamEndpointDesc::_maxDecompressRatio`). */
        PROPERTY( Required, Min = 1, Max = 32768 )
        int32 _maxDecompressRatio{ 0 };
        /**
         * @brief 띄울 키트입니다. 키는 키트 이름(`account`, `chat` …), 값은 키트 설정 객체(`OnlineServerKitEntry::_settings` 로 넘어간다)입니다. 키트의 시작 순서로 붙습니다.
         * @details 객체인 까닭은 `_base` 위에 덮을 때 키트 설정이 키 단위로 합쳐지게 하려는 것이다(배열은 덮어쓰기가 통째로 바꾼다). 옛 배열 꼴(`_listKit`)은 모르는 키로 거절된다.
         */
        PROPERTY()
        map<string, string> _mapKit{};
        /** @brief 서버 설정 `_mapStore` 에서 쓸 항목 이름입니다. 전용 서버는 필수이며, 프로세스 안 저장소도 `memory` 드라이버 항목으로 고릅니다(`OnlineServerRuntime::resolveStores`). */
        PROPERTY()
        string _storeName{};
        /** @brief 서버 설정 `_mapCache` 에서 쓸 항목 이름입니다. 전용 서버는 필수이며, 프로세스 안 캐시도 `memory` 드라이버 항목으로 고릅니다(`OnlineServerRuntime::resolveStores`). */
        PROPERTY()
        string _cacheName{};
        /** @brief 이 서버의 디렉터리 등록 종류(`game`, `lobby`)입니다. */
        PROPERTY( Required )
        string _serverType{};
        /** @brief 이 서버의 지역(`kr`, `us-west`)입니다. 매칭과 서버 고르기가 같은 지역을 먼저 고릅니다. */
        PROPERTY( Required )
        string _region{};
        /** @brief 클라이언트가 이 서버의 게임 포트에 붙을 주소입니다. 비우면 디렉터리에 이 서버를 등록하지 않습니다(서비스 전용 서버). */
        PROPERTY()
        string _publicAddress{};
        /** @brief 서버 간 버스와 접속 상태의 서버 id 입니다. 서버마다 달라야 합니다(32 비트 안). 필수다 — 기본값을 두 서버가 나눠 쓰면 버스가 서로의 메시지를 자기 것으로 보고 버린다. */
        PROPERTY( Required, Min = 1, Max = 2000000000 )
        int32 _serverID{ 1 };
        /** @brief 디렉터리에 알릴 수용 인원입니다. */
        PROPERTY( Required, Min = 0, Max = 1000000 )
        int32 _capacity{ 0 };
        /** @brief 서비스 연결 상한입니다. */
        PROPERTY( Required, Min = 1, Max = 1000000 )
        int32 _maxConnections{ 0 };
        /** @brief 서비스 전송의 I/O 스레드 수입니다. 0 이면 서버 루프가 전송을 돕니다(테스트). */
        PROPERTY( Required, Min = 0, Max = 64 )
        int32 _ioThreadCount{ 0 };
        /** @brief SQL 저장소의 워커 수입니다. */
        PROPERTY( Required, Min = 1, Max = 64 )
        int32 _storeWorkerCount{ 0 };
        /** @brief 로그인 전 주소마다 한꺼번에 받는 요청 수입니다. 서버 전체 창은 그 절반을 받는다(`SharedWindowLimit::fromBucket`). */
        PROPERTY( Required, Min = 2, Max = 1000000 )
        int32 _requestBurstPerRemote{ 0 };
        /** @brief 계정마다 한꺼번에 받는 요청 수입니다. 서버 전체 창은 그 절반을 받는다. */
        PROPERTY( Required, Min = 2, Max = 1000000 )
        int32 _requestBurstPerAccount{ 0 };
        /**
         * @brief 계정 창이 한 번에 여러 번으로 셀 메서드의 표입니다. 키는 `<프로토콜>.<메서드>`(`Leaderboard.GetScoresOf`), 값은 요청 하나를 몇 번으로 셀지다. 적지 않은 메서드는 1 이다.
         * @details 저장소를 여러 번 읽거나 다른 계정에 알림을 보내는 메서드를 가벼운 읽기와 같은 수로 받으면 계정 하나가 저장소와 남의 알림을 채운다(GitHub · Discord 의 요청 비용과 같은 꼴).
         *          없는 이름이나, 1 보다 작거나 계정 창보다 큰 값은 기동을 멈춘다.
         */
        PROPERTY( Required )
        map<string, int32> _mapRequestWeight{};
        /**
         * @brief 주소(IP · IPv6 /64)마다 동시에 여는 서비스 연결 상한입니다. 넘는 연결은 위로 알리지 않고 닫습니다. 한 주소에서 많이 붙는 부하 봇이나 NAT 뒤 사무실은 올립니다.
         * @details 전송이 센다(`StreamTransportDesc::_maxConnectionsPerRemote`). 프록시 뒤에서는 PROXY 머리의 원래 주소로 센다. 서비스 리슨 · GM 리슨이 같은 값을 쓴다.
         */
        PROPERTY( Required, Min = 1, Max = 1000000 )
        int32 _maxConnectionsPerRemote{ 0 };
        /**
         * @brief 받은 서비스 연결이 PROXY 머리 · WebSocket 업그레이드 · TLS · Hello 를 모두 끝내야 하는 시간(초)입니다. 넘으면 끊습니다(slowloris).
         * @details 전송이 수락부터 잰다(`StreamTransportDesc::_handshakeTimeout`, 언리얼 `InitialConnectTimeout` · Nginx `client_header_timeout` 자리).
         */
        PROPERTY( Required, Min = 1, Max = 600, Units = s )
        Duration _handshakeTimeout{};
        /** @brief 서비스(키트) 하나가 응답을 기다리게 둘 호출 상한입니다. 넘는 요청은 저장소에 맡기지 않고 `kBusy`(같은 키로 다시 한다)로 끝납니다 — 저장소 대기열의 상한이다(감사 O-3). */
        PROPERTY( Required, Min = 1, Max = 1000000 )
        int32 _maxPendingCallsPerService{ 0 };
        /**
         * @brief 받아 놓고 서버 루프가 아직 처리하지 않은 바이트의 합(모든 서비스 연결)입니다. 넘는 동안에는 줄에 프레임이 남은 연결의 읽기를 멈춥니다(`StreamEndpointDesc::_maxTotalPendingReceiveBytes`).
         * @details 이 값의 네 배에 닿으면 그 프레임을 보낸 연결을 끊는다(단단한 상한). 하한은 연결 하나의 상한(4 MiB), 상한은 단단한 상한이 1 GiB 를 넘지 않는 값이다.
         */
        PROPERTY( Required, Min = 4194304, Max = 268435456 )
        int32 _maxTotalPendingReceiveBytes{ 0 };
        /** @brief 보낼 바이트가 남은 서비스 연결이 한 바이트도 받아 가지 않은 채 버티는 시간(초)입니다. 넘으면 끊습니다(`StreamTransportDesc::_sendStallTimeout`, Nginx `send_timeout` 60 초 자리). */
        PROPERTY( Required, Min = 1, Max = 3600, Units = s )
        Duration _sendStallTimeout{};
        /** @brief 연결마다 1 초에 답하는 핑 상한입니다. 넘으면 끊습니다. */
        PROPERTY( Required, Min = 1, Max = 1000 )
        int32 _maxPingsPerSecond{ 0 };
        /** @brief 퐁을 받지 못한 채 보낸 핑 상한입니다. 넘으면 IdleTimeout 으로 끊습니다. */
        PROPERTY( Required, Min = 1, Max = 1000 )
        int32 _maxOutstandingPings{ 0 };
        /** @brief 클라이언트가 요청 머리에 적을 수 있는 시한 상한(초)입니다. 넘으면 Malformed 로 답합니다(gRPC 서버의 deadline 상한 자리). */
        PROPERTY( Required, Min = 1, Max = 3600, Units = s )
        Duration _maxRequestTimeout{};
        /**
         * @brief 요청 창에 닿기 전에 끝나는 요청(깨진 머리 · 모르는 메서드 · 과부하 · 끝난 멱등 키 재생)을 연결마다 1 초에 받는 상한입니다. 넘으면 끊습니다.
         * @details 연결 하나의 진행 상한(64)보다 크게 둔다 — 한꺼번에 몰린 정상 클라이언트도 과부하 답을 받는다(`NetRequestServerDesc::_maxRefusedRequestsPerSecond`).
         */
        PROPERTY( Required, Min = 1, Max = 1000000 )
        int32 _maxRefusedRequestsPerSecond{ 0 };
        /** @brief 서비스 전송이 읽기 차례 한 번에 한 연결을 읽는 횟수 상한입니다. 남은 바이트는 다음 차례로 미룹니다(`StreamTransportDesc::_maxReadsPerEvent`, Netty `maxMessagesPerRead`). */
        PROPERTY( Required, Min = 1, Max = 1024 )
        int32 _maxReadsPerEvent{ 0 };
        /** @brief 서비스 전송이 읽기 차례 한 번에 한 연결에서 읽는 바이트 상한입니다. 수신 청크(16 KiB) 이상이어야 합니다(`StreamTransportDesc::_maxReadBytesPerEvent`). */
        PROPERTY( Required, Min = 16384, Max = 67108864 )
        int32 _maxReadBytesPerEvent{ 0 };
        /** @brief 외부 제공자(APNs)에 붙는 HTTP/2 연결이 1 초에 답하는 PING · SETTINGS 상한입니다. 넘으면 그 연결을 끊습니다(제어 프레임 홍수, `HTTP2ConnectionDesc::_maxControlRepliesPerSecond`). */
        PROPERTY( Required, Min = 1, Max = 10000 )
        int32 _maxHTTP2ControlRepliesPerSecond{ 0 };
        /**
         * @brief 서버 백필(`ServiceBackfillRecord` — TTL 색인 · 탈퇴 훅 다시 돌기 · 귓속말 참여자 색인)의 순차 배포 창(시간)입니다. 새 판을 처음 본 뒤 이 시간 안에 끝난 바퀴는 처음부터 다시 돈다.
         * @details 옛 판 서버가 모두 내려갈 때까지(배포가 끝날 때까지) 걸리는 시간보다 길게 둔다. 창이 지난 뒤 시작한 마지막 바퀴가 옛 판이 새 꼴 없이 쓴 줄을 줍는다.
         */
        PROPERTY( Required, Min = 0, Max = 8760 )
        int32 _backfillRolloutHours{ 0 };
        /**
         * @brief 서비스 리슨 앞의 L4 프록시(AWS NLB · HAProxy) IPv4 주소 목록입니다. 비우면 프록시 없이 클라이언트가 바로 붙는다(빈 목록도 적어야 한다 — 배치를 숨은 기본값으로 정하지 않는다).
         * @details 적으면 이 주소에서 온 연결만 받고 PROXY protocol v2 머리로 실제 클라이언트 주소를 얻는다 — 주소 단위 제한(연결 · 시도)이 프록시 하나로 뭉치지 않는다. 다른 출처는 닫는다(감사 O-17).
         */
        PROPERTY( Required )
        vector<string> _listTrustedProxy{};
        /** @brief 서버를 고른 뒤 그 좌석을 서버 사이에 잡아 두는 시간(초)입니다. 이 안에 게임 서버가 부하로 확정하지 않으면 풀린다(Agones 할당과 같은 자리, 감사 O-18). */
        PROPERTY( Required, Min = 1, Max = 3600, Units = s )
        Duration _seatReservation{};
        /** @brief 감사 기록(`service_audit`)의 보존 기간 · 쓸기 상한입니다. 기간 0 이면 지우지 않습니다. */
        PROPERTY( Required )
        ServiceTTLConfig _auditRetention{};
        /** @brief 원장 분개와 내역(`ledger_journal`, `ledger_history`)의 보존 기간 · 쓸기 상한입니다. 기간 0 이면 지우지 않습니다. 분개 키는 멱등 키이기도 해서 이 기간이 지나면 같은 키의 재시도를 가리지 못합니다.
         *         키트 멱등 기록(`service_idempotency`, GM 지급 · 길드 허용 · 순위표 누적 · 채팅 신고)도 같은 기간으로 지운다 — 분개보다 먼저 지워지면 그 재시도가 값을 두 번 옮긴다. */
        PROPERTY( Required )
        ServiceTTLConfig _ledgerRetention{};
        /** @brief 닫힌 신고(`service_report`)의 TTL 입니다. 기간 0 이면 지우지 않습니다. 열린 신고는 지우지 않습니다. */
        PROPERTY( Required )
        ServiceTTLConfig _closedReportTTL{};
        /** @brief 우편 보낸 기록(`mail_sent`, 보내기 멱등)의 TTL 입니다. 기간 0 이면 지우지 않습니다. 이 기간이 지나면 같은 멱등 키로 다시 보낸 우편(일괄 우편 다시 돌리기 등)을 가리지 못합니다.
         *         우편 보관(30 일) + 받은 우편 보관(우편함 `_claimedRetentionDays`)보다 길게 둔다. */
        PROPERTY( Required )
        ServiceTTLConfig _mailSentTTL{};
        /** @brief 예약 작업 차지 레코드(`service_schedule`)의 TTL 입니다. 기간 0 이면 지우지 않습니다. 가장 긴 구간 작업(시즌 정산 7 일)보다 길어야 합니다(짧으면 그 작업 등록이 진다). */
        PROPERTY( Required )
        ServiceTTLConfig _scheduleRunTTL{};
        /** @brief TTL 쓸기(`ServiceTTLMonitor`)를 도는 시각(UTC 분, 0..1439)입니다. 저장소가 한가한 시간에 둡니다. */
        PROPERTY( Required, Min = 0, Max = 1439 )
        int32 _ttlSweepMinuteOfDay{ 0 };
        /** @brief 방어용 바이트 상한입니다. 적지 않은 칸은 선언의 기본값이다(`OnlineLimitSettings`). 접속한 클라이언트에는 호스트가 이 값을 알린다. */
        PROPERTY()
        OnlineLimitSettings _limit{};

        /** @brief 칸 사이 규칙을 봅니다(`OnlineLimitSettings::validate`). 설정 읽기(`ConfigReader::readConfigJSON`)가 부른다. */
        void validate( ValidationContext& context ) const { _limit.validate( context ); }

        /** @brief 배포 창(`_backfillRolloutHours`)을 시간 값으로 돌려줍니다. 백필을 돌리는 곳(TTL 규칙 · 계정 · 채팅 키트)이 모두 이것을 쓴다. */
        Duration getBackfillRollout() const { return Duration::fromSeconds( static_cast<int64>( _backfillRolloutHours ) * constant::time::kSecondsPerHour ); }

        /** @brief 서버 설정 파일 경로에서 온라인 설정 파일 경로를 만듭니다(`x.json` → `x.online.json`). */
        static string makeConfigPath( string_view serverConfigPath );

        /**
         * @brief 온라인 설정 파일 @p path 를 @p outConfig 로 엄격하게 읽습니다. `_base` 사슬은 설정 읽기(`ConfigReader::readConfigFile`)가 합친다.
         * @return 파일이 없으면 `Missing`(로그 없음), 틀렸거나 바탕을 못 읽거나 사슬이 순환하면 `Invalid`(오류를 남겼다)
         */
        [[nodiscard]] static ReadResult readFile( OnlineServerConfig& outConfig, const DiskPath& path );
    };
} // namespace sw

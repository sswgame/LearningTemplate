/**
 * @file AccountKitConfig.h
 * @brief 계정 키트의 서버 설정입니다(`_mapKit` 의 키트 설정 객체). 게임 서버 조립(`gameConnect`)의 설정도 여기 있습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 로그인 · 세션 · 탈퇴의 운영 값입니다. 코드 기본값이 없다. */
    REFLECT()
    struct SW_KIT_SERVER_API LoginSettings
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _sessionLifetime{}; ///< 세션의 절대 수명이다. 지나면 비밀번호로 다시 로그인해야 한다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _reconnectGrace{}; ///< 연결이 끊긴 뒤 토큰으로 돌아올 수 있는 시간이다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _tombstoneLifetime{}; ///< 밀려난 세션이 `Revoked` 로 응답하는 시간이다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _ticketLifetime{}; ///< 게임 접속 티켓의 시한이다. 새 UDP 연결만 막는다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _lockout{}; ///< (이름, 주소) 쌍 시도 창의 길이다. 창 안에서 `_maxFailedCount` 를 넘으면 창이 끝날 때까지 `kRateLimited` 다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _attemptRefill{}; ///< 연결(주소)마다 시도 횟수 하나가 채워지는 간격이다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _deletionGrace{}; ///< 탈퇴를 요청한 뒤 계정을 지울 때까지의 유예 시간이다. 그 안에 취소할 수 있다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _revocationScan{}; ///< 탈퇴한 계정의 연동 비밀 철회 대기열을 읽는 간격이다(철회할 제공자가 있을 때만)
        PROPERTY( Required, Min = 1, Max = OnlineLimit::kMaxListPage )
        int32 _revocationBatchSize{ 0 }; ///< 한 번에 읽어 철회를 맡기는 대기열 항목 수이다. 넘으면 저장소가 그 읽기를 거절한다
        PROPERTY( Required, Min = 1 )
        int32 _maxFailedCount{ 0 }; ///< (이름, 주소) 쌍마다 창 하나에 받는 비밀번호 로그인 수다. 로그인이 되면 셈을 지운다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _accountLockout{}; ///< 계정(이름) 시도 창의 길이다. 주소와 무관하게 이름 하나로 센다(여러 주소로 나눈 추측, OWASP 인증 치트시트의 계정 단위 제한)
        PROPERTY( Required, Min = 1 )
        int32 _maxAccountFailedCount{ 0 }; ///< 계정 창 하나에 받는 비밀번호 로그인 수다. 로그인이 되면 셈을 지운다. 낯선 곳 · 낯익은 곳 창이 따로 이 상한을 쓴다
        PROPERTY( Required, Min = 1 )
        int32 _maxAddressAttemptCount{ 0 }; ///< 주소 창 하나에 받는 비밀번호 로그인 수다(성공도 센다 — 지우면 제 계정 로그인을 섞어 셈을 비운다). 이동통신 NAT 를 생각해 넉넉히 둔다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _familiarLocationLifetime{}; ///< 로그인에 성공한 (이름, 주소) 를 낯익은 곳으로 기억하는 시간이다. 낯익은 곳의 시도는 계정 창을 따로 세어 낯선 곳에서 남이 틀린 비밀번호로 본인을 잠그지 못한다(Microsoft Entra 스마트 잠금)
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _addressLockout{}; ///< 주소의 비밀번호 로그인 창 길이다. 이름을 바꿔 가며 훑는 크리덴셜 스터핑을 긴 창으로 묶는다
        /**
         * @brief 주소마다 한꺼번에 받는 로그인 시도 수입니다(부하 봇은 크게). 비밀번호를 해시하는 가입 · 이름 연동도 같은 한도를 쓴다.
         * @details 서버 전체 고정 창(`SharedWindowLimit::fromBucket` — 창 하나에 ⌊값/2⌋ 번, 창은 그만큼의 `_attemptRefill`)으로 센다. 1 이면 창 상한이 0 이라 2 부터 받는다.
         */
        PROPERTY( Required, Min = 2 )
        int32 _attemptBurst{ 0 };
        /**
         * @brief 동시에 도는 비밀번호 해시 수입니다(작업 풀 위의 해시 줄 `PasswordHashQueue`). 메모리 상한은 이 수 × 19 MiB × 2 다(다시 해시). 감사 O-3.
         * @details 값은 코어 수 · 메모리로 정한다(Keycloak Argon2 의 `cpu-cores` 와 같은 자리). 부하 측정(`login_storm`) 뒤에 맞춘다.
         */
        PROPERTY( Required, Min = 1, Max = 64 )
        int32 _maxConcurrentPasswordHashes{ 0 };
        /** @brief 자리를 기다리는 비밀번호 해시 수입니다. 넘는 가입 · 로그인 · 연동은 저장소를 읽기 전에 `kBusy`(다시 시도)로 끝난다. "기다릴 시간 × 해시 처리율" 로 정한다. */
        PROPERTY( Required, Min = 1 )
        int32 _maxQueuedPasswordHashes{ 0 };
        /** @brief 서버 전체(휘발 저장소)에서 창 하나에 주소마다 받는 로그인 · 가입 · 이름 연동 시도 수입니다. `_attemptBurst` 의 짧은 창 위에 긴 창 하나를 더 둔다(감사 O-14). */
        PROPERTY( Required, Min = 1, Max = 100000000 )
        int32 _sharedAttemptLimit{ 0 };
        /** @brief 위 시도 창의 길이(초)입니다. 0 이면 `LoginLogic::initialize` 가 거절한다. */
        PROPERTY( Required, Min = 1, Max = 86400, Units = s )
        Duration _sharedAttemptSpan{};
        /** @brief 서버가 낸 외부 로그인 nonce 의 수명(초)입니다. 이 안에 제공자 로그인을 마쳐야 합니다(감사 O-13). 0 이면 nonce 를 내지 못한다(Unavailable). */
        PROPERTY( Required, Min = 1, Max = 3600, Units = s )
        Duration _loginNonceLifetime{};
        /** @brief 제재 하나(종류별)에 받는 이의 신청 수입니다. */
        PROPERTY( Required, Min = 1, Max = 100 )
        int32 _maxAppealCount{ 0 };
        /** @brief 정지라 로그인을 거절당한 연결이 이의 신청 · 조회를 할 수 있는 시간입니다. 지나면 다시 로그인을 시도해야 한다. */
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _appealSessionLifetime{};
    };

    /** @brief 접속 상태 기록의 운영 값입니다. 코드 기본값이 없다. */
    REFLECT()
    struct SW_KIT_SERVER_API CacheAccountPresenceConfig
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _ttl{}; ///< 캐시 키의 시한이다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _refreshInterval{}; ///< 캐시에 다시 기록하는 간격이다. 시한의 절반이다
    };

    /** @brief 계정 서버가 도는 주기와 한 번에 다루는 수입니다. 코드 기본값이 없다. */
    REFLECT()
    struct SW_KIT_SERVER_API AccountServiceSettings
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _deleteInterval{}; ///< 유예가 지난 탈퇴 계정을 지우는 간격이다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _refreshInterval{}; ///< 접속해 있는 세션을 다시 읽는 간격이다. 서버가 여러 대일 때 버스 알림을 놓친 변경을 찾아낸다
        PROPERTY( Required, Min = 1 )
        int32 _refreshCount{ 0 };
        PROPERTY( Required, Min = 1, Max = OnlineLimit::kMaxListPage )
        int32 _deleteCount{ 0 }; ///< 한 번에 지우는 계정 수이다(저장소 목록 읽기 쪽 크기이기도 하다)
        PROPERTY( Required )
        CacheAccountPresenceConfig _presence{}; ///< 접속 상태 기록
    };

    /** @brief 서버가 서자마자 가입시켜 둘 개발용 계정 하나입니다. 이미 있으면 그대로 둡니다. */
    REFLECT()
    struct AccountSeedEntry
    {
        REFLECT_BODY();
        PROPERTY( Required )
        string _loginName{};
        PROPERTY( Required )
        SecretText _password{}; ///< 설정 글에서 지우는 형식으로 바로 읽는다(`JSONValue::readSecret`). 글로 쓰면 가린 글이 나간다
        /** @brief 정한 계정 id 입니다. 0 이면 무작위다. GM 키트의 첫 관리자(`_listSeedAdmin`)가 id 로 가리키므로, 메모리 저장소의 개발 서버에서 관리자를 심으려면 정한다. */
        PROPERTY( Min = 0 )
        int64 _accountID{ 0 };
    };

    /** @brief 계정 키트의 서버 설정입니다. 파일 경로는 프로젝트 루트 기준이고, 기동 때 절대 경로로 풀며 못 풀면 기동 실패입니다. */
    REFLECT()
    struct AccountKitConfig
    {
        REFLECT_BODY();
        /** @brief 만료된 세션(밀려난 세션의 묘비 포함)의 TTL 입니다. 만료 뒤 이 기간이 지나면 TTL 쓸기가 세션 레코드를 지웁니다. */
        PROPERTY( Required )
        ServiceTTLConfig _expiredSessionTTL{};
        /** @brief 가벼운 Argon2id 를 씁니다(테스트 · 부하 봇 — DevOnline 단위만, 실제 비용을 재려면 끕니다). */
        PROPERTY()
        bool _bLightPasswordHash{ false };
        /** @brief 게임 접속 티켓 주 키(32 B, 16 진수 64 자)를 담은 환경 변수 이름입니다. 비우면 개발 키(DevOnline 단위), 그 단위가 없는 구성(배포)은 기동 실패입니다. */
        PROPERTY()
        string _ticketKeySecretEnvironment{};
        /**
         * @brief 개발 · 두 프로세스 시나리오(`Scripts/network_sessions/login_connect_session.py`)용 시드 계정입니다. DevOnline 단위만 — 그 단위가 없는 구성(배포)은 기동 실패입니다.
         * @details 비밀번호를 설정 파일에 적어 두는 길을 운영에 남기지 않습니다. 상용 엔진의 테스트 계정 시드(언리얼 서버의 `-ini` 계정 · 유니티 UGS 의 테스트 플레이어)와 같은 자리입니다(기억에 의존).
         */
        PROPERTY()
        vector<AccountSeedEntry> _listSeedTestAccount{};
        /** @brief 외부 로그인 제공자 설정 JSON 입니다(항목 형식은 `PlatformLoginProviderConfig::readEntry`). 비우면 외부 로그인이 없습니다. */
        PROPERTY()
        string _platformProvidersFile{};
        /** @brief 제공자 HTTPS 를 검증할 CA 번들 PEM 입니다. `https://` 제공자가 있으면 필수입니다. */
        PROPERTY()
        string _platformTrustFile{};
        /** @brief 연동 비밀(애플의 refresh token)을 저장소에 쓰기 전에 암호화할 키(32 B, 16 진수 64 자)를 담은 환경 변수 이름입니다. 탈퇴 때 연동 토큰을 철회하는 제공자를 쓰면 필수입니다. */
        PROPERTY()
        string _linkSecretKeySecretEnvironment{};
        /** @brief 로그인 · 시도 창 · 세션 · 탈퇴의 운영 값입니다. 로그인 서비스 설정(`LoginLogicDesc`)이 그대로 품는다. */
        PROPERTY( Required )
        LoginSettings _login{};
        /** @brief 계정 서버가 도는 주기와 접속 상태 기록입니다. */
        PROPERTY( Required )
        AccountServiceSettings _server{};
    };

    /** @brief 게임 서버 조립(`gameConnect`)의 서버 설정입니다. */
    REFLECT()
    struct AccountGameConnectKitConfig
    {
        REFLECT_BODY();
        /** @brief 로그인 서버와 같은 티켓 주 키의 환경 변수입니다(`AccountKitConfig` 와 같은 규칙). */
        PROPERTY()
        string _ticketKeySecretEnvironment{};
        /** @brief 티켓이 가리켜야 하는 이 서버의 이름입니다. 클라이언트가 `AccountClient` 의 티켓 요청에 주는 이름입니다. */
        PROPERTY( Required )
        string _serverName{};
    };
} // namespace sw

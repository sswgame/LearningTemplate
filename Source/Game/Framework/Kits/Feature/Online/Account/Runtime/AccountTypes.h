/**
 * @file AccountTypes.h
 * @brief 계정 키트의 와이어 타입입니다. 클라이언트와 서버가 공유하며, 크기 상수, 결과 코드, 세션 종료 사유, 세션 토큰, 게임 접속 티켓, 클라이언트 정보, 빌드 버전 비교를 담고 있습니다.
 * @details 와이어 타입은 스키마 결합형이며 바이트 배치는 `PROPERTY` 선언 순서와 키가 정한다. 바뀌면 온라인 스키마 해시가 함께 바뀐다(`OnlineProtocolRegistry.h`).
 *          서버 전용 타입(설정, 저장, 암호)은 `Game_Server_Account` 의 `LoginLogicDesc.h` 에 있다.
 */
#pragma once
#include "Core/Base/CharUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Sanction/ServiceSanctionState.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 계정 키트의 크기 상수입니다. 비밀 칸의 크기는 그 값 형식(`Secret32` · `SecretText` · `SecretBytes`)이 정한다. */
    struct LoginConstant
    {
        static constexpr int32 kSaltSize              = 16;
        static constexpr int32 kPasswordHashSize      = Secret32::kSize;
        static constexpr int32 kDigestSize            = Secret32::kSize;
        static constexpr int32 kDigestHexSize         = kDigestSize * 2; ///< 다이제스트를 16 진 글로 적은 길이
        static constexpr int32 kTokenSecretSize       = Secret32::kSize;
        static constexpr int32 kMinLoginNameSize      = 3;
        static constexpr int32 kMaxLoginNameSize      = 16;
        static constexpr int32 kMinPasswordSize       = 8;                         ///< NIST 800-63B 를 따라 길이만 검사하고 조합 규칙은 두지 않는다
        static constexpr int32 kMaxPasswordSize       = SecretText::kMaxWireSize;  ///< 느린 해시에 거대한 입력을 넣는 공격을 막기 위한 상한이다(128)
        static constexpr int32 kDeviceSecretSize      = Secret32::kSize;           ///< 게스트 장치 비밀이다. 클라이언트가 처음 실행할 때 만든다
        static constexpr int32 kMaxProviderNameSize   = 16;                        ///< 외부 로그인 제공자 이름 `[a-z0-9_]`
        static constexpr int32 kMaxPlatformTicketSize = SecretBytes::kMaxWireSize; ///< 외부 로그인 티켓(ID 토큰, 액세스 토큰)의 최대 크기이다(8192)
        static constexpr int32 kMaxDisplayNameSize    = 32;
        static constexpr int32 kMaxBuildTextSize      = 32;
        static constexpr int32 kMaxPlatformTextSize   = 16;
        static constexpr int32 kMaxReasonCodeSize     = 64;
        static constexpr int32 kMaxLoginNameWireSize  = kMaxLoginNameSize * 4; ///< 요청이 싣는 이름의 상한(UTF-8 바이트)이다. 규칙 검사는 서버가 해 사유를 돌려준다
        static constexpr int32 kMaxServerIDSize       = 32;
        static constexpr int32 kLoginNonceSize        = 16;                  ///< 서버가 내는 외부 로그인 nonce 의 난수 바이트이다(`IssueLoginNonce`)
        static constexpr int32 kLoginNonceTextSize    = kLoginNonceSize * 2; ///< nonce 글(소문자 16진)의 길이이다
        static constexpr int32 kMaxStoreURLSize       = 512;
        static constexpr int32 kMaxProviderCount      = 32;
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 서버가 낸 외부 로그인 nonce(`IssueLoginNonce`, 소문자 16진 `LoginConstant::kLoginNonceTextSize` 글자)입니다.
     * @details `parse` 만 만들므로 클라이언트가 스스로 지은 nonce 를 제공자 요청에 실을 자리가 없다. 서버는 그 nonce 를 휘발 저장소에서 지워 한 번만 받는다(`LoginLogic::prepareVerification`).
     */
    class LoginNonce
    {
    public:
        /** @brief 서버가 낸 모양이면 true 입니다. 캐시 키 규칙 밖의 글자가 키에 들어가지 않게 서버도 먼저 본다. */
        static bool isValidText( string_view text )
        {
            if ( text.size() != static_cast<size_t>( LoginConstant::kLoginNonceTextSize ) )
                return false;
            for ( const utf8 character : text )
            {
                const bool bHex = CharUtil::isHexDigit( character ) && CharUtil::isUpper( character ) == false; // 소문자 16진만
                if ( bHex == false )
                    return false;
            }
            return true;
        }
        /** @brief 서버가 준 글(`AccountClientReply::_loginNonce`)을 읽습니다. 모양이 틀리면 비어 있다. */
        static optional<LoginNonce> parse( string_view text )
        {
            if ( isValidText( text ) == false )
                return nullopt;
            return LoginNonce( text );
        }

        const string& getText() const { return _text; }

    private:
        explicit LoginNonce( string_view text )
            : _text{ text }
        {
        }

    private:
        string _text;
    };
} // namespace sw

namespace sw
{
    /** @brief 계정 호출의 결과입니다. 와이어 형식이며 새 값은 뒤에만 추가합니다. */
    ENUM()
    enum class LoginResult : uint8
    {
        Ok = 0,
        InvalidName,         ///< 가입과 연동에서 이름 형식이 틀렸다. ASCII 영숫자와 `_` 로 3~16자여야 한다
        InvalidPassword,     ///< 가입과 연동에서 비밀번호 길이가 틀렸다. 8~128바이트여야 한다
        NameTaken,           ///< 가입에서 이미 있는 이름이다
        WrongCredentials,    ///< 없는 계정이거나 틀린 비밀번호이다. 둘을 구분하지 않는다
        AccountLocked,       ///< 서버가 더 내지 않는다(계정 잠금을 없앴다). 와이어 값 자리를 지키려고 남긴다. 시도가 많으면 `kRateLimited` 다
        InvalidToken,        ///< 형식이나 비밀이 틀렸거나 없는 세션이다
        Expired,             ///< 세션 수명이나 재접속 유예 시간이 지났다
        Revoked,             ///< 다른 곳에서 로그인했거나 운영 조치로 세션에서 밀려났다. 이유는 `_revokeReason` 에 있다
        AlreadyLoggedIn,     ///< `RejectNew` 정책에서 이미 접속해 있는 계정이다
        AlreadyLinked,       ///< 연동에서 이름이나 외부 계정이 이미 다른 계정에 묶여 있거나, 이 계정에 이미 이름이 있다. 계정을 자동으로 합치지는 않는다
        AccountSuspended,    ///< 정지 또는 영구 정지 상태이다. 종료 시각은 `_sanctionUntil`, 사유는 `_sanctionReasonCode` 에 있다
        ProviderUnavailable, ///< 없는 제공자이거나 제공자 서버에 닿지 못했다. 다시 시도한다
        ProviderRejected,    ///< 제공자가 티켓을 거절했다. 서명, 만료, 대상이 틀린 경우이다
        LastLoginMethod,     ///< 연동 해제에서 마지막 로그인 수단은 해제할 수 없다
        NotLinked,           ///< 연동 해제에서 이 계정에 그 제공자가 연동돼 있지 않다
        NotSanctioned,       ///< 이의 신청에서 그 종류의 제재가 걸려 있지 않다
        AppealLimitReached,  ///< 이 제재의 이의 신청 횟수를 다 썼다
        Count
    };

    /**
     * @brief 계정 요청의 결과입니다. 업무 결과(`LoginResult`) 또는 공통 범주(`OnlineError`)입니다.
     * @details 저장소 장애 · 깨진 레코드는 `kUnavailable`, 연결(주소)의 시도가 너무 많으면 `kRateLimited`(기다릴 ms 는 `LoginGrant::_retryAfter`),
     *          빌드가 최소 판보다 낮으면 `kUpdateRequired`(상점 주소는 `LoginGrant::_storeURL`), 깨진 본문 · 상한 초과는 `kInvalidRequest` 이다.
     *          서버 로직 · 바인딩 · 클라이언트 응답(`AccountClientReply`)이 같은 형식을 쓴다.
     */
    using LoginServiceResult = OnlineServiceResult<LoginResult>;

    /** @brief 세션이 끝난 이유입니다. 묘비와 알림에 남으며 와이어 형식입니다. */
    ENUM()
    enum class LoginRevokeReason : uint8
    {
        None = 0,
        DuplicateLogin, ///< 같은 계정이 다른 곳에서 로그인했다
        LoggedOut,
        Administrative, ///< 운영자나 게임이 끊었다(`revokeAccountSessions`)
        Sanctioned,     ///< 정지 또는 영구 정지가 걸렸다
        AccountDeleted  ///< 계정 삭제를 요청했다
    };
} // namespace sw

namespace sw
{
    /** @brief 계정이 스스로 조회하는 걸린 제재 하나입니다. */
    REFLECT()
    struct AccountSanctionView
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ServiceSanctionState::kMaxReasonCodeSize )
        string _reasonCode{};
        PROPERTY( Name = "_untilMs" )
        UnixMilliseconds _until{}; ///< 영구 정지는 `ServiceSanctionState::kPermanent`
        PROPERTY()
        int32 _appealCount{ 0 };
        PROPERTY()
        ServiceSanctionKind _kind{ ServiceSanctionKind::ChatMute };
    };
} // namespace sw

namespace sw
{
    /** @brief 세션 토큰입니다. 선택자(세션 id)와 검증자(비밀)로 이루어집니다. 비밀은 클라이언트만 가지고 있고, 저장소에는 비밀의 다이제스트만 남깁니다. */
    REFLECT()
    struct LoginSessionToken
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _sessionID{ 0 };
        PROPERTY()
        Secret32 _secret{};

        bool isEmpty() const { return _sessionID == 0; }
    };
} // namespace sw

namespace sw
{
    /** @brief 클라이언트가 TLS 로 받는 게임(UDP) 접속 티켓입니다. 티켓은 UDP 연결 때 제시하고, 비밀은 제시하지 않고 키 유도에만 씁니다. */
    REFLECT()
    struct NetGameTicket
    {
        REFLECT_BODY();
        static constexpr int32 kBodySize   = 48;
        static constexpr int32 kTagSize    = 16;
        static constexpr int32 kTokenSize  = kBodySize + kTagSize; ///< 64
        static constexpr int32 kSecretSize = Secret32::kSize;

        PROPERTY( Min = 0, Max = 255 )
        uint8 _arrToken[kTokenSize]{};
        PROPERTY()
        Secret32 _secret{};
        PROPERTY( Name = "_expiresAtMs" )
        UnixMilliseconds _expiresAt{};
    };
} // namespace sw

namespace sw
{
    /** @brief 로그인과 재접속의 결과입니다. 문구 상한은 `LoginConstant::kMaxReasonCodeSize` 와 상점 주소 상한(512)입니다. */
    REFLECT()
    struct LoginGrant
    {
        REFLECT_BODY();
        PROPERTY()
        AccountIdentity _identity{};
        PROPERTY()
        LoginSessionToken _token{};
        PROPERTY( MaxCount = LoginConstant::kMaxReasonCodeSize )
        string _sanctionReasonCode{}; ///< AccountSuspended 일 때의 사유 코드이다
        PROPERTY( MaxCount = LoginConstant::kMaxStoreURLSize )
        string _storeURL{}; ///< UpdateRequired 이거나 업데이트 권장일 때 원격 설정에서 가져온 상점 주소이다
        PROPERTY( Name = "_expiresAtMs" )
        UnixMilliseconds _expiresAt{}; ///< 세션의 절대 시한이다
        PROPERTY( Units = ms )
        Duration _retryAfter{}; ///< RateLimited 일 때 이만큼 뒤에 다시 시도한다
        PROPERTY( Name = "_sanctionUntilMs" )
        UnixMilliseconds _sanctionUntil{}; ///< AccountSuspended 일 때의 종료 시각이다. 영구 정지는 `ServiceSanctionState::kPermanent` 이다
        PROPERTY( Name = "_deletionDueMs" )
        UnixMilliseconds _deletionDue{}; ///< 탈퇴 예약 시각이다. 기준점(0)이 아니면 이때 계정을 지우며 취소할 수 있다
        PROPERTY()
        uint64 _replacedSessionID{ 0 }; ///< KickExisting 으로 밀어낸 이전 세션이다. 없으면 0이다
        PROPERTY()
        LoginRevokeReason _revokeReason{ LoginRevokeReason::None }; ///< Revoked 일 때의 이유이다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bCreated{ SW_FALSE }; ///< 게스트 로그인이나 외부 로그인이 새 계정을 만들었다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bUpdateRecommended{ SW_FALSE }; ///< 권장 빌드보다 낮다. 로그인은 성공했다
    };
} // namespace sw

namespace sw
{
    /** @brief 로그인, 게스트 로그인, 재접속 요청에 싣는 클라이언트 정보입니다. 서버가 원격 설정의 최소 빌드와 권장 빌드와 비교합니다. 상한은 `LoginConstant` 와 같은 값입니다. */
    REFLECT()
    struct SW_KIT_API AccountClientInfo
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kMaxBuildTextSize )
        string _build{}; ///< 게임 빌드 버전이다(예: "1.4.2"). 점으로 나눈 정수열이다
        PROPERTY( MaxCount = LoginConstant::kMaxPlatformTextSize )
        string _platform{}; ///< `[a-z0-9_]` 형식이다(예: "windows", "linux", "android", "ios")

        /**
         * @brief 이 빌드(`_build`)를 @p otherBuild 와 점으로 나눈 정수열로 비교합니다("1.10.0" > "1.9.9"). 빈 항목은 0으로 보고, 숫자가 아닌 글자가 있으면 그 항목부터 0으로 봅니다.
         * @return 이 빌드가 작으면 음수, 같으면 0, 크면 양수입니다.
         */
        [[nodiscard]] int32 compareBuildTo( string_view otherBuild ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief 연동한 외부 제공자 하나입니다. 이름 상한은 `LoginConstant::kMaxProviderNameSize` 와 같은 값입니다. */
    REFLECT()
    struct AccountLinkedProvider
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kMaxProviderNameSize )
        string _name{};
    };
} // namespace sw

namespace sw
{
    /** @brief 계정의 로그인 수단 요약입니다. 연동 화면과 해제 규칙에 씁니다. */
    REFLECT()
    struct AccountLinkSummary
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kMaxProviderCount )
        vector<AccountLinkedProvider> _listProvider{}; ///< 연동한 외부 제공자이다. 이름 순으로 정렬한다
        PROPERTY( Name = "_deletionDueMs" )
        UnixMilliseconds _deletionDue{}; ///< 탈퇴 예약 시각이다. 기준점(0)이면 예약이 없다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bHasCredential{ SW_FALSE }; ///< 이름과 비밀번호가 있다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bGuest{ SW_FALSE }; ///< 아직 게스트이다. 이름과 외부 계정이 없다
    };
} // namespace sw

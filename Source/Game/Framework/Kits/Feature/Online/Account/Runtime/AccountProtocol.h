/**
 * @file AccountProtocol.h
 * @brief 계정 키트의 와이어 형식입니다. 메서드와 알림 번호(영역 `OnlineMethodRange::kAccount`)와 요청과 응답 본문을 정의하며, 서버(`AccountService`)와 클라이언트(`AccountClient`)가 함께 씁니다.
 * @details - 요청, 응답, 알림, 오류 상세, 서버 버스 본문은 `REFLECT` 구조체 하나씩이고 스키마 결합형이다. 바이트 배치는 `PROPERTY` 선언 순서와 키가 정한다.
 *          - 응답 본문의 결과는 `LoginResult` 이다. 로그인, 연동, 탈퇴의 업무 결과는 본문에 담고, 전송 실패만 공통 오류 코드를 쓴다.
 *            예외는 시도 제한, 저장소 오류, 빌드 버전이다. 이 셋은 공통 오류(`kRateLimited` 와 기다릴 ms, `kUnavailable`, `kUpdateRequired` 와 상점 주소)로 보낸다.
 *            그래야 모든 키트가 같은 화면(다시 시도, 업데이트)을 보여 줄 수 있다.
 *          - 비밀번호, 장치 비밀, 세션 비밀은 TLS 안에서 보내므로 그대로 싣는다. 서버 로그에는 본문을 찍지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountTypes.h"
#include "Game/Framework/Runtime/Online/Report/ServiceReport.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 계정 키트 메서드 이름입니다. 열거자 순서가 와이어 번호(`OnlineMethodTable`)입니다. 새 메서드는 `Count` 앞에만 더합니다. */
    ENUM()
    enum class AccountMethodName : uint8
    {
        Register,
        Login,
        GuestLogin,
        PlatformLogin,
        Resume,
        Logout,
        LinkCredential,
        LinkPlatform,
        IssueGameTicket,
        UnlinkPlatform,
        ListLinks,
        RequestDeletion,
        CancelDeletion,
        IssueLoginNonce,
        SubmitAppeal,
        ReadSanctions,
        Count,
    };

    /** @brief 계정 키트 알림 이름입니다. 열거자 순서가 와이어 번호(`OnlineMethodTable`)입니다. 새 알림은 `Count` 앞에만 더합니다. */
    ENUM()
    enum class AccountPushName : uint8
    {
        Revoked,
        Count,
    };
} // namespace sw

namespace sw
{
    /** @brief 가입(`Register`)과 이름 연동(`LinkCredential`)의 요청입니다. 이름 상한은 `LoginConstant::kMaxLoginNameSize` 의 네 배(UTF-8 바이트), 비밀번호 상한은 `SecretText::kMaxWireSize` 입니다(`kMaxPasswordSize` 와 같다). */
    REFLECT()
    struct AccountCredentialRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kMaxLoginNameWireSize )
        string _loginName{};
        PROPERTY()
        SecretText _password{};
    };
} // namespace sw

namespace sw
{
    /** @brief 로그인(`Login`)의 요청입니다. */
    REFLECT()
    struct AccountLoginRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kMaxLoginNameWireSize )
        string _loginName{};
        PROPERTY()
        SecretText _password{};
        PROPERTY()
        AccountClientInfo _clientInfo{};
    };
} // namespace sw

namespace sw
{
    /** @brief 게스트 로그인(`GuestLogin`)의 요청입니다. */
    REFLECT()
    struct AccountGuestLoginRequest
    {
        REFLECT_BODY();
        PROPERTY()
        Secret32 _deviceSecret{};
        PROPERTY()
        AccountClientInfo _clientInfo{};
    };
} // namespace sw

namespace sw
{
    /** @brief 외부 로그인(`PlatformLogin`)의 요청입니다. 티켓(ID · 액세스 토큰)은 사라질 때 지우는 비밀 형식이다. */
    REFLECT()
    struct AccountPlatformRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kMaxProviderNameSize )
        string _provider{};
        PROPERTY()
        SecretBytes _ticketBytes{};
        PROPERTY()
        AccountClientInfo _clientInfo{};
    };

    /**
     * @brief 외부 연동(`LinkPlatform`)의 요청입니다. 비밀번호가 있는 계정은 현재 비밀번호를 다시 보내야 하고(훔친 세션이 제 외부 계정을 붙여 계정을 가로채지 못하게), 없는 계정은 비워 보낸다.
     * @details 연동은 클라이언트 정보를 쓰지 않아 `AccountPlatformRequest` 에서 갈랐다. 비밀번호는 끝에 둔 칸이다.
     */
    REFLECT()
    struct AccountLinkPlatformRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kMaxProviderNameSize )
        string _provider{};
        PROPERTY()
        SecretBytes _ticketBytes{};
        PROPERTY()
        SecretText _password{};
    };
} // namespace sw

namespace sw
{
    /** @brief 재접속(`Resume`)의 요청입니다. */
    REFLECT()
    struct AccountResumeRequest
    {
        REFLECT_BODY();
        PROPERTY()
        LoginSessionToken _token{};
        PROPERTY()
        AccountClientInfo _clientInfo{};
    };
} // namespace sw

namespace sw
{
    /** @brief 게임 접속 티켓 발급(`IssueGameTicket`)의 요청입니다. 서버 id 는 비어 있으면 안 됩니다. */
    REFLECT()
    struct AccountGameTicketRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kMaxServerIDSize )
        string _serverID{};
    };
} // namespace sw

namespace sw
{
    /** @brief 외부 연동 해제(`UnlinkPlatform`)의 요청입니다. */
    REFLECT()
    struct AccountProviderRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kMaxProviderNameSize )
        string _provider{};
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 탈퇴(`RequestDeletion`)의 요청입니다. 비밀번호가 있는 계정은 현재 비밀번호를 다시 보내야 하고(세션 토큰만으로는 지우지 않는다), 게스트 · 외부 로그인만 있는 계정은 비워 보낸다.
     * @details 비밀번호 상한은 `SecretText::kMaxWireSize` 이다. 본문이 없던 요청에 칸이 생겼으므로 온라인 스키마 해시가 바뀐다 — 옛 빌드의 클라이언트는 접속 때 거절된다.
     */
    REFLECT()
    struct AccountDeletionRequest
    {
        REFLECT_BODY();
        PROPERTY()
        SecretText _password{};
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 계정 응답 넷(`AccountGrantReply` · `AccountTicketReply` · `AccountNonceReply` · `AccountLinkReply`)이 함께 쓰는, 같은 멱등 키로 다시 시도할 업무 결과(제공자 일시 장애, 시간이 지나면 풀리는 잠금)의 규칙입니다.
     * @details 서버는 이 결과를 멱등 응답으로 기억하지 않는다(`NetResponseRetention::Discard`) — 기억하면 같은 키의 재시도가 서비스에 닿지 못하고 같은 답을 받는다.
     *          저장소 장애 · 주소 제한은 공통 범주(`kUnavailable` · `kRateLimited`)로 오고 보존은 그 범주가 정한다 — 이 판정은 업무 결과만 본다.
     */
    template <>
    struct OnlineResultRetry<LoginResult>
    {
        [[nodiscard]] static constexpr bool isRetryable( LoginResult result ) { return result == LoginResult::ProviderUnavailable || result == LoginResult::AccountLocked; }
    };

    /** @brief 로그인, 게스트 로그인, 외부 로그인, 재접속, 연동, 탈퇴의 응답입니다. 결과와 발급 결과를 담으며, 실패하면 결과와 이유 필드만 의미가 있습니다. */
    REFLECT()
    struct AccountGrantReply
    {
        REFLECT_BODY();
        PROPERTY()
        LoginGrant _grant{};
        PROPERTY()
        LoginResult _result{ LoginResult::Ok };
    };
} // namespace sw

namespace sw
{
    /** @brief 게임 접속 티켓 발급의 응답입니다. */
    REFLECT()
    struct AccountTicketReply
    {
        REFLECT_BODY();
        PROPERTY()
        NetGameTicket _ticket{};
        PROPERTY()
        LoginResult _result{ LoginResult::Ok };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 외부 로그인 nonce 발급(`IssueLoginNonce`)의 응답입니다. 클라이언트는 이 nonce 로 제공자(OIDC)의 ID 토큰을 받아 `토큰|nonce` 티켓으로 `PlatformLogin` 합니다.
     * @details nonce 는 서버가 휘발 저장소에 수명과 함께 두고 로그인에서 한 번 지운다 — 같은 토큰을 다시 쓰거나 서버가 내지 않은 nonce 를 쓰면 거절된다(감사 O-13, OIDC Core 15.5.2).
     */
    REFLECT()
    struct AccountNonceReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kLoginNonceTextSize )
        string _nonce{};
        PROPERTY()
        LoginResult _result{ LoginResult::Ok };
    };

    /** @brief 로그인 수단 목록(`ListLinks`)과 연동 해제의 응답입니다. */
    REFLECT()
    struct AccountLinkReply
    {
        REFLECT_BODY();
        PROPERTY()
        AccountLinkSummary _summary{};
        PROPERTY()
        LoginResult _result{ LoginResult::Ok };
    };
} // namespace sw

namespace sw
{
    /** @brief 이의 신청(`SubmitAppeal`)의 요청입니다. 글은 GM 의 신고 목록에 문맥 줄로 실립니다. */
    REFLECT()
    struct AccountAppealRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ServiceReportConstant::kMaxLineTextSize )
        string _text{};
        PROPERTY()
        ServiceSanctionKind _kind{ ServiceSanctionKind::Suspend };
    };

    /** @brief 이의 신청 · 제재 조회의 응답입니다. */
    REFLECT()
    struct AccountSanctionReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ServiceSanctionState::kMaxSanctionCount )
        vector<AccountSanctionView> _listSanction{};
        PROPERTY()
        int32 _maxAppealCount{ 0 };
        PROPERTY()
        LoginResult _result{ LoginResult::Ok };
    };
} // namespace sw

namespace sw
{
    /** @brief 세션 종료 알림(`Revoked`)의 본문입니다. 사유 코드 상한은 `LoginConstant::kMaxReasonCodeSize` 와 같습니다. */
    REFLECT()
    struct SW_KIT_API AccountRevokedPush
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< push 중계(`OnlinePushRelay`)의 의미 버전. 운영 서버는 끊김을 `AccountRevoked` 버스로 알리고, 이 알림의 중계는 접속 상태 끝단 테스트만 쓴다
        PROPERTY( MaxCount = LoginConstant::kMaxReasonCodeSize )
        string _reasonCode{};
        PROPERTY()
        LoginRevokeReason _reason{ LoginRevokeReason::None };
    };
} // namespace sw

namespace sw
{
    /** @brief 공통 오류 `kUpdateRequired` 의 상세 본문입니다. 원격 설정의 상점 주소이며 비어 있을 수 있습니다. */
    REFLECT()
    struct AccountUpdateDetail
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LoginConstant::kMaxStoreURLSize )
        string _storeURL{};
    };
} // namespace sw

namespace sw
{
    /** @brief 서버 버스(`AccountBus::kRevokeTopic`)의 본문입니다. 다른 서버에서 끊긴 세션을 알립니다. 버스에만 쓰므로 `MessageTypes` 에 없습니다(A). */
    REFLECT()
    struct SW_KIT_API AccountRevoked
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 의미 버전
        PROPERTY( MaxCount = LoginConstant::kMaxReasonCodeSize )
        string _reasonCode{};
        PROPERTY()
        AccountID _accountID{ kInvalidAccountID };
        PROPERTY()
        uint64 _sessionID{ 0 };
        PROPERTY()
        LoginRevokeReason _reason{ LoginRevokeReason::None };
    };
} // namespace sw

namespace sw
{
    /** @brief Account 메서드 표입니다. 번호는 열거자 순서에서 나오고, 요청 · 응답의 짝과 호출 규칙은 서술자가 정합니다. */
    struct AccountMethod : OnlineMethodTable<AccountMethodName, OnlineMethodRange::kAccount, AccountPushName>
    {
        using Register        = Method<MethodName::Register, AccountCredentialRequest, AccountGrantReply, OnlineMethodFlag::RequiresIdempotencyKey | OnlineMethodFlag::Anonymous>; ///< 이름 · 비밀번호
        using Login           = Method<MethodName::Login, AccountLoginRequest, AccountGrantReply, OnlineMethodFlag::IdempotentIssue | OnlineMethodFlag::Anonymous>;                ///< 이름, 비밀번호, 클라이언트 정보를 받는다
        using GuestLogin      = Method<MethodName::GuestLogin, AccountGuestLoginRequest, AccountGrantReply, OnlineMethodFlag::IdempotentIssue | OnlineMethodFlag::Anonymous>;      ///< 장치 비밀 32바이트와 클라이언트 정보를 받는다
        using PlatformLogin   = Method<MethodName::PlatformLogin, AccountPlatformRequest, AccountGrantReply, OnlineMethodFlag::IdempotentIssue | OnlineMethodFlag::Anonymous>;     ///< 제공자, 티켓, 클라이언트 정보를 받는다
        using Resume          = Method<MethodName::Resume, AccountResumeRequest, AccountGrantReply, OnlineMethodFlag::IdempotentIssue | OnlineMethodFlag::Anonymous>;              ///< 토큰과 클라이언트 정보를 받는다
        using Logout          = Method<MethodName::Logout, OnlineNoBody, AccountGrantReply, OnlineMethodFlag::IdempotentRemove>;
        using LinkCredential  = Method<MethodName::LinkCredential, AccountCredentialRequest, AccountGrantReply, OnlineMethodFlag::RequiresIdempotencyKey>; ///< 이름과 비밀번호를 받는다
        using LinkPlatform    = Method<MethodName::LinkPlatform, AccountLinkPlatformRequest, AccountGrantReply, OnlineMethodFlag::RequiresIdempotencyKey>; ///< 제공자와 티켓을 받고, 비밀번호가 있는 계정은 비밀번호도 받는다
        using IssueGameTicket = Method<MethodName::IssueGameTicket, AccountGameTicketRequest, AccountTicketReply, OnlineMethodFlag::IdempotentIssue>;      ///< 서버 id 문자열을 받아 티켓 64바이트, 비밀 32바이트, 시한을 돌려준다
        using UnlinkPlatform  = Method<MethodName::UnlinkPlatform, AccountProviderRequest, AccountGrantReply, OnlineMethodFlag::RequiresIdempotencyKey>;
        using ListLinks       = Method<MethodName::ListLinks, OnlineNoBody, AccountLinkReply, OnlineMethodFlag::ReadOnly>;
        using RequestDeletion = Method<MethodName::RequestDeletion, AccountDeletionRequest, AccountGrantReply, OnlineMethodFlag::RequiresIdempotencyKey>; ///< 비밀번호가 있는 계정은 현재 비밀번호를 받는다
        using CancelDeletion  = Method<MethodName::CancelDeletion, OnlineNoBody, AccountGrantReply, OnlineMethodFlag::RequiresIdempotencyKey>;
        using IssueLoginNonce = Method<MethodName::IssueLoginNonce, OnlineNoBody, AccountNonceReply, OnlineMethodFlag::IdempotentIssue | OnlineMethodFlag::Anonymous>; ///< 외부 로그인 전에 받는 한 번 쓰는 nonce
        /** @brief 정지된 계정도 보내야 해서 익명 메서드다. 계정은 서버가 연결에서 정한다(`AccountService::findAppealAccount`). */
        using SubmitAppeal  = Method<MethodName::SubmitAppeal, AccountAppealRequest, AccountSanctionReply, OnlineMethodFlag::RequiresIdempotencyKey | OnlineMethodFlag::Anonymous>;
        using ReadSanctions = Method<MethodName::ReadSanctions, OnlineNoBody, AccountSanctionReply, OnlineMethodFlag::ReadOnly | OnlineMethodFlag::Anonymous>;
        using Revoked       = Push<PushName::Revoked, AccountRevokedPush>; ///< 이유와 사유 코드를 보내며, 보낸 뒤 서버가 연결을 닫는다
    };
} // namespace sw

namespace sw
{
    /**
     * @struct AccountProtocol
     * @brief 계정 키트의 메시지 타입 목록과 등록 항목입니다. 본문은 스키마 결합형이며 `MessageTypes::write` · `read` 로만 쓰고 읽습니다.
     */
    struct SW_KIT_API AccountProtocol
    {
        using Table        = OnlineProtocolTable<AccountMethod, OnlineMethodList<AccountMethod::Register, AccountMethod::Login, AccountMethod::GuestLogin, AccountMethod::PlatformLogin, AccountMethod::Resume, AccountMethod::Logout, AccountMethod::LinkCredential, AccountMethod::LinkPlatform, AccountMethod::IssueGameTicket, AccountMethod::UnlinkPlatform, AccountMethod::ListLinks, AccountMethod::RequestDeletion, AccountMethod::CancelDeletion, AccountMethod::IssueLoginNonce, AccountMethod::SubmitAppeal, AccountMethod::ReadSanctions>, OnlinePushList<AccountMethod::Revoked>, OnlineErrorBodyList<AccountUpdateDetail>>;
        using MessageTypes = Table::MessageTypes;
        using ResultName   = LoginResult;

        static const OnlineProtocolEntry kOnlineEntry; ///< 온라인 스키마 해시에 섞이는 이 키트의 등록 항목. 정의가 `.cpp` 에 있어 모듈이 오를 때 등록된다
    };
} // namespace sw

/**
 * @file AdminProtocol.h
 * @brief GM 명령의 와이어 형식입니다. 메서드 번호(영역 `AdminProtocol::kMethodRange`), 권한 등급, 결과, 요청과 응답 형식, 명령별 필요 등급을 정의합니다.
 * @details 요청과 응답은 명령 하나에 `REFLECT` 구조체 하나를 쓰며 명령마다 쓰는 필드만 채운다. GM 요청은 드물어서 크기보다 형식을 하나로 두는 편이 낫다.
 *          본문은 스키마 결합형이고 바이트 배치는 `PROPERTY` 선언 순서와 키가 정한다. 업무 결과는 응답 본문(`AdminReply::_result`)에 담는다.
 *          권한 등급은 넷이며 `Viewer` < `Support` < `Operator` < `Super` 순서이다. 국내 게임사 GM 툴의 권한 그룹과 Nakama 콘솔의 역할에 해당한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Audit/ServiceAuditEntry.h"
#include "Game/Framework/Runtime/Online/Directory/ServerRecord.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Mail/ServiceMailState.h"
#include "Game/Framework/Runtime/Online/Report/ServiceReport.h"
#include "Game/Framework/Runtime/Online/Sanction/ServiceSanctionState.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 권한 등급입니다. 큰 등급이 작은 등급을 포함합니다. 저장 값이므로 순서를 바꾸지 않습니다. `Count` 는 누구도 가질 수 없는 등급이며 와이어에 오르지 않습니다.
     * @details 열거자 옆 글(`Text`)은 감사 기록에 남는 등급 이름이다(`toString`). 등급을 더할 때 고치는 곳은 그 열거자 한 줄이다.
     */
    ENUM()
    enum class AdminRole : uint8
    {
        None     ENUMERATOR( Text = "none" ) = 0,
        Viewer   ENUMERATOR( Text = "viewer" ),   ///< 조회, 감사 기록과 신고 열람이 가능하다
        Support  ENUMERATOR( Text = "support" ),  ///< Viewer 권한에 채팅 금지와 신고 처리가 더해진다
        Operator ENUMERATOR( Text = "operator" ), ///< Support 권한에 지급, 회수, 정지, 매칭 제한, 우편이 더해진다
        Super    ENUMERATOR( Text = "super" ),    ///< Operator 권한에 영구 정지, 일괄 지급, 전체 우편, 권한 부여가 더해진다
        Count,
    };

    /**
     * @brief GM 명령 결과입니다. 와이어 값이므로 새 값은 끝에만 추가합니다.
     * @details 회수가 잔액보다 크면 `OnlineError::kInsufficientFunds`(환불 회수가 아니면 음수가 되지 않게 막는다), 상한을 넘으면 `kCapExceeded`,
     *          처리하려는 대상(열린 신고 · 공지 · 점검)이 없으면 `kNotFound` 이다.
     */
    ENUM()
    enum class AdminResult : uint8
    {
        Ok = 0, ///< 0 이어야 한다 — 멱등 기록이 결과 한 바이트(`Ok`)를 저장소에 남긴다(`AdminStoreLogic::execute`)
        UnknownAccount,
        PreviewChanged, ///< 롤백 미리 보기 뒤 대상 분개가 바뀌었다 — 다시 미리 본다
        Count,
    };

    /** @brief 롤백 대상 분개 하나의 상태입니다. */
    ENUM()
    enum class AdminRollbackStatus : uint8
    {
        Ready = 0,         ///< 미리 보기 — 되돌릴 수 있다
        Reverted,          ///< 이번에 되돌렸다
        AlreadyReverted,   ///< 앞서 되돌렸다
        Blocked,           ///< 원장이 거꾸로 적지 않는 분개다. 까닭은 `AdminRollbackLine::_blockReason` 이다
        SelfTarget,        ///< 운영자 자신에게 자산이 생긴다
        ProtectedTarget,   ///< 자산이 줄어드는 계정의 GM 등급이 같거나 높다
        InsufficientFunds, ///< 이미 써서 잔액이 모자란다(빚을 만들지 않는다)
        CapExceeded,       ///< 돌려주면 계정 상한을 넘는다
        Failed,            ///< 원장이 거절했다(탈퇴한 상대 계정 등)
    };

    /**
     * @brief GM 명령의 결과입니다. 업무 결과(`AdminResult`) 또는 공통 범주(`OnlineError`)입니다.
     * @details 등급 부족 · 모르는 명령은 `kForbidden`, 본문 · 메모 · 멱등 키 · 상한 위반은 `kInvalidRequest`, 버전 충돌이 상한을 넘으면 `kBusy`, 저장소 장애는 `kUnavailable`,
     *          로그인 없음은 `kUnauthenticated` 이다. 서버 로직, 같은 프로세스 호출, 에디터 도구가 같은 형식을 쓴다.
     */
    using AdminServiceResult = OnlineServiceResult<AdminResult>;

    /** @brief GM 명령 하나의 입력입니다. 명령마다 쓰는 필드만 채웁니다. 문구 상한(256)은 관리자 프로토콜 공통 값입니다. */
    REFLECT()
    struct AdminRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ServiceMailConstant::kMaxAttachmentCount )
        vector<LedgerAssetAmount> _listAttachment{}; ///< SendMail, BulkMail, CreateCampaign 에서 쓴다. 상한은 `ServiceMailConstant::kMaxAttachmentCount` 와 같다
        PROPERTY( MaxCount = AdminProtocol::kMaxBulkCount )
        vector<AccountID> _listAccountID{}; ///< BulkMail 에서 쓰며 12개 이하이다. 우편 하나가 쓰기 넷이라 감사와 멱등 기록까지 한 트랜잭션(64) 안에 들어간다
        PROPERTY( MaxCount = AdminProtocol::kMaxTextSize )
        string _displayName{}; ///< LookupAccount 에서 계정 id 대신 쓴다. 계정 키트의 이름 색인으로 찾으므로 접속하지 않은 계정도 찾는다
        PROPERTY( MaxCount = ServiceAuditEntry::kMaxSubjectSize )
        string _subject{}; ///< ListAudit 의 주체 접두어이다(예: `acct.<16진>/`)
        PROPERTY()
        LedgerAssetID _assetID{}; ///< 자산 명령만 쓴다. 규칙 밖 글은 와이어 읽기가 거절한다(`LedgerAssetID::validateRead`)
        PROPERTY( MaxCount = ServiceSanctionState::kMaxReasonCodeSize )
        string _reasonCode{}; ///< 제재 표시 사유이며 로컬라이제이션 키이다
        PROPERTY( MaxCount = ServiceScopedSanction::kMaxScopeSize )
        string _sanctionScope{}; ///< SetSanction 의 범위(`server.<16진>` · `channel.<16진>` · 대화방 id). 비면 전체 범위(`_sanctionType`)이다
        PROPERTY( MaxCount = AdminProtocol::kMaxMemoSize )
        string _memo{}; ///< 티켓이나 사유이다. 상태를 바꾸는 명령에는 필수이며 1 KB 이하이다
        PROPERTY( MaxCount = ServiceMailConstant::kMaxTitleSize )
        string _titleKey{}; ///< 상한은 `ServiceMailConstant::kMaxTitleSize` 와 같다
        PROPERTY( MaxCount = ServiceMailConstant::kMaxBodySize )
        string _body{}; ///< 상한은 `ServiceMailConstant::kMaxBodySize` 와 같다
        PROPERTY( MaxCount = OnlineLimit::kMaxKeySize )
        string _cursor{};
        PROPERTY( MaxCount = ServerRecord::kMaxNameSize )
        string _scope{}; ///< 점검 범위(`all` 또는 서버 종류)이다. 상한은 `ServerRecord::kMaxNameSize` 와 같다
        PROPERTY( MaxCount = AdminProtocol::kMaxMessageKeySize )
        string _messageKey{}; ///< 점검 안내 문구 키이다
        PROPERTY( MaxCount = AdminProtocol::kMaxEventIDSize )
        string _eventID{}; ///< RemoveLiveEvent 의 이벤트 id 이다
        PROPERTY( MaxCount = AdminProtocol::kMaxEventJSONSize )
        string _eventJSON{}; ///< SetLiveEvent 의 정의(`LiveEventDef` 의 리플렉션 JSON)이다. 상한은 `AdminProtocol::kMaxEventJSONSize` 와 같다
        PROPERTY( MaxCount = ServiceReportConstant::kMaxReportKeySize )
        string _reportKey{}; ///< ResolveReport 의 대상이다. 상한은 `ServiceReportConstant::kMaxReportKeySize` 와 같다
        PROPERTY( MaxCount = OnlineLimit::kMaxKeySize )
        string _contentKey{}; ///< TakeDownContent 의 대상이다. 신고(`ServiceReportConstant::kUserContentCategory`)의 문맥 줄에 있다
        PROPERTY()
        AccountID _accountID{ kInvalidAccountID };
        PROPERTY()
        uint64 _batchID{ 0 }; ///< BulkMail 의 배치 id 이거나 CreateCampaign 의 id 이다
        PROPERTY()
        int64 _amount{ 0 }; ///< AdjustAsset 에서 양수는 지급이고 음수는 회수이다
        PROPERTY( Name = "untilMs" )
        UnixMilliseconds _until{}; ///< SetSanction 의 종료 시각이다. 0이면 해제한다
        PROPERTY( Name = "startMs" )
        UnixMilliseconds _start{};
        PROPERTY( Name = "endMs" )
        UnixMilliseconds _end{};
        PROPERTY( Min = 1, Max = AdminProtocol::kMaxListCount )
        int32 _maxCount{ 20 }; ///< 상한은 `AdminProtocol::kMaxListCount` 와 같다
        PROPERTY()
        ServiceSanctionType _sanctionType{ ServiceSanctionType::ChatMute };
        PROPERTY()
        ServiceScopedSanctionType _scopedType{ ServiceScopedSanctionType::EntryBan }; ///< `_sanctionScope` 가 있을 때의 종류
        PROPERTY()
        uint64 _announcementID{ 0 }; ///< PostAnnouncement, RemoveAnnouncement 의 공지 id 이다
        PROPERTY()
        uint32 _channelNumber{ 0 }; ///< SetChannelOperator 의 채널 번호이다
        PROPERTY()
        int32 _priority{ 0 }; ///< PostAnnouncement 의 우선순위이며 큰 것이 위에 온다
        PROPERTY()
        AdminRole _role{ AdminRole::None };
        PROPERTY()
        ServiceReportStatus _reportStatus{ ServiceReportStatus::Open }; ///< ListReports 는 Open 이면 열린 목록, ResolveReport 는 Resolved 나 Dismissed
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bRefund{ SW_FALSE }; ///< AdjustAsset 회수에서 환불이나 결제 취소로 회수하는 경우이다. 잔액이 모자라면 빚으로 남기며 사유는 "refund.revoke" 이다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bLiteralText{ SW_FALSE }; ///< PostAnnouncement 의 `_body` 가 GM 이 쓴 문구면 1, 로컬라이제이션 키면 0 이다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bAssign{ SW_FALSE }; ///< SetChannelOperator 에서 1 이면 지정, 0 이면 해제
        PROPERTY()
        uint64 _previewDigest{ 0 }; ///< ApplyRollback 이 되돌려 보내는 PreviewRollback 의 대상 요약이다
    };

    /** @brief 롤백 대상 분개 한 건과 거꾸로 적을 다리입니다. */
    REFLECT()
    struct AdminRollbackLine
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LedgerConstant::kMaxPostingCount )
        vector<LedgerPosting> _listPosting{}; ///< 되돌릴 때 적는(적은) 다리
        PROPERTY( MaxCount = LedgerConstant::kMaxJournalKeySize )
        string _journalKey{}; ///< 원 분개 키
        PROPERTY( MaxCount = LedgerConstant::kMaxReasonSize )
        string _reason{}; ///< 원 분개의 사유
        PROPERTY( Name = "timeMs" )
        UnixMilliseconds _time{};
        PROPERTY()
        AdminRollbackStatus _status{ AdminRollbackStatus::Ready };
        PROPERTY()
        LedgerRevertBlockReason _blockReason{ LedgerRevertBlockReason::None }; ///< `Blocked` 일 때만 None 이 아니다
    };

    /** @brief 조회 결과의 분개 한 줄입니다. 그 계정 쪽의 자산별 순변화입니다. */
    REFLECT()
    struct AdminJournalLine
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = OnlineLimit::kMaxBalanceCount )
        vector<LedgerBalance> _listChange{}; ///< 상한은 `OnlineLimit::kMaxBalanceCount` 와 같다
        PROPERTY( MaxCount = LedgerConstant::kMaxReasonSize )
        string _reason{}; ///< 상한은 `LedgerConstant::kMaxReasonSize` 와 같다
        PROPERTY( MaxCount = LedgerConstant::kMaxMemoSize )
        string _memo{}; ///< 상한은 `LedgerConstant::kMaxMemoSize` 와 같다
        PROPERTY( Name = "timeMs" )
        UnixMilliseconds _time{};
        PROPERTY()
        uint64 _instigatorID{ 0 };
        PROPERTY()
        LedgerInstigatorType _instigatorType{ LedgerInstigatorType::System };
    };

    /** @brief 라이브 이벤트 정의 하나입니다. 가변 길이 글의 목록이라 원소를 구조체로 감쌌습니다. */
    REFLECT()
    struct AdminLiveEventView
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = AdminProtocol::kMaxEventJSONSize )
        string _definitionJSON{}; ///< 상한은 `AdminProtocol::kMaxEventJSONSize` 와 같다
    };

    /** @brief GM 명령의 응답입니다. */
    REFLECT()
    struct AdminReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = OnlineLimit::kMaxBalanceCount )
        vector<LedgerBalance> _listBalance{}; ///< 상한은 `OnlineLimit::kMaxBalanceCount` 와 같다
        PROPERTY( MaxCount = AdminProtocol::kMaxListCount )
        vector<AdminJournalLine> _listJournal{}; ///< 상한은 `AdminProtocol::kMaxListCount` 와 같다
        PROPERTY( MaxCount = AdminProtocol::kMaxListCount )
        vector<ServiceAuditEntry> _listAudit{}; ///< 상한은 `AdminProtocol::kMaxListCount` 와 같다
        PROPERTY( MaxCount = AdminProtocol::kMaxLiveEventCount )
        vector<AdminLiveEventView> _listLiveEvent{}; ///< ListLiveEvents 의 결과이다. 상한은 `AdminProtocol::kMaxLiveEventCount` 와 같고 다음 쪽은 `_nextCursor`
        PROPERTY( MaxCount = AdminProtocol::kMaxReportListCount )
        vector<ServiceReport> _listReport{}; ///< ListReports 의 결과이며 ResolveReport 는 닫힌 신고 하나이다. 상한은 `AdminProtocol::kMaxReportListCount` 와 같다
        PROPERTY( MaxCount = AdminProtocol::kMaxRollbackCount )
        vector<AdminRollbackLine> _listRollback{}; ///< PreviewRollback · ApplyRollback 의 대상이다. 다음 쪽은 `_nextCursor`
        PROPERTY()
        uint64 _previewDigest{ 0 }; ///< 이 쪽의 대상 요약
        PROPERTY()
        ServiceSanctionState _sanction{};
        PROPERTY()
        AccountIdentity _identity{};
        PROPERTY( MaxCount = OnlineLimit::kMaxKeySize )
        string _nextCursor{};
        PROPERTY()
        AccountID _targetAccountID{ kInvalidAccountID }; ///< 요청이 가리킨 계정(`AdminRequest::_accountID`)이다. 답이 늦거나 섞여 와도 어느 계정의 명령인지 답이 안다
        PROPERTY()
        int32 _processedCount{ 0 }; ///< BulkMail 에서 이번에 새로 보낸 수이다
        PROPERTY()
        AdminRole _targetRole{ AdminRole::None };
        PROPERTY()
        AdminResult _result{ AdminResult::Ok };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bOnline{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bReplayed{ SW_FALSE };
        uint8 _bRevokeSessions{ SW_FALSE }; ///< 서버 안에서만 쓴다. 정지나 영구 정지가 걸렸다는 뜻이며 `PROPERTY` 가 아니어서 와이어에 싣지 않는다
    };

    /** @brief GM 명령을 다르게 다루는 묶음입니다. 메서드 줄에 적습니다(`AdminMethodDesc`). */
    ENUM()
    enum class AdminMethodGroup : uint8
    {
        None = 0,
        Rollback,        ///< 운영 롤백. 필요한 등급은 서버 설정이 정한다(`AdminRoleLimit::getRollbackRole`)
        ServerDirectory, ///< 서버 디렉터리 키트(`IServerDirectoryControl`)가 효과를 쓴다. GM 키트는 등급만 확인하고 넘긴다
        LiveEvent,       ///< 라이브 운영 키트(`ILiveEventControl`)가 처리한다. GM 키트는 등급만 확인하고 넘긴다
        Count,
    };

    /** @brief GM 메서드 줄에 적은 규칙의 값입니다. */
    struct AdminMethodRuleValue
    {
        AdminRole        _requiredRole{ AdminRole::Count }; ///< `Count` 는 줄이 정하지 않는다는 뜻이다(서버 설정이 정하거나 모르는 메서드). 누구도 가질 수 없는 등급이다
        AdminMethodGroup _group{ AdminMethodGroup::None };
    };

    /** @brief GM 메서드의 규칙입니다(`OnlineMethodDesc` 의 `TRule`). */
    template <AdminRole RequiredRole, AdminMethodGroup Group>
    struct AdminMethodRule
    {
        static constexpr AdminMethodRuleValue kValue{ RequiredRole, Group };
    };

    /** @brief GM 메서드 줄 하나입니다. 요청과 응답은 모두 `AdminRequest` · `AdminReply` 이고, 필요한 등급은 꼭 적는다(서버 설정이 정하면 `AdminRole::Count`). */
    template <typename TKey, OnlineMethodFlag Flags, AdminRole RequiredRole, AdminMethodGroup Group = AdminMethodGroup::None>
    using AdminMethodDesc = OnlineMethodDesc<TKey, AdminRequest, AdminReply, Flags, AdminMethodRule<RequiredRole, Group>>;

    /** @brief 제재 종류마다 그 제재를 걸거나 풀 수 있는 가장 낮은 등급입니다. 서버는 키트 설정에서 채웁니다. */
    using AdminSanctionRoleTable = EnumArray<ServiceSanctionType, AdminRole>;
    /** @brief 범위 제재 종류마다 그 제재를 걸거나 풀 수 있는 가장 낮은 등급입니다. */
    using AdminScopedRoleTable = EnumArray<ServiceScopedSanctionType, AdminRole>;

    /**
     * @struct AdminProtocol
     * @brief GM 명령의 메시지 타입 목록, 등록 항목, 상한, 등급 테이블입니다. 본문은 스키마 결합형이며 `MessageTypes::write` · `read` 로만 쓰고 읽습니다.
     */
    struct SW_KIT_API AdminProtocol
    {
        static constexpr uint16 kMethodRange = 0x0600; ///< 메서드 · 알림 번호의 영역(와이어 값, 키트마다 다르다)

        using Table        = OnlineProtocolTable<AdminProtocol, kMethodRange,
                                                 OnlineMethodList<
                                                     AdminMethodDesc<struct AdminLookupAccountMethod, OnlineMethodFlag::ReadOnly, AdminRole::Viewer>,
                                                     AdminMethodDesc<struct AdminAdjustAssetMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Operator>,
                                                     // 등급은 제재 종류마다 다르다(`AdminSanctionRoleTable`)
                                                     AdminMethodDesc<struct AdminSetSanctionMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Count>,
                                                     AdminMethodDesc<struct AdminSendMailMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Operator>,
                                                     AdminMethodDesc<struct AdminBulkMailMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Super>,
                                                     AdminMethodDesc<struct AdminCreateCampaignMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Super>,
                                                     AdminMethodDesc<struct AdminListAuditMethod, OnlineMethodFlag::ReadOnly, AdminRole::Viewer>,
                                                     AdminMethodDesc<struct AdminSetRoleMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Super>,
                                                     // 신고 목록(`_reportStatus` 가 Open 이면 열린 것, 아니면 닫힌 것)을 최근 것부터
                                                     AdminMethodDesc<struct AdminListReportsMethod, OnlineMethodFlag::ReadOnly, AdminRole::Viewer>,
                                                     // 열린 신고 `_reportKey` 를 `_reportStatus` 로 닫는다. 메모가 처리 메모다
                                                     AdminMethodDesc<struct AdminResolveReportMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Support>,
                                                     // 점검 창 `_scope` 를 건다(`_messageKey`, `_start`, `_end`, 허용 계정 `_listAccountID`)
                                                     AdminMethodDesc<struct AdminSetMaintenanceMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Operator, AdminMethodGroup::ServerDirectory>,
                                                     // 점검 창 `_scope` 를 푼다
                                                     AdminMethodDesc<struct AdminClearMaintenanceMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Operator, AdminMethodGroup::ServerDirectory>,
                                                     // 공지 `_announcementID` 를 게시한다(`_body`, `_start`, `_end`, `_priority`, `_bLiteralText`)
                                                     AdminMethodDesc<struct AdminPostAnnouncementMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Operator, AdminMethodGroup::ServerDirectory>,
                                                     // 공지 `_announcementID` 를 삭제한다
                                                     AdminMethodDesc<struct AdminRemoveAnnouncementMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Operator, AdminMethodGroup::ServerDirectory>,
                                                     // 라이브 이벤트 정의를 JSON 글로 돌려준다(`_listLiveEvent`, 다음 쪽은 `_cursor`)
                                                     AdminMethodDesc<struct AdminListLiveEventsMethod, OnlineMethodFlag::ReadOnly, AdminRole::Viewer, AdminMethodGroup::LiveEvent>,
                                                     // `_eventJSON` 정의 하나를 올리거나 덮어쓴다
                                                     AdminMethodDesc<struct AdminSetLiveEventMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Operator, AdminMethodGroup::LiveEvent>,
                                                     // 이벤트 `_eventID` 를 지운다
                                                     AdminMethodDesc<struct AdminRemoveLiveEventMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Operator, AdminMethodGroup::LiveEvent>,
                                                     // 계정 `_accountID` 를 채널 `_channelNumber` 운영자로 지정 · 해제한다(Super)
                                                     AdminMethodDesc<struct AdminSetChannelOperatorMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Super>,
                                                     // `_accountID` 의 [`_start`, `_end`) 분개 가운데 `_assetID`(비면 모두)에 닿는 것을 최근 것부터 보여 준다
                                                     AdminMethodDesc<struct AdminPreviewRollbackMethod, OnlineMethodFlag::ReadOnly, AdminRole::Count, AdminMethodGroup::Rollback>,
                                                     // 미리 본 쪽(`_cursor`, `_previewDigest`)을 거꾸로 적는다
                                                     AdminMethodDesc<struct AdminApplyRollbackMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Count, AdminMethodGroup::Rollback>,
                                                     // 사용자 제작 콘텐츠 `_contentKey` 를 내린다. 필요한 등급은 서버 설정이 정한다(`AdminRoleLimit::getContentTakeDownRole`)
                                                     AdminMethodDesc<struct AdminTakeDownContentMethod, OnlineMethodFlag::RequiresIdempotencyKey, AdminRole::Count>>,
                                                 OnlinePushList<>>;
        using MessageTypes = Table::MessageTypes;
        using ResultName   = AdminResult;

        /** @brief 번호가 @p method 인 줄에 적은 묶음입니다. 모르는 메서드는 `None` 입니다. */
        static constexpr AdminMethodGroup getMethodGroup( uint16 method ) { return Table::getRuleOf( method, AdminMethodRuleValue{} )._group; }
        /** @brief 다른 키트에 넘기는 명령이면 true 입니다(저장소 작업은 등급과 형식만 확인한다). */
        static constexpr bool isForwardedMethod( uint16 method ) { return getMethodGroup( method ) == AdminMethodGroup::ServerDirectory || getMethodGroup( method ) == AdminMethodGroup::LiveEvent; }

        static const OnlineProtocolEntry kOnlineEntry; ///< 온라인 스키마 해시에 섞이는 이 키트의 등록 항목. 정의가 `.cpp` 에 있어 모듈이 오를 때 등록된다
        static constexpr int32           kMaxBulkCount       = 12;
        static constexpr int32           kMaxMemoSize        = 1024;
        static constexpr int32           kMaxLookupCount     = 10;
        static constexpr int32           kMaxListCount       = 100;
        static constexpr int32           kMaxReportListCount = 10; ///< 신고 하나가 문맥 줄 20 개를 담아 커서 한 번에 열 개까지만 싣는다
        static constexpr int32           kMaxEventJSONSize   = 8192;
        static constexpr int32           kMaxLiveEventCount  = 64;
        static constexpr int32           kMaxTextSize        = 256; ///< 표시 이름 조회 문구의 상한이다. 감사 대상 · 제재 사유는 제 형식의 상수(`ServiceAuditEntry` · `ServiceSanctionState`)를 따른다
        static constexpr int32           kMaxMessageKeySize  = 64;
        static constexpr int32           kMaxEventIDSize     = 48;
        static constexpr int32           kMaxRollbackCount   = 10; ///< 롤백 한 쪽의 분개 수. 분개마다 다리 16 개까지 싣는다

        /** @brief 명령에 필요한 등급(메서드 줄에 적은 값)을 반환합니다. 모르는 메서드와 등급을 서버 설정이 정하는 메서드(제재 · 롤백 · 콘텐츠 내리기)는 `Count` 이며 누구도 가질 수 없는 등급입니다. */
        static constexpr AdminRole getRequiredRole( uint16 method ) { return Table::getRuleOf( method, AdminMethodRuleValue{} )._requiredRole; }
        /** @brief `getRequiredRole` 에 제재를 더한 판입니다. 제재는 @p table 의 종류별 등급이고, 표에 없는 종류는 Super 입니다(형식 검사가 뒤에서 거절한다). */
        static AdminRole getRequiredRole( uint16 method, ServiceSanctionType sanctionType, const AdminSanctionRoleTable& table );
        /** @brief 등급 @p role 이 등급 @p required 인 명령을 쓸 수 있으면 true 입니다. 모르는 명령(`Count`)은 누구도 쓸 수 없습니다. 서버와 메모리 제공자가 같이 씁니다. */
        static bool isRoleAllowed( AdminRole role, AdminRole required ) { return required < AdminRole::Count && role >= required; }
        /** @brief 상태를 바꾸는 명령의 메모(처리 근거)로 받을 수 있으면 true 입니다(비지 않고 `kMaxMemoSize` 이하). */
        static bool isMemoValid( string_view memo ) { return memo.empty() == false && memo.size() <= static_cast<size_t>( kMaxMemoSize ); }

        /** @brief 감사 기록에 남는 등급 이름(`ENUMERATOR( Text )`)입니다. 등급이 아닌 값(`Count` 부터)은 `"unknown"` 입니다. */
        static const utf8* toString( AdminRole role );
    };
} // namespace sw

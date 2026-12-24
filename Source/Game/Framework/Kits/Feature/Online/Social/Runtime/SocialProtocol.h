/**
 * @file SocialProtocol.h
 * @brief 친구 키트의 와이어 형식입니다. 메서드 번호(영역 `OnlineMethodRange::kSocial`), 요청과 응답, 알림, 서버 버스 본문의 형식을 정의합니다.
 * @details - 요청, 응답, 알림은 `REFLECT` 구조체 하나씩이고 본문은 스키마 결합형이다. 바이트 배치는 `PROPERTY` 선언 순서와 키가 정한다.
 *            응답은 메서드마다 따로이다. 업무 결과(`_result`)는 도메인 값만이고, 범위 밖 값 · 로그인 없음 · 저장소 장애 · 경합은 공통 범주(`OnlineError`)로 온다.
 *          - 요청은 메서드마다 쓰는 칸만 가진 형식이다. 알림은 `Notification` 하나에 종류를 붙여 보낸다.
 *          - 길드 채팅 채널은 게임 조립 단계가 길드 이벤트(`GuildEvent`)로 채팅 키트에 연결한다. 키트끼리는 서로 모른다.
 *          - 이름으로 친구 신청(`RequestFriendByName`)은 정식 계정만 찾는다(계정 이름 인덱스). 게스트가 만든 이름은 고유하지 않으므로 계정 id 로 신청한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialTypes.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 소셜 메서드 이름입니다. 열거자 순서가 와이어 번호(`OnlineMethodTable`)입니다. 새 메서드는 `Count` 앞에만 더합니다. */
    ENUM()
    enum class SocialMethodName : uint8
    {
        RequestFriend,
        RequestFriendByName,
        RespondFriend,
        RemoveFriend,
        Block,
        Unblock,
        ListLinks,
        SetPresence,
        FriendPresence,
        GuildCreate,
        GuildInvite,
        GuildAccept,
        GuildLeave,
        GuildKick,
        GuildSetRole,
        GuildSetAnnouncement,
        GuildGet,
        GuildDeposit,
        GuildWithdraw,
        GuildStorage,
        GuildSetJoinPolicy,
        GuildApply,
        GuildApplications,
        GuildApprove,
        GuildReject,
        GuildGrantWithdrawal,
        GuildRevokeWithdrawal,
        GuildBrowse,
        GuildActivity,
        GuildCheckIn,
        GuildDonate,
        GuildActivateBuff,
        GuildClaimBase,
        GuildInviteByName,
        Count,
    };

    /** @brief 소셜 알림 이름입니다. 열거자 순서가 와이어 번호(`OnlineMethodTable`)입니다. 새 알림은 `Count` 앞에만 더합니다. */
    ENUM()
    enum class SocialPushName : uint8
    {
        Notification,
        Count,
    };
} // namespace sw

namespace sw
{
    /** @brief 계정 하나를 가리키는 요청입니다(친구 신청 · 지우기 · 차단, 길드 초대 · 내보내기 · 신청 처리). */
    REFLECT()
    struct SocialAccountRequest
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _otherID{ kInvalidAccountID };
    };

    /** @brief 글 하나를 받는 요청입니다(이름으로 친구 신청 · 길드 초대, 길드 만들기, 길드 공지). 글마다의 상한은 로직이 검사합니다. */
    REFLECT()
    struct SocialTextRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxAnnouncementSize )
        string _text{}; ///< 상한은 가장 긴 공지(`GuildLimit::kMaxAnnouncementSize`)와 같다
    };

    /** @brief 친구 신청 응답(`RespondFriend`)의 요청입니다. */
    REFLECT()
    struct SocialRespondRequest
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _otherID{ kInvalidAccountID };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bAccept{ SW_FALSE };
    };

    /** @brief 접속 상태(`SetPresence`)의 요청입니다. */
    REFLECT()
    struct SocialPresenceRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxAnnouncementSize )
        string _text{}; ///< 활동 문구이다. 상한은 로직이 검사한다
        PROPERTY()
        SocialPresenceStatus _status{ SocialPresenceStatus::Offline };
    };

    /** @brief 길드 하나를 가리키는 요청입니다(초대 수락, 가입 신청). */
    REFLECT()
    struct GuildIDRequest
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _guildID{ 0 };
    };

    /** @brief 역할 바꾸기(`GuildSetRole`)의 요청입니다. */
    REFLECT()
    struct GuildRoleRequest
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _otherID{ kInvalidAccountID };
        PROPERTY()
        GuildRole _role{ GuildRole::Member };
    };

    /** @brief 길드 창고 이동(`GuildDeposit` · `GuildWithdraw`)의 요청입니다. */
    REFLECT()
    struct GuildAssetRequest
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerAssetID _assetID{}; ///< 규칙 밖 글은 와이어 읽기가 거절한다(`LedgerAssetID::validateRead`)
        PROPERTY()
        int64 _amount{ 0 }; ///< 1 이상
        PROPERTY()
        AccountID _depositorID{ kInvalidAccountID }; ///< 꺼내기만 쓴다. 이전 불가 자산이면 꺼낼 몫의 주인, 공용 창고 자산이면 `kInvalidAccountID`. 맡기기는 비워 둔다(몫 주인은 서버가 정한다)
    };

    /** @brief 길드 창고 꺼내기 허용(`GuildGrantWithdrawal` · `GuildRevokeWithdrawal`)의 요청입니다. 맡긴 사람이 자기 몫(이전 불가 자산)에 대해 보냅니다. */
    REFLECT()
    struct GuildWithdrawalGrantRequest
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _otherID{ kInvalidAccountID }; ///< 허용을 받는 멤버이다
        PROPERTY()
        LedgerAssetID _assetID{}; ///< 규칙 밖 글은 와이어 읽기가 거절한다(`LedgerAssetID::validateRead`)
        PROPERTY()
        int64 _amount{ 0 }; ///< 부여의 한도(1 이상, 덮어쓴다). 회수는 보지 않는다
    };

    /** @brief 공개 길드 켜고 끄기(`GuildSetJoinPolicy`)의 요청입니다. */
    REFLECT()
    struct GuildJoinPolicyRequest
    {
        REFLECT_BODY();
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bOpen{ SW_FALSE };
    };

    /** @brief 납품(`GuildDonate`)의 요청입니다. 재화 종류는 서버 설정이 정합니다. */
    REFLECT()
    struct GuildDonateRequest
    {
        REFLECT_BODY();
        PROPERTY()
        int64 _amount{ 0 }; ///< 1 이상
    };

    /** @brief 정의 하나(버프 · 거점)를 가리키는 요청입니다. */
    REFLECT()
    struct GuildNamedRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxIDSize )
        string _id{};
    };
} // namespace sw

namespace sw
{
    /** @brief 길드 활동의 응답입니다(조회 · 출석 · 납품 · 버프 · 거점). 거절이면 `_activity` 는 비어 있습니다. */
    REFLECT()
    struct GuildActivityReply
    {
        REFLECT_BODY();
        PROPERTY()
        GuildActivityInfo _activity{};
        PROPERTY()
        SocialResult _result{ SocialResult::Ok };
    };

    /** @brief 가입할 길드 목록(`GuildBrowse`)의 응답입니다. */
    REFLECT()
    struct GuildBrowseReply
    {
        REFLECT_BODY();
        PROPERTY()
        GuildBrowseInfo _browse{};
        PROPERTY()
        SocialResult _result{ SocialResult::Ok };
    };

    /** @brief 결과만 있는 응답입니다(접속 상태 쓰기 · 길드 초대 · 수락 · 탈퇴 · 추방 · 역할 · 공지 · 가입 방식 · 신청 · 승인 · 거절). */
    REFLECT()
    struct SocialResultReply
    {
        REFLECT_BODY();
        PROPERTY()
        SocialResult _result{ SocialResult::Ok };
    };

    /** @brief 관계를 바꾼 응답입니다(신청 · 응답 · 지우기 · 막기 · 풀기). */
    REFLECT()
    struct SocialLinkReply
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _otherID{ kInvalidAccountID }; ///< 관계를 바꾼 상대이다. 이름으로 찾았으면 찾은 계정이다
        PROPERTY()
        SocialResult _result{ SocialResult::Ok };
    };

    /** @brief 관계 목록(`ListLinks`)의 응답입니다. */
    REFLECT()
    struct SocialLinksReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = SocialLimit::kMaxLinkPage )
        vector<SocialLink> _listLink{}; ///< 상한은 `SocialLimit::kMaxLinkPage` 와 같다
    };

    /** @brief 친구 접속 상태(`FriendPresence`)의 응답입니다. */
    REFLECT()
    struct SocialPresenceReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = SocialLimit::kMaxFriend )
        vector<SocialPresence> _listPresence{}; ///< 상한은 `SocialLimit::kMaxFriend` 와 같다
    };

    /** @brief 길드 정보의 응답입니다(`GuildCreate` 는 id 와 이름, `GuildGet` 은 전체 정보). */
    REFLECT()
    struct GuildInfoReply
    {
        REFLECT_BODY();
        PROPERTY()
        GuildInfo _guild{};
        PROPERTY()
        SocialResult _result{ SocialResult::Ok };
    };

    /** @brief 길드 창고의 응답입니다(`GuildStorage` 는 창고 한 쪽, `GuildDeposit` · `GuildWithdraw` 는 옮긴 자산의 창고 잔액 하나). */
    REFLECT()
    struct GuildStorageReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxStoragePage )
        vector<GuildStorageItem> _listStorage{}; ///< 상한은 `GuildLimit::kMaxStoragePage` 와 같다
        PROPERTY()
        GuildStorageCursor _nextCursor{}; ///< 쪽이 가득 찼으면 다음 요청의 `_cursor` 이다. 비면(`isEnd`) 더 없다
        PROPERTY( MaxCount = GuildLimit::kMaxStorageGrant )
        vector<GuildStorageGrant> _listGrant{}; ///< 내가 준 꺼내기 허용. 목록의 첫 쪽에만 싣는다
        PROPERTY()
        SocialResult _result{ SocialResult::Ok };
    };

    /** @brief 길드 창고 한 쪽(`GuildStorage`)의 요청입니다. 쪽 크기가 `GuildLimit::kMaxStoragePage` 보다 크면 서버가 그 값으로 자른다. */
    REFLECT()
    struct GuildStoragePageRequest
    {
        REFLECT_BODY();
        PROPERTY()
        GuildStorageCursor _cursor{}; ///< 앞 응답의 `_nextCursor` 이다. 처음에는 빈 커서다
        PROPERTY( Min = 1 )
        int32 _maxCount{ GuildLimit::kMaxStoragePage }; ///< 위 끝은 두지 않는다 — 서버가 상한으로 자른다
    };

    /** @brief 가입 신청 목록(`GuildApplications`)의 응답입니다. */
    REFLECT()
    struct GuildApplicationsReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxApplication )
        vector<GuildApplication> _listApplication{}; ///< 상한은 `GuildLimit::kMaxApplication` 와 같다
        PROPERTY()
        SocialResult _result{ SocialResult::Ok };
    };
} // namespace sw

namespace sw
{
    /** @brief 서버 버스 `SocialBus::kLinksTopic` 의 본문입니다. 관계가 바뀐 두 사람이며, 받은 서버는 그 계정이 자기에게 있으면 관계를 다시 읽습니다. 버스에만 쓰므로 `MessageTypes` 에 없습니다(A). */
    REFLECT()
    struct SW_KIT_API SocialLinkChanged
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 의미 버전
        PROPERTY()
        AccountID _firstID{ kInvalidAccountID };
        PROPERTY()
        AccountID _secondID{ kInvalidAccountID };
    };
} // namespace sw

namespace sw
{
    /** @brief Social 메서드 표입니다. 번호는 열거자 순서에서 나오고, 요청 · 응답의 짝과 호출 규칙은 서술자가 정합니다. */
    struct SocialMethod : OnlineMethodTable<SocialMethodName, OnlineMethodRange::kSocial, SocialPushName>
    {
        using RequestFriend         = Method<MethodName::RequestFriend, SocialAccountRequest, SocialLinkReply, OnlineMethodFlag::RequiresIdempotencyKey>;
        using RequestFriendByName   = Method<MethodName::RequestFriendByName, SocialTextRequest, SocialLinkReply, OnlineMethodFlag::RequiresIdempotencyKey>; ///< 상대의 표시 이름(정식 계정)을 받으며 응답의 `_otherID` 에 찾은 계정이 들어간다
        using RespondFriend         = Method<MethodName::RespondFriend, SocialRespondRequest, SocialLinkReply, OnlineMethodFlag::RequiresIdempotencyKey>;
        using RemoveFriend          = Method<MethodName::RemoveFriend, SocialAccountRequest, SocialLinkReply, OnlineMethodFlag::RequiresIdempotencyKey>; ///< 친구, 보낸 신청, 받은 신청을 지운다
        using Block                 = Method<MethodName::Block, SocialAccountRequest, SocialLinkReply, OnlineMethodFlag::RequiresIdempotencyKey>;
        using Unblock               = Method<MethodName::Unblock, SocialAccountRequest, SocialLinkReply, OnlineMethodFlag::RequiresIdempotencyKey>;
        using ListLinks             = Method<MethodName::ListLinks, OnlineNoBody, SocialLinksReply, OnlineMethodFlag::ReadOnly>; ///< 관계 목록을 돌려주며 이 서버의 메모리에도 로드한다
        using SetPresence           = Method<MethodName::SetPresence, SocialPresenceRequest, SocialResultReply, OnlineMethodFlag::IdempotentSet>;
        using FriendPresence        = Method<MethodName::FriendPresence, OnlineNoBody, SocialPresenceReply, OnlineMethodFlag::ReadOnly>;                  ///< 친구들의 접속 상태를 돌려준다
        using GuildCreate           = Method<MethodName::GuildCreate, SocialTextRequest, GuildInfoReply, OnlineMethodFlag::RequiresIdempotencyKey>;       ///< 이름을 받아 길드(id 와 이름)를 돌려준다
        using GuildInvite           = Method<MethodName::GuildInvite, SocialAccountRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>; ///< 모집 역할 이상(설정)
        using GuildAccept           = Method<MethodName::GuildAccept, GuildIDRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>;
        using GuildLeave            = Method<MethodName::GuildLeave, OnlineNoBody, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>;
        using GuildKick             = Method<MethodName::GuildKick, SocialAccountRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>;                    ///< 더 높은 역할만 부를 수 있다
        using GuildSetRole          = Method<MethodName::GuildSetRole, GuildRoleRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>;                     ///< 길드장만 부를 수 있다. 역할이 Master 이면 길드장을 넘기는 것이다
        using GuildSetAnnouncement  = Method<MethodName::GuildSetAnnouncement, SocialTextRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>;            ///< 공지 역할 이상(설정)
        using GuildGet              = Method<MethodName::GuildGet, OnlineNoBody, GuildInfoReply, OnlineMethodFlag::ReadOnly>;                                              ///< 내 길드를 멤버 목록까지 돌려준다
        using GuildDeposit          = Method<MethodName::GuildDeposit, GuildAssetRequest, GuildStorageReply, OnlineMethodFlag::RequiresIdempotencyKey>;                    ///< 내 계정에서 길드 창고로 옮긴다
        using GuildWithdraw         = Method<MethodName::GuildWithdraw, GuildAssetRequest, GuildStorageReply, OnlineMethodFlag::RequiresIdempotencyKey>;                   ///< 길드 창고에서 내 계정으로 옮긴다. 공용 창고는 설정의 최소 역할 이상, 맡긴 사람별 몫은 본인이나 허용을 받은 멤버
        using GuildStorage          = Method<MethodName::GuildStorage, GuildStoragePageRequest, GuildStorageReply, OnlineMethodFlag::ReadOnly>;                            ///< 길드 창고의 잔액 목록 한 쪽을 돌려준다
        using GuildSetJoinPolicy    = Method<MethodName::GuildSetJoinPolicy, GuildJoinPolicyRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>;         ///< 모집 역할 이상
        using GuildApply            = Method<MethodName::GuildApply, GuildIDRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>;                         ///< 공개 길드에 가입 신청을 낸다. 다시 내면 기한이 늘어난다
        using GuildApplications     = Method<MethodName::GuildApplications, OnlineNoBody, GuildApplicationsReply, OnlineMethodFlag::ReadOnly>;                             ///< 내 길드의 살아 있는 신청 목록이다. 모집 역할 이상
        using GuildApprove          = Method<MethodName::GuildApprove, SocialAccountRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>;                 ///< 신청한 계정을 받아들인다. 모집 역할 이상
        using GuildReject           = Method<MethodName::GuildReject, SocialAccountRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>;                  ///< 신청한 계정의 신청을 지운다. 모집 역할 이상
        using GuildGrantWithdrawal  = Method<MethodName::GuildGrantWithdrawal, GuildWithdrawalGrantRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>;  ///< 내 몫을 다른 멤버가 한도까지 꺼내도록 허용한다
        using GuildRevokeWithdrawal = Method<MethodName::GuildRevokeWithdrawal, GuildWithdrawalGrantRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>; ///< 내가 준 꺼내기 허용을 거둔다
        using GuildBrowse           = Method<MethodName::GuildBrowse, OnlineNoBody, GuildBrowseReply, OnlineMethodFlag::ReadOnly>;                                         ///< 공개 길드와 받은 초대
        using GuildActivity         = Method<MethodName::GuildActivity, OnlineNoBody, GuildActivityReply, OnlineMethodFlag::ReadOnly>;                                     ///< 내 길드의 자금 · 퀘스트 · 버프 · 거점
        using GuildCheckIn          = Method<MethodName::GuildCheckIn, OnlineNoBody, GuildActivityReply, OnlineMethodFlag::RequiresIdempotencyKey>;                        ///< 하루 한 번
        using GuildDonate           = Method<MethodName::GuildDonate, GuildDonateRequest, GuildActivityReply, OnlineMethodFlag::RequiresIdempotencyKey>;                   ///< 재화를 태우고 길드 경험치 · 자금 · 전쟁 점수를 올린다
        using GuildActivateBuff     = Method<MethodName::GuildActivateBuff, GuildNamedRequest, GuildActivityReply, OnlineMethodFlag::RequiresIdempotencyKey>;              ///< 설정의 최소 역할 이상
        using GuildClaimBase        = Method<MethodName::GuildClaimBase, GuildNamedRequest, GuildActivityReply, OnlineMethodFlag::RequiresIdempotencyKey>;                 ///< 빈 거점은 점령, 남의 거점은 선전포고. 설정의 최소 역할 이상
        using GuildInviteByName     = Method<MethodName::GuildInviteByName, SocialTextRequest, SocialResultReply, OnlineMethodFlag::RequiresIdempotencyKey>;               ///< 표시 이름(정식 계정)으로 초대한다. `GuildInvite` 와 같은 판정이다
        using Notification          = Push<PushName::Notification, SocialNotification>;                                                                                    ///< 알림 하나이다
    };
} // namespace sw

namespace sw
{
    /**
     * @struct SocialProtocol
     * @brief 친구 키트의 메시지 타입 목록과 등록 항목입니다. 본문은 스키마 결합형이며 `MessageTypes::write` · `read` 로만 쓰고 읽습니다.
     * @details 알림 본문은 `SocialNotification`, 서버 버스 본문은 `SocialPresence` · `SocialLinkChanged` 입니다.
     */
    struct SW_KIT_API SocialProtocol
    {
        using Table        = OnlineProtocolTable<SocialMethod, OnlineMethodList<SocialMethod::RequestFriend, SocialMethod::RequestFriendByName, SocialMethod::RespondFriend, SocialMethod::RemoveFriend, SocialMethod::Block, SocialMethod::Unblock, SocialMethod::ListLinks, SocialMethod::SetPresence, SocialMethod::FriendPresence, SocialMethod::GuildCreate, SocialMethod::GuildInvite, SocialMethod::GuildAccept, SocialMethod::GuildLeave, SocialMethod::GuildKick, SocialMethod::GuildSetRole, SocialMethod::GuildSetAnnouncement, SocialMethod::GuildGet, SocialMethod::GuildDeposit, SocialMethod::GuildWithdraw, SocialMethod::GuildStorage, SocialMethod::GuildSetJoinPolicy, SocialMethod::GuildApply, SocialMethod::GuildApplications, SocialMethod::GuildApprove, SocialMethod::GuildReject, SocialMethod::GuildGrantWithdrawal, SocialMethod::GuildRevokeWithdrawal, SocialMethod::GuildBrowse, SocialMethod::GuildActivity, SocialMethod::GuildCheckIn, SocialMethod::GuildDonate, SocialMethod::GuildActivateBuff, SocialMethod::GuildClaimBase, SocialMethod::GuildInviteByName>, OnlinePushList<SocialMethod::Notification>>;
        using MessageTypes = Table::MessageTypes;
        using ResultName   = SocialResult;

        static const OnlineProtocolEntry kOnlineEntry; ///< 온라인 스키마 해시에 섞이는 이 키트의 등록 항목. 정의가 `.cpp` 에 있어 모듈이 오를 때 등록된다
    };
} // namespace sw

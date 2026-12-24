/**
 * @file SocialTypes.h
 * @brief 친구 키트의 타입입니다. 결과, 관계 상태, 관계 한 줄, 접속 상태, 알림 종류, 상한, 길드(역할, 멤버, 정보, 상한)를 정의합니다.
 * @details 관계에는 방향이 있다. "나에서 상대로" 가는 한 줄이 상태를 가지며, 상태는 친구, 보낸 신청, 받은 신청, 내가 막음 중 하나이다. 친구는 양쪽 줄이 모두 친구인 경우이다.
 *          접속 상태는 친구에게 보이는 "상태와 짧은 활동 문구"이다. Steam Rich Presence 와 EOS Presence 에 해당한다.
 *          계정이 어느 서버에 접속해 있는지(`AccountPresence`)와는 별개이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 친구 키트의 업무 결과입니다. 응답 본문의 첫 값입니다. 와이어 값이므로 새 값은 끝에만 추가합니다. */
    ENUM()
    enum class SocialResult : uint8
    {
        Ok = 0,
        AlreadyFriend,
        AlreadyRequested,
        FriendLimit,
        PendingLimit, ///< 내가 보낸 신청이나 상대가 받은 신청이 가득 찼다
        BlockLimit,
        YouBlocked, ///< 내가 막은 상대이다
        GuildNameTaken,
        AlreadyInGuild,
        NotInGuild,
        NotAllowed, ///< 길드 역할이 부족하다
        GuildFull,
        InviteExpired,
        StorageNotEmpty, ///< 길드 창고에 남은 것이 있어 길드를 해산할 수 없다(먼저 꺼낸다)
        GuildClosed,     ///< 가입 신청을 받지 않는 길드이다
        StorageLimit,    ///< 길드 창고 — 맡긴 사람별 몫의 자산 종류(`GuildLimit::kMaxDepositorAsset`)나 그가 준 꺼내기 허용 수(`kMaxStorageGrant`)가 상한이다
        DailyLimit,      ///< 오늘 납품 상한을 넘는다
        AlreadyCheckedIn,
        NotEnoughGuildFunds,
        GuildLevelTooLow,
        BuffActive,       ///< 그 버프가 이미 켜져 있다
        BuffLimit,        ///< 동시에 켤 수 있는 버프 수다
        AlreadyHoldsBase, ///< 길드는 거점을 단계(`GuildBaseTier`)마다 하나만 갖거나 노린다
        BaseProtected,    ///< 전쟁 직후 보호 기간이다
        WarInProgress,    ///< 그 거점은 이미 전쟁 중이다
        NodeRequired,     ///< 성은 거점(Node)을 가진 길드만 노린다
        Count
    };

    /**
     * @brief 친구 · 길드 결과입니다. 업무 결과(`SocialResult`) 또는 공통 범주(`OnlineError`)입니다.
     * @details 그런 관계 · 신청 · 계정 · 길드가 없으면 `kNotFound`, 길드 창고의 잔액이 모자라면(맡기는 계정 · 꺼낼 창고) `kInsufficientFunds`,
     *          꺼내면 계정 잔액 상한을 넘으면 `kCapExceeded` 이다. 자기 자신 · 0 · 규칙 밖 값은 `kInvalidRequest`, 저장소 · 캐시 장애는 `kUnavailable`, 다시 해도 경합이면 `kBusy`, 로그인 없음은 `kUnauthenticated` 이다.
     */
    using SocialServiceResult = OnlineServiceResult<SocialResult>;
} // namespace sw

namespace sw
{
    /** @brief "나에서 상대로" 가는 한 줄의 상태입니다. 와이어와 레코드에 쓰는 값입니다. */
    ENUM()
    enum class SocialLinkState : uint8
    {
        None = 0,
        Friend,
        Outgoing, ///< 내가 신청했다
        Incoming, ///< 신청을 받았다
        Blocked,  ///< 내가 막았다
        Count
    };
} // namespace sw

namespace sw
{
    /** @brief 관계 한 줄입니다. 응답(`SocialLinksReply`)에 스키마 결합형으로 실립니다. */
    REFLECT()
    struct SocialLink
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _otherID{ kInvalidAccountID };
        PROPERTY( Name = "_sinceMs" )
        UnixMilliseconds _since{};
        PROPERTY()
        SocialLinkState _state{ SocialLinkState::None };
    };
} // namespace sw

namespace sw
{
    /** @brief 접속 상태입니다. 와이어 값입니다. */
    ENUM()
    enum class SocialPresenceStatus : uint8
    {
        Offline ENUMERATOR( DisplayName = "offline" ) = 0,
        Online  ENUMERATOR( DisplayName = "online" ),
        Away    ENUMERATOR( DisplayName = "away" ),
        Busy    ENUMERATOR( DisplayName = "busy" ),
        InGame  ENUMERATOR( DisplayName = "in game" ),
        Count
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 한 계정의 접속 상태입니다. 친구에게 보이는 값입니다.
     * @details 응답과 알림에는 스키마 결합형으로, 서버 버스(`SocialBus::kPresenceTopic`)에는 자기 기술형으로 실립니다.
     *          캐시 값(시한 있는 접속 상태)은 배포 중에 다른 빌드의 서버가 읽을 수 있으므로 자기 기술형(A, `CacheRecordTable<SocialPresence>`)입니다.
     */
    REFLECT()
    struct SW_KIT_API SocialPresence
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< 서버 버스(`SocialBus::kPresenceTopic`)의 의미 버전. 캐시 레코드의 판과 따로다
        PROPERTY( MaxCount = SocialLimit::kMaxActivitySize )
        string _activity{}; ///< 활동 문구이다(예: "던전 3층"). 상한은 `SocialLimit::kMaxActivitySize` 와 같다
        PROPERTY()
        AccountID _accountID{ kInvalidAccountID };
        PROPERTY()
        SocialPresenceStatus _status{ SocialPresenceStatus::Offline };
    };
} // namespace sw

namespace sw
{
    /** @brief 알림 종류입니다. 와이어 값이므로 새 값은 끝에만 추가합니다. */
    ENUM()
    enum class SocialNotificationKind : uint8
    {
        FriendRequested = 0, ///< 받은 신청이다. 상대는 신청한 사람이다
        FriendAdded,         ///< 친구가 되었다
        FriendRemoved,
        PresenceChanged, ///< 친구의 접속 상태가 바뀌었다
        GuildInvited,    ///< 길드 초대이다. 상대는 초대한 사람이고 길드는 `_guildID` 이다
        GuildChanged,    ///< 멤버, 역할, 공지가 바뀌었다. 다시 조회해야 하며, 내보내졌다면 조회 결과가 NotInGuild 이다
        Count
    };
} // namespace sw

namespace sw
{
    /** @brief 알림 하나입니다. 알림(`SocialMethod::Notification`)의 본문입니다. 받는 사람(`_recipientID`)은 `PROPERTY` 가 아니어서 와이어에 싣지 않으며, 서버가 고른 연결로 전달됩니다. */
    REFLECT()
    struct SW_KIT_API SocialNotification
    {
        REFLECT_BODY();
        static constexpr uint32 kBusVersion = 0; ///< push 중계(`OnlinePushRelay`)의 의미 버전
        PROPERTY()
        SocialPresence _presence{}; ///< PresenceChanged
        AccountID      _recipientID{ kInvalidAccountID };
        PROPERTY()
        AccountID _otherID{ kInvalidAccountID };
        PROPERTY()
        uint64 _guildID{ 0 }; ///< 길드 알림의 길드 id 이다
        PROPERTY()
        SocialNotificationKind _kind{ SocialNotificationKind::FriendRequested };
    };
} // namespace sw

namespace sw
{
    /** @brief 상한 값들입니다. 상한은 저장소 트랜잭션이 버전 조건으로 지키므로 경합이 나도 넘지 않습니다. */
    struct SocialLimit
    {
        static constexpr int32 kMaxFriend       = 200;  ///< 와이어 상한(`ListPresence` 응답)이다. 운영 값은 서버 설정 `SocialLinkPolicy::_maxFriend` 가 이 안에서 정한다
        static constexpr int32 kMaxActivitySize = 64;   ///< UTF-8 바이트 수이다
        static constexpr int32 kMaxLinkPage     = 1000; ///< 와이어 상한(`ListLinks` 응답)이다. 서버 설정의 친구 · 받은 신청 · 보낸 신청 · 막음 상한의 합이 이것을 넘으면 기동 오류다
    };
} // namespace sw

namespace sw
{
    /** @brief 길드 역할입니다. 와이어와 레코드에 쓰는 값입니다. */
    ENUM()
    enum class GuildRole : uint8
    {
        Member = 0,
        Officer, ///< 초대, 공지, 멤버 내보내기를 할 수 있다
        Master,  ///< 길드에 하나뿐이다. 역할 바꾸기와 길드장 넘기기를 할 수 있고, 혼자일 때만 떠날 수 있으며 그러면 길드가 해산된다
        Count
    };
} // namespace sw

namespace sw
{
    /** @brief 길드 멤버 하나입니다. */
    REFLECT()
    struct GuildMember
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _accountID{ kInvalidAccountID };
        PROPERTY( Name = "_joinedMs" )
        UnixMilliseconds _joined{};
        PROPERTY()
        GuildRole _role{ GuildRole::Member };
    };
} // namespace sw

namespace sw
{
    /** @brief 길드 정보입니다. 조회는 멤버 목록까지 담고, 만들기 응답은 id 와 이름만 담습니다. 응답(`GuildInfoReply`)에 스키마 결합형으로 실립니다. */
    REFLECT()
    struct GuildInfo
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxMember )
        vector<GuildMember> _listMember{}; ///< 상한은 `GuildLimit::kMaxMember` 와 같다
        PROPERTY( MaxCount = GuildLimit::kMaxNameSize )
        string _name{}; ///< 상한은 `GuildLimit::kMaxNameSize` 와 같다
        PROPERTY( MaxCount = GuildLimit::kMaxAnnouncementSize )
        string _announcement{}; ///< 상한은 `GuildLimit::kMaxAnnouncementSize` 와 같다
        PROPERTY()
        uint64 _guildID{ 0 };
        PROPERTY()
        AccountID _masterID{ kInvalidAccountID };
        PROPERTY( Name = "_createdMs" )
        UnixMilliseconds _created{};
        PROPERTY()
        int32 _memberCount{ 0 };
        PROPERTY()
        int64 _experience{ 0 }; ///< 길드 경험치이다. 서버 시스템(`GuildLogic::addExperience`)만 늘린다
        PROPERTY()
        int32 _level{ 1 }; ///< 경험치와 서버 설정의 레벨 표(`SocialKitConfig::_listGuildLevelExperience`)로 응답할 때 정한다. 저장하지 않는다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bOpenToApply{ SW_FALSE }; ///< 누구나 가입 신청을 낼 수 있는 공개 길드이면 1 이다
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 길드 창고의 자산 하나입니다. 자산 상한은 `LedgerConstant::kMaxAssetIDSize` 와 같은 값입니다.
     * @details 이전 가능 자산은 공용 맡김(`esc/guild/<길드 16진>`)이고 `_depositorID` 가 없다. 이전 불가 자산(유료 재화)은 맡긴 사람별 맡김
     *          (`esc/guild/<길드 16진>.<계정 16진>`)이며 `_depositorID` 가 그 몫의 주인이다 — 맡긴 본인이나 그가 허용한 멤버만 꺼낸다.
     */
    REFLECT()
    struct GuildStorageItem
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerAssetID _assetID{};
        PROPERTY()
        int64 _amount{ 0 };
        PROPERTY()
        AccountID _depositorID{ kInvalidAccountID }; ///< 맡긴 사람별 몫의 주인이다. 공용 창고 자산이면 `kInvalidAccountID`
    };

    /** @brief 내가 준 꺼내기 허용 하나입니다. */
    REFLECT()
    struct GuildStorageGrant
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _otherID{ kInvalidAccountID }; ///< 허용을 받은 멤버
        PROPERTY()
        LedgerAssetID _assetID{};
        PROPERTY()
        int64 _remaining{ 0 }; ///< 남은 한도. 꺼낼 때마다 줄어든다
    };

    /**
     * @struct GuildStorageCursor
     * @brief 길드 창고 목록의 키셋 커서입니다 — 앞 쪽의 마지막 품목(맡긴 사람, 자산)이며 다음 쪽은 그 뒤부터다. 자산이 비면 처음부터(요청) · 끝(응답)이다.
     * @details 품목 순서는 공용 창고(`kInvalidAccountID`)가 먼저, 그다음 맡긴 사람 id 순, 그 안은 자산 id 순이다 — 저장소 키 순서와 같아 쪽 사이에 품목이 늘거나 줄어도
     *          빠짐 · 겹침이 없다(PlayFab `ContinuationToken` · Nakama `cursor` 와 같은 자리).
     */
    REFLECT()
    struct GuildStorageCursor
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerAssetID _assetID{};
        PROPERTY()
        AccountID _depositorID{ kInvalidAccountID };

        [[nodiscard]] bool isEnd() const { return _assetID.isEmpty(); }
    };
} // namespace sw

namespace sw
{
    /** @brief 공개 길드의 가입 신청 하나입니다. 임원 이상이 목록으로 받습니다. */
    REFLECT()
    struct GuildApplication
    {
        REFLECT_BODY();
        PROPERTY()
        AccountID _accountID{ kInvalidAccountID };
        PROPERTY( Name = "_appliedMs" )
        UnixMilliseconds _applied{};
    };
} // namespace sw

namespace sw
{
    /** @brief 길드 버프 · 거점이 주는 효과입니다. 값은 %이며 서버가 적용합니다. */
    ENUM()
    enum class GuildEffect : uint8
    {
        ExperienceBonus = 0, ///< 납품 · 출석 · 퀘스트의 길드 경험치
        FundsBonus,          ///< 납품 · 출석 · 퀘스트의 길드 자금
        WarScoreBonus,       ///< 거점 전쟁 점수
        Count
    };

    /** @brief 길드 퀘스트가 세는 일입니다. 서버가 스스로 아는 일만 있습니다. */
    ENUM()
    enum class GuildQuestMetric : uint8
    {
        Donation = 0, ///< 납품한 재화
        CheckIn,      ///< 출석한 사람 · 날
        Count
    };

    /** @brief 이번 기간의 길드 퀘스트 하나입니다. */
    REFLECT()
    struct GuildQuestView
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxIDSize )
        string _id{};
        PROPERTY()
        GuildQuestMetric _metric{ GuildQuestMetric::Donation };
        PROPERTY()
        int64 _progress{ 0 };
        PROPERTY()
        int64 _target{ 0 };
    };

    /** @brief 길드 버프 하나의 정의와 켜진 상태입니다. */
    REFLECT()
    struct GuildBuffView
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxIDSize )
        string _id{};
        PROPERTY()
        GuildEffect _effect{ GuildEffect::ExperienceBonus };
        PROPERTY()
        int32 _percent{ 0 };
        PROPERTY()
        int64 _cost{ 0 };
        PROPERTY()
        int32 _minLevel{ 1 };
        PROPERTY( Name = "_activeUntilMs" )
        UnixMilliseconds _activeUntil{}; ///< 0 이면 꺼져 있다
    };

    /** @brief 거점의 단계입니다. 와이어 값입니다. 성의 선전포고가 공성전입니다. */
    ENUM()
    enum class GuildBaseTier : uint8
    {
        Node = 0, ///< 거점전의 대상
        Castle,   ///< 공성전의 대상. 거점을 가진 길드만 노린다
        Count
    };

    /** @brief 거점 하나의 정의와 점유 · 전쟁 상태입니다. */
    REFLECT()
    struct GuildBaseView
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxIDSize )
        string _id{};
        PROPERTY()
        GuildEffect _effect{ GuildEffect::ExperienceBonus };
        PROPERTY()
        int32 _percent{ 0 };
        PROPERTY()
        int64 _cost{ 0 }; ///< 점령 · 선전포고에 드는 길드 자금
        PROPERTY()
        int32 _minLevel{ 1 };
        PROPERTY()
        uint64 _ownerGuildID{ 0 };
        PROPERTY()
        uint64 _attackerGuildID{ 0 };
        PROPERTY()
        int64 _ownerScore{ 0 };
        PROPERTY()
        int64 _attackerScore{ 0 };
        PROPERTY( Name = "_warEndsMs" )
        UnixMilliseconds _warEnds{};
        PROPERTY()
        GuildBaseTier _tier{ GuildBaseTier::Node };
    };

    /** @brief 내 길드의 활동(자금 · 퀘스트 · 버프 · 거점)입니다. 값은 요청을 처리한 시각 기준입니다. */
    REFLECT()
    struct GuildActivityInfo
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxQuest )
        vector<GuildQuestView> _listQuest{};
        PROPERTY( MaxCount = GuildLimit::kMaxBuff )
        vector<GuildBuffView> _listBuff{};
        PROPERTY( MaxCount = GuildLimit::kMaxBase )
        vector<GuildBaseView> _listBase{};
        PROPERTY()
        uint64 _guildID{ 0 };
        PROPERTY()
        int64 _funds{ 0 };
        PROPERTY()
        int64 _experience{ 0 };
        PROPERTY()
        int64 _donatedToday{ 0 };
        PROPERTY()
        int64 _dailyDonationLimit{ 0 };
        PROPERTY()
        int64 _contribution{ 0 }; ///< 이 길드에 납품한 누적량
        PROPERTY()
        int32 _level{ 1 };
        PROPERTY()
        GuildRole _role{ GuildRole::Member };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bCheckedIn{ SW_FALSE };
        /** @brief 내 역할이 서버 설정의 모집(초대 · 신청 · 공개) · 공지 최소 역할 이상인지입니다. 화면이 줄을 고를 때만 쓰고 판정은 요청마다 서버가 한다. */
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bMayRecruit{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bMayAnnounce{ SW_FALSE };
    };

    /** @brief 길드 창의 목록 한 줄입니다(공개 길드 · 받은 초대). */
    REFLECT()
    struct GuildListEntry
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxNameSize )
        string _name{};
        PROPERTY()
        uint64 _guildID{ 0 };
        PROPERTY()
        int32 _memberCount{ 0 };
    };

    /** @brief 가입할 길드를 고르는 목록입니다. */
    REFLECT()
    struct GuildBrowseInfo
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxBrowse )
        vector<GuildListEntry> _listOpen{}; ///< 가입 신청을 받는 길드
        PROPERTY( MaxCount = GuildLimit::kMaxBrowse )
        vector<GuildListEntry> _listInvite{}; ///< 살아 있는 초대를 보낸 길드
        PROPERTY()
        uint64 _myGuildID{ 0 }; ///< 없으면 0
    };

    struct GuildLimit
    {
        static constexpr int32 kMaxIDSize           = 32; ///< 퀘스트 · 버프 · 거점 id
        static constexpr int32 kMaxQuest            = 16;
        static constexpr int32 kMaxBuff             = 16;
        static constexpr int32 kMaxBase             = 8;
        static constexpr int32 kMaxBrowse           = 20;                               ///< 목록 한 번에 싣는 공개 길드 · 초대 수
        static constexpr int32 kMaxStoragePage      = 128;                              ///< 창고 목록 한 쪽의 품목 수 상한이다. 요청의 쪽 크기가 더 크면 서버가 이 값으로 자른다
        static constexpr int32 kMaxMember           = 100;                              ///< 와이어 상한(`GuildInfo::_listMember`)이다. 정원은 서버 설정 `GuildPolicy::_maxMember` 가 이 안에서 정한다
        static constexpr int32 kMaxNameSize         = 24;                               ///< UTF-8 바이트 수이다
        static constexpr int32 kMaxAnnouncementSize = 256;                              ///< UTF-8 바이트 수이다
        static constexpr int32 kMaxApplication      = 50;                               ///< 와이어 상한(`ListApplications` 응답)이다. 살아 있는 신청 수는 서버 설정 `GuildPolicy::_maxApplication` 이 이 안에서 정한다
        static constexpr int32 kMaxLevelCount       = 100;                              ///< 레벨 테이블의 길이 상한이다
        static constexpr int32 kMaxDepositorAsset   = LedgerConstant::kMaxPostingCount; ///< 맡긴 사람 한 명의 몫에 드는 이전 불가 자산 종류 수이다. 떠날 때 돌려주는 이동 하나(다리 상한)에 담긴다
        static constexpr int32 kMaxStorageGrant     = 32;                               ///< 맡긴 사람 한 명의 꺼내기 허용(받는 계정 · 자산 쌍)을 한 번에 읽는 수의 위 끝이다. 줄 수 있는 수는 서버 설정 `GuildPolicy::_maxStorageGrant` 가 이 안에서 정한다
    };
} // namespace sw

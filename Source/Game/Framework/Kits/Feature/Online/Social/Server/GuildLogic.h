/**
 * @file GuildLogic.h
 * @brief 길드 로직입니다. 만들기, 초대, 수락, 떠나기, 내보내기, 역할, 공지, 조회를 처리합니다. 모든 변경은 읽은 뒤 버전 조건으로 쓰는 트랜잭션이며 충돌이 나면 최대 4번 다시 시도합니다. 전송과 채팅은 모릅니다.
 * @details - 테이블은 여섯 개이다.
 *            길드는 `social_guild`, 멤버는 `social_guild_member`(`<길드>/<계정>`), 계정의 길드는 `social_account_guild` 에 둔다.
 *            이름은 `social_guild_name` 에 ASCII 소문자로 바꾼 바이트의 16진 문자열로 두므로 대소문자를 무시하고 유일하다.
 *            초대는 `social_guild_invite`(`<계정>/<길드>`, 7일)에, 순번은 `social_sequence/guild` 에 두며 순번은 만들기와 같은 트랜잭션에서 늘린다.
 *            초대를 쓰는 트랜잭션이 TTL 색인 `social_guild_invite_expiry`(`<만료 16진>/<초대 키>`)를 함께 넣고, TTL 규칙(`makeInviteTTLRule`,
 *            기간은 `SocialKitConfig::_expiredInviteTTL`)이 만료 뒤 기간이 지난 초대를 지운다. 다시 보내 늦춰진 초대는 새 줄이 맡는다.
 *            초대는 수락 권한일 뿐 다른 합 · 멱등의 근거가 아니다 — 만료된 초대는 지우기 전에도 수락이 거절된다.
 *            가입 신청(`social_guild_application`, `<길드>/<계정>`, 7일)도 같다 — 신청을 쓰는 트랜잭션이 `social_guild_application_expiry` 줄을 함께 넣고,
 *            TTL 규칙(`makeApplicationTTLRule`, 기간은 `SocialKitConfig::_expiredApplicationTTL`)이 지운다. 신청은 받아들이기 권한일 뿐이다 — 멤버 · 계정의 길드는
 *            "없어야 함" 조건으로 따로 쓰고, 정원은 길드 레코드가 센다. 그래서 지워도 합 · 멱등이 깨지지 않는다.
 *          - 한 계정은 한 길드에만 들어간다. 계정의 길드를 "없어야 함" 조건으로 쓰기 때문이다. 정원은 100명이다.
 *            아래의 모집 · 공지 · 꺼내기 역할은 서버 설정 `GuildSettings::_minRecruitRole` · `_minAnnouncementRole` · `_minStorageRole` 이다.
 *            길드장은 혼자일 때만 떠날 수 있고 그때 길드가 해산되며 이름도 지운다. 내보내기는 더 높은 역할만 할 수 있다.
 *          - 변경한 뒤 멤버 목록을 한 번 더 읽어 `GuildChanged` 알림을 보낸다. 받는 사람이 오프라인이면 호스트가 버린다.
 *          - 채팅 길드 채널은 이벤트(`GuildEvent`)로 친구 키트 서버 조립이 연결한다(`registerEventDelegate` → 기반 `IGroupChannelMembership`). 이벤트는 가입, 떠남, 로그인한 멤버이며 키트끼리는 서로 모른다.
 *            로그인한 계정의 길드는 바인딩(`SocialService::onAccountJoined`)이 다음 틱에 `attachAccount` 를 불러 `MemberAttached` 로 받는다.
 *
 *          - 길드 창고는 원장의 맡김(`esc/guild/<길드 16진>`)이다. 맡기기는 멤버 누구나, 꺼내기는 꺼내기 역할 이상이 하며 둘 다 클라이언트 멱등 키로 만든 분개 키가 필수이다.
 *            이동은 멤버 레코드의 버전 조건과 한 트랜잭션에 들어가므로 그사이 내보내지거나 역할이 바뀌면 충돌로 다시 읽는다.
 *            맡기기는 길드 레코드를 다시 써서 해산과 겹치지 않게 하며, 창고에 남은 것이 있으면 해산(혼자 남은 길드장의 떠나기)은 `StorageNotEmpty` 이다.
 *          - 이전 불가 자산(원장 정책 `isTransferable` 이 false — 유료 재화)은 공용 창고가 아니라 맡긴 사람별 보유자(`esc/guild/<길드 16진>.<계정 16진>`)에 든다.
 *            맡긴 사람은 `social_guild_depositor`(`<길드>/<계정>`)에 적어 해산 확인과 창고 목록이 열거한다. 꺼내기는 어느 몫인지(`_depositorID`) 적고,
 *            맡긴 본인이거나 그가 준 허용(`social_guild_storage_grant`, `<길드>/<맡긴 사람>/<받는 계정>/<자산>`, 남은 한도)이 있을 때만 옮기며 한도는 같은 트랜잭션에서 줄인다.
 *            맡긴 사람이 떠나거나 내보내지면 그의 몫은 같은 트랜잭션에서 그 계정으로 돌아가고 그가 준 허용 · 받은 허용도 지운다(사용자 결정 2026-11-12, 감사 O-10).
 *            허용 부여 · 회수는 멱등 기록(`ServiceIdempotency`)을 남겨 재전송이 상태를 바꾸지 않는다.
 *
 *          PlayFab Groups 와 Nakama Groups(역할, 초대, 정원)에 해당한다.
 *          - 레벨은 경험치(`addExperience`, 서버 시스템만)와 서버 설정의 레벨 테이블로 응답할 때 정한다. 테이블이 바뀌면 저장된 데이터를 고치지 않아도 레벨이 따라간다.
 *          - 활동(`social_guild_activity` · `social_guild_activity_account` · `social_guild_base`)은 서버가 아는 일만 센다 — 클라이언트가 점수 · 진행을 보고하는 요청은 없다.
 *            납품은 재화를 태우고(원장 sink) 길드 경험치 · 자금 · 퀘스트 · 전쟁 점수를 같은 트랜잭션에서 올린다. 창고 맡기기는 되돌려 받을 수 있어 세지 않는다.
 *            거점의 점유 · 전쟁은 거점 레코드 하나가 정본이고, 끝난 전쟁은 다음에 읽는 요청이 정산한다(동점은 방어 승). 해산한 길드의 거점은 읽을 때 빈 거점으로 본다.
 *          - 공개 길드(`_bOpenToApply`)에는 누구나 가입 신청을 내고 모집 역할 이상이 받아들이거나 지운다. 신청은 `social_guild_application`(키 `<길드>/<계정>`)이며 7일 뒤 죽는다.
 *            길드마다 살아 있는 신청은 50개까지이고, 새 신청을 받을 때 죽은 신청을 같은 트랜잭션에서 지운다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/DelegateSlot.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialTypes.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

#include "Foundation/Network/Message/NetRequestClient.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IAccountNameIndex;
    class ILedgerPolicy;
    class ServiceIndexTable;
    class ServiceLinkTable;
    class ServiceStore;
    struct ServiceTTLRule;
    template <typename TRecord>
    class ServiceRecordTable;
    struct GuildApplicationStoreRecord;
    struct GuildAccountActivityStoreRecord;
    struct GuildActivityStoreRecord;
    struct GuildBaseStoreRecord;
    struct GuildGrantStoreRecord;
    struct GuildInviteStoreRecord;
    struct GuildMemberStoreRecord;
    struct GuildStoreRecord;

    /** @brief 길드 요청 종류입니다. */
    ENUM()
    enum class GuildOperation : uint8
    {
        Create = 0,
        Invite,
        Accept,
        Leave,
        Kick,
        SetRole,
        SetAnnouncement,
        Get,
        Attach,           ///< 로그인한 계정의 길드를 찾는다. 완료는 없고 이벤트만 발생한다
        Deposit,          ///< 내 계정에서 길드 창고로 옮긴다
        Withdraw,         ///< 길드 창고에서 내 계정으로 옮긴다. 공용 창고는 꺼내기 역할 이상, 맡긴 사람별 몫은 본인이나 허용을 받은 멤버
        ListStorage,      ///< 길드 창고의 잔액 목록이다
        SetJoinPolicy,    ///< 공개 길드를 켜고 끈다. 모집 역할 이상
        Apply,            ///< 공개 길드에 가입 신청을 낸다. 길드가 없는 계정만
        ListApplications, ///< 살아 있는 신청 목록이다. 모집 역할 이상
        Approve,          ///< 신청을 받아들인다. 모집 역할 이상
        Reject,           ///< 신청을 지운다. 모집 역할 이상
        AddExperience,    ///< 서버 시스템이 길드 경험치를 늘린다(`addExperience`). 완료는 없다
        GrantWithdrawal,  ///< 내 몫(이전 불가 자산)을 다른 멤버가 한도까지 꺼내도록 허용한다. 한도는 덮어쓴다
        RevokeWithdrawal, ///< 내가 준 꺼내기 허용을 거둔다
        Browse,           ///< 공개 길드와 받은 초대. 길드가 없어도 된다
        ViewActivity,     ///< 자금 · 퀘스트 · 버프 · 거점
        CheckIn,          ///< 하루 한 번 출석
        Donate,           ///< 재화를 태워 길드 경험치 · 자금 · 퀘스트 · 전쟁 점수를 올린다
        ActivateBuff,     ///< 길드 자금으로 버프를 켠다
        ClaimBase,        ///< 빈 거점은 점령, 남의 거점은 선전포고
    };

    /** @brief 게임 조립이 받는 이벤트입니다. 채팅 길드 채널의 멤버를 맞추는 데 씁니다. */
    struct GuildEvent
    {
        ENUM()
        enum class Type : uint8
        {
            Joined = 0,
            Left,
            MemberAttached,
        };

        AccountID        _accountID{ kInvalidAccountID };
        uint64           _guildID{ 0 };
        UnixMilliseconds _now{ 0 }; ///< 이벤트를 낸 요청의 시각이다
        Type             _type{ Type::Joined };
    };

    using GuildEventDelegate = Delegate<void( const GuildEvent& )>;

    /** @brief 길드 퀘스트 정의입니다. 기간마다 처음부터 세며 목표에 닿으면 한 번 보상합니다. */
    REFLECT()
    struct GuildQuestDef
    {
        REFLECT_BODY();
        PROPERTY( Required, MaxCount = GuildLimit::kMaxIDSize )
        string _id{};
        PROPERTY( Required )
        GuildQuestMetric _metric{ GuildQuestMetric::Donation };
        PROPERTY( Required, Min = 1 )
        int64 _target{ 0 };
        PROPERTY( Min = 0, Max = 1000000000 )
        int64 _experience{ 0 };
        PROPERTY( Min = 0, Max = 1000000000 )
        int64 _funds{ 0 };
    };

    /** @brief 길드 버프 정의입니다. */
    REFLECT()
    struct GuildBuffDef
    {
        REFLECT_BODY();
        PROPERTY( Required, MaxCount = GuildLimit::kMaxIDSize )
        string _id{};
        PROPERTY( Required )
        GuildEffect _effect{ GuildEffect::ExperienceBonus };
        PROPERTY( Required, Min = 1, Max = 100 )
        int32 _percent{ 0 };
        PROPERTY( Min = 0 )
        int64 _cost{ 0 };
        PROPERTY( Min = 1 )
        int32 _minLevel{ 1 };
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _duration{};
    };

    /** @brief 길드 거점 정의입니다. 가진 길드에 효과가 걸립니다. */
    REFLECT()
    struct GuildBaseDef
    {
        REFLECT_BODY();
        PROPERTY( Required, MaxCount = GuildLimit::kMaxIDSize )
        string _id{};
        PROPERTY( Required )
        GuildEffect _effect{ GuildEffect::ExperienceBonus };
        PROPERTY( Required, Min = 1, Max = 100 )
        int32 _percent{ 0 };
        PROPERTY( Min = 0 )
        int64 _cost{ 0 };
        PROPERTY( Min = 1 )
        int32 _minLevel{ 1 };
        PROPERTY()
        GuildBaseTier _tier{ GuildBaseTier::Node };
    };

    /** @brief 길드 활동(납품 · 출석 · 퀘스트 · 버프 · 거점 전쟁)의 운영 값입니다. */
    REFLECT()
    struct GuildActivitySettings
    {
        REFLECT_BODY();
        /** @brief 납품이 태우는 재화 id 입니다. */
        PROPERTY( Required )
        string _currency{};
        /** @brief 계정 하나의 하루 납품 상한입니다. */
        PROPERTY( Required, Min = 1, Max = 1000000000 )
        int64 _dailyDonationLimit{ 0 };
        /** @brief 납품 재화 1 이 주는 길드 경험치입니다(길드 자금은 1 씩 는다). */
        PROPERTY( Min = 0, Max = 1000 )
        int64 _experiencePerCurrency{ 0 };
        PROPERTY( Min = 0, Max = 1000000000 )
        int64 _checkInExperience{ 0 };
        PROPERTY( Min = 0, Max = 1000000000 )
        int64 _checkInFunds{ 0 };
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _questPeriod{};
        /** @brief 선전포고 뒤 점수를 겨루는 시간입니다. */
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _warDuration{};
        /** @brief 전쟁이 끝난 거점에 다시 선전포고할 수 없는 시간입니다. */
        PROPERTY( Min = 0, Units = ms )
        Duration _baseProtection{};
        /** @brief 동시에 켤 수 있는 버프 수입니다. */
        PROPERTY( Min = 0, Max = GuildLimit::kMaxBuff )
        int32 _maxActiveBuff{ 0 };
        /** @brief 버프를 켤 수 있는 가장 낮은 역할입니다. */
        PROPERTY( Required )
        GuildRole _minBuffRole{ GuildRole::Officer };
        /** @brief 거점을 점령 · 선전포고할 수 있는 가장 낮은 역할입니다. */
        PROPERTY( Required )
        GuildRole _minWarRole{ GuildRole::Officer };
        PROPERTY( MaxCount = GuildLimit::kMaxQuest )
        vector<GuildQuestDef> _listQuest{};
        PROPERTY( MaxCount = GuildLimit::kMaxBuff )
        vector<GuildBuffDef> _listBuff{};
        PROPERTY( MaxCount = GuildLimit::kMaxBase )
        vector<GuildBaseDef> _listBase{};

        /** @brief 칸 사이 규칙(재화 id, 겹치지 않는 id, 거점 id 는 저장소 키라 `[a-z0-9_]`)을 봅니다. */
        [[nodiscard]] expected<void> validate() const;
    };

    /** @brief 길드의 운영 값입니다(서버 설정 `SocialKitConfig::_guild` — 값이 없으면 기동 오류). 수 상한은 와이어 · 읽기 상한(`GuildLimit`) 안에서만 정할 수 있습니다. */
    REFLECT()
    struct GuildSettings
    {
        REFLECT_BODY();
        /** @brief 길드 정원입니다. */
        PROPERTY( Required, Min = 1, Max = GuildLimit::kMaxMember )
        int32 _maxMember{ 0 };
        /** @brief 길드 하나가 쌓아 두는 살아 있는 가입 신청 수입니다. */
        PROPERTY( Required, Min = 1, Max = GuildLimit::kMaxApplication )
        int32 _maxApplication{ 0 };
        /** @brief 맡긴 사람 한 명이 남겨 둘 수 있는 꺼내기 허용(받는 계정 · 자산 쌍) 수입니다. */
        PROPERTY( Required, Min = 1, Max = GuildLimit::kMaxStorageGrant )
        int32 _maxStorageGrant{ 0 };
        /** @brief 초대 · 가입 신청 처리 · 공개 여부를 다룰 수 있는 가장 낮은 역할입니다. */
        PROPERTY( Required )
        GuildRole _minRecruitRole{ GuildRole::Officer };
        /** @brief 공지를 바꿀 수 있는 가장 낮은 역할입니다. */
        PROPERTY( Required )
        GuildRole _minAnnouncementRole{ GuildRole::Officer };
        /** @brief 공용 창고에서 꺼낼 수 있는 가장 낮은 역할입니다. 맡긴 사람별 몫은 역할과 무관하게 본인 · 허용만 봅니다. */
        PROPERTY( Required )
        GuildRole _minStorageRole{ GuildRole::Officer };
        /** @brief 초대가 살아 있는 시간입니다. */
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _inviteLifetime{};
        /** @brief 가입 신청이 살아 있는 시간입니다. */
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _applicationLifetime{};
        /** @brief 납품 · 퀘스트 · 버프 · 거점의 값입니다. */
        PROPERTY( Required )
        GuildActivitySettings _activity{};
    };

    /** @brief 길드 요청 하나입니다. */
    struct GuildRequest
    {
        string             _text{};                           ///< 길드 이름, 공지, 이름으로 초대할 때(`_targetID` 없음)의 표시 이름이다
        LedgerAssetID      _assetID{};                        ///< Deposit · Withdraw · 꺼내기 허용의 자산이다. 와이어 칸(`LedgerAssetID`)을 그대로 옮긴다
        string             _journalKey{};                     ///< 창고 이동 · 몫을 돌려주는 떠나기와 내보내기의 분개 키이다. `LedgerJournalKey::makeFromIdempotency( makeAccountScope( 계정 ), 멱등 키 )`
        AccountID          _accountID{ kInvalidAccountID };   ///< 요청한 사람이다
        AccountID          _targetID{ kInvalidAccountID };    ///< 초대, 내보내기, 역할 변경의 대상, 꺼내기 허용을 받는 계정이다
        AccountID          _depositorID{ kInvalidAccountID }; ///< Withdraw 가 꺼낼 맡긴 사람별 몫의 주인이다. 공용 창고 자산이면 `kInvalidAccountID`
        NetIdempotencyKey  _idempotencyKey{};                 ///< 호출의 멱등 키이다. GrantWithdrawal · RevokeWithdrawal 이 멱등 기록(`ServiceIdempotency`)에 쓴다
        GuildStorageCursor _storageCursor{};                  ///< ListStorage 가 이어 읽을 자리이다(앞 쪽의 `_storageNextCursor`). 비면 처음부터
        int32              _storageMaxCount{ 0 };             ///< ListStorage 의 쪽 크기이다. 1 보다 작으면 규칙 밖, `GuildLimit::kMaxStoragePage` 보다 크면 그 값으로 자른다
        uint64             _guildID{ 0 };                     ///< 수락할 길드이다
        int64              _amount{ 0 };                      ///< Deposit · Withdraw 의 양, AddExperience 의 경험치, GrantWithdrawal 의 한도이다
        UnixMilliseconds   _now{ 0 };
        GuildRole          _role{ GuildRole::Member };
        GuildOperation     _operation{ GuildOperation::Get };
        uint8              _bOpen{ SW_FALSE };        ///< SetJoinPolicy 의 값이다
        int32              _experiencePercent{ 100 }; ///< 요청한 사람의 경험치 배율(%, `IExperienceRateSource`). CheckIn · Donate 가 쓴다
    };

    /** @brief 요청 하나의 완료입니다. */
    struct GuildCompletion
    {
        GuildInfo                   _info{};              ///< Create 에서는 id 와 이름이고 Get 에서는 멤버까지 담는다
        vector<GuildStorageItem>    _listStorage{};       ///< ListStorage 는 창고 한 쪽, Deposit · Withdraw 는 옮긴 자산의 창고 잔액 하나이다
        vector<GuildApplication>    _listApplication{};   ///< ListApplications 의 결과이다
        vector<GuildStorageGrant>   _listGrant{};         ///< ListStorage 첫 쪽의 내가 준 허용이다
        GuildStorageCursor          _storageNextCursor{}; ///< ListStorage 의 쪽이 가득 찼으면 다음 쪽의 커서이다. 비면 끝
        GuildActivityInfo           _activity{};          ///< 활동 요청(ViewActivity · CheckIn · Donate · ActivateBuff · ClaimBase)의 결과이다
        GuildBrowseInfo             _browse{};            ///< Browse 의 결과이다
        vector<LedgerBalanceChange> _listBalanceChange{}; ///< 창고 · 납품 · 몫 돌려주기가 바꾼 계정 잔액이다. 서비스가 경제 키트의 알림 창구에 넘긴다
        uint64                      _requestTag{ 0 };
        SocialServiceResult         _result{ SocialResult::Ok };
    };

    /** @brief 작업 하나가 정한 결과입니다. 서비스가 완료, 알림, 이벤트로 나눕니다. */
    struct GuildResult
    {
        GuildInfo                   _info{};
        vector<GuildStorageItem>    _listStorage{};
        vector<GuildApplication>    _listApplication{};
        vector<GuildStorageGrant>   _listGrant{};
        vector<AccountID>           _listNotifyMember{};  ///< GuildChanged 를 받을 멤버이다
        GuildStorageCursor          _storageNextCursor{}; ///< ListStorage 의 다음 쪽 커서이다
        GuildActivityInfo           _activity{};
        GuildBrowseInfo             _browse{};
        vector<LedgerBalanceChange> _listBalanceChange{};
        AccountID                   _invitedID{ kInvalidAccountID };
        AccountID                   _joinedID{ kInvalidAccountID };
        AccountID                   _leftID{ kInvalidAccountID };
        AccountID                   _attachedID{ kInvalidAccountID };
        uint64                      _guildID{ 0 };
        SocialServiceResult         _result{ SocialResult::Ok };
    };

    /**
     * @class GuildLogic
     * @brief 길드 로직입니다. 서비스 스레드에서 씁니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_SERVER_API GuildLogic
    {
    public:
        REFLECT_BODY( DevReflect );
        static const ServiceRecordTable<GuildStoreRecord>&                getGuildTable();              ///< "social_guild" 이다
        static const ServiceRecordTable<GuildMemberStoreRecord>&          getMemberTable();             ///< "social_guild_member" 이다
        static const ServiceLinkTable&                                    getAccountGuildTable();       ///< "social_account_guild" 이다
        static const ServiceLinkTable&                                    getNameTable();               ///< "social_guild_name" 이다
        static const ServiceRecordTable<GuildInviteStoreRecord>&          getInviteTable();             ///< "social_guild_invite" 이다
        static const ServiceIndexTable&                                   getInviteExpiryTable();       ///< "social_guild_invite_expiry" 이다
        static const ServiceRecordTable<GuildApplicationStoreRecord>&     getApplicationTable();        ///< "social_guild_application" 이다
        static const ServiceIndexTable&                                   getApplicationExpiryTable();  ///< "social_guild_application_expiry" 이다
        static const ServiceIndexTable&                                   getAccountApplicationTable(); ///< "social_account_application" 이다. 신청의 역색인 `<계정>/<길드>`(값 없음)입니다. 신청 키가 길드 앞이라 탈퇴 정리가 계정의 신청을 여기서 찾는다. 신청을 쓰고 지우는 트랜잭션이 함께 맞춘다.
        static const ServiceLinkTable&                                    getDepositorTable();          ///< "social_guild_depositor" 이다. 이전 불가 자산을 맡긴 사람(`<길드>/<계정>`)입니다. 원장은 보유자를 열거하지 못하므로 해산 확인과 창고 목록이 이것으로 몫을 찾습니다.
        static const ServiceRecordTable<GuildGrantStoreRecord>&           getGrantTable();              ///< "social_guild_storage_grant" 이다. 맡긴 사람이 준 꺼내기 허용(`<길드>/<맡긴 사람>/<받는 계정>/<자산>`)입니다.
        static const ServiceLinkTable&                                    getSequenceTable();           ///< "social_sequence" 이다
        static const ServiceRecordTable<GuildActivityStoreRecord>&        getActivityTable();           ///< "social_guild_activity" 이다
        static const ServiceRecordTable<GuildAccountActivityStoreRecord>& getAccountActivityTable();    ///< "social_guild_activity_account" 이다
        static const ServiceRecordTable<GuildBaseStoreRecord>&            getBaseTable();               ///< "social_guild_base" 이다

        GuildLogic();

        /**
         * @param policy 운영 값(서버 설정에서 읽은 것 — 설정 읽기가 범위를 이미 봤다)
         * @param ledgerPolicy 창고가 이전 가능 여부와 꺼낼 때의 계정 상한을 볼 원장 정책(화폐 카탈로그)이다. 빌려 쓴다.
         *        참조로 받는다. 빈 정책을 허용하면 유료 재화까지 공용 창고에 들어가 다른 임원이 꺼내 갈 수 있다.
         * @param pNameIndex 초대 대상이 있는 계정인지 볼 계정 이름 색인이다(빌려 쓴다). null 이면(계정 키트 없이 선 조립) 확인할 수 없어 초대가 NotFound 로 끝난다.
         */
        void initialize( ServiceStore* pStore, const GuildSettings& policy, const ILedgerPolicy& ledgerPolicy, const IAccountNameIndex* pNameIndex );
        void shutdown();

        void submit( const GuildRequest& request, uint64 requestTag );
        /** @brief 로그인한 계정의 길드를 찾아 `MemberAttached` 이벤트를 냅니다. 완료는 없습니다. */
        void attachAccount( AccountID accountID, UnixMilliseconds now );
        /** @brief 서버 시스템(퀘스트, 전투)이 길드 경험치를 @p amount(1 이상)만큼 늘립니다. 완료는 없고 멤버에게 GuildChanged 를 알립니다. */
        void addExperience( uint64 guildID, int64 amount, UnixMilliseconds now );
        /**
         * @brief 레벨 테이블을 정합니다. @p listLevelExperience 의 i 번째 값은 레벨 i + 2 가 되는 누적 경험치이며 1 이상이고 늘어나야 합니다.
         * @return 규칙에 맞지 않으면 오류(대상에 틀린 값)이고 테이블을 바꾸지 않습니다. 비어 있으면 모든 길드가 레벨 1 입니다.
         */
        [[nodiscard]] expected<void> setLevelTable( const vector<int64>& listLevelExperience );
        /** @brief 길드 이벤트를 받을 함수를 겁니다(게임 조립 단계, 비어 있으면 이벤트를 버린다). 칸 주인은 하나다(이미 걸려 있으면 단언) — 구독이 풀리면 빈다. */
        [[nodiscard]] Subscription registerEventDelegate( GuildEventDelegate onEvent ) { return _onEvent.bind( std::move( onEvent ) ); }
        void                       takeCompletions( vector<GuildCompletion>& outListCompletion ) { _completionBuffer.takeAll( outListCompletion ); }
        void                       pollNotifications( vector<SocialNotification>& outListNotification ) { _notificationBuffer.takeAll( outListNotification ); }
        int32                      getPendingCount() const { return _store.getOpenCount(); }

        /** @brief 이름 규칙을 검사합니다. 1~24바이트이고, 올바른 UTF-8 이며, 제어 문자가 없고, 앞뒤 공백이 없어야 합니다. */
        static bool isValidName( string_view name );
        /** @brief 만료된 길드 초대의 TTL 규칙입니다(TTL 색인 규칙). 키트 조립이 `IOnlineServerKit::addTTLRule` 로 올립니다. */
        static ServiceTTLRule makeInviteTTLRule( Duration expireAfter );
        /** @brief 만료된 가입 신청의 TTL 규칙입니다(TTL 색인 규칙). 해산한 길드 · 다시 오지 않는 신청자의 신청이 남지 않게 한다. */
        static ServiceTTLRule makeApplicationTTLRule( Duration expireAfter );
        /**
         * @brief 탈퇴한 계정의 길드 레코드를 지웁니다(친구 키트의 `IAccountDeletionHook` 몫). 저장소 스레드에서 부릅니다.
         * @details 그가 낸 허용 부여 · 회수의 멱등 기록(`ServiceIdempotency::deleteAccount`), 받은 초대와 그 만료 색인, 낸 신청(역색인 `social_account_application`), 멤버십이다. 멤버십은 맡긴 몫을 소각하고(돌려줄 계정이 없다) 그가 주거나 받은 허용을 지운다.
         *          길드장이면 남은 멤버 중 가장 높은 역할 · 먼저 들어온 사람에게 넘기고, 혼자면 공용 창고를 소각하고 길드를 해산한다. 단계마다 커밋하고 멱등이다.
         *          Nakama 의 DeleteAccount 가 그룹 소유권을 넘기고 멤버십을 지우는 것과 같은 자리다.
         */
        [[nodiscard]] static ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now );

    private:
        /** @brief 저장소 일의 완료입니다. */
        void applyServiceResult( const GuildRequest& request, uint64 requestTag, GuildResult&& result );
        void raiseEvent( AccountID accountID, uint64 guildID, GuildEvent::Type type, UnixMilliseconds now );
        /** @brief 경험치에 맞는 레벨입니다(1 부터). */
        FUNCTION( TestCallable )
        int32 computeLevel( int64 experience ) const;

    private:
        EventBuffer<GuildCompletion>     _completionBuffer;
        EventBuffer<SocialNotification>  _notificationBuffer;
        DelegateSlot<GuildEventDelegate> _onEvent;
        ExperienceCurve                  _levelCurve;    ///< 표 곡선(레벨 사이 차이)이다. 데이터(서버 설정의 누적 경험치)가 원본이다
        const ILedgerPolicy*             _pLedgerPolicy; ///< `initialize` 의 원장 정책이다. 그 전과 `shutdown` 뒤에만 null 이다
        const IAccountNameIndex*         _pNameIndex;    ///< `initialize` 의 계정 이름 색인이다. 초대 대상 확인에 쓴다
        GuildSettings                    _policy;        ///< 운영 값이다(`initialize`)
        ServiceStoreTracker              _store;         ///< 저장소에 맡긴 일의 앞이다
    };
} // namespace sw

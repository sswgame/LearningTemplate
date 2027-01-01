/**
 * @file GuildStoreRecord.h
 * @brief 소셜 키트(길드 · 친구)의 저장소 레코드 형식입니다(`ServiceRecordTable` — 판은 형식의 `REFLECT( Version )`, 모르는 칸 보존).
 * @details 길드 하나 · 계정 → 길드 · 이름 → 길드 · 맡긴 사람 · 다음 길드 id 는 id 하나라 연결 표(`ServiceLinkTable`)다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ReadLimits.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialTypes.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 길드 하나(`social_guild`, 키는 길드 16 진)입니다. */
    REFLECT()
    struct GuildStoreRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxNameSize )
        string _name{};
        PROPERTY( MaxCount = GuildLimit::kMaxAnnouncementSize )
        string _announcement{};
        PROPERTY()
        uint64 _masterID{ 0 };
        PROPERTY( Name = "createdMs" )
        UnixMilliseconds _created{};
        PROPERTY( Min = 0 )
        int64 _experience{ 0 };
        PROPERTY( Min = 0 )
        int32 _memberCount{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bOpenToApply{ SW_FALSE };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 길드 멤버 하나(`social_guild_member`, 키 `<길드>/<계정>`)입니다. */
    REFLECT()
    struct GuildMemberStoreRecord
    {
        REFLECT_BODY();
        PROPERTY()
        GuildRole _role{ GuildRole::Member };
        PROPERTY( Name = "joinedMs" )
        UnixMilliseconds _joined{};

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 길드 초대(`social_guild_invite`)입니다. */
    REFLECT()
    struct GuildInviteStoreRecord
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _inviterID{ 0 };
        PROPERTY( Name = "expiresMs" )
        UnixMilliseconds _expires{};

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 가입 신청(`social_guild_application`, 키 `<길드>/<계정>`)입니다. */
    REFLECT()
    struct GuildApplicationStoreRecord
    {
        REFLECT_BODY();
        PROPERTY( Name = "appliedMs" )
        UnixMilliseconds _applied{};
        PROPERTY( Name = "expiresMs" )
        UnixMilliseconds _expires{};

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 창고 꺼내기 허용의 남은 한도(`social_guild_storage_grant`)입니다. */
    REFLECT()
    struct GuildGrantStoreRecord
    {
        REFLECT_BODY();
        PROPERTY( Min = 0 )
        int64 _remaining{ 0 };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 이번 기간의 퀘스트 진행입니다. */
    REFLECT()
    struct GuildQuestProgress
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxIDSize )
        string _id{};
        PROPERTY( Min = 0 )
        int64 _progress{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bRewarded{ SW_FALSE };
    };

    /** @brief 켜진 버프 하나입니다. */
    REFLECT()
    struct GuildBuffState
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = GuildLimit::kMaxIDSize )
        string _id{};
        PROPERTY( Name = "expiresMs" )
        UnixMilliseconds _expires{};
    };

    /**
     * @brief 길드의 활동(`social_guild_activity`, 키 길드 16 진)입니다 — 자금 · 퀘스트 · 버프.
     * @details 길드 레코드와 따로 둔다. 길드 레코드는 `GuildInfo` 로 다시 만들어 쓰므로 거기 더한 칸은 공지 · 맡기기 때 지워진다.
     */
    REFLECT()
    struct GuildActivityStoreRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<GuildQuestProgress> _listQuest{};
        PROPERTY( MaxCount = ReadLimits::kMaxContentCount )
        vector<GuildBuffState> _listBuff{};
        PROPERTY( Min = 0 )
        int64 _funds{ 0 };
        PROPERTY( Min = 0 )
        int64 _questPeriod{ 0 }; ///< `_listQuest` 가 속한 기간 번호

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /**
     * @brief 계정의 길드 활동(`social_guild_activity_account`, 키 계정 16 진)입니다.
     * @details 하루 상한은 계정을 따라간다 — 길드를 옮기거나 다시 가입해도 오늘 몫이 늘지 않는다.
     */
    REFLECT()
    struct GuildAccountActivityStoreRecord
    {
        REFLECT_BODY();
        PROPERTY( Min = 0 )
        int64 _day{ 0 };
        PROPERTY( Min = 0 )
        int64 _donated{ 0 };
        PROPERTY( Min = 0 )
        int64 _contribution{ 0 };
        PROPERTY()
        uint64 _contributionGuildID{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bCheckedIn{ SW_FALSE };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 거점 하나(`social_guild_base`, 키 거점 id)의 점유 · 전쟁입니다. 점유의 정본은 이 표 하나입니다. */
    REFLECT()
    struct GuildBaseStoreRecord
    {
        REFLECT_BODY();
        PROPERTY()
        uint64 _ownerID{ 0 };
        PROPERTY()
        uint64 _attackerID{ 0 };
        PROPERTY( Min = 0 )
        int64 _ownerScore{ 0 };
        PROPERTY( Min = 0 )
        int64 _attackerScore{ 0 };
        PROPERTY( Name = "warEndsMs" )
        UnixMilliseconds _warEnds{};
        PROPERTY( Name = "protectedUntilMs" )
        UnixMilliseconds _protectedUntil{};

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 두 계정 사이의 친구 관계(`social_link`, 키 `<나>/<상대>`)입니다. */
    REFLECT()
    struct SocialLinkStoreRecord
    {
        REFLECT_BODY();
        PROPERTY()
        SocialLinkState _state{ SocialLinkState::None };
        PROPERTY( Name = "sinceMs" )
        UnixMilliseconds _since{};

        ServiceRecordUnknownFields _unknownProperties{};
    };
} // namespace sw

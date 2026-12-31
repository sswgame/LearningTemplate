/**
 * @file BondRules.h
 * @brief 관계(호감도 · 친밀도 · 유대) 하나의 값과 규칙입니다. 평판(`ReputationState`) · 몬스터 친밀도 · 말 유대가 같은 값 형식을 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ItemDef;

    /** @brief 관계 활동 한 번의 결과입니다. */
    ENUM()
    enum class BondResult : uint8
    {
        Ok = 0,
        UnknownActivity, ///< 규칙에 없는 활동
        DailyLimit,      ///< 그 활동을 오늘 더 못 한다
        WeeklyLimit,     ///< 그 활동을 이번 주에 더 못 한다
        DailyCap,        ///< 오늘 오를 수 있는 양을 다 채웠다
    };

    /** @brief 단계 하나입니다. 값이 `_minValue` 이상이면 이 단계입니다. */
    REFLECT()
    struct SW_GAME_API ReputationTier
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _name{};
        PROPERTY( Name = "min" )
        optional<int32> _minValue{}; ///< 적지 않으면 관계의 하한이다 — 범위 안인지는 읽기가 본다
    };

    /** @brief 관계를 올리거나 내리는 활동 하나입니다(대화 · 선물 · 함께 싸움). */
    REFLECT()
    struct SW_GAME_API BondActivityDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _id{};
        PROPERTY( Name = "points", Required )
        int32 _points{ 0 };
        PROPERTY( Name = "perDay", Min = 0 )
        int32 _perDay{ 0 }; ///< 하루 횟수(0 은 제한 없음)
        PROPERTY( Name = "perWeek", Min = 0 )
        int32 _perWeek{ 0 }; ///< 주 횟수(0 은 제한 없음). 스타듀의 선물 주 2 회
        PROPERTY( Name = "firstBonus", Min = 0 )
        int32 _firstBonus{ 0 }; ///< 그 상대에게 그 활동을 처음 했을 때 더 주는 점수(첫 선물 보상)
    };

    /** @brief 선물 취향 하나입니다. 맞는 아이템을 주면 활동의 점수 대신 이 점수입니다(싫어하는 것은 음수). `item` 과 `tag` 중 하나만 적습니다. */
    REFLECT()
    struct SW_GAME_API BondTasteDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "item" )
        CatalogKey<ItemDef> _itemID{};
        PROPERTY()
        TagID _tag{}; ///< 이 태그나 하위 태그의 아이템이면 맞는다
        PROPERTY( Min = 0 )
        int32 _minQuality{ 0 }; ///< `tag` 로 고를 때의 품질 하한
        PROPERTY( Name = "points", Required )
        int32 _points{ 0 };

        /** @brief 고르는 조건(점수 말고)이 같으면 true 입니다. */
        bool isSameCondition( const BondTasteDef& other ) const { return _itemID == other._itemID && _tag == other._tag && _minQuality == other._minQuality; }
    };

    /** @brief 활동 하나를 언제 몇 번 했는지입니다. */
    REFLECT()
    struct BondActivityRecord
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _activityID{};
        PROPERTY( Min = 0 )
        int32 _day{ 0 }; ///< 마지막으로 한 날
        PROPERTY( Min = 0 )
        int32 _dayCount{ 0 };
        PROPERTY( Min = 0 )
        int32 _weekCount{ 0 }; ///< `_day` 가 든 주의 횟수
    };

    /** @brief 관계 하나의 상태입니다. 범위는 규칙(주인)이 줍니다. */
    REFLECT()
    struct SW_GAME_API BondValue
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _value{ 0 };
        PROPERTY( Min = 0 )
        int32 _capDay{ 0 }; ///< `_gainedToday` 를 센 날
        PROPERTY()
        vector<BondActivityRecord> _listUse{};
        PROPERTY( Min = 0 )
        int32 _gainedToday{ 0 };
        PROPERTY()
        bool _bActive{ false }; ///< 지난 날 바꿈 뒤에 활동이 있었나(방치 감소 판정)

        /** @brief 더해 [@p minValue, @p maxValue] 로 자르고 실제로 바뀐 양을 돌려줍니다. 64 비트로 셈해 int32 끝값도 넘치지 않는다. */
        int64 add( int64 delta, int32 minValue, int32 maxValue );
    };

    /** @brief 관계 규칙입니다. 범위, 단계, 활동 제한, 취향, 감소를 데이터로 가집니다. */
    REFLECT()
    struct SW_GAME_API BondRules
    {
        REFLECT_BODY();

        static constexpr int32 kDaysPerWeek = 7;
        // 코드가 부르는 활동의 id 다(점수 · 횟수는 데이터의 `<Activity id>`). 코드가 부르는 활동은 여기에만 적고 `ReputationState::performRequired` 로 한다.
        static constexpr utf8 kTalkActivity[]     = "talk";
        static constexpr utf8 kGiftActivity[]     = "gift";
        static constexpr utf8 kRequestActivity[]  = "request";
        static constexpr utf8 kTogetherActivity[] = "together";
        static constexpr utf8 kPetActivity[]      = "pet";
        static constexpr utf8 kFeedActivity[]     = "feed";

        PROPERTY( XMLForm = Repeated, Name = "Tier" )
        vector<ReputationTier> _listTier{}; ///< 낮은 값부터 나열한다
        PROPERTY( XMLForm = Repeated, Name = "Activity" )
        vector<BondActivityDef> _listActivity{};
        PROPERTY( XMLForm = Repeated, Name = "Taste" )
        vector<BondTasteDef> _listTaste{};
        PROPERTY( Name = "min" )
        int32 _minValue{ -1000 };
        PROPERTY( Name = "max", Min = "_minValue" )
        int32 _maxValue{ 1000 };
        PROPERTY( Name = "start", Min = "_minValue", Max = "_maxValue" )
        int32 _startValue{ 0 };
        PROPERTY( Name = "decay", Min = 0 )
        int32 _dailyDecay{ 0 }; ///< 하루마다 시작값 쪽으로 돌아가는 양. 호감도가 식는다
        PROPERTY( Name = "dailyCap", Min = 0 )
        int32 _dailyCap{ 0 }; ///< 활동으로 하루에 오를 수 있는 양(0 은 제한 없음)
        PROPERTY( Name = "idleOnly" )
        bool _bDecayWhenIdle{ false }; ///< 그날 활동이 없었을 때만 식는다
        PROPERTY( Name = "birthday", Min = 0 )
        int32 _birthday{ 0 }; ///< `_yearDays` 안의 날(날 번호를 나눈 나머지). 배율이 1 이면 쓰지 않는다
        PROPERTY( Name = "birthdayScale", Min = 1 )
        int32 _birthdayScale{ 1 }; ///< 생일의 선물 점수 배율(스타듀 밸리는 8)
        PROPERTY( Name = "yearDays", Min = 1 )
        int32 _yearDays{ 112 }; ///< 한 해의 날 수(네 계절 × 28)

        const BondActivityDef* findActivity( const hashed_string& activityID ) const;
        /** @brief 값 이하인 마지막 단계입니다. 그런 단계가 없으면 0(가장 낮은 단계)이고, 단계가 아예 없으면 없음입니다. */
        optional<int32> computeTierIndex( int32 value ) const;
        /** @brief @p day 에 그 활동을 할 수 있는지 봅니다. 상태를 바꾸지 않습니다. */
        BondResult canPerform( const BondValue& bond, const hashed_string& activityID, int32 day ) const;
        /**
         * @brief 활동 한 번을 기록하고 줄 점수를 @p outPoints 에 씁니다. 값은 바꾸지 않습니다(부른 쪽이 더한다).
         * @param pGift 선물이면 그 아이템(취향이 있으면 취향 점수), 아니면 nullptr
         * @param giftQuality 건넨 묶음의 품질(`InventorySlot::_quality`). 태그 취향의 품질 하한이 봅니다
         */
        BondResult consume( BondValue& bond, const hashed_string& activityID, int32 day, const ItemDef* pGift, int32 giftQuality, int32& outPoints ) const;

    private:
        /** @brief 품질 @p giftQuality(건넨 묶음의 `InventorySlot::_quality`)인 @p gift 에 맞는 취향입니다. 아이템을 적은 줄이 태그 줄보다 앞서고, 태그 줄끼리는 데이터에 먼저 적은 것입니다. 없으면 nullptr 입니다. */
        const BondTasteDef* findTaste( const ItemDef& gift, int32 giftQuality ) const;
    };
} // namespace sw

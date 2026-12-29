/**
 * @file WesternCatalog.h
 * @brief 오픈월드 서부극의 데이터입니다. 범죄, 지역, 추적 단계, 명예 단계와 행동, 말 품종, 유대 단계, 생존 수치, 데드아이 단계,
 *        동물, 명중 부위, 가죽 등급 값을 담습니다. 음식 · 옷 · 사냥 무기는 아이템 조각(`WesternFoodFragment` 등)으로 공통 `ItemCatalog` 에 둡니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 명예 단계 하나의 효과입니다(값 범위는 `ReputationTier` 입니다). */
    REFLECT()
    struct WesternHonorTierDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Name = "flag" )
        FlagName _dialogueFlag{}; ///< 이 단계에서 켜지는 플래그(대사 분기에 쓰며 `GameFlags` 에 켠다)
        PROPERTY( Name = "discount", Min = -1.0, Max = 1.0 )
        float32 _shopDiscount{ 0.0f }; ///< 상점 값 할인 비율(음수면 웃돈)
    };

    /** @brief 명예가 바뀌는 행동 하나입니다. */
    REFLECT()
    struct WesternHonorActionDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        int32 _delta{ 0 };
    };

    /** @brief 말 품종 하나입니다. */
    REFLECT()
    struct WesternHorseDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 1.0 )
        float32 _health{ 100.0f };
        PROPERTY( Min = 1.0 )
        float32 _stamina{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _speed{ 1.0f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _courage{ 0.5f }; ///< 0..1 범위이며, 클수록 겁을 덜 먹는다
        PROPERTY( Min = 0.0 )
        float32 _gallopDrain{ 12.0f }; ///< 질주할 때 초당 소모하는 스태미나
        PROPERTY( Name = "coreDrain", Min = 0.0 )
        float32 _coreDrainPerHour{ 2.0f }; ///< 게임 시간 한 시간마다 코어가 줄어드는 양
        PROPERTY( Name = "gallopCoreDrain", Min = 0.0 )
        float32 _gallopCoreDrainPerHour{ 6.0f }; ///< 질주 중에는 이만큼 더 줄어든다
        PROPERTY( Name = "fearDecay", Min = 0.0 )
        float32 _fearDecayPerSecond{ 0.25f }; ///< 쌓인 겁이 식는 속도(초당)
        PROPERTY( Name = "buckChance", Min = 0.0, Max = 1.0 )
        float32 _buckChanceScale{ 0.8f }; ///< 저항이 0일 때 탄 사람을 떨어뜨릴 확률
        PROPERTY( Name = "healthRegenRatio", Required, Min = 0.0 )
        float32 _healthRegenRatio{ 0.0f }; ///< 초당 회복하는 체력(최대 체력의 비율)
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _healthRegenDelay{}; ///< 다친 뒤 회복이 다시 시작하기까지
        PROPERTY( Name = "staminaRegenRatio", Required, Min = 0.0 )
        float32 _staminaRegenRatio{ 0.0f }; ///< 초당 회복하는 스태미나(최대의 비율)
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _staminaRegenDelay{}; ///< 쓴 뒤 회복이 다시 시작하기까지
        PROPERTY( Name = "exhaustRatio", Required, Min = 0.0, Max = 1.0 )
        float32 _exhaustRatio{ 0.0f }; ///< 바닥난 스태미나가 이 비율까지 차야 다시 달린다
    };

    /** @brief 말 유대 단계 하나입니다. */
    REFLECT()
    struct WesternBondLevelDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "unlocks" )
        vector<hashed_string> _listUnlock{}; ///< 이 단계에서 열리는 능력(뒷발 들기, 드리프트, 피아페 등)
        PROPERTY( Name = "xp", Min = 0.0 )
        float32 _experience{ 0.0f }; ///< 이 단계가 되는 누적 경험치(정수로 반올림해 `getBondCurve` 의 테이블이 된다)
        PROPERTY( Name = "stamina" )
        float32 _staminaBonus{ 0.0f };
        PROPERTY( Name = "health" )
        float32 _healthBonus{ 0.0f };
        PROPERTY()
        float32 _fearResist{ 0.0f }; ///< 겁 저항에 더하는 값
        PROPERTY( Min = 1 )
        int32 _level{ 1 };
    };

    /** @brief `<Breeding>` — 말 교배 규칙입니다. */
    REFLECT()
    struct WesternBreedingDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        int32 _bondLevel{ 2 }; ///< 두 말 모두 이 유대 단계 이상이어야 한다
        PROPERTY( Min = 0 )
        int32 _maxBreed{ 2 }; ///< 한 말이 교배에 쓰이는 횟수
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _upChance{ 0.5f }; ///< 새끼의 세대가 부모의 낮은 세대보다 하나 오를 확률
        PROPERTY( Min = 0.0 )
        float32 _bonusPerGeneration{ 0.05f }; ///< 세대 하나마다 체력 · 스태미나 최대에 더하는 비율
        PROPERTY( Min = 1 )
        int32 _maxGeneration{ 8 };
    };

    /** @brief 말의 유대 경험치를 주는 행동입니다. */
    REFLECT()
    struct WesternBondExperience
    {
        REFLECT_BODY();

        PROPERTY( Name = "ride", Min = 0.0 )
        float32 _ridePerSecond{ 0.1f };
        PROPERTY( Min = 0.0 )
        float32 _brush{ 15.0f };
        PROPERTY( Min = 0.0 )
        float32 _feed{ 10.0f };
        PROPERTY( Min = 0.0 )
        float32 _calm{ 5.0f };
        PROPERTY( Name = "brushCooldown", Min = 0.0 )
        float32 _brushCooldownHours{ 6.0f }; ///< 다시 손질해도 경험치가 붙기까지의 시간(게임 시간)
    };

    /**
     * @brief 서부극 음식의 아이템 조각입니다(`<Item id="jerky"><WesternFood healthCore="25" health="20"/></Item>`, 공통 `ItemCatalog`).
     *        말 먹이와 사람 음식이 같은 구조입니다(코어 회복, 바로 회복, 유대). 조각이 없는 아이템은 먹지 못합니다.
     */
    REFLECT()
    struct WesternFoodFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "WesternFood";

        PROPERTY()
        float32 _healthCore{ 0.0f };
        PROPERTY()
        float32 _staminaCore{ 0.0f };
        PROPERTY()
        float32 _deadEyeCore{ 0.0f };
        PROPERTY()
        float32 _health{ 0.0f }; ///< 게이지를 바로 채우는 양
        PROPERTY()
        float32 _stamina{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _bond{ 0.0f }; ///< 말 먹이일 때의 유대 경험치(비어 있으면 `WesternBondExperience::_feed`)
    };

    /** @brief 서부극 옷 한 벌의 아이템 조각입니다(`<WesternClothing warmth="15" mask="true"/>`, 겹쳐 입습니다). 조각이 없는 아이템은 입지 못합니다. */
    REFLECT()
    struct WesternClothingFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "WesternClothing";

        PROPERTY()
        float32 _warmth{ 0.0f }; ///< 체감 온도에 더한다
        PROPERTY( Name = "mask" )
        bool _bMask{ false }; ///< 복면이다. 입고 저지른 범죄는 지역의 `_maskedBountyScale` 만큼만 현상금이 붙는다(얼굴을 못 봤다)
    };

    /** @brief 플레이어 생존 수치입니다. 온도는 섭씨이고, 코어는 0..100 입니다. */
    REFLECT()
    struct SW_KIT_API WesternSurvivalDef
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _comfortMin{ 5.0f }; ///< 체감 온도가 이보다 낮으면 춥다고 보고, 체력 코어가 더 준다
        PROPERTY( Min = "_comfortMin" )
        float32 _comfortMax{ 30.0f }; ///< 체감 온도가 이보다 높으면 덥다고 보고, 스태미나 코어가 더 준다
        PROPERTY( Name = "coreDrain", Min = 0.0 )
        float32 _coreDrainPerHour{ 1.5f }; ///< 게임 한 시간마다 모든 코어가 줄어드는 양
        PROPERTY( Min = 0.0 )
        float32 _temperatureDrain{ 0.5f }; ///< 편한 범위를 1도 벗어날 때마다 한 시간에 더 줄어드는 양
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _minRegenScale{ 0.2f }; ///< 코어가 0일 때의 게이지 회복 배율(가득이면 1)
        PROPERTY( Min = 1.0 )
        float32 _health{ 100.0f };
        PROPERTY( Min = 1.0 )
        float32 _stamina{ 100.0f };
        PROPERTY( Min = 1.0 )
        float32 _slowAim{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _healthRegen{ 2.0f }; ///< 초당 회복량
        PROPERTY( Min = 0.0 )
        float32 _staminaRegen{ 15.0f }; ///< 초당 회복량
        PROPERTY( Min = 0.0 )
        float32 _deadEyeRegen{ 1.0f }; ///< 초당 회복량
        PROPERTY( Min = 0.0 )
        float32 _deadEyeDrain{ 20.0f }; ///< 데드아이를 켜 둔 동안 초당 소모량
        PROPERTY( Min = 0.0 )
        float32 _deadEyeMinimum{ 10.0f }; ///< 이만큼 있어야 켤 수 있다
        PROPERTY( Name = "shotDamage", Min = 0.0 )
        float32 _shotDamagePerSecond{ 10.0f }; ///< 쏘는 추적 단계(`LawPursuitDef::_bShootOnSight`)의 보안관이 보는 동안 체력 코어가 초당 줄어드는 양
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _healthRegenDelay{}; ///< 다친 뒤 체력 회복이 다시 시작하기까지
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _staminaRegenDelay{}; ///< 쓴 뒤 스태미나 회복이 다시 시작하기까지
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _deadEyeRegenDelay{}; ///< 끈 뒤 데드아이 회복이 다시 시작하기까지
        PROPERTY( Name = "exhaustRatio", Required, Min = 0.0, Max = 1.0 )
        float32 _exhaustRatio{ 0.0f }; ///< 바닥난 스태미나가 이 비율까지 차야 다시 달린다

        /** @brief 코어 @p core 일 때의 게이지 회복 배율입니다(0 이면 `_minRegenScale`, 가득이면 1). 플레이어와 말이 함께 쓴다. */
        float32 computeRegenScale( float32 core ) const;
    };

    /** @brief 데드아이 단계 하나입니다. */
    REFLECT()
    struct WesternSlowAimLevelDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.01, Max = 1.0 )
        float32 _timeScale{ 0.5f }; ///< 켜 둔 동안의 시간 배율
        PROPERTY( Min = 1 )
        int32 _level{ 1 };
        PROPERTY( Name = "marks", Min = 0 )
        int32 _markCount{ 0 }; ///< 표시할 수 있는 개수(0이면 표시 없이 느려지기만 한다)
        PROPERTY( Name = "hunts", Min = 0 )
        int32 _huntCount{ 0 }; ///< 이 단계가 열리는 데 필요한 지금까지의 사냥 수(단계가 오를수록 같거나 커야 한다 — `WesternCatalog::findSlowAimLevelForHuntCount`)
    };

    /** @brief 동물 크기입니다. 크기마다 알맞은 무기가 다릅니다. */
    ENUM()
    enum class WesternAnimalSize : uint8
    {
        Small = 0,
        Medium,
        Large,
    };

    /** @brief 동물 한 종입니다. */
    REFLECT()
    struct WesternAnimalDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "loot" )
        hashed_string _lootTable{}; ///< 손질하면 굴리는 전리품 테이블(고기, 깃털 등이며 `LootCatalog` 의 것이다)
        PROPERTY( Name = "pelt", Min = 0.0 )
        float32 _peltPrice{ 1.0f }; ///< 3성 가죽 값(달러)
        PROPERTY( Name = "carcass", Min = 0.0 )
        float32 _carcassPrice{ 2.0f }; ///< 3성 사체 값
        PROPERTY( Min = 0.1 )
        float32 _decayHours{ 48.0f }; ///< 사체가 다 썩는 게임 시간(반이 지나면 한 단계 떨어진다)
        PROPERTY( Min = 1, Max = 3 )
        int32 _quality{ 3 }; ///< 이 개체의 원래 품질(1..3)
        PROPERTY()
        WesternAnimalSize _size{ WesternAnimalSize::Medium };
    };

    /** @brief 사냥에 쓴 무기의 아이템 조각입니다(`<WesternHuntWeapon sizes="Small" ruinsPelt="true"/>`). 조각이 없는 무기는 크기 감점 없이 친다. */
    REFLECT()
    struct SW_KIT_API WesternHuntWeaponFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "WesternHuntWeapon";

        PROPERTY( Name = "sizes" )
        vector<WesternAnimalSize> _listSize{ WesternAnimalSize::Small, WesternAnimalSize::Medium, WesternAnimalSize::Large }; ///< 알맞은 크기(`sizes="Small,Medium"`)이며, 아니면 한 단계 떨어진다
        PROPERTY()
        bool _bRuinsPelt{ false }; ///< 폭발물이라 가죽을 못 쓴다

        /** @brief 스키마 칸을 읽습니다. 모르는 크기 · 빈 크기 목록은 오류이고 false 입니다. */
        [[nodiscard]] bool load( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 명중 부위 하나입니다. */
    REFLECT()
    struct WesternHitZoneDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _penalty{ 0 }; ///< 떨어지는 등급
    };

    /** @brief `<PeltGrade>` 의 칸입니다. */
    REFLECT()
    struct WesternPeltGradeParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "scales" )
        vector<float32> _listScale{}; ///< 0..3 성의 값 배율 넷
    };

    /** @brief `<WesternCatalog>` 루트 속성의 스키마입니다. */
    REFLECT()
    struct WesternCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _currency;
        PROPERTY( Min = 0 )
        int32 _extraHitPenalty{ 1 }; ///< 첫 발 뒤 한 발마다 떨어지는 등급
    };

    /** @brief `<Honor>` 의 값 범위(최소 · 최대 · 시작)입니다. 시작은 범위 안이어야 합니다. */
    REFLECT()
    struct WesternHonorRangeDef
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _min{ -1000 };
        PROPERTY( Min = "_min" )
        int32 _max{ 1000 };
        PROPERTY( Min = "_min", Max = "_max" )
        int32 _start{ 0 };
    };

    /** @brief `<Honor><Tier>` 하나의 경계입니다(효과는 `WesternHonorTierDef`). */
    REFLECT()
    struct WesternHonorTierBoundDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        int32 _min{ 0 }; ///< 이 단계가 시작하는 명예 값
    };

    /** @brief 무기 손질 규칙입니다(레드 데드 2 의 총기 상태 — 쏠수록 더러워져 성능이 떨어지고 총포상에서 닦으면 돌아옵니다. 망가지지 않습니다). `foulPerShot` 0 이면 더러워지지 않습니다. */
    REFLECT()
    struct WesternWeaponCareDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Max = 100 )
        int32 _foulPerShot{ 0 }; ///< 한 발마다 쌓이는 때
        PROPERTY( Min = 1, Max = 100 )
        int32 _dirtyAt{ 100 }; ///< 때가 이만큼 차면 성능이 떨어진다
        PROPERTY( Min = 0, Max = 3 )
        int32 _starPenalty{ 1 }; ///< 더러운 총으로 잡은 사냥감에서 떨어지는 등급
        PROPERTY( Min = 0 )
        int32 _cleanCost{ 0 }; ///< 총포상의 손질 값(카탈로그 통화)
    };

    /** @brief 가게에서 산 것을 몸에 그리는 규칙입니다(`<Store>`). 가게를 여는 맵은 반드시 적습니다. */
    REFLECT()
    struct WesternStoreDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _bagItem{}; ///< 짐을 든 동안 몸에 함께 그리는 봉투(진열 메시 이름의 아이템 자리)
        PROPERTY( Required, Name = "styleCategories" )
        vector<hashed_string> _listStyleCategory{}; ///< 시술로 다루는 아이템 분류(분류마다 하나만 걸치고 훔치지 못한다)
    };

    /** @brief 살 수 있는 부동산 · 사업 하나입니다. 산 뒤 `periodDays` 게임 일마다 `income` 이 들어옵니다. */
    REFLECT()
    struct WesternBusinessDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _price{ 0 };
        PROPERTY( Min = 1 )
        int32 _income{ 1 };
        PROPERTY( Min = 1 )
        int32 _periodDays{ 7 };
        PROPERTY()
        hashed_string _owner{}; ///< 이 주인공(`WesternProtagonistComponent` 의 id)만 산다. 비면 누구나 산다
    };

    /** @brief `<Haul>` — 잡은 사체를 들어 말에 실어야 가진 것이 되는 규칙입니다(레드 데드 2 의 사체 운반). 적지 않으면(`capacity` 0) 꺼져 있어 잡은 사체가 바로 가진 것이 됩니다. */
    REFLECT()
    struct WesternHaulDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int32 _capacity{ 0 }; ///< 말에 싣는 사체 수
    };

    /** @brief 길목에 매복하는 습격자 한 종류입니다. `id` 는 매복 구성 표(`*.spawns.xml`)의 `<Entry id>` 입니다(누가 몇이나 서는지는 그 표가 정한다). */
    REFLECT()
    struct WesternRaiderDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "damage", Min = 0.0 )
        float32 _damagePerSecond{ 0.0f }; ///< 서 있는 동안 곁의 기수 체력 코어를 초당 깎는 양
        PROPERTY( Min = 0 )
        int32 _reward{ 0 }; ///< 쓰러뜨리면 얻는 돈(카탈로그 통화)
    };

    /**
     * @class WesternCatalog
     * @brief 서부극 키트의 XML 하나를 읽는 카탈로그입니다. 형식은 다음과 같습니다.
     * @code
     *     <WesternCatalog currency="Dollar" extraHitPenalty="1">
     *       <Crime id="murder" bounty="50" wanted="2" reputation="-40" reportTime="20"/>
     *       <Region id="lemoyne" wantedCooldown="60" disguiseScale="2" maskedBountyScale="0.5" bountyDecayPerDay="1" maxWanted="5"/>
     *       <Pursuit level="1" name="Search" lawmen="2"/><Pursuit level="3" name="Manhunt" lawmen="8" shootOnSight="true" bountyHunter="true"/>
     *       <Honor min="-1000" max="1000" start="0">
     *         <Tier name="Outlaw" min="-1000" discount="-0.1" flag="honor_low"/><Tier name="Neutral" min="-200"/>
     *         <Action id="help_stranger" delta="25"/>
     *       </Honor>
     *       <Horse id="arabian" health="90" stamina="120" speed="1.2" courage="0.7" gallopDrain="12" coreDrain="2" gallopCoreDrain="6" healthRegenRatio="0.02" healthRegenDelay="3" staminaRegenRatio="0.1" staminaRegenDelay="1" exhaustRatio="0.25"/>
     *       <Bond level="1" xp="0"/><Bond level="2" xp="100" unlocks="rear" stamina="10" fearResist="0.1"/>
     *       <BondExperience ride="0.1" brush="15" feed="10" calm="5" brushCooldown="6"/>
     *       <Survival comfortMin="5" comfortMax="30" coreDrain="1.5" temperatureDrain="0.5" minRegenScale="0.2" deadEyeDrain="20" healthRegenDelay="4" staminaRegenDelay="1" deadEyeRegenDelay="2" exhaustRatio="0.2"/>
     *       <SlowAim level="1" timeScale="0.5" marks="0"/><SlowAim level="2" timeScale="0.4" marks="3" hunts="5"/>
     *       <Animal id="deer" size="Medium" quality="3" pelt="1.5" carcass="3" decayHours="48" loot="deer_parts"/>
     *       <HitZone id="head" penalty="0"/><HitZone id="body" penalty="1"/>
     *       <PeltGrade scales="0,0.3,0.6,1"/>
     *       <WeaponCare foulPerShot="20" dirtyAt="100" starPenalty="1" cleanCost="2"/>
     *       <Store bagItem="paper_bag" styleCategories="Hair,Tattoo"/>
     *       <Business id="saloon" price="100" income="12" periodDays="7" owner="gunslinger"/>
     *       <Haul capacity="2"/>
     *       <Raider id="rustler" damage="2" reward="12"/>
     *     </WesternCatalog>
     * @endcode
     * @details 음식 · 옷 · 사냥 무기는 공통 `ItemCatalog` 의 아이템 조각(`WesternFoodFragment` · `WesternClothingFragment` · `WesternHuntWeaponFragment`)이다(언리얼 Lyra 아이템 조각 자리).
     */
    class SW_KIT_API WesternCatalog : public XMLCatalog<WesternCatalog>
    {
        friend class XMLCatalog<WesternCatalog>;

    public:
        static constexpr const utf8* kHonorFactionID = "western.honor"; ///< 명예가 쓰는 평판 세력 id(키트 접두어를 붙인다)
        /** @brief 명예 세력의 형식 있는 키입니다(`getHonorReputation().find`) — 다른 카탈로그의 키로 찾으면 컴파일 오류다. */
        static CatalogKey<FactionDef> getHonorFactionKey() { return CatalogKey<FactionDef>{ hashed_string( kHonorFactionID ) }; }
        /** @brief 이 데이터 종류입니다(등록은 `WesternCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 접미사가 없어 타입 있는 참조 `AssetRef<WesternCatalog>` 는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( "western", {} );

        WesternCatalog();

        /** @brief 범죄 · 지역 · 추적과 화폐입니다(`<Crime>` · `<Region>` · `<Pursuit>`). `LawState` 가 빌려 씁니다. */
        const LawCatalog&       getLawCatalog() const { return _law; }
        const WesternHorseDef*  findHorse( const hashed_string& id ) const { return _horseCatalog.find( id ); }
        const WesternAnimalDef* findAnimal( const hashed_string& id ) const { return _animalCatalog.find( id ); }
        /** @brief 전리품 테이블(`loot`)을 적은 첫 동물입니다. 없으면 nullptr 입니다. */
        const WesternAnimalDef* findAnimalWithLoot() const
        {
            return _animalCatalog.findIf( []( const WesternAnimalDef& animal )
            { return animal._lootTable.empty() == false; } );
        }
        const WesternHitZoneDef*     findHitZone( const hashed_string& id ) const { return _hitZoneCatalog.find( id ); }
        const WesternHonorActionDef* findHonorAction( const hashed_string& id ) const { return _honorActionCatalog.find( id ); }
        const WesternHonorTierDef*   findHonorTier( const hashed_string& name ) const;
        /** @brief 데드아이 단계 @p level 이하에서 가장 높은 것을 반환합니다. 없으면 nullptr 을 반환합니다. */
        const WesternSlowAimLevelDef* findSlowAimLevel( int32 level ) const;
        /** @brief 지금까지 @p huntCount 번 사냥했을 때 열린 가장 높은 데드아이 단계 번호입니다(`hunts` 가 그 수 이하인 단계 가운데). 열린 단계가 없으면 0 입니다. */
        int32 findSlowAimLevelForHuntCount( int32 huntCount ) const;
        /** @brief 유대 단계 @p level 이하에서 가장 높은 것을 반환합니다. 없으면 nullptr 을 반환합니다. */
        const WesternBondLevelDef* findBondLevel( int32 level ) const;

        const vector<WesternBondLevelDef>& getBondLevels() const { return _listBondLevel; }
        /** @brief 유대 단계 사이의 경험치 테이블(기반 `ExperienceCurve`)입니다. 레벨 L 은 `getBondLevels()[L − 1]` 단계입니다. */
        const ExperienceCurve&       getBondCurve() const { return _bondCurve; }
        const WesternBondExperience& getBondExperience() const { return _bondExperience; }
        const WesternBreedingDef&    getBreeding() const { return _breeding; }
        const WesternSurvivalDef&    getSurvival() const { return _survival; }
        const WesternWeaponCareDef&  getWeaponCare() const { return _weaponCare; }
        /** @brief 가게 규칙(`<Store>`)입니다. 적지 않았으면 nullptr 입니다. */
        const WesternStoreDef*    findStore() const { return _store._bagItem.empty() ? nullptr : &_store; }
        const WesternBusinessDef* findBusiness( const hashed_string& id ) const { return _businessCatalog.find( id ); }
        /** @brief 사체를 들어 옮기는 규칙(`<Haul>`)입니다. 적지 않았으면 nullptr 입니다. */
        const WesternHaulDef*   findHaul() const { return _haul._capacity > 0 ? &_haul : nullptr; }
        const WesternRaiderDef* findRaider( const hashed_string& id ) const { return _raiderCatalog.find( id ); }
        /** @brief 명예 세력 하나가 가진 평판 카탈로그입니다(`ReputationState` 가 빌려 씁니다). */
        const ReputationCatalog& getHonorReputation() const { return _honorReputation; }
        /** @brief 등급(0..3)의 값 배율입니다. */
        float32       getGradeScale( int32 stars ) const;
        int32         getExtraHitPenalty() const { return _extraHitPenalty; }
        hashed_string getCurrency() const { return _law.getCurrency(); }

    private:
        static constexpr const utf8* kXMLRootName = "WesternCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadPeltGrade( const XMLNode& node, ValidationContext& context );
        /** @brief `<Honor>` 를 읽습니다. 범위가 깨졌으면 세력을 넣지 않고, 단계 · 행동의 스키마 오류는 그것만 빼고 false 입니다. */
        [[nodiscard]] bool loadHonor( const XMLNode& node, ValidationContext& context );
        // 법 원소는 `LawCatalog` 의 읽기에 넘긴다
        [[nodiscard]] bool loadCrime( const XMLNode& node, ValidationContext& context ) { return _law.loadCrime( node, context ); }
        [[nodiscard]] bool loadRegion( const XMLNode& node, ValidationContext& context ) { return _law.loadRegion( node, context ); }
        [[nodiscard]] bool loadPursuit( const XMLNode& node, ValidationContext& context ) { return _law.loadPursuit( node, context ); }

    private:
        XMLCatalogFieldList<WesternCatalog> _elementRows{};
        GameCatalog<WesternHorseDef>        _horseCatalog{ _elementRows.add<&WesternCatalog::_horseCatalog>( "Horse" ) };
        GameCatalog<WesternAnimalDef>       _animalCatalog{ _elementRows.add<&WesternCatalog::_animalCatalog>( "Animal" ) };
        GameCatalog<WesternHitZoneDef>      _hitZoneCatalog{ _elementRows.add<&WesternCatalog::_hitZoneCatalog>( "HitZone" ) };
        GameCatalog<WesternHonorActionDef>  _honorActionCatalog;
        GameCatalog<WesternBusinessDef>     _businessCatalog{ _elementRows.add<&WesternCatalog::_businessCatalog>( "Business" ) };
        GameCatalog<WesternRaiderDef>       _raiderCatalog{ _elementRows.add<&WesternCatalog::_raiderCatalog>( "Raider" ) };
        vector<WesternHonorTierDef>         _listHonorTier;                                                                         ///< 낮은 값부터
        vector<WesternBondLevelDef>         _listBondLevel{ _elementRows.add<&WesternCatalog::_listBondLevel>( "Bond" ) };          ///< 낮은 단계부터
        vector<WesternSlowAimLevelDef>      _listSlowAimLevel{ _elementRows.add<&WesternCatalog::_listSlowAimLevel>( "SlowAim" ) }; ///< 낮은 단계부터
        vector<float32>                     _listGradeScale;                                                                        ///< 등급 0..3
        ReputationCatalog                   _honorReputation;
        WesternBondExperience               _bondExperience{ _elementRows.add<&WesternCatalog::_bondExperience>( "BondExperience" ) };
        WesternBreedingDef                  _breeding{ _elementRows.add<&WesternCatalog::_breeding>( "Breeding" ) };
        ExperienceCurve                     _bondCurve; ///< 단계 사이 경험치(정렬한 `_listBondLevel` 의 임계값 차이)
        WesternSurvivalDef                  _survival{ _elementRows.add<&WesternCatalog::_survival>( "Survival" ) };
        WesternWeaponCareDef                _weaponCare{ _elementRows.add<&WesternCatalog::_weaponCare>( "WeaponCare" ) };
        WesternStoreDef                     _store{ _elementRows.add<&WesternCatalog::_store>( "Store" ) };
        WesternHaulDef                      _haul{ _elementRows.add<&WesternCatalog::_haul>( "Haul" ) };
        LawCatalog                          _law;
        int32                               _extraHitPenalty; ///< 첫 발 뒤 한 발마다 떨어지는 등급
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<WesternCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, WesternCatalog );
} // namespace sw

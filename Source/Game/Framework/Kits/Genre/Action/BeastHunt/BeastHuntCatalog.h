/**
 * @file BeastHuntCatalog.h
 * @brief 수렵 데이터(`*.beasthunt.xml`) — 무기(연속 동작 · 예리도 · 탄창) · 방어구 · 방어구 스킬 · 세트 보너스 · 식사 · 인원별 체력 · 대형 괴물 · 영역 다툼 상대입니다.
 * @details 부위 파괴 · 절단 · 갈무리는 `<Strike>`(`StrikeRules`), 괴물 체력 · 경직은 `<Health>`(`HealthRules`), 분노는 `<Rage>`(`AwakeningRules`), 갈무리 표는 전리품 카탈로그를 그대로 씁니다.
 *          부위의 `_damageScale` 이 곧 육질입니다. 예리도 단계의 `minHitzone` 보다 낮은 부위를 근접 무기로 치면 튕깁니다(몬스터 헌터).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntBoard.h"
#include "Game/Framework/Runtime/Base/GameData/CountTierUtil.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/AwakeningGauge.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 속성 탄이 게이지를 채우면 괴물에게 거는 효과입니다. */
    ENUM()
    enum class BeastHuntElementEffect : uint8
    {
        Burn = 0, ///< 초당 `_strength` 피해
        Slow,     ///< 빠르기를 `_strength` 비율만큼 늦춘다
        Stun,     ///< 지속 동안 아무것도 못 한다
    };

    /** @brief 속성 하나입니다(`<Element id="fire" effect="Burn" …/>`). 원거리 무기의 탄과 인계선이 씁니다. */
    REFLECT()
    struct BeastHuntElementDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Required )
        BeastHuntElementEffect _effect{ BeastHuntElementEffect::Burn };
        PROPERTY( Min = 1.0 )
        float32 _threshold{ 100.0f }; ///< 게이지가 여기 차면 효과가 난다
        PROPERTY( Min = 0.0 )
        float32 _thresholdGrowth{ 0.0f }; ///< 효과가 날 때마다 문턱에 더한다(괴물의 내성)
        PROPERTY( Min = 0.0 )
        float32 _gaugePerHit{ 30.0f }; ///< 탄 하나가 채우는 게이지(괴물 약점 배율을 곱한다)
        PROPERTY( Min = 0 )
        int32 _ammo{ 6 };
        PROPERTY( Min = 0.1, Units = s )
        Duration _duration{ Duration::fromSeconds( 5 ) };
        PROPERTY( Min = 0.0 )
        float32 _strength{ 0.0f };
        PROPERTY( Min = 1.0 )
        float32 _wetScale{ 1.0f }; ///< 괴물이 물웅덩이에 서 있으면 지속에 곱한다
    };

    /** @brief 괴물의 속성 약점 하나입니다(`<Weakness element scale/>`, 적지 않은 속성은 1 배). */
    REFLECT()
    struct BeastHuntWeaknessDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _element{};
        PROPERTY( Min = 0.0 )
        float32 _scale{ 1.0f };
    };

    /** @brief 순찰 지점 하나입니다(`<Waypoint x z/>`). */
    REFLECT()
    struct BeastHuntWaypointDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        float32 _x{ 0.0f };
        PROPERTY( Required )
        float32 _z{ 0.0f };
    };

    /** @brief 부위가 잘리면 떨어지는 무기입니다(`<Heavy part …/>`, 호라이즌의 뜯어낸 중화기). `_part` 가 비면 없습니다. */
    REFLECT()
    struct BeastHuntHeavyDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _part{}; ///< `<Part name>`. 잘리는 부위여야 한다
        PROPERTY()
        string _name{};
        PROPERTY()
        StrikeKind _kind{ StrikeKind::Blunt };
        PROPERTY( Min = 0.1 )
        float32 _reach{ 4.0f };
        PROPERTY( Min = 0.0 )
        float32 _damage{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _poise{ 50.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _windup{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _recovery{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Min = 1 )
        int32 _ammo{ 3 }; ///< 다 쓰면 버리고 원래 무기로 돌아간다
    };

    /** @brief 무기 동작의 쓰임입니다. */
    ENUM()
    enum class BeastHuntMoveKind : uint8
    {
        Combo = 0, ///< 땅 위 연속 동작의 한 마디
        Jump,      ///< 점프 입력이 내는 공격(위를 친다)
        Focus,     ///< 집중 모드에서 열린 상처를 겨눠 터뜨리는 공격
    };

    /** @brief 무기 동작 하나입니다. */
    REFLECT()
    struct BeastHuntMoveDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.0, Units = s )
        Duration _windup{ Duration::fromMilliseconds( 200 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _recovery{ Duration::fromMilliseconds( 300 ) };
        PROPERTY( Min = 0.0 )
        float32 _damage{ 10.0f };
        PROPERTY( Min = 0.0 )
        float32 _poise{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _mount{ 0.0f }; ///< 점프 공격이 쌓는 올라타기 값
        PROPERTY()
        BeastHuntMoveKind _kind{ BeastHuntMoveKind::Combo };
        PROPERTY()
        bool _bHeavy{ false }; ///< 상처를 터뜨리는 강타
    };

    /** @brief 예리도 단계 하나입니다(`<Sharpness points scale minHitzone/>`, 위에 적은 것부터 씁니다). */
    REFLECT()
    struct BeastHuntSharpnessDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        int32 _points{ 10 }; ///< 이 단계에서 버티는 타격 수
        PROPERTY( Min = 0.0 )
        float32 _scale{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _minHitzone{ 0.0f }; ///< 육질이 이보다 낮은 부위는 튕긴다
    };

    /** @brief 무기 하나입니다. 근접은 `<Sharpness>`, 원거리는 탄창(`magazine` > 0)을 씁니다. */
    REFLECT()
    struct BeastHuntWeaponDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY()
        StrikeKind _kind{ StrikeKind::Slash };
        PROPERTY( Min = 0.1 )
        float32 _reach{ 2.5f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _moveScale{ 0.5f }; ///< 동작 중 걷는 빠르기 배율
        PROPERTY( Min = 0 )
        int32 _magazine{ 0 };
        PROPERTY( Min = 0 )
        int32 _reserve{ 0 };
        PROPERTY( Min = 0.0, Units = s )
        Duration _reload{ Duration::fromSeconds( 1 ) };

        vector<BeastHuntMoveDef>      _listMove{};
        vector<BeastHuntSharpnessDef> _listSharpness{};

        bool isRanged() const { return _magazine > 0; }
    };

    /** @brief 방어구 조각 하나입니다. `<Stats>` 의 값은 스킬 포인트입니다. 이름은 앞에 적은 `<Skill id>` 이고 모르는 이름은 읽기 오류입니다. */
    REFLECT()
    struct BeastHuntArmorDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY()
        hashed_string _set{};

        StatBlock _points{};
    };

    /** @brief 방어구 스킬이 바꾸는 값입니다(`BeastHuntEffects` 의 칸). */
    ENUM()
    enum class BeastHuntSkillEffect : uint8
    {
        Attack = 0, ///< 주는 피해 비율
        Guard,      ///< 받는 피해를 줄이는 비율
        Sharpness,  ///< 예리도 비율
        Trapper,    ///< 덫 비율
        Health,     ///< 최대 체력
        Carve,      ///< 갈무리 횟수
    };

    /** @brief 방어구 스킬 하나입니다(`<Skill id="attack" effect="Attack" …/>`). 포인트 `perLevel` 마다 한 단계, 효과는 단계 × `value` 입니다. */
    REFLECT()
    struct BeastHuntSkillDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{}; ///< `<Stats>` 가 포인트를 적는 이름이다
        PROPERTY( Required )
        BeastHuntSkillEffect _effect{ BeastHuntSkillEffect::Attack };
        PROPERTY( Min = 1 )
        int32 _perLevel{ 2 };
        PROPERTY( Min = 1 )
        int32 _maxLevel{ 3 };
        PROPERTY( Min = 0.0 )
        float32 _value{ 0.1f };
    };

    /** @brief 세트 효과 한 단계(`<Bonus count="3"><Stats attack="1"/></Bonus>`)입니다. 그 세트를 `count` 벌 입으면 스킬 포인트를 더합니다. */
    REFLECT()
    struct BeastHuntSetBonusDef : public CountTierDef
    {
        REFLECT_BODY();

        StatBlock _points{};
    };

    /** @brief 방어구 세트 하나(`<Set id="mire">`)입니다. `<Armor set>` 이 이 id 를 가리키고, 채운 단계가 모두 걸립니다(`CountTierUtil`). */
    REFLECT()
    struct BeastHuntSetDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};

        vector<BeastHuntSetBonusDef> _listBonus{};
    };

    /** @brief `<Loadout>` 의 `<Piece>` 한 줄입니다. */
    REFLECT()
    struct BeastHuntPieceParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _armor{};
    };

    /** @brief 장비 한 벌(방어구 조각 묶음)입니다. */
    REFLECT()
    struct BeastHuntLoadoutDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};

        vector<hashed_string> _listArmor{};
    };

    /**
     * @brief 출발 전 식사 하나입니다. `<Stats>` 는 스킬 포인트, `<Cost item count/>` 는 야영지에서 요리할 때 쓰는 재료입니다.
     * @details 재료가 있는 식사는 요리해야 고를 수 있습니다. `duration` 은 사냥 중에만 흐르는 효과 시간이며 0 이면 한 사냥 내내입니다.
     *          시간제 식사는 최대 체력(`BeastHuntSkillEffect::Health`)을 줄 수 없습니다(효과가 끝날 때 체력 상한이 바뀌지 않게).
     */
    REFLECT()
    struct BeastHuntMealDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Min = 0.0, Units = s )
        Duration _duration{};

        StatBlock     _points{};
        ItemStackList _cost{};
    };

    /** @brief 바이옴 계절 하나입니다. 사냥 한 번마다 다음 계절로 넘어가며 적은 차례로 돕니다(`<Season>` 이 없으면 계절이 없다). */
    REFLECT()
    struct BeastHuntSeasonDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Min = 0.0 )
        float32 _damageScale{ 1.0f }; ///< 괴물 공격 피해 배율
        PROPERTY( Min = 0.1 )
        float32 _rivalDelayScale{ 1.0f }; ///< 영역 다툼 상대가 나타나기까지의 배율
        PROPERTY()
        hashed_string _gatherTable{}; ///< 이 계절에 사냥을 마치면 야영지가 채집해 두는 표
    };

    /** @brief 참가 인원별 괴물 체력 배율입니다. */
    REFLECT()
    struct BeastHuntPartyDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1, Max = 4 )
        int32 _members{ 1 };
        PROPERTY( Min = 0.1 )
        float32 _healthScale{ 1.0f };
    };

    /** @brief 괴물의 공격 하나입니다(앞 부채꼴, `halfAngle` 180 이면 둘레). */
    REFLECT()
    struct BeastHuntAttackDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.0 )
        float32 _damage{ 15.0f };
        PROPERTY( Min = 0.1 )
        float32 _reach{ 3.0f };
        PROPERTY( Min = 1.0, Max = 180.0 )
        Radians _halfAngle{ Radians::fromDegrees( 60.0f ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _windup{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _interval{ Duration::fromSeconds( 2 ) };
    };

    /** @brief 영역을 다투러 오는 다른 괴물입니다(`<Rival>`). */
    REFLECT()
    struct BeastHuntRivalDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY( Min = 0.0, Units = s )
        Duration _delay{ Duration::fromSeconds( 20 ) }; ///< 사냥이 시작되고 이만큼 지나 나타난다
        PROPERTY( Min = 0.1, Units = s )
        Duration _fightDuration{ Duration::fromSeconds( 4 ) };
        PROPERTY( Min = 0.0 )
        float32 _damage{ 60.0f }; ///< 싸움이 괴물에게 주는 피해(체력 1 아래로는 내리지 않는다)
        PROPERTY( Min = 0.1 )
        float32 _speed{ 4.0f };
        PROPERTY( Min = 0.1 )
        float32 _range{ 3.0f };
        PROPERTY()
        float32 _startX{ 14.0f };
        PROPERTY()
        float32 _startZ{ 8.0f };
    };

    /** @brief 사냥 대상 하나입니다. */
    REFLECT()
    struct BeastHuntMonsterDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Min = 0.0 )
        float32 _speed{ 3.0f };
        PROPERTY( Min = 0.0 )
        float32 _turnRate{ 2.0f };
        PROPERTY()
        float32 _startX{ 8.0f };
        PROPERTY()
        float32 _startZ{ 0.0f };
        PROPERTY()
        float32 _nestX{ 0.0f };
        PROPERTY()
        float32 _nestZ{ 14.0f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _fleeBelow{ 0.3f }; ///< 체력 비율이 이보다 낮아지면 한 번 둥지로 달아난다
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _captureBelow{ 0.3f }; ///< 함정에 걸린 채 이 아래면 마취로 잡을 수 있다
        PROPERTY( Min = 0.0 )
        float32 _nestRegen{ 5.0f }; ///< 둥지에서 자는 동안의 초당 회복
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _nestWakeRatio{ 0.6f }; ///< 이 비율까지 차면 스스로 깬다
        PROPERTY( Min = 1.0 )
        float32 _wakeDamageScale{ 2.0f }; ///< 자는 괴물의 첫 타격 배율
        PROPERTY( Min = 1 )
        float32 _mountNeed{ 30.0f };
        PROPERTY( Min = 1 )
        int32 _mountAttacks{ 4 }; ///< 올라타 때려 눕히는 데 드는 공격 수
        PROPERTY( Min = 0.1, Units = s )
        Duration _shakeInterval{ Duration::fromSeconds( 2 ) };
        PROPERTY( Min = 0.0 )
        float32 _shakeDamage{ 20.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _trapDuration{ Duration::fromSeconds( 6 ) };
        PROPERTY()
        hashed_string _carveTable{}; ///< 토벌한 몸통의 갈무리 표
        PROPERTY( Min = 0 )
        int32 _carveCount{ 3 };
        PROPERTY()
        hashed_string _captureTable{}; ///< 포획 보상 표
        PROPERTY( Min = 0 )
        int32 _captureRolls{ 3 };
        PROPERTY( Min = 0.0 )
        float32 _sightRange{ 0.0f }; ///< 순찰 중에 사냥꾼을 알아채는 거리(`<Waypoint>` 가 있을 때)

        HealthRules                  _health{};
        StrikeRules                  _strike{};
        AwakeningRules               _rage{};
        BeastHuntRivalDef            _rival{}; ///< `_id` 가 비면 영역 다툼이 없다
        vector<BeastHuntAttackDef>   _listAttack{};
        BeastHuntHeavyDef            _heavy{};
        vector<BeastHuntWeaknessDef> _listWeakness{};
        vector<BeastHuntWaypointDef> _listWaypoint{}; ///< 비면 처음부터 사냥꾼을 안다
    };

    /** @brief 사냥터의 물웅덩이 하나입니다(`<Water id x z radius table/>`). 잠수하면 괴물이 못 보고, 바닥의 것을 한 번 건집니다. */
    REFLECT()
    struct BeastHuntWaterDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        float32 _x{ 0.0f };
        PROPERTY( Required )
        float32 _z{ 0.0f };
        PROPERTY( Min = 0.5 )
        float32 _radius{ 2.0f };
        PROPERTY()
        hashed_string _table{}; ///< 건져 올리는 전리품 표(비면 없다)
    };

    /** @brief 루트 `<BeastHuntCatalog>` 의 속성입니다. */
    REFLECT()
    struct BeastHuntRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int32 _faints{ 2 }; ///< 이만큼까지 캠프에서 되살아난다
        PROPERTY( Min = 0.0, Units = s )
        Duration _carveTime{ Duration::fromSeconds( 30 ) }; ///< 토벌 뒤 갈무리할 시간
        PROPERTY( Min = 1.0 )
        float32 _hunterHealth{ 100.0f };
        PROPERTY( Min = 0.1 )
        float32 _hunterSpeed{ 5.0f };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _focusMoveScale{ 0.4f }; ///< 집중 모드에서 걷는 빠르기 배율
        PROPERTY( Min = 0.0, Units = s )
        Duration _dodgeDuration{ Duration::fromMilliseconds( 600 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _sharpenDuration{ Duration::fromSeconds( 2 ) };
        PROPERTY( Min = 0 )
        int32 _traps{ 1 };
        PROPERTY( Min = 0.1 )
        float32 _trapRadius{ 1.5f };
        PROPERTY( Min = 0 )
        int32 _tranqBombs{ 3 };
        PROPERTY( Min = 1 )
        int32 _tranqNeeded{ 2 };
        PROPERTY( Min = 0.1 )
        float32 _tranqRange{ 8.0f };
        PROPERTY( Min = 0 )
        int32 _potions{ 3 };
        PROPERTY( Min = 0.0 )
        float32 _potionHeal{ 50.0f };
        PROPERTY( Min = 0.1 )
        float32 _carveRange{ 3.0f };
        PROPERTY( Min = 0, Max = 3 )
        int32 _maxAllies{ 3 };
        PROPERTY( Min = 0.0 )
        float32 _allyDamage{ 8.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _allyInterval{ Duration::fromSeconds( 1.5 ) };
        PROPERTY( Min = 1.0 )
        float32 _allyHealth{ 80.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _allyReturn{ Duration::fromSeconds( 10 ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _scanDuration{ Duration::fromSeconds( 6 ) };
        PROPERTY( Min = 0.0, Units = s )
        Duration _scanCooldown{ Duration::fromSeconds( 8 ) };
        PROPERTY( Min = 0 )
        int32 _wires{ 2 }; ///< 인계선 수
        PROPERTY( Min = 0.1 )
        float32 _wireLength{ 8.0f };
        PROPERTY( Min = 0.0 )
        float32 _wireDamage{ 80.0f };
        PROPERTY( Min = 0.0 )
        float32 _wirePoise{ 60.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _glideDuration{ Duration::fromMilliseconds( 1500 ) };
        PROPERTY( Min = 1.0 )
        float32 _glideSpeed{ 2.0f }; ///< 걷는 빠르기 배율
        PROPERTY( Min = 0.1, Units = s )
        Duration _diveDuration{ Duration::fromSeconds( 8 ) }; ///< 숨이 버티는 시간
        PROPERTY( Min = 0.1 )
        float32 _diveSpeed{ 0.6f };
    };

    /**
     * @class BeastHuntCatalog
     * @brief 수렵 키트의 데이터입니다. 인원별 체력 표는 혼자부터 `1 + maxAllies` 명까지 빠짐없이 있어야 합니다.
     */
    class SW_KIT_API BeastHuntCatalog : public XMLCatalog<BeastHuntCatalog>
    {
        friend class XMLCatalog<BeastHuntCatalog>;

    public:
        static constexpr const utf8* kDataKind         = "beasthunt";
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".beasthunt.xml", AssetSuffixRole::Plain },
        };
        static constexpr AssetTypeDesc kAssetType =
            AssetTypeDesc{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        BeastHuntCatalog();

        const BeastHuntRules&              getRules() const { return _rules; }
        const vector<BeastHuntWeaponDef>&  getWeapons() const { return _catalogWeapon.getAll(); }
        const vector<BeastHuntLoadoutDef>& getLoadouts() const { return _catalogLoadout.getAll(); }
        const vector<BeastHuntMealDef>&    getMeals() const { return _catalogMeal.getAll(); }
        const vector<BeastHuntElementDef>& getElements() const { return _catalogElement.getAll(); }
        /** @brief 캠프 말판입니다. `<Board>` 가 없으면 `_size` 가 0 입니다. */
        const BeastHuntBoardDef&         getBoard() const { return _board; }
        const vector<BeastHuntWaterDef>& getWaterPools() const { return _catalogWater.getAll(); }
        const BeastHuntWaterDef*         findWater( const hashed_string& id ) const { return _catalogWater.find( id ); }
        const vector<BeastHuntSkillDef>& getSkills() const { return _catalogSkill.getAll(); }
        const vector<BeastHuntSetDef>&   getSets() const { return _catalogSet.getAll(); }
        /** @brief 벌 @p loadout 이 입은 세트 @p setID 의 방어구 수입니다. */
        int32                             countSetPieces( const BeastHuntLoadoutDef& loadout, const hashed_string& setID ) const;
        const vector<BeastHuntSeasonDef>& getSeasons() const { return _catalogSeason.getAll(); }
        /** @brief 저장이 없는 첫 야영지의 재료입니다(`<Pantry>`). */
        const ItemStackList&               getStarterPantry() const { return _starterPantry; }
        const vector<BeastHuntMonsterDef>& getMonsters() const { return _catalogMonster.getAll(); }
        const BeastHuntArmorDef*           findArmor( const hashed_string& id ) const { return _catalogArmor.find( id ); }
        const BeastHuntMonsterDef*         findMonster( const hashed_string& id ) const { return _catalogMonster.find( id ); }
        /** @brief @p members 명의 체력 배율입니다. 표에 없으면 빈 값입니다. */
        optional<float32> findHealthScale( int32 members ) const;

    private:
        static constexpr const utf8* kXMLRootName = "BeastHuntCatalog";
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadWeapon( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadArmor( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSkill( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSet( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadLoadout( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadMeal( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadParty( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadElement( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadBoard( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadWater( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSeason( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadPantry( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadMonster( const XMLNode& node, ValidationContext& context );

    private:
        BeastHuntRules                   _rules;
        BeastHuntBoardDef                _board;
        GameCatalog<BeastHuntWeaponDef>  _catalogWeapon;
        GameCatalog<BeastHuntArmorDef>   _catalogArmor;
        GameCatalog<BeastHuntSkillDef>   _catalogSkill;
        GameCatalog<BeastHuntLoadoutDef> _catalogLoadout;
        GameCatalog<BeastHuntMealDef>    _catalogMeal;
        GameCatalog<BeastHuntElementDef> _catalogElement;
        GameCatalog<BeastHuntWaterDef>   _catalogWater;
        GameCatalog<BeastHuntMonsterDef> _catalogMonster;
        GameCatalog<BeastHuntSetDef>     _catalogSet;
        vector<BeastHuntPartyDef>        _listParty;
        GameCatalog<BeastHuntSeasonDef>  _catalogSeason;
        ItemStackList                    _starterPantry;
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, BeastHuntCatalog );
} // namespace sw

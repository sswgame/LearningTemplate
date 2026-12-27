/**
 * @file BossRaidCatalog.h
 * @brief 레이드 데이터(`*.raid.xml`) — 관문(보스 · 타격 규칙 · 장판 패턴 · 기믹 · 광폭화) · 직업 · 각인 · 전투 물품입니다.
 * @details 무력화 게이지는 보스 `<Health poiseMax>`(`HealthStateMachine` 의 poise), 머리 · 등 · 부위는 `<Strike>`(`StrikeRules`), 직업 게이지는 `<Identity>`(`AwakeningRules`)를
 *          그대로 씁니다. 스킬 갈래는 스킬 트리(`*.skilltrees.xml`)의 마디를 `<Tripod node>` 로 가리킵니다.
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

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/AwakeningGauge.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Combat/StrikeState.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/AreaIndicatorComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 전투가 읽는 각인 · 스킬 갈래 능력치의 이름입니다. 그 밖의 이름을 적은 각인은 카탈로그가, 갈래는 판을 열 때 거절한다. */
    struct BossRaidStat
    {
        static constexpr utf8 kDamage[]      = "damage";
        static constexpr utf8 kStagger[]     = "stagger";
        static constexpr utf8 kCooldown[]    = "cooldown";
        static constexpr utf8 kRange[]       = "range";
        static constexpr utf8 kDestruction[] = "destruction";
        static constexpr utf8 kCounter[]     = "counter"; ///< 0 보다 크면 반격할 수 있는 스킬이 된다
        static constexpr utf8 kBack[]        = "back";    ///< 등 뒤 피해 배율. 사람의 값이라 각인만 준다
        static constexpr utf8 kHealth[]      = "health";  ///< 최대 체력 배율. 사람의 값이라 각인만 준다

        static constexpr const utf8* kArrSkillName[]     = { kDamage, kStagger, kCooldown, kRange, kDestruction, kCounter };
        static constexpr const utf8* kArrEngravingName[] = { kDamage, kStagger, kCooldown, kRange, kDestruction, kCounter, kBack, kHealth };
    };

    /** @brief 단계 기믹의 종류입니다. 실패하면 전멸합니다. */
    ENUM()
    enum class BossRaidMechanicKind : uint8
    {
        Position = 0, ///< 제한 시간 끝에 모두가 안전 자리 안에 있어야 한다
        Order,        ///< 플레이어가 기둥을 알려 준 순서대로 밟는다
        Color,        ///< 각자 받은 색 자리에 서 있어야 한다
        Stagger,      ///< 제한 시간 안에 무력화 게이지를 깨야 한다
    };

    /** @brief 장판을 놓는 방법입니다. */
    ENUM()
    enum class BossRaidAim : uint8
    {
        Front = 0, ///< 보스 자리에서 보스가 보는 쪽
        Target,    ///< 고른 공격대원의 자리(원) 또는 그쪽(부채꼴 · 직선)
        Around,    ///< 보스를 가운데에 둔다
    };

    /** @brief `<Skill>` 의 `<Tripod>` 한 줄입니다. */
    REFLECT()
    struct BossRaidSkillModifierParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _node{};
    };

    /** @brief 스킬 하나입니다. `<Skill>` 아래의 `<Tripod node="…"/>` 는 스킬 트리 마디입니다. */
    REFLECT()
    struct BossRaidSkillDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Min = 0.0 )
        float32 _damage{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _stagger{ 0.0f };
        PROPERTY( Min = 0.0 )
        float32 _range{ 2.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _cooldown{ Duration::fromSeconds( 1 ) };
        PROPERTY( Min = 0.0, Tooltip = "Part damage multiplier (destruction)" )
        float32 _destruction{ 1.0f };
        PROPERTY()
        bool _bCounter{ false }; ///< 카운터 스킬

        vector<hashed_string> _listTripod{};
    };

    /** @brief 직업 하나입니다. */
    REFLECT()
    struct BossRaidClassDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Required )
        hashed_string _tripodTree{};
        PROPERTY( Min = 1.0 )
        float32 _maxHealth{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _speed{ 5.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Party damage taken while this class is in identity" )
        float32 _partyGuard{ 1.0f };

        AwakeningRules           _identity{};
        vector<BossRaidSkillDef> _listSkill{};
    };

    /** @brief 각인 하나입니다. `<Stats>` 는 단계 하나의 보정입니다(이름은 `BossRaidStat::kArrEngravingName`). */
    REFLECT()
    struct BossRaidEngravingDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Min = 1 )
        int32 _maxLevel{ 3 };

        StatBlock _statsPerLevel{};
    };

    /** @brief 바닥 장판 공격 하나입니다. */
    REFLECT()
    struct BossRaidPatternDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        BossRaidAim _aim{ BossRaidAim::Front };
        PROPERTY()
        AreaShapeKind _shape{ AreaShapeKind::Circle };
        PROPERTY( Min = 0.1 )
        float32 _radius{ 3.0f };
        PROPERTY( Min = 0.0 )
        float32 _innerRadius{ 0.0f };
        PROPERTY( Min = 1.0, Max = 180.0 )
        Radians _halfAngle{ Radians::fromDegrees( 45.0f ) }; ///< 부채꼴 반각
        PROPERTY( Min = 0.1 )
        float32 _width{ 2.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _windup{ Duration::fromSeconds( 1.2 ) };
        PROPERTY( Min = 0.0 )
        float32 _damage{ 30.0f };
        PROPERTY()
        bool _bCounterable{ false };
        PROPERTY()
        hashed_string _part{}; ///< 이 부위가 부서지면 이 패턴은 나오지 않는다(비면 늘 나온다)
    };

    /** @brief 단계 기믹 하나입니다. */
    REFLECT()
    struct BossRaidMechanicDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        BossRaidMechanicKind _kind{ BossRaidMechanicKind::Position };
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _healthBelow{ 0.5f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _duration{ Duration::fromSeconds( 8 ) };
        PROPERTY( Min = 0.1 )
        float32 _radius{ 1.5f };
    };

    /** @brief 관문 하나입니다. */
    REFLECT()
    struct BossRaidGateDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{};
        PROPERTY( Min = 0 )
        int32 _requiredItemLevel{ 0 };
        PROPERTY( Min = 0 )
        int32 _itemLevelReward{ 0 };
        PROPERTY( Min = 0 )
        int32 _weeklyGold{ 0 };
        PROPERTY( Min = 0.0 )
        float32 _turnRate{ 2.0f };
        PROPERTY( Min = 1.0, Units = s )
        Duration _enrageTime{ Duration::fromSeconds( 120 ) };
        PROPERTY( Min = 1.0 )
        float32 _enrageDamageScale{ 4.0f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _patternInterval{ Duration::fromSeconds( 2 ) };
        PROPERTY( Min = 0 )
        int32 _revives{ 1 };

        HealthRules                 _health{};
        StrikeRules                 _strike{};
        vector<BossRaidPatternDef>  _listPattern{};
        vector<BossRaidMechanicDef> _listGimmick{};
    };

    /** @brief 루트 `<BossRaidCatalog>` 의 속성입니다. */
    REFLECT()
    struct BossRaidRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int32 _startItemLevel{ 1300 };
        PROPERTY( Min = 0, Units = s )
        Duration _weekResetOffset{}; ///< 1970-01-01(목) 0 시에서 주가 바뀌는 때까지
        PROPERTY( Min = 0 )
        int32 _skillPoints{ 4 };
        PROPERTY( Min = 0 )
        int32 _engravingPoints{ 4 };
        PROPERTY( Min = 0 )
        int32 _gemCount{ 2 };
        PROPERTY( Min = 0.0 )
        float32 _gemDamage{ 0.3f };
        PROPERTY( Min = 0.0, Max = 0.9 )
        float32 _gemCooldownCut{ 0.2f };
        PROPERTY( Min = 0 )
        int32 _potionCount{ 3 };
        PROPERTY( Min = 0.0 )
        float32 _potionHeal{ 40.0f };
        PROPERTY( Min = 0 )
        int32 _grenadeCount{ 2 };
        PROPERTY( Min = 0.0 )
        float32 _grenadeStagger{ 40.0f };
        PROPERTY( Min = 0 )
        int32 _bombCount{ 2 };
        PROPERTY( Min = 0.0 )
        float32 _bombPartDamage{ 60.0f };
        PROPERTY( Min = 1.0 )
        float32 _summonCapacity{ 300.0f }; ///< 소환(에스더) 게이지: 공격대가 준 피해로 찬다
        PROPERTY( Min = 0.0 )
        float32 _summonDamage{ 150.0f };
        PROPERTY( Min = 0.0 )
        float32 _summonStagger{ 80.0f };
        PROPERTY( Min = 0.0 )
        float32 _mvpStaggerWeight{ 2.0f };
        PROPERTY( Min = 0.0 )
        float32 _mvpCounterWeight{ 100.0f };
    };

    /**
     * @class BossRaidCatalog
     * @brief 관문은 적힌 순서가 입장 순서입니다(앞 관문을 이번 주에 깨야 다음을 연다).
     */
    class SW_KIT_API BossRaidCatalog : public XMLCatalog<BossRaidCatalog>
    {
        friend class XMLCatalog<BossRaidCatalog>;

    public:
        static constexpr const utf8* kDataKind         = "raid";
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".raid.xml", AssetSuffixRole::Plain },
        };
        static constexpr AssetTypeDesc kAssetType =
            AssetTypeDesc{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        BossRaidCatalog();

        const BossRaidRules&                getRules() const { return _rules; }
        const vector<BossRaidGateDef>&      getGates() const { return _catalogGate.getAll(); }
        const vector<BossRaidClassDef>&     getClasses() const { return _catalogClass.getAll(); }
        const vector<BossRaidEngravingDef>& getEngravings() const { return _catalogEngraving.getAll(); }

    private:
        static constexpr const utf8* kXMLRootName = "BossRaidCatalog";
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadGate( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadClass( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadEngraving( const XMLNode& node, ValidationContext& context );

    private:
        BossRaidRules                     _rules;
        GameCatalog<BossRaidGateDef>      _catalogGate;
        GameCatalog<BossRaidClassDef>     _catalogClass;
        GameCatalog<BossRaidEngravingDef> _catalogEngraving;
    };

    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, BossRaidCatalog );
} // namespace sw

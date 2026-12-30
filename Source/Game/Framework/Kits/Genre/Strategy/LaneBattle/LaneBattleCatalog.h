/**
 * @file LaneBattleCatalog.h
 * @brief 공격로 대전(MOBA) 한 판의 데이터(`*.lanebattle.xml`)입니다. 챔피언 · 어빌리티 · 아이템 조합 · 유닛 수치와 맵 배치(공격로 · 건물 · 정글 · 수풀)를 읽습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Defense/DefenseState.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/AreaIndicatorComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 어빌리티 · 소환 주문을 겨누는 방식입니다. */
    ENUM()
    enum class LaneAimType : uint8
    {
        Self = 0,  ///< 자기 둘레
        Point,     ///< 지점(사거리 안)
        Direction, ///< 방향
        Unit,      ///< 대상 하나
    };

    /** @brief 어빌리티가 맞은 곳에 하는 일입니다. */
    ENUM()
    enum class LaneAbilityEffect : uint8
    {
        Damage = 0, ///< 적에게 피해
        Heal,       ///< 자기 회복
        Blink,      ///< 겨눈 지점으로 순간 이동
        Ward,       ///< 겨눈 지점에 시야 토템
    };

    /** @brief 어빌리티 · 소환 주문 하나입니다. */
    REFLECT()
    struct LaneAbilityDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        LaneAimType _aim{ LaneAimType::Direction };
        PROPERTY()
        AreaShapeType _shape{ AreaShapeType::Circle };
        PROPERTY()
        LaneAbilityEffect _effect{ LaneAbilityEffect::Damage };
        PROPERTY( Min = 0.0 )
        float32 _range{ 8.0f };
        PROPERTY( Min = 0.0 )
        float32 _radius{ 3.0f }; ///< 원 · 부채꼴의 반지름
        PROPERTY( Min = 0.1 )
        float32 _width{ 1.5f };
        PROPERTY( Min = 0.0 )
        float32 _amount{ 0.0f }; ///< 랭크 1 의 피해 · 회복량
        PROPERTY( Min = 0.0 )
        float32 _amountPerRank{ 0.0f };
        PROPERTY( Min = 0.0, Units = s )
        Duration _cooldown{ Duration::fromSeconds( 6 ) };
    };

    /** @brief 챔피언 하나입니다. */
    REFLECT()
    struct LaneChampionDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 1.0 )
        float32 _health{ 600.0f };
        PROPERTY( Min = 0.0 )
        float32 _attack{ 55.0f };
        PROPERTY( Min = 0.0 )
        float32 _range{ 2.0f };
        PROPERTY( Min = 0.1 )
        float32 _attackTime{ 1.0f };
        PROPERTY( Min = 0.1 )
        float32 _speed{ 6.0f };
        PROPERTY( Min = 0.0 )
        float32 _sight{ 14.0f };
        PROPERTY( Min = 0.0 )
        float32 _growthHealth{ 80.0f };
        PROPERTY( Min = 0.0 )
        float32 _growthAttack{ 4.0f };
        PROPERTY( Required )
        hashed_string _q{};
        PROPERTY( Required )
        hashed_string _w{};
        PROPERTY( Required )
        hashed_string _e{};
        PROPERTY( Required )
        hashed_string _r{}; ///< 궁극기(레벨 6 · 11 · 16 에 랭크가 열린다)
    };

    /** @brief 상점 아이템 하나입니다. `from` 의 아이템을 가지고 있으면 그 값만큼 싸게 사고 재료는 없어집니다(조합 트리). */
    REFLECT()
    struct LaneItemDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _cost{ 0 }; ///< 완성품의 전체 값
        PROPERTY()
        hashed_string _from{}; ///< 첫 재료(없으면 빈칸)
        PROPERTY()
        hashed_string _from2{}; ///< 둘째 재료
        PROPERTY()
        float32 _attack{ 0.0f };
        PROPERTY()
        float32 _health{ 0.0f };
        PROPERTY()
        float32 _speed{ 0.0f };
    };

    /** @brief 챔피언이 아닌 것(미니언 · 포탑 · 본진 · 야생 몬스터)의 수치입니다. */
    REFLECT()
    struct LaneUnitDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{}; ///< `minion` · `turret` · `nexus` · `ward` 는 규칙이 찾는 이름
        PROPERTY( Min = 1.0 )
        float32 _health{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _attack{ 10.0f };
        PROPERTY( Min = 0.0 )
        float32 _range{ 2.0f };
        PROPERTY( Min = 0.1 )
        float32 _attackTime{ 1.0f };
        PROPERTY( Min = 0.0 )
        float32 _speed{ 4.0f };
        PROPERTY( Min = 0.0 )
        float32 _sight{ 10.0f };
        PROPERTY( Min = 0 )
        int32 _gold{ 0 }; ///< 막타 보상
        PROPERTY( Min = 0 )
        int32 _experience{ 0 };
    };

    /** @brief 배치 한 줄의 종류입니다. */
    ENUM()
    enum class LanePlacementType : uint8
    {
        LanePoint = 0, ///< 공격로의 점(`lane` 이름마다 적은 차례, 0 팀 본진에서 1 팀 본진 쪽)
        Turret,
        Nexus,
        Camp,  ///< 야생 몬스터(`unit`)
        Brush, ///< 수풀(중심 x · y, 반지름 `radius`)
        Spawn, ///< 팀의 부활 자리(상점 · 귀환 자리)
    };

    /** @brief 맵에 놓는 것 하나입니다. */
    REFLECT()
    struct LanePlacementDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        LanePlacementType _type{ LanePlacementType::LanePoint };
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _y{ 0.0f };
        PROPERTY( Min = 0 )
        int32 _team{ 0 };
        PROPERTY()
        hashed_string _lane{};
        PROPERTY()
        hashed_string _unit{};
        PROPERTY( Min = 0.0 )
        float32 _radius{ 3.0f };
    };

    /** @brief 루트 `<LaneBattleCatalog>` 의 속성(판 규칙)입니다. */
    REFLECT()
    struct LaneRulesDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1, Max = 5 )
        int32 _teamSize{ 3 };
        PROPERTY( Min = 10.0 )
        float32 _mapSize{ 100.0f };
        PROPERTY( Required )
        string _draft{}; ///< 밴픽 차례(`DraftState::Rules::parseTurns`). 블라인드면 쓰지 않는다
        PROPERTY( Min = 0.1 )
        float32 _draftTime{ 20.0f };
        PROPERTY()
        uint8 _bBlind{ 0 };
        PROPERTY( Min = 0.0 )
        float32 _swapTime{ 0.0f }; ///< 고르기 뒤 같은 팀끼리 챔피언을 바꾸는 시간(초)
        PROPERTY( Min = 0.0 )
        float32 _firstWave{ 10.0f };
        PROPERTY( Min = 1.0 )
        float32 _waveTime{ 25.0f };
        PROPERTY( Min = 1 )
        int32 _waveSize{ 3 };
        PROPERTY( Min = 0.0 )
        float32 _respawnBase{ 5.0f };
        PROPERTY( Min = 0.0 )
        float32 _respawnPerLevel{ 2.0f };
        PROPERTY( Min = 0.0 )
        float32 _recallTime{ 5.0f };
        PROPERTY( Min = 0 )
        int32 _startGold{ 500 };
        PROPERTY( Min = 0.0 )
        float32 _goldPerSecond{ 2.0f };
        PROPERTY( Min = 0 )
        int32 _killGold{ 300 };
        PROPERTY( Min = 0 )
        int32 _firstKillGold{ 100 }; ///< 판의 첫 챔피언 처치에 더 받는 골드
        PROPERTY( Min = 0 )
        int32 _assistGold{ 150 };
        PROPERTY( Min = 0 )
        int32 _bountyGold{ 100 }; ///< 연속 처치 중인 챔피언을 끊으면 처치 하나마다 더 받는 골드
        PROPERTY( Min = 0 )
        int32 _bountyCap{ 5 }; ///< 현상금에 세는 연속 처치 상한
        PROPERTY( Min = 0 )
        int32 _turretGold{ 200 }; ///< 포탑을 부순 팀 모두에게
        PROPERTY( Min = 0 )
        int32 _killExperience{ 200 };
        PROPERTY( Min = 1 )
        int32 _experiencePerLevel{ 200 }; ///< 레벨 L → L+1 은 이 값 × L
        PROPERTY( Min = 1 )
        int32 _maxLevel{ 18 };
        PROPERTY( Min = 0.0 )
        float32 _wardTime{ 60.0f };
        PROPERTY( Min = 0, Max = 100 )
        int32 _sellPercent{ 70 }; ///< 되팔면 돌려받는 값의 백분율
        PROPERTY( Min = 0.0, Units = s )
        Duration _guardTime{}; ///< 가드를 유지하는 시간. 0 이면 이 판에는 가드 · 패리가 없다
        PROPERTY( Min = 0.0, Units = s )
        Duration _guardCooldown{ Duration::fromSeconds( 8 ) };
        PROPERTY( Min = 0.0 )
        float32 _assistSpan{ 10.0f }; ///< 쓰러지기 전 이 시간(초) 안에 피해를 준 챔피언이 도움을 받는다
        PROPERTY( Min = 0.0 )
        float32 _aggroSpan{ 2.0f }; ///< 아군 챔피언을 친 적 챔피언을 포탑이 먼저 노리는 시간(초)
        PROPERTY( Min = 0.0 )
        float32 _shopRadius{ 8.0f }; ///< 부활 자리에서 이 거리 안이면 상점을 쓰고 체력이 찬다
        PROPERTY( Min = 0.0 )
        float32 _spawnHealRate{ 0.15f }; ///< 부활 자리에서 초마다 차는 최대 체력의 비율
        PROPERTY( Min = 0.0 )
        float32 _shareRadius{ 16.0f }; ///< 유닛이 쓰러질 때 이 거리 안의 적 챔피언이 경험치를 받는다
        PROPERTY( Min = 0.0 )
        float32 _campLeash{ 12.0f }; ///< 야생 몬스터가 자리에서 이보다 멀어지면 돌아간다
        PROPERTY( Min = 0.0 )
        float32 _campRespawn{ 30.0f }; ///< 캠프가 비고 다시 서기까지(초)
        PROPERTY( Min = 0.0 )
        float32 _botThink{ 0.5f }; ///< 봇이 다시 생각하는 간격(초). 한 걸음(`LaneBattleMatch::kStep`)보다 짧으면 판을 열지 않는다
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _botLowHealth{ 0.3f }; ///< 봇이 물러나는 체력 비율
        PROPERTY( Min = 0.0 )
        float32 _botDangerRange{ 10.0f }; ///< 물러나는 봇이 이 거리 안에 적이 있으면 귀환하지 않고 걸어서 돌아간다
        PROPERTY( Min = 0.0 )
        float32 _botEngageRange{ 12.0f }; ///< 봇이 싸움을 거는 거리
        PROPERTY( Min = 0.0 )
        float32 _waypointReach{ 0.5f }; ///< 공격로의 점에 닿았다고 보는 거리
        PROPERTY( Required )
        hashed_string _spell{}; ///< 소환 주문(모든 챔피언이 든다)
        PROPERTY( Required )
        hashed_string _trinket{}; ///< 와드 어빌리티
    };

    /**
     * @class LaneBattleCatalog
     * @brief `<LaneBattleCatalog teamSize="3" …><Champion …/><Ability …/><Item …/><Unit …/><Place …/><Defense …/></LaneBattleCatalog>` 를 읽습니다.
     */
    class SW_KIT_API LaneBattleCatalog : public XMLCatalog<LaneBattleCatalog>
    {
        friend class XMLCatalog<LaneBattleCatalog>;

    public:
        SW_PACK_CATALOG_TYPE( lanebattle );
        /** @name 규칙이 이름으로 만드는 유닛(`<Unit id>`). 읽을 때 모두 있는지 본다 */
        ///@{
        static constexpr utf8 kMinionUnit[] = "minion";
        static constexpr utf8 kTurretUnit[] = "turret";
        static constexpr utf8 kNexusUnit[]  = "nexus";
        static constexpr utf8 kWardUnit[]   = "ward";
        ///@}

        LaneBattleCatalog();

        const LaneRulesDef&                 getRules() const { return _rules; }
        const GameCatalog<LaneChampionDef>& getChampions() const { return _championCatalog; }
        const GameCatalog<LaneAbilityDef>&  getAbilities() const { return _abilityCatalog; }
        const GameCatalog<LaneItemDef>&     getItems() const { return _itemCatalog; }
        const GameCatalog<LaneUnitDef>&     getUnits() const { return _unitCatalog; }
        const vector<LanePlacementDef>&     getPlacements() const { return _placeCatalog.getAll(); }
        /** @brief 가드 · 패리 규칙(`<Defense>`)입니다. */
        const DefenseRules& getDefenseRules() const { return _defense; }

    private:
        static constexpr const utf8* kXMLRootName = "LaneBattleCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadDefense( const XMLNode& node, ValidationContext& context );

    private:
        XMLCatalogFieldList<LaneBattleCatalog> _elementRows{};
        LaneRulesDef                           _rules;
        GameCatalog<LaneChampionDef>           _championCatalog{ _elementRows.add<&LaneBattleCatalog::_championCatalog>( "Champion" ) };
        GameCatalog<LaneAbilityDef>            _abilityCatalog{ _elementRows.add<&LaneBattleCatalog::_abilityCatalog>( "Ability" ) };
        GameCatalog<LaneItemDef>               _itemCatalog{ _elementRows.add<&LaneBattleCatalog::_itemCatalog>( "Item" ) };
        GameCatalog<LaneUnitDef>               _unitCatalog{ _elementRows.add<&LaneBattleCatalog::_unitCatalog>( "Unit" ) };
        GameCatalog<LanePlacementDef>          _placeCatalog{ _elementRows.add<&LaneBattleCatalog::_placeCatalog>( "Place" ) };
        DefenseRules                           _defense;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, LaneBattleCatalog );
} // namespace sw

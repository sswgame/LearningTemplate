/**
 * @file MonsterCatalog.h
 * @brief *.monsters.xml 에서 읽는 몬스터 스탯, AI, 사격 데이터 카탈로그입니다(ActionCombat 킷).
 * @details XML 형식은 다음과 같다.
 * @code
 *     <MonsterCatalog>
 *       <Combatant abilitySet="ActionCombat.Combatant"/>
 *       <Monster id="boss" name="Boss" archetype="RangedShooter" prefab="guid:..."><Drop rewardID="exp" amount="10"/><Drop rewardID="gold" amount="5"/>
 *         <Stats hp="220" maxHP="220" atk="12" def="16" speed="0.9" radius="0.7" invincibility="0"/>
 *         <AI coolTime="1.6" firstDelay="1.2"/>
 *         <Shot angle="0" projectile="boss_orb"/>
 *         <Shot angle="90" projectile="boss_orb_slow"/>
 *       </Monster>
 *       <Monster id="warden" name="Warden" pattern="warden"> ... </Monster>
 *       <Pattern id="warden" start="stalk"><State id="stalk" frames="90" next="lunge" moveX="0.5"/><State id="lunge" frames="20" next="stalk" moveX="1" attack="true"/></Pattern>
 *     </MonsterCatalog>
 * @endcode
 *          `<Pattern>` 은 적 · 우두머리의 패턴(`AIPatternDef`)이고 `<Monster pattern>` 이 가리킨다. 패턴이 있는 종은 액션 룸이 걷기 · 쏘기 · 닿은 피해를 패턴으로 돌린다(`ActionCombatRoom`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/AIPatternDef.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbilitySystemComponent;
    struct AbilitySetDef;
    struct ProjectileDef;
    class XMLNode;

    /** @brief 몬스터 AI 행동 유형입니다. *.monsters.xml 의 `archetype` 속성이 열거자 이름 그대로입니다(리플렉션 이름). */
    ENUM()
    enum class MonsterArchetype : uint8
    {
        MeleePatrol = 0,
        RangedShooter,
        FlyingPursuer,
        ChargerRush,
    };

    /**
     * @brief 몬스터가 한 번 쏠 때 나가는 탄 하나입니다. 한 번에 여러 발을 쏘려면 `MonsterDef::_listShot` 에 여러 개를 적습니다(겨냥한 한 발과 옆으로 한 발 같은 패턴).
     * @details *.monsters.xml 의 `<Shot angle="90" projectile="boss_orb"/>` 한 줄에 해당한다. 쏘는 법(각도)만 여기 두고, 탄속 · 수명 · 반지름 · 피해는 탄 정의
     *          (`ProjectileCatalog`, 게임 서비스)다 — 같은 탄을 여러 종이 나눠 쓰고 탄 하나의 변형은 탄 항목 `_base` 로 차이만 적는다(무기와 탄을 나눈 것과 같은 까닭).
     */
    REFLECT()
    struct MonsterShotDef
    {
        REFLECT_BODY();

        PROPERTY()
        Radians _angle{}; ///< 겨냥 방향에서 돌린 각도(데이터는 도). 0은 겨냥 방향이고, 90° 는 겨냥 방향 (x, y) 를 (−y, x) 로 돌린 쪽이다
        PROPERTY( Name = "projectile", Required )
        CatalogKey<ProjectileDef> _projectileID{}; ///< 탄 정의 id(`ProjectileCatalog`). 액션 룸은 수명이나 사거리가 있는 탄만 받는다(벽이 없는 방에서 영원히 남지 않게)
    };

    /**
     * @brief 몬스터 한 종의 기본 스탯입니다(`<Stats>`). `applyTo` 가 오브젝트의 어빌리티 시스템(전투 세트)에 그대로 옮깁니다.
     * @details 단위는 월드 단위다. 거리는 m, 속도는 m/s, 시간은 s 이다. 이동 속도의 상한은 50 m/s 다 —
     *          넘으면 로드 오류다(픽셀 단위로 적은 값을 잡아낸다).
     */
    REFLECT()
    struct SW_KIT_BASE_API MonsterStatsDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        int32 _maxHP{ 100 };
        PROPERTY( Min = 1, Max = "_maxHP" )
        int32 _hp{ 100 }; ///< 처음 HP(범위 필드는 앞에 선언해야 고정 레이아웃 읽기가 먼저 안다)
        PROPERTY( Min = 0 )
        int32 _atk{ 10 }; ///< 공격력. 액션 룸에서는 닿은 플레이어에게 주는 피해다
        PROPERTY( Min = 0 )
        int32 _def{ 0 }; ///< 고정 방어(`DamageMath::applyArmor`)
        PROPERTY( Min = 0.0, Max = 50.0 )
        float32 _speed{ 3.0f }; ///< 이동 속도(m/s)
        PROPERTY( Min = 0.0 )
        float32 _invincibility{ 0.2f }; ///< 피격 뒤 무적 시간(s)
        PROPERTY( Min = 0.01 )
        float32 _radius{ 0.35f }; ///< 몸 반지름(m). 액션 룸의 맞음 상자다

        /**
         * @brief 어빌리티 세트 @p setID 를 주면서 체력 · 최대 체력 · 공격력 · 이동 속도를 전투 세트의 시작값으로 정합니다(`AbilitySystemComponent::giveAbilitySet( setID, 행 )`).
         * @details 이 네 값은 세트가 적지 않는다 — 몬스터 표가 정본이고 세트에 또 적으면 거절한다. 방어 · 피격 뒤 무적은 액션 룸의 규칙이라 옮기지 않는다(세트의 방어는 감쇠 공식이 다르다).
         * @return 세트를 줬으면 true 입니다. 세트가 없거나 전투 세트가 없거나 값이 겹치면 false 이고 아무것도 주지 않는다.
         */
        [[nodiscard]] bool applyTo( AbilitySystemComponent& abilities, const hashed_string& setID ) const;
    };

    /**
     * @brief 몬스터 한 종의 사격 시간 수치입니다(`<AI>`). 시간은 s 입니다.
     * @details 순찰 · 감지 · 공격 거리와 탄 프리팹 칸은 읽기만 하고 액션 룸이 쓰지 않아 지웠다(적은 데이터도 없었다). 액션 룸의 적은 언제나 플레이어를 쫓는다 — 거리 판정이 생기면 그때 칸을 둔다.
     */
    REFLECT()
    struct MonsterAIDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "coolTime", Min = 0.0, Units = s )
        Duration _attackCoolTime{ Duration::fromMilliseconds( 1500 ) }; ///< 공격 간격. `<Shot>` 이 있는 종은 0 보다 커야 한다
        PROPERTY( Name = "firstDelay", Min = 0.0, Units = s )
        Duration _firstAttackDelay{}; ///< 나타나서 첫 공격까지의 시간
    };

    /** @brief 처치 보상 하나입니다(`<Monster><Drop rewardID="exp" amount="10"/><Drop rewardID="gold" amount="5"/>` 의 한 낱말). 보상 종류를 코드가 정하지 않는다 — 소울, 탄약, 파편을 주는 게임도 이 킷을 쓴다. */
    REFLECT()
    struct MonsterDropDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _rewardID{};
        PROPERTY( Required, Min = 0 )
        int32 _amount{ 0 };
    };

    /**
     * @brief 몬스터 한 종의 데이터 정의입니다(이름과 행동 유형, 스탯, AI, 사격, 드롭 보상).
     * @details 스탯(`_stats`)과 AI(`_ai`)는 각자의 스키마로 읽는다 — 원소 하나가 스키마 하나다(언리얼 DataTable 행의 하위 구조체 자리).
     *          액션 룸(`ActionCombatRoom`)은 스탯과 사격(`_ai._attackCoolTime`, `_ai._firstAttackDelay`, `_listShot`)을 읽는다.
     */
    REFLECT()
    struct SW_KIT_BASE_API MonsterDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY()
        MonsterArchetype _archetype{ MonsterArchetype::MeleePatrol };
        /// @brief 같은 표의 `<Pattern>` id 입니다. 적으면 액션 룸이 걷기 · 쏘기 · 닿은 피해를 패턴으로 돌리고 `archetype` 과 `<AI>` 는 쓰지 않는다. 비면 `archetype` 대로다
        PROPERTY( Name = "pattern" )
        hashed_string _patternID{};

        PROPERTY( Name = "Stats" )
        MonsterStatsDef _stats{}; ///< `<Stats>`
        PROPERTY( Name = "AI" )
        MonsterAIDef _ai{}; ///< `<AI>`
        PROPERTY( XMLForm = Repeated, Name = "Shot" )
        vector<MonsterShotDef> _listShot{}; ///< 한 번 쏠 때 나가는 탄 목록. 비어 있으면 쏘지 않는다

        /** @brief 모습 프리팹입니다(`<Monster prefab="guid:...">`). 프리팹의 첫 메시가 몸 반지름으로 늘어 보입니다. 비면 뷰의 공통 프리팹을 씁니다. */
        PROPERTY( Name = "prefab" )
        AssetRef<PrefabAsset> _prefab{};

        /** @brief 처치 보상입니다. 적은 차례대로 줍니다. */
        PROPERTY( XMLForm = Repeated, Name = "Drop" )
        vector<MonsterDropDef> _listDrop{};

        /** @brief 보상 수량의 합입니다. 적지 않은 보상은 주지 않으므로 0 입니다. */
        int32 getDrop( const hashed_string& rewardID ) const
        {
            int32 amount = 0;
            for ( const MonsterDropDef& drop : _listDrop )
            {
                amount += drop._rewardID == rewardID ? drop._amount : 0;
            }
            return amount;
        }
    };

    /** @brief 게임 기능 ActionCombat 가 받는 이름 `Combatant` 의 오브젝트에 주는 것입니다(`<Combatant>`). 그 기능을 켜는 미니게임의 표는 반드시 적습니다. */
    REFLECT()
    struct MonsterCombatantDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CatalogKey<AbilitySetDef> _abilitySet{}; ///< 체력을 쥐는 어빌리티 세트(게임의 어빌리티 카탈로그)
    };

    /** @brief *.monsters.xml 몬스터 데이터 카탈로그 서비스입니다. 순서는 읽은 순서다(`GameCatalog::getAll`). */
    class SW_KIT_BASE_API MonsterCatalog : public GameCatalog<MonsterDef, XMLCatalog<MonsterCatalog>>
    {
        friend class XMLCatalog<MonsterCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 액션 룸이 게임 서비스로 찾으므로 게임은 `GameInstance::loadRequiredCatalog` 로 팩의 `*.monsters.xml` 을 건다(탄 `ProjectileCatalog` 와 같은 길). */
        SW_PACK_CATALOG_TYPE( monsters );

        MonsterCatalog();

        MonsterCatalog( const MonsterCatalog& )            = delete;
        MonsterCatalog& operator=( const MonsterCatalog& ) = delete;
        MonsterCatalog& operator=( MonsterCatalog&& )      = default; ///< 카탈로그 읽기가 새 카탈로그에 읽어 옮긴다(`XMLCatalog`)

        /** @brief 허수아비 · 부서지는 소품에 주는 것(`<Combatant>`)입니다. 적지 않았으면 nullptr 입니다. */
        const MonsterCombatantDef* findCombatant() const { return _combatant._abilitySet.empty() ? nullptr : &_combatant; }
        /** @brief 표의 패턴(`<Pattern>`) 전부입니다. 액션 룸이 싸움을 열 때 사본을 떠 두뇌(`AIPatternBrain`)에 빌려 준다. */
        const GameCatalog<AIPatternDef>& getPatternCatalog() const { return _patternCatalog; }
        /** @brief 종마다 적은 모습 프리팹의 경로를 더합니다(뷰가 쓰므로 클라이언트 코드가 있을 때만) — 미리 읽기가 표와 함께 읽는다(`AssetLoadOperation::collectReferencedAssetPaths`). */
        void collectReferencedAssetPaths( vector<string>& inoutListPath ) const;

    private:
        static constexpr const utf8* kXMLRootName = "MonsterCatalog"; ///< 루트 원소(`XMLCatalog`)

        /**
         * @brief `<MonsterCatalog>` 루트의 `<Monster>` 들을 표로 읽습니다(`XMLCatalog`).
         * @details `<Monster>` 가 하나도 없으면 실패다. 성공으로 넘기면 태그 철자를 틀렸을 때 텅 빈 카탈로그가 조용히 만들어진다. 실패하면 카탈로그는 부르기 전 그대로다(코드 폴백 정의는 없다).
         */
        XMLElementReadResult loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

        /**
         * @brief `<Monster>` 하나를 스키마(`MonsterDef` · `MonsterStatsDef` · `MonsterAIDef` · `MonsterShotDef`)로 읽습니다.
         * @return 오류가 없으면 true 이고 카탈로그에 더합니다. 오류면 더하지 않습니다(모르는 archetype · 범위 밖 속도 포함).
         */
        [[nodiscard]] bool loadMonster( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool loadPattern( const XMLNode& node, ValidationContext& context );
        /** @brief 패턴이 쏘는데(`fire`) 그 패턴을 쓰는 종에 `<Shot>` 이 없으면 오류를 적고 false 입니다. 없는 패턴 id 는 참조 표(`data_catalog_references.xml`)가 본다. */
        [[nodiscard]] bool validatePatternShots( ValidationContext& context ) const;

    private:
        XMLCatalogFieldList<MonsterCatalog> _elementRows{};
        MonsterCombatantDef                 _combatant{ _elementRows.addOnce<&MonsterCatalog::_combatant>( "Combatant" ) };
        GameCatalog<AIPatternDef>           _patternCatalog{};
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<MonsterCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_BASE_API_EXTERN_TEMPLATE, MonsterCatalog );
} // namespace sw

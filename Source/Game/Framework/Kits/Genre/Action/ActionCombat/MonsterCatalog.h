/**
 * @file MonsterCatalog.h
 * @brief monsters.xml 에서 읽는 몬스터 스탯, AI, 사격 데이터 카탈로그입니다(ActionCombat 킷).
 * @details XML 형식은 다음과 같다.
 * @code
 *     <MonsterCatalog>
 *       <Monster id="boss" name="Boss" archetype="RangedShooter">
 *         <Stats hp="220" maxHP="220" atk="12" def="16" speed="0.9" radius="0.7" invincibility="0"/>
 *         <AI coolTimeSeconds="1.6" firstDelaySeconds="1.2"/>
 *         <Shot angle="0" projectile="boss_orb"/>
 *         <Shot angle="90" projectile="boss_orb_slow"/>
 *         <Prefab path=""/>
 *         <Drop exp="10" gold="5"/>
 *       </Monster>
 *     </MonsterCatalog>
 * @endcode
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/Reference/CatalogKey.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbilitySystemComponent;
    class XMLNode;
    struct ProjectileDef;

    /** @brief 몬스터 AI 행동 유형입니다. monsters.xml 의 `archetype` 속성이 열거자 이름 그대로입니다(리플렉션 이름). */
    ENUM()
    enum class MonsterArchetype : uint8
    {
        MeleePatrol = 0,
        RangedShooter,
        FlyingPursuer,
        ChargerRush
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 몬스터가 한 번 쏠 때 나가는 탄 하나입니다. 한 번에 여러 발을 쏘려면 `MonsterDef::_listShot` 에 여러 개를 적습니다(겨냥한 한 발과 옆으로 한 발 같은 패턴).
     * @details monsters.xml 의 `<Shot angle="90" projectile="boss_orb"/>` 한 줄에 해당한다. 쏘는 법(각도)만 여기 두고, 탄속 · 수명 · 반지름 · 피해는 탄 정의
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
} // namespace sw

namespace sw
{
    /**
     * @brief 몬스터 한 종의 기본 스탯입니다(`<Stats>`). `applyTo` 가 오브젝트의 어빌리티 시스템(전투 세트)에 그대로 옮깁니다.
     * @details 단위는 월드 단위다. 거리는 m, 속도는 m/s, 시간은 s 이다. 이동 속도의 상한은 50 m/s 다 —
     *          넘으면 로드 오류다(픽셀 단위로 적은 값을 잡아낸다).
     */
    REFLECT()
    struct SW_KIT_API MonsterStatsDef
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

        /** @brief 이 종의 스탯을 @p unit 에 정합니다. 단위는 같습니다(이동 속도는 m/s, 무적 시간은 s). */
        /** @brief 체력 · 최대 체력 · 공격력 · 이동 속도를 전투 세트의 base 에 씁니다. 방어 · 피격 뒤 무적은 액션 룸의 규칙이라 옮기지 않는다(세트의 방어는 감쇠 공식이 다르다). 전투 세트가 없으면 false 입니다. */
        [[nodiscard]] bool applyTo( AbilitySystemComponent& abilities ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 몬스터 한 종의 사격 시간 수치입니다(`<AI>`). 시간은 s 입니다.
     * @details 순찰 · 감지 · 공격 거리와 탄 프리팹 칸은 읽기만 하고 액션 룸이 쓰지 않아 지웠다(적은 데이터도 없었다). 액션 룸의 적은 언제나 플레이어를 쫓는다 — 거리 판정이 생기면 그때 칸을 둔다.
     */
    REFLECT()
    struct MonsterAIDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "coolTimeSeconds", Min = 0.0 )
        Duration _attackCoolTimeSeconds{ Duration::fromMilliseconds( 1500 ) }; ///< 공격 간격. `<Shot>` 이 있는 종은 0 보다 커야 한다
        PROPERTY( Name = "firstDelaySeconds", Min = 0.0 )
        Duration _firstAttackDelaySeconds{}; ///< 나타나서 첫 공격까지의 시간
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 몬스터 한 종의 데이터 정의입니다(이름과 행동 유형, 스탯, AI, 사격, 드롭 보상).
     * @details 스탯(`_stats`)과 AI(`_ai`)는 각자의 스키마로 읽는다 — 원소 하나가 스키마 하나다(언리얼 DataTable 행의 하위 구조체 자리).
     *          액션 룸(`ActionCombatRoom`)은 스탯과 사격(`_ai._attackCoolTimeSeconds`, `_ai._firstAttackDelaySeconds`, `_listShot`)을 읽는다.
     */
    REFLECT()
    struct SW_KIT_API MonsterDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY()
        MonsterArchetype _archetype{ MonsterArchetype::MeleePatrol };

        MonsterStatsDef        _stats{};    ///< `<Stats>`
        MonsterAIDef           _ai{};       ///< `<AI>`
        vector<MonsterShotDef> _listShot{}; ///< 한 번 쏠 때 나가는 탄 목록. 비어 있으면 쏘지 않는다

        // 에셋 경로
        string _prefabPath{};

        /**
         * @brief 처치 보상입니다(보상 이름과 수량).
         * @details 보상 종류를 코드가 정하지 않는다. 소울, 탄약, 파편을 주는 게임도 이 킷을 쓴다.
         *          `<Drop exp="10" gold="5" souls="3"/>` 처럼 속성 이름이 곧 보상 이름이다.
         */
        unordered_map<hashed_string, int32> _mapDrop{};

        /** @brief 보상 수량을 찾습니다. 적지 않은 보상은 주지 않으므로 0 입니다. */
        int32 getDrop( const hashed_string& rewardID ) const
        {
            const auto mapIter = _mapDrop.find( rewardID );
            return mapIter != _mapDrop.end() ? mapIter->second : 0;
        }
    };
} // namespace sw

namespace sw
{
    /** @brief monsters.xml 몬스터 데이터 카탈로그 서비스입니다. 순서는 읽은 순서다(`GameCatalog::getAll`). */
    class SW_KIT_API MonsterCatalog : public GameCatalog<MonsterDef, XMLCatalog<MonsterCatalog>>
    {
        friend class XMLCatalog<MonsterCatalog>;
        friend struct AssetTypeLoader;

    public:
        /** @brief 데이터 종류 이름입니다. 액션 룸이 게임 서비스로 찾으므로 게임은 `GameInstance::loadRequiredCatalog` 로 팩의 `data/monsters.xml` 을 건다(탄 `ProjectileCatalog` 와 같은 길). */
        static constexpr const utf8* kDataKind = "MonsterCatalog";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<MonsterCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".monsters.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `MonsterCatalog.cpp` 의 줄이 로더를 더한다). 팩의 `data/monsters.xml` 은 경로 규칙으로 가른다(게임의 필수 데이터). */
        static constexpr AssetTypeDef kAssetType =
            AssetTypeDef{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPathRule( AssetPathRule::game( "/data/monsters.xml" ) );

        MonsterCatalog() = default;

        MonsterCatalog( const MonsterCatalog& )            = delete;
        MonsterCatalog& operator=( const MonsterCatalog& ) = delete;
        MonsterCatalog& operator=( MonsterCatalog&& )      = default; ///< 카탈로그 읽기가 새 카탈로그에 읽어 옮긴다(`XMLCatalog`)

        /** @brief 몬스터 ID 로 정의를 찾습니다. */
        const MonsterDef* findMonster( const hashed_string& id ) const { return find( id ); }

    private:
        static constexpr const utf8* kXMLRootName = "MonsterCatalog"; ///< 루트 원소(`XMLCatalog`)

        /**
         * @brief XML 에서 몬스터 정의 테이블을 로드합니다. 종류의 로더(공유 캐시)만 부른다 — 쓰는 쪽은 `SharedAssetCache<MonsterCatalog>::acquire` 로 받는다.
         * @return 틀린 몬스터 없이 하나 이상 읽었으면 true 입니다. 아니면 오류를 남기고 false 이며 카탈로그는 부르기 전 그대로입니다(코드 폴백 정의는 없습니다).
         * @details 실패는 세 가지이고 모두 같게 다룬다. 파일이 없는 경우, 루트가 `<MonsterCatalog>` 가 아닌 경우, 읽었는데 `<Monster>` 가 하나도 없는 경우다.
         *          마지막 경우를 성공으로 취급하면 태그 철자를 틀렸을 때 텅 빈 카탈로그가 조용히 만들어진다.
         */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );

        /** @brief `<MonsterCatalog>` 루트의 `<Monster>` 들을 표로 읽습니다(`XMLCatalog`). */
        XMLElementReadResult loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

        /**
         * @brief `<Monster>` 하나를 스키마(`MonsterDef` · `MonsterStatsDef` · `MonsterAIDef` · `MonsterShotDef`)로 읽습니다.
         * @return 오류가 없으면 true 이고 카탈로그에 더합니다. 오류면 더하지 않습니다(모르는 archetype · 범위 밖 속도 포함).
         */
        [[nodiscard]] bool loadMonster( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<MonsterCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, MonsterCatalog );
} // namespace sw

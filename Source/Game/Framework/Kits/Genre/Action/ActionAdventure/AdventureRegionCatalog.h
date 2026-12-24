/**
 * @file AdventureRegionCatalog.h
 * @brief 액션 어드벤처 한 판의 지역 표(`*.regions.xml`)입니다 — 지역마다 평면 위 사각 경계, 쓰러졌을 때 일어설 자리, 쉬는 자리(야영지), 불 켤 봉화, 전투(홀 · 보스 배치), 들어서면 받는 퀘스트.
 * @details 지역은 겹치지 않는다(읽을 때 거절한다). 한 자리는 한 지역이다. 확장 팩(DLC)은 이 표에 덮어쓰기 층으로 지역을 더한다(`<Layer>` — `datacataloginheritance.xml` 의 `Region` 열쇠 `id`).
 *          전투 배치의 종 id 는 전투를 도는 쪽(게임 — 몬스터 표를 아는 키트를 섞는다)의 종 id 이고, 그쪽이 판을 열 때 모두 있는지 본다. 이 키트는 종의 뜻을 모른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB2D.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureElementGrid.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRelicState.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameFlags;
    class XMLNode;

    /** @brief 지역 안의 이름 있는 자리 하나(야영지 · 봉화, `<Camp id at/>` · `<Beacon id at/>`)입니다. id 가 비면 없는 자리입니다. */
    REFLECT()
    struct AdventureSiteDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Name = "at" )
        float2 _position{ 0.0f, 0.0f };

        bool isSet() const { return _id.empty() == false; }
    };

    /** @brief 지역 전투에 세울 적 하나입니다(`<Hall monster at/>` · `<Boss monster at/>`). 종 id 와 평면 위 자리(m)입니다. */
    REFLECT()
    struct AdventureSpawnDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "monster" )
        hashed_string _monsterID{};
        PROPERTY( Required, Name = "at" )
        float2 _position{ 0.0f, 0.0f };
    };

    /** @brief 도구로 여는 막힌 길 하나입니다(`<Barrier id min max flag needs/>`). `needs` 플래그(얻은 도구)가 있는 채로 닿으면 `flag` 를 켜고 열린다. */
    REFLECT()
    struct AdventureBarrierDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        float2 _min{ 0.0f, 0.0f };
        PROPERTY( Required )
        float2 _max{ 0.0f, 0.0f };
        PROPERTY( Required )
        FlagName _flag{}; ///< 열리면 켠다
        PROPERTY( Required, Name = "needs" )
        FlagName _toolFlag{};

        bool contains( const float2& position ) const { return AABB2D{ _min, _max }.contains( position ); }
    };

    /**
     * @brief 지역 하나입니다(`<Region id name min max respawn startQuest visitedFlag beaconFlag clearedFlag>`). 속성은 반사 칸이고 자식(야영지 · 봉화 · 전투)은 `loadRegion` 이 읽는다. 이름이 비면 id 를 쓴다.
     * @details 깃발은 판 상태에 남는 선언된 플래그다. 봉화가 있는 지역은 `beaconFlag`, 전투가 있는 지역은 `clearedFlag` 가 있어야 한다(`AdventureRegionCatalog::loadRegion`).
     */
    REFLECT()
    struct SW_KIT_API AdventureRegionDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{}; ///< 보이는 이름(비면 id)
        PROPERTY( Required )
        float2 _min{ 0.0f, 0.0f }; ///< 평면(x, z) 경계의 작은 쪽(포함) — `x,z`
        PROPERTY( Required )
        float2 _max{ 0.0f, 0.0f }; ///< 큰 쪽(포함)
        PROPERTY( Required )
        float2 _respawn{ 0.0f, 0.0f };
        PROPERTY( HandRead, Name = "startQuest" )
        vector<hashed_string> _listStartQuest{}; ///< 들어설 때마다 받기를 시도하는 퀘스트(`a, b`, 조건이 맞을 때 받는다)
        PROPERTY( Required )
        FlagName _visitedFlag{}; ///< 처음 들어서면 켠다
        PROPERTY()
        FlagName _beaconFlag{}; ///< 봉화를 켜면 켠다(봉화가 있는 지역만)
        PROPERTY()
        FlagName _clearedFlag{}; ///< 전투를 깨면 켠다(전투가 있는 지역만)

        AdventureSiteDef            _camp{};   ///< 쉬면 체력을 채우고 체크포인트로 저장한다
        AdventureSiteDef            _beacon{}; ///< 불을 켜면 지도에 드러난다(퀘스트 목표 `Light`)
        vector<AdventureSpawnDef>   _listHallSpawn{};
        vector<AdventureSpawnDef>   _listBossSpawn{};
        vector<AdventurePropDef>    _listProp{};    ///< `<Prop>` — 유물 능력이 다루는 물체(`AdventureRelicState`)
        vector<AdventurePlateDef>   _listPlate{};   ///< `<Plate>` — 작은 퍼즐(무게 · 불 · 전기 · 달리기)
        vector<AdventureCellDef>    _listCell{};    ///< `<Cell>` — 풀밭 격자의 금속 · 물 칸
        vector<AdventureBarrierDef> _listBarrier{}; ///< `<Barrier>` — 도구로 여는 막힌 길

        bool contains( const float2& position ) const { return AABB2D{ _min, _max }.contains( position ); }
        bool hasEncounter() const { return _listHallSpawn.empty() == false || _listBossSpawn.empty() == false; }
        /** @brief 판 깃발 @p flags 로 본 진행입니다(방문 · 봉화 켬 · 전투 깸). */
        bool isVisited( const GameFlags& flags ) const;
        bool isBeaconLit( const GameFlags& flags ) const;
        bool isEncounterCleared( const GameFlags& flags ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @class AdventureRegionCatalog
     * @brief `<AdventureRegionCatalog><Region id min max respawn startQuest visitedFlag beaconFlag clearedFlag><Camp id at/><Beacon id at/><Hall monster at/><Boss monster at/></Region></AdventureRegionCatalog>` 를 읽습니다.
     * @details 경계 · 일어설 자리 · 방문 깃발은 필수이고 일어설 자리는 경계 안이어야 한다. 야영지 · 봉화 · 전투 자리도 경계 안이다. 봉화 · 전투가 있으면 그 깃발도 필수다. 틀린 지역은 넣지 않고 오류다.
     */
    class SW_KIT_API AdventureRegionCatalog : public GameCatalog<AdventureRegionDef, XMLCatalog<AdventureRegionCatalog>>
    {
        friend class XMLCatalog<AdventureRegionCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다(게임 기능 `ActionAdventure` 가 미니게임 범위에 팩의 `*.regions.xml` 을 건다). */
        static constexpr const utf8*  kDataKind  = "adventureregions";
        static constexpr AssetTypeDef kAssetType = AssetTypeDef::makePackData( kDataKind, {} );

        /** @brief @p position 을 품은 지역입니다. 없으면 nullptr 입니다(지역은 겹치지 않는다). */
        const AdventureRegionDef* findAt( const float2& position ) const;
        /** @brief @p from 에서 @p to 로 가는 걸음이 들어서는 아직 닫힌 막힌 길입니다. 없으면 nullptr 입니다. */
        const AdventureBarrierDef* findClosedBarrier( const float2& from, const float2& to, const GameFlags& flags ) const;

    private:
        static constexpr const utf8* kXMLRootName = "AdventureRegionCatalog";
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadRegion( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 이 종류의 공유 캐시입니다 — 인스턴스화는 `AdventureRegionCatalog.cpp` 의 정의 줄이 한다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, AdventureRegionCatalog );
} // namespace sw

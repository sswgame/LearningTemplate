#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Client/CityViewComponent.h"

#include "Core/Log/LogOnce.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Client/CityBuildingViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Client/CityWalkerViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"

namespace sw
{
    namespace
    {

        constexpr float32 kCityHalfCell      = 0.5f;
        constexpr float32 kGroundThickness   = 0.2f;  ///< 땅 상자의 두께(m)
        constexpr float32 kRockWidth         = 0.9f;  ///< 바위 상자가 차지하는 칸 비율
        constexpr float32 kCityZoneThickness = 0.04f; ///< 구역 표시의 두께(m). 땅 윗면 위에 얹어 겹쳐 깜빡이지 않게 한다
        constexpr float32 kZoneWidth         = 0.92f; ///< 구역 표시가 차지하는 칸 비율(칸 경계가 보이게)

        /** @brief 일꾼 모습 번호입니다 = 종류 × @p stride + 서비스 행 번호 + 1(서비스 없음이 0). */
        int32 makeWalkerLookKey( int32 stride, CityWalkerType type, int32 serviceIndex )
        {
            return static_cast<int32>( type ) * stride + serviceIndex + 1;
        }
    } // namespace

    CityViewComponent::CityViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&CityViewComponent::updateView>() )
        , _buildingModels{}
        , _tintCache{}
        , _buildingViews{}
        , _roadViews{}
        , _zoneViews{}
        , _listGroundObject{}
        , _listWalkerObject{}
        , _listWalkerLook{}
        , _shownCatalog{}
        , _walkerLookStride{ 0 }
        , _spawnedTerrainTileCount{ 0 }
        , _bViewsValid{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    CityViewComponent::~CityViewComponent() = default;

    void CityViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _shownCatalog.reset();
    }

    void CityViewComponent::destroyViews( GameObjectManager& manager )
    {
        despawnViews( manager );
        _buildingModels.releaseModels();
    }

    void CityViewComponent::despawnViews( GameObjectManager& manager )
    {
        _buildingViews.destroyAll( manager );
        _roadViews.destroyAll( manager );
        _zoneViews.destroyAll( manager );
        manager.destroyGameObjects( _listGroundObject );
        manager.destroyGameObjects( _listWalkerObject );
        invalidateViewRevision();
        _spawnedTerrainTileCount = 0;
    }

    const shared_ptr<MaterialInstance>& CityViewComponent::findWalkerLook( const CityWalker& walker ) const
    {
        return _listWalkerLook.find( makeWalkerLookKey( _walkerLookStride, walker._type, walker._service ) );
    }

    void CityViewComponent::updateView( GameObjectManager& manager, const CityBuilderGameModeComponent& director )
    {
        const CityCatalog& catalog = *director.findCatalog(); // 열린 판은 카탈로그를 쥐고 있다
        if ( _shownCatalog.get() != &catalog )
        {
            despawnViews( manager ); // 도시가 새 판에 묶였다 — 땅 · 서비스의 색과 집 단계가 바뀌었을 수 있다
            _listWalkerLook.clear();
            _shownCatalog = director.getCatalogSnapshot();
            _bViewsValid  = loadBuildingViews( catalog ) ? SW_TRUE : SW_FALSE;
        }
        if ( _bViewsValid == SW_FALSE )
            return;
        _buildingModels.follow( [this, &manager]
        { despawnViews( manager ); } );
        const CitySimulation& city = director.getCity();
        spawnTerrain( manager, city, catalog );
        if ( consumeViewRevision( director ) )
            collectTiles( city );
        spawnTiles( manager, city );
        spawnWalkers( manager, catalog, city.getWalkers().size() );
    }

    bool CityViewComponent::loadBuildingViews( const CityCatalog& catalog )
    {
        if ( _buildingViewPath.empty() )
            return true; // 모두 색 상자인 도시
        const RuleViewCatalog* const pViews = _buildingModels.open( _buildingViewPath, "CityViewComponent" );
        if ( pViews == nullptr )
            return false;
        // 집은 단계마다 모델이 바뀐다 — 표에 빠진 단계가 있으면 그 단계만 조용히 색 상자가 되므로 처음에 막는다.
        for ( const CityBuildingDef& def : catalog.getBuildings() )
        {
            if ( def._type != CityBuildingType::House )
                continue;
            bool bComplete = CityBuildingViewComponent::findView( *pViews, def, 0, false ) != nullptr; // 빈 땅
            for ( int32 level = 0; level < static_cast<int32>( catalog.getHouseLevels().size() ); ++level )
            {
                bComplete = bComplete && CityBuildingViewComponent::findView( *pViews, def, level, true ) != nullptr;
            }
            if ( bComplete )
                continue;
            SW_LOG_ERROR_ID( "City.HouseViewMissing", "City view: %# needs '%#.empty' and '%#.<level>' rows for every house level - nothing is drawn", _buildingViewPath.c_str(), def._id.c_str(),
                             def._id.c_str() );
            return false;
        }
        return true;
    }

    // ------------------------------------------------------------------------------
    // 스폰(틱 뒤 · 게임 스레드). 도시는 절대 자리에서 돈다 — 메시에 쓸 때 월드 원점 기준 로컬로 옮긴다.
    // ------------------------------------------------------------------------------
    void CityViewComponent::collectTiles( const CitySimulation& city )
    {
        const vector<CitySimulation::Building>& listBuilding = city.getBuildings();
        _buildingViews.beginCollect();
        for ( size_t buildingIndex = 0; buildingIndex < listBuilding.size(); ++buildingIndex )
        {
            const CitySimulation::Building& building = listBuilding[buildingIndex];
            if ( building._bAlive != SW_FALSE )
                _buildingViews.show( buildingIndex, BuildingView{ building._pDef, building._origin } );
        }
        _buildingViews.endCollect();
        const GridTopology& topology = city.getTopology();
        for ( int32 tileIndex = 0; tileIndex < topology.getCellCount(); ++tileIndex )
        {
            const int2                  cell  = topology.toCell( tileIndex );
            const CitySimulation::Tile* pTile = city.findTile( cell._x, cell._y );
            const bool                  bRoad = pTile != nullptr && pTile->_bRoad != SW_FALSE;
            _roadViews.show( static_cast<size_t>( tileIndex ), bRoad ? SW_TRUE : SW_FALSE );
            const bool bBareZone = pTile != nullptr && bRoad == false && city.findBuildingAt( cell._x, cell._y ) == nullptr;
            _zoneViews.show( static_cast<size_t>( tileIndex ), bBareZone ? pTile->_zone : uint8{ 0 } );
        }
    }

    void CityViewComponent::spawnTiles( GameObjectManager& manager, const CitySimulation& city )
    {
        const GridTopology& topology = city.getTopology();
        _buildingViews.flush( getSpawnBudget(), manager, [this, &manager]( size_t buildingIndex, const BuildingView& view )
        { return spawnBuilding( manager, buildingIndex, *view._pDef ); } );
        _roadViews.flush( getSpawnBudget(), manager, [this, &manager, &topology]( size_t tileIndex, uint8 )
        { return spawnRoad( manager, topology.toCell( static_cast<int32>( tileIndex ) ) ); } );
        _zoneViews.flush( getSpawnBudget(), manager, [this, &manager, &city, &topology]( size_t tileIndex, uint8 zone )
        { return spawnZoneMarker( manager, city, topology.toCell( static_cast<int32>( tileIndex ) ), zone ); } );
    }

    GameObjectHandle CityViewComponent::spawnZoneMarker( GameObjectManager& manager, const CitySimulation& city, const int2& tile, uint8 zone )
    {
        if ( _zonePrefab.empty() )
        {
            SW_LOG_ERROR_ONCE_ID( "CityView.ZonePrefabMissing", "[City]: the catalog has zones but the city view has no zone prefab - zoned tiles are not drawn" );
            return GameObjectHandle{};
        }
        const float32 surface = _shownCatalog->getTerrainRows()[city.findTile( tile._x, tile._y )->_terrain]._surfaceHeight;
        const float3  center{ static_cast<float32>( tile._x ) + kCityHalfCell, surface + kCityZoneThickness * 0.5f, static_cast<float32>( tile._y ) + kCityHalfCell };
        const float3  scale{ kZoneWidth, kCityZoneThickness, kZoneWidth };
        return spawnColorBox( manager, _zonePrefab, center, scale, _shownCatalog->getZones()[static_cast<size_t>( zone - 1 )]._color, "CityZone" );
    }

    int32 CityViewComponent::countZoneMarkers() const
    {
        int32 count = 0;
        for ( const SimulationViewSync<uint8>::Slot& slot : _zoneViews.getSlots() )
        {
            count += slot._object.isValid() ? 1 : 0;
        }
        return count;
    }

    void CityViewComponent::spawnTerrain( GameObjectManager& manager, const CitySimulation& city, const CityCatalog& catalog )
    {
        if ( _groundPrefab.empty() )
            return;
        // 줄마다 같은 땅이 이어지는 구간을 상자 하나로 만든다(타일마다 스폰하면 2000개가 되며, 땅은 바뀌지 않는다). 솟은 돌은 타일마다 상자다.
        // 구간의 상자는 첫 타일이 세운다. 스폰 예산이 닳으면 그 타일부터 다음 프레임이 잇는다.
        const GridTopology& topology = city.getTopology();
        for ( ; _spawnedTerrainTileCount < topology.getCellCount(); ++_spawnedTerrainTileCount )
        {
            const int2            cell        = topology.toCell( _spawnedTerrainTileCount );
            const uint8           terrainType = city.findTile( cell._x, cell._y )->_terrain;
            const CityTerrainDef& terrain     = catalog.getTerrainRows()[terrainType];
            const bool            bRunStart   = cell._x == 0 || city.findTile( cell._x - 1, cell._y )->_terrain != terrainType;
            const bool            bRock       = terrain._rockHeight > 0.0f;
            if ( bRunStart == false && bRock == false )
                continue;
            if ( tryStartSpawn() == false )
                return;
            const float32 centerZ = static_cast<float32>( cell._y ) + kCityHalfCell;
            if ( bRunStart )
            {
                int32 runEnd = cell._x + 1;
                while ( runEnd < city.getWidth() && city.findTile( runEnd, cell._y )->_terrain == terrainType )
                {
                    ++runEnd;
                }
                const float32 length = static_cast<float32>( runEnd - cell._x );
                spawnGroundBox( manager, float3{ static_cast<float32>( cell._x ) + length * 0.5f, terrain._surfaceHeight - kGroundThickness * 0.5f, centerZ },
                                float3{ length, kGroundThickness, 1.0f }, terrain._color );
            }
            if ( bRock )
            {
                spawnGroundBox( manager, float3{ static_cast<float32>( cell._x ) + kCityHalfCell, terrain._rockHeight * 0.5f, centerZ },
                                float3{ kRockWidth, terrain._rockHeight, kRockWidth }, terrain._color );
            }
        }
    }

    void CityViewComponent::spawnGroundBox( GameObjectManager& manager, const float3& center, const float3& scale, const SRGBColor& color )
    {
        const GameObjectHandle box = spawnColorBox( manager, _groundPrefab, center, scale, color, "CityGround" );
        if ( box.isValid() )
            _listGroundObject.push_back( box );
    }

    GameObjectHandle CityViewComponent::spawnColorBox( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const float3& center, const float3& scale, const SRGBColor& color,
                                                       const utf8* pName )
    {
        GameObject* const pBox = spawnView( manager, prefab, pName );
        if ( pBox == nullptr )
            return GameObjectHandle{};
        MeshComponent* const pMesh = pBox->getComponent<MeshComponent>();
        if ( pMesh != nullptr )
        {
            pMesh->setZeroOriginPosition( center );
            pMesh->setLocalScale( scale );
            if ( _tintCache.apply( *pMesh, color ) == false )
                SW_LOG_ERROR_ONCE_ID( "CityView.GroundWithoutMaterial", "[City]: prefab '%#' has a mesh without a material - it keeps the prefab colour", prefab.c_str() );
        }
        return pBox->getHandle();
    }

    GameObjectHandle CityViewComponent::spawnRoad( GameObjectManager& manager, const int2& tile )
    {
        // 도로 조각의 크기 · 높이는 프리팹이 정한다(팔레트 머티리얼 그대로면 `_roadColor` 는 흰색이다).
        GameObject* const    pRoad = spawnView( manager, _roadPrefab, "CityRoad" );
        MeshComponent* const pMesh = pRoad != nullptr ? pRoad->getComponent<MeshComponent>() : nullptr;
        if ( pMesh != nullptr )
        {
            const float3 center{ static_cast<float32>( tile._x ) + kCityHalfCell, 0.0f, static_cast<float32>( tile._y ) + kCityHalfCell };
            pMesh->setZeroOriginPosition( center + pMesh->getLocalPosition() );
            if ( _tintCache.apply( *pMesh, _roadColor ) == false )
                SW_LOG_ERROR_ONCE_ID( "CityView.RoadWithoutMaterial", "[City]: prefab '%#' has a mesh without a material - it keeps the prefab colour", _roadPrefab.c_str() );
        }
        return pRoad != nullptr ? pRoad->getHandle() : GameObjectHandle{};
    }

    GameObjectHandle CityViewComponent::spawnBuilding( GameObjectManager& manager, size_t buildingIndex, const CityBuildingDef& def )
    {
        // 모델이 있는 건물은 팔레트 머티리얼(뷰 줄에 material 이 있으면 그것), 밭은 색 상자다. 자리 · 단계 · 사람에 따른 모델 · 높이는 뷰가 맞춘다.
        const RuleViewCatalog* const pViews    = getBuildingViews();
        const RuleViewDef* const     pViewDef  = pViews != nullptr ? CityBuildingViewComponent::findView( *pViews, def, 0, true ) : nullptr;
        const bool                   bModel    = pViewDef != nullptr;
        GameObject* const            pBuilding = spawnView( manager, bModel ? _modelBuildingPrefab : _blockBuildingPrefab, "CityBuilding" );
        if ( pBuilding == nullptr )
            return GameObjectHandle{};
        MeshComponent* const pMesh        = pBuilding->getComponent<MeshComponent>();
        const bool           bOwnMaterial = pViewDef != nullptr && pViewDef->_material.empty() == false;
        if ( pMesh != nullptr && bOwnMaterial )
            pMesh->setMaterialPath( pViewDef->_material.path() ); // 색 인스턴스를 얹기 전에 바꾼다
        if ( pMesh != nullptr && _tintCache.apply( *pMesh, bModel ? def._modelTint : def._blockColor ) == false )
            SW_LOG_ERROR_ONCE_ID( "CityView.BuildingWithoutMaterial", "[City]: prefab '%#' has a mesh without a material - it keeps the prefab colour", ( bModel ? _modelBuildingPrefab : _blockBuildingPrefab ).c_str() );
        CityBuildingViewComponent* const pView = pBuilding->getComponent<CityBuildingViewComponent>();
        if ( pView != nullptr )
            pView->assignBuilding( getOwner().getHandle(), static_cast<int32>( buildingIndex ) );
        return pBuilding->getHandle();
    }

    void CityViewComponent::spawnWalkers( GameObjectManager& manager, const CityCatalog& catalog, size_t count )
    {
        if ( _walkerPrefab.empty() )
            return;
        while ( _listWalkerObject.size() < count && tryStartSpawn() )
        {
            GameObject* const pWalker = spawnView( manager, _walkerPrefab, "CityWalker" );
            if ( pWalker == nullptr )
                return;
            MeshComponent* const pMesh        = pWalker->getComponent<MeshComponent>();
            const bool           bHasMaterial = pMesh != nullptr && pMesh->getMaterial() != nullptr;
            if ( bHasMaterial && _listWalkerLook.empty() ) // 머티리얼 없이 만들면 빈 모습이 남아 다시 만들지 않는다
                prepareWalkerLooks( catalog, pMesh->getMaterial() );
            CityWalkerViewComponent* const pView = pWalker->getComponent<CityWalkerViewComponent>();
            if ( pView != nullptr )
                pView->assignWalker( getOwner().getHandle(), static_cast<int32>( _listWalkerObject.size() ) );
            _listWalkerObject.push_back( pWalker->getHandle() );
        }
    }

    void CityViewComponent::prepareWalkerLooks( const CityCatalog& catalog, Material* pMaterial )
    {
        _walkerLookStride = static_cast<int32>( catalog.getServiceRows().size() ) + 1;
        // 번호를 `makeWalkerLookKey` 의 거꾸로 푼다.
        _listWalkerLook.build( _tintCache, pMaterial, static_cast<int32>( kEnumCount<CityWalkerType> ) * _walkerLookStride, [this, &catalog]( int32 key )
        { return computeWalkerColor( catalog, static_cast<CityWalkerType>( key / _walkerLookStride ), key % _walkerLookStride - 1 ); } );
    }

    GameObject* CityViewComponent::spawnView( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const utf8* pName )
    {
        return PrefabCache::spawnInScene( manager, prefab.path(), SpawnLifetime::Derived, pName );
    }

    // ------------------------------------------------------------------------------
    // 색 — 땅 · 서비스 · 건물은 카탈로그의 행, 일꾼 종류(코드 동작이 다른 열거형)는 PROPERTY 다
    // ------------------------------------------------------------------------------
    SRGBColor CityViewComponent::computeWalkerColor( const CityCatalog& catalog, CityWalkerType type, int32 serviceIndex ) const
    {
        if ( type == CityWalkerType::Service && serviceIndex >= 0 )
            return catalog.getServiceRows()[static_cast<size_t>( serviceIndex )]._color;
        return _arrWalkerColor[type];
    }
} // namespace sw

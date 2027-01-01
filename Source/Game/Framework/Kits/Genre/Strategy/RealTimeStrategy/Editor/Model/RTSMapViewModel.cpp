#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Editor/Model/RTSMapViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/IDirectoryWatcher.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/TileMap/TileMapData.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/SkirmishGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/SkirmishMatch.h"

namespace sw::editor
{
    namespace
    {
        struct RTSMapViewModelInternal
        {
            static int32 computeFootprint( const RTSUnitDef* pDef )
            {
                return pDef != nullptr && pDef->_type != RTSUnitType::Unit ? pDef->_footprint : 1;
            }

            /** @brief 왼쪽 아래 칸 @p cell, 한 변 @p size 인 사각형이 배치 @p placement 와 겹치면 true 입니다. */
            static bool overlaps( const RTSCatalog& catalog, const SkirmishUnitPlacement& placement, const int2& cell, int32 size )
            {
                return RTSSimulation::overlapsFootprint( cell, size, placement._cell, computeFootprint( catalog.find( placement._unitID ) ) );
            }

            static bool isMarked( const TileMapData& tileMap, const optional<uint32> layer, int32 x, int32 y )
            {
                int32 value = 0;
                return layer.has_value() && tileMap.tryGetCellData( static_cast<int32>( *layer ), x, y, value ) && value != 0;
            }

            /** @brief 왼쪽 아래 칸 @p cell, 한 변 @p size 인 건물의 둘레 한 칸 안에 물이 있으면 true 입니다. */
            static bool hasWaterAround( const TileMapData& tileMap, const int2& cell, int32 size )
            {
                const optional<uint32> water = tileMap.findDataLayer( SkirmishMap::kWaterLayer );
                return RTSSimulation::hasCellAround( cell, size, [&]( int32 x, int32 y )
                {
                    return isMarked( tileMap, water, x, y );
                } );
            }

            /** @brief @p cell 에 놓인, 추출기가 올라갈 수 있는 크기 @p size 의 자원 배치입니다. 없으면 nullptr 입니다. */
            static const SkirmishUnitPlacement* findExtractorNode( const RTSCatalog& catalog, const SkirmishMap& map, const int2& cell, int32 size )
            {
                for ( const SkirmishUnitPlacement& placement : map._listPlacement )
                {
                    const RTSUnitDef* pNode = catalog.find( placement._unitID );
                    const bool        bNode = pNode != nullptr && pNode->_bNeedsExtractor && pNode->_footprint == size;
                    if ( bNode && placement._cell == cell )
                        return &placement;
                }
                return nullptr;
            }

            static SkirmishGameModeComponent* findDirector()
            {
                const GameObjectManager* pManager = Scene::findObjectManager( editor::EditorSceneUtil::getActiveScene() );
                return pManager != nullptr ? SkirmishGameModeComponent::findInScene( *pManager ) : nullptr;
            }

            [[nodiscard]] static bool readPlacementCount( const GameObjectManager* pManager, float64& outValue )
            {
                SkirmishGameModeComponent* pDirector = pManager != nullptr ? SkirmishGameModeComponent::findInScene( *pManager ) : nullptr;
                if ( pDirector == nullptr )
                    return false;
                outValue = static_cast<float64>( pDirector->getMutableMap()._listPlacement.size() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorRTSMapPlacementCount, "Editor.RTSMapPlacementCount", "Placements of the skirmish map in the open scene",
                         &RTSMapViewModelInternal::readPlacementCount, Simulation );

    RTSMapViewModel::RTSMapViewModel()
        : _catalog{}
        , _pTileMap{}
        , _catalogPath{}
        , _tileMapPath{}
        , _unitID{}
        , _owner{ 0 }
        , _tool{ RTSMapTool::Place }
        , _bTileMapStale{ SW_FALSE }
        , _tileMapWatch{}
    {
    }

    RTSMapViewModel::~RTSMapViewModel() = default;

    RTSMapEditResult RTSMapViewModel::apply( SkirmishMap& map, const RTSCatalog& catalog, const TileMapData& tileMap, const int2& cell ) const
    {
        const bool bInside = 0 <= cell._x && cell._x < tileMap._width && 0 <= cell._y && cell._y < tileMap._height;
        if ( bInside == false )
            return RTSMapEditResult::Outside;
        switch ( _tool )
        {
            case RTSMapTool::Place:
            {
                return place( map, catalog, tileMap, cell );
            }
            case RTSMapTool::Remove:
            {
                const size_t before = map._listPlacement.size();
                VectorUtil::removeIf( map._listPlacement, [&catalog, &cell]( const SkirmishUnitPlacement& placement )
                { return RTSMapViewModelInternal::overlaps( catalog, placement, cell, 1 ); } );
                return map._listPlacement.size() != before ? RTSMapEditResult::Ok : RTSMapEditResult::Nothing;
            }
            case RTSMapTool::Start:
            {
                const bool bKnownOwner = 0 <= _owner && static_cast<size_t>( _owner ) < map._listPlayerStart.size();
                if ( bKnownOwner == false )
                    return RTSMapEditResult::UnknownOwner;
                map._listPlayerStart[static_cast<size_t>( _owner )]._position = float2{ static_cast<float32>( cell._x ) + 0.5f, static_cast<float32>( cell._y ) + 0.5f };
                return RTSMapEditResult::Ok;
            }
            case RTSMapTool::Count:
            {
                break;
            }
        }
        return RTSMapEditResult::Nothing;
    }

    RTSMapEditResult RTSMapViewModel::place( SkirmishMap& map, const RTSCatalog& catalog, const TileMapData& tileMap, const int2& cell ) const
    {
        const RTSUnitDef* pDef          = catalog.find( _unitID );
        const bool        bNotPlaceable = pDef == nullptr || pDef->_type == RTSUnitType::Research; // 판(`spawnUnit`)도 연구를 놓지 않는다
        if ( bNotPlaceable )
            return RTSMapEditResult::UnknownUnit;
        const bool bResource   = pDef->_type == RTSUnitType::Resource;
        const bool bKnownOwner = 0 <= _owner && static_cast<size_t>( _owner ) < map._listPlayerStart.size();
        if ( bResource == false && bKnownOwner == false )
            return RTSMapEditResult::UnknownOwner;

        const int32 size    = RTSMapViewModelInternal::computeFootprint( pDef );
        const bool  bInside = cell._x + size <= tileMap._width && cell._y + size <= tileMap._height;
        if ( bInside == false )
            return RTSMapEditResult::Outside;
        // 추출기는 간헐천 위에만 놓고 지형을 보지 않는다(`RTSSimulation::canPlaceBuilding` 과 같은 규칙).
        const SkirmishUnitPlacement* pNode = nullptr;
        if ( pDef->_bExtractor )
        {
            pNode = RTSMapViewModelInternal::findExtractorNode( catalog, map, cell, size );
            if ( pNode == nullptr )
                return RTSMapEditResult::NoResource;
        }
        const optional<uint32> cliffLayer = tileMap.findDataLayer( SkirmishMap::kCliffLayer );
        const optional<uint32> waterLayer = tileMap.findDataLayer( SkirmishMap::kWaterLayer );
        const bool             bOnGround  = pDef->_bAir == false && pDef->_bExtractor == false;
        for ( int32 y = cell._y; bOnGround && y < cell._y + size; ++y )
        {
            for ( int32 x = cell._x; x < cell._x + size; ++x )
            {
                const bool bCliff = RTSMapViewModelInternal::isMarked( tileMap, cliffLayer, x, y );
                const bool bWater = RTSMapViewModelInternal::isMarked( tileMap, waterLayer, x, y );
                if ( bCliff || bWater != pDef->_bNaval )
                    return RTSMapEditResult::Terrain;
            }
        }
        for ( const SkirmishUnitPlacement& other : map._listPlacement )
        {
            if ( &other != pNode && RTSMapViewModelInternal::overlaps( catalog, other, cell, size ) )
                return RTSMapEditResult::Occupied;
        }
        const bool bNeedsCoast = pDef->_type == RTSUnitType::Building && catalog.needsCoast( _unitID );
        if ( bNeedsCoast && RTSMapViewModelInternal::hasWaterAround( tileMap, cell, size ) == false )
            return RTSMapEditResult::NoCoast;

        SkirmishUnitPlacement placement;
        placement._unitID = CatalogKey<RTSUnitDef>{ _unitID };
        placement._owner  = bResource ? RTSSimulation::kNoOwner : _owner;
        placement._cell   = cell;
        map._listPlacement.push_back( placement );
        return RTSMapEditResult::Ok;
    }

    bool RTSMapViewModel::refreshAssets( string_view catalogPath, string_view tileMapPath )
    {
        if ( catalogPath.empty() || tileMapPath.empty() )
            return false;
        if ( string_view( _catalogPath ) != catalogPath )
        {
            _catalogPath = string( catalogPath );
            _catalog     = SharedAssetCache<RTSCatalog>::load( catalogPath );
        }
        const bool bOtherMap = string_view( _tileMapPath ) != tileMapPath;
        if ( bOtherMap || _bTileMapStale == SW_TRUE )
        {
            _bTileMapStale = SW_FALSE;
            _tileMapPath   = string( tileMapPath );
            _pTileMap      = make_unique<TileMapData>();
            if ( _pTileMap->load( AssetID{ tileMapPath } ) == false )
                _pTileMap.reset(); // 실패는 load 가 남겼다. 파일이 바뀌거나 reload 하면 다시 읽는다
            if ( bOtherMap )
                watchTileMapFolder();
        }
        return _catalog != nullptr && _pTileMap != nullptr;
    }

    void RTSMapViewModel::watchTileMapFolder()
    {
        _tileMapWatch.reset();
        IDirectoryWatcher* pFolderWatch = EditorSubsystem::findSubsystem<IDirectoryWatcher>(); // 개발 도구가 건다. 없으면 Reload 단추로 읽는다
        if ( pFolderWatch == nullptr )
            return;
        const IDirectoryWatcher::ChangedDelegate onChanged = SW_DELEGATE_METHOD( IDirectoryWatcher::ChangedDelegate, &RTSMapViewModel::onTileMapFolderChanged, this );
        const string                             folder{ PathUtil::getFolderPart( _tileMapPath ) };
        _tileMapWatch = pFolderWatch->watchAssetFolder( folder, { ".xml" }, onChanged );
    }

    void RTSMapViewModel::reload()
    {
        _catalogPath.clear();
        _tileMapPath.clear();
    }

    void RTSMapViewModel::gather( State& outState )
    {
        outState._width  = 0;
        outState._height = 0;
        outState._tool   = _tool;
        outState._owner  = _owner;
        outState._listStart.clear();
        outState._listUnitID.clear();
        SkirmishGameModeComponent* pDirector = RTSMapViewModelInternal::findDirector();
        if ( pDirector == nullptr || refreshAssets( pDirector->getUnitDataPath(), pDirector->getMutableMap()._tileMapPath.c_str() ) == false )
            return;

        const RTSCatalog& catalog = *_catalog;
        // 고른 값은 원본이 바뀌면 낡는다(다른 카탈로그를 쓰는 씬, 빠진 유닛, 적은 지도). 콤보가 보이는 것과 붓이 놓는 것이 갈리지 않게 여기서 맞춘다
        const RTSUnitDef* const pPicked = catalog.find( _unitID );
        if ( pPicked == nullptr || pPicked->_type == RTSUnitType::Research )
            _unitID = hashed_string{};
        const int32 lastOwner = MathUtil::max( 0, static_cast<int32>( pDirector->getMutableMap()._listPlayerStart.size() ) - 1 );
        _owner                = MathUtil::clamp( _owner, 0, lastOwner );
        outState._owner       = _owner;
        outState._unitIndex   = 0;
        for ( const RTSUnitDef& def : catalog.getAll() )
        {
            if ( def._type == RTSUnitType::Research )
                continue;
            if ( _unitID.empty() )
                _unitID = def._id;
            if ( def._id == _unitID )
                outState._unitIndex = static_cast<uint32>( outState._listUnitID.size() );
            outState._listUnitID.push_back( string( def._id.c_str() ) );
        }

        const SkirmishMap& map     = pDirector->getMutableMap();
        const TileMapData& tileMap = *_pTileMap;
        outState._width            = tileMap._width;
        outState._height           = tileMap._height;
        outState._listCell.assign( static_cast<size_t>( tileMap._width ) * static_cast<size_t>( tileMap._height ), static_cast<uint8>( RTSMapCellType::Ground ) );
        const optional<uint32> cliffLayer = tileMap.findDataLayer( SkirmishMap::kCliffLayer );
        const optional<uint32> waterLayer = tileMap.findDataLayer( SkirmishMap::kWaterLayer );
        for ( int32 y = 0; y < tileMap._height; ++y )
        {
            for ( int32 x = 0; x < tileMap._width; ++x )
            {
                uint8& cell = outState._listCell[static_cast<size_t>( y ) * static_cast<size_t>( tileMap._width ) + static_cast<size_t>( x )];
                if ( RTSMapViewModelInternal::isMarked( tileMap, cliffLayer, x, y ) )
                    cell = static_cast<uint8>( RTSMapCellType::Cliff );
                else if ( RTSMapViewModelInternal::isMarked( tileMap, waterLayer, x, y ) )
                    cell = static_cast<uint8>( RTSMapCellType::Water );
            }
        }
        for ( const SkirmishUnitPlacement& placement : map._listPlacement )
        {
            const int32 size = RTSMapViewModelInternal::computeFootprint( catalog.find( placement._unitID ) );
            const uint8 type = placement._owner < 0 ? static_cast<uint8>( RTSMapCellType::Resource )
                                                    : static_cast<uint8>( static_cast<int32>( RTSMapCellType::Player ) + placement._owner );
            for ( int32 y = placement._cell._y; y < placement._cell._y + size; ++y )
            {
                for ( int32 x = placement._cell._x; x < placement._cell._x + size; ++x )
                {
                    const bool bInside = 0 <= x && x < tileMap._width && 0 <= y && y < tileMap._height;
                    if ( bInside )
                        outState._listCell[static_cast<size_t>( y ) * static_cast<size_t>( tileMap._width ) + static_cast<size_t>( x )] = type;
                }
            }
        }
        for ( const SkirmishPlayerStart& start : map._listPlayerStart )
        {
            outState._listStart.push_back( int2{ static_cast<int32>( start._position._x ), static_cast<int32>( start._position._y ) } );
        }
    }

    void RTSMapViewModel::paintCell( const int2& cell )
    {
        SkirmishGameModeComponent* pDirector = RTSMapViewModelInternal::findDirector();
        const bool                 bNoAssets = _catalog == nullptr || _pTileMap == nullptr;
        if ( pDirector == nullptr || bNoAssets )
            return;
        if ( EditorPlaySessionSubsystem::routeSceneEdit( "Edit RTS map" ) == EditorSceneEditRoute::Refused )
            return; // 까닭은 routeSceneEdit 가 남겼다
        RTSMapEditResult  result = RTSMapEditResult::Nothing;
        EditorTransaction transaction;
        const bool        bChanged = transaction.modify( &pDirector->getOwner(), "Edit RTS map", [this, pDirector, &cell, &result]
        {
            result = apply( pDirector->getMutableMap(), *_catalog, *_pTileMap, cell );
            return result == RTSMapEditResult::Ok;
        } );
        if ( bChanged == false )
            SW_LOG_WARNING_ID( "RTSMapViewModel.EditRefused", "The RTS map was not changed at cell (%#, %#) - reason %#", cell._x, cell._y, static_cast<uint32>( result ) );
    }
} // namespace sw::editor

#include "pch.h"

#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/AsyncLoadState.h"
#include "Core/File/ByteRange.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    // 셀을 짓는 일은 파괴를 처리한 뒤(`DestroyPost`)다 — 이번 프레임에 내린 셀의 오브젝트와 겹치지 않고, 만든 오브젝트는 다음 프레임 병합에서 틱에 든다.
    // 셀 오브젝트를 지으며 자리를 놓으므로 Transform 은 쓰기다(쓰기가 지난 값 읽기를 덮는다 — 하위 레벨 · 데이터 레이어와 같은 선언).
    SW_SCENE_SUBSYSTEM( SceneStreamingSubsystem, DestroyPost, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform }, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{} ) )

    namespace
    {
        /** @brief 세이브의 조각 하나가 적어도 쓰는 바이트입니다(좌표 둘 · 레이어 수 · 표시 둘 · 섹션 머리 넷). 깨진 수가 큰 할당이 되지 않게 `StateIO::list` 가 쓴다. */
        constexpr uint32      kSceneStreamingSubsystemMinBytesPerCell = sizeof( int32 ) * 2 + sizeof( uint32 ) + sizeof( uint8 ) * 2 + sizeof( int64 ) + sizeof( uint32 ) * 4;
        constexpr const utf8* kSaveSource                             = "save game (streaming cells)";
    } // namespace

    SceneStreamingSubsystem::SceneStreamingSubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _listGrid{}
        , _listExternalSource{}
        , _listCameraSource{}
        , _listLinkSource{}
        , _removedFloorSerial{ 0 }
        , _changeSerial{ 0 }
        , _bExternalSources{ SW_FALSE }
    {
        _listGrid.push_back( sw::make_unique<Grid>( manager, _changeSerial ) );
    }

    SceneStreamingSubsystem::~SceneStreamingSubsystem() = default;

    bool SceneStreamingSubsystem::beginScene( Scene& scene, const SceneSettings& settings, const vector<SceneDocument::StreamingCell>& listCell, string_view contentPath, const uint64 maxFileCellFileID )
    {
        endScene();
        Grid& host = getHostGrid();
        if ( host.begin( scene, settings, listCell, contentPath, maxFileCellFileID ) == false )
            return false;
        _listCameraSource.clear(); // 지난 월드의 자리에 선 원점을 남기지 않는다
        _listLinkSource.clear();
        feedSources( host );
        return true;
    }

    void SceneStreamingSubsystem::endScene()
    {
        for ( const unique_ptr<Grid>& pGrid : getSubLevelGrids() )
        {
            pGrid->end();
        }
        removeSubLevelGrids();
        getHostGrid().end();
    }

    bool SceneStreamingSubsystem::addSubLevel( Scene& scene, SubLevelDesc desc )
    {
        removeSubLevel( desc._name );
        unique_ptr<Grid> pGrid = sw::make_unique<Grid>( *_pManager, _changeSerial );
        if ( pGrid->beginSubLevel( scene, std::move( desc ) ) == false )
            return false;
        _listGrid.push_back( std::move( pGrid ) );
        return true;
    }

    void SceneStreamingSubsystem::removeSubLevel( string_view name )
    {
        Grid* const pRemoved = findSubLevelGrid( name );
        if ( pRemoved == nullptr )
            return;
        pRemoved->end();
        _removedFloorSerial += pRemoved->getFloorSerial() + 1; // 바닥 번호는 줄지 않는다
        (void)VectorUtil::removeIf( _listGrid, [pRemoved]( const unique_ptr<Grid>& pGrid )
        { return pGrid.get() == pRemoved; } );
    }

    void SceneStreamingSubsystem::clearSubLevelGrids()
    {
        for ( const unique_ptr<Grid>& pGrid : getSubLevelGrids() )
        {
            pGrid->onSceneCleared(); // 걸린 읽기를 취소한다
        }
        removeSubLevelGrids();
    }

    void SceneStreamingSubsystem::removeSubLevelGrids()
    {
        for ( const unique_ptr<Grid>& pGrid : getSubLevelGrids() )
        {
            _removedFloorSerial += pGrid->getFloorSerial() + 1;
        }
        _listGrid.resize( 1 );
    }

    SceneStreamingSubsystem::Grid* SceneStreamingSubsystem::findSubLevelGrid( string_view name )
    {
        for ( const unique_ptr<Grid>& pGrid : getSubLevelGrids() )
        {
            if ( pGrid->getName() == name )
                return pGrid.get();
        }
        return nullptr;
    }

    bool SceneStreamingSubsystem::hasStreamingCells() const
    {
        return getHostGrid().isStreaming() || getSubLevelGrids().empty() == false;
    }

    void SceneStreamingSubsystem::update( GameSeconds )
    {
        for ( const unique_ptr<Grid>& pGrid : getSubLevelGrids() )
        {
            feedSources( *pGrid );
            pGrid->update();
        }
        getHostGrid().update(); // 원점은 넣을 때 이미 받았다
    }

    void SceneStreamingSubsystem::onSceneCleared()
    {
        clearSubLevelGrids(); // 하위 레벨은 복원이 다시 더한다
        getHostGrid().onSceneCleared();
    }

    void SceneStreamingSubsystem::onModuleUnloading( string_view )
    {
        // 숨긴 오브젝트의 형식을 하나씩 보지 않고 모두 버린다 — 모듈 내리기는 드물고, 다시 짓는 값이 싸다
        for ( const unique_ptr<Grid>& pGrid : getSubLevelGrids() )
        {
            pGrid->abandonBuildingCells();
        }
        getHostGrid().abandonBuildingCells();
    }

    bool SceneStreamingSubsystem::setCameraSources( span<const float3> listPosition )
    {
        const WorldOrigin& origin = _pManager->getWorldOrigin();
        StreamingSource    source{};
        source._loadingRadius = getHostGrid().getLoadingRadius();
        // 하나라도 틀리면 지난 원점을 그대로 둔다 — 먼저 모두 거른다.
        for ( const float3& position : listPosition )
        {
            source._position = origin.toAbsolute( position ); // 격자는 절대 좌표다 — 원점을 옮긴 클라이언트의 카메라도 같은 셀을 본다
            if ( source.validate() == false )
                return false;
        }
        _listCameraSource.clear();
        for ( const float3& position : listPosition )
        {
            source._position = origin.toAbsolute( position );
            _listCameraSource.push_back( source );
        }
        feedSources( getHostGrid() );
        return true;
    }

    bool SceneStreamingSubsystem::setExternalSources( span<const StreamingSource> listSource )
    {
        const bool bAllValid = VectorUtil::allOf( listSource, []( const StreamingSource& source )
        { return source.validate(); } );
        if ( bAllValid == false )
            return false;
        _listExternalSource.assign( listSource.begin(), listSource.end() );
        _bExternalSources = SW_TRUE;
        feedSources( getHostGrid() );
        return true;
    }

    bool SceneStreamingSubsystem::setLinkSources( span<const StreamingSource> listSource )
    {
        const bool bAllValid = VectorUtil::allOf( listSource, []( const StreamingSource& source )
        { return source.validate(); } );
        if ( bAllValid == false )
            return false;
        _listLinkSource.assign( listSource.begin(), listSource.end() );
        feedSources( getHostGrid() );
        return true;
    }

    void SceneStreamingSubsystem::feedSources( Grid& grid ) const
    {
        const bool bCamera = _bExternalSources == SW_FALSE;
        grid.setSources( bCamera ? _listCameraSource : _listExternalSource, bCamera, _listLinkSource );
    }

    void SceneStreamingSubsystem::releaseObject( const Scene::Part& part, const uint64 objectID )
    {
        for ( const unique_ptr<Grid>& pGrid : _listGrid )
        {
            if ( pGrid->getAnchorObjectID() == part._anchorObjectID )
                pGrid->releaseObject( part._index, objectID );
        }
    }

    bool SceneStreamingSubsystem::isFloorMissing( const float3& position ) const
    {
        return ContainerUtil::containsIf( _listGrid, [&position]( const unique_ptr<Grid>& pGrid )
        { return pGrid->isFloorMissing( position ); } );
    }

    uint64 SceneStreamingSubsystem::getFloorSerial() const
    {
        uint64 serial = _removedFloorSerial + _pManager->getSubsystem<SceneDataLayerSubsystem>().getActiveSerial();
        for ( const unique_ptr<Grid>& pGrid : _listGrid )
        {
            serial += pGrid->getFloorSerial();
        }
        return serial;
    }

    void SceneStreamingSubsystem::collectBoundsChangedSince( const uint64 serial, vector<StreamingCellBounds>& outListBounds ) const
    {
        outListBounds.clear();
        for ( const unique_ptr<Grid>& pGrid : _listGrid )
        {
            pGrid->appendBoundsChangedSince( serial, outListBounds );
        }
    }

    bool SceneStreamingSubsystem::readSaveState( const uint8* pData, const size_t size, SaveState& outState )
    {
        if ( StateIO::readBytes( pData, size, outState ) )
            return true;
        if ( pData == nullptr )
            return false;
        SW_LOG_ERROR_ID( "SceneStreaming.SaveCellsCorrupted", "Save game streaming cells could not be read - the save is not used" );
        return false;
    }

    void SceneStreamingSubsystem::SavedCell::serializeState( StateIO& io )
    {
        io.value( _cell._x );
        io.value( _cell._z );
        io.list( _listDataLayer );
        io.flag( _bContentHeld );
        io.flag( _bLoaded );
        io.value( _awayTime );
        SceneDocument::serializeSavedNodes( io, _listNode, kSaveSource );
        SceneDocument::serializeSavedNodes( io, _listArrivedNode, kSaveSource );
    }

    void SceneStreamingSubsystem::SaveState::serializeState( StateIO& io )
    {
        serializeCells( io );
        io.end();
    }

    void SceneStreamingSubsystem::SaveState::serializeCells( StateIO& io )
    {
        io.list( _listCell, kSceneStreamingSubsystemMinBytesPerCell, [&io]( SavedCell& cell )
        { io.value( cell ); } );
    }

    SceneStreamingSubsystem::Grid::Grid( GameObjectManager& manager, uint64& changeSerial )
        : _pManager{ &manager }
        , _pChangeSerial{ &changeSerial }
        , _pScene{ nullptr }
        , _settings{}
        , _contentPath{}
        , _cellGrid{}
        , _listSourceCell{}
        , _listCell{}
        , _mapCellIndex{}
        , _mapCoverIndex{}
        , _listActive{}
        , _listHLODDirty{}
        , _listLayeredHLOD{}
        , _listActiveSource{}
        , _floorSerial{ 0 }
        , _listScratchCell{}
        , _listScratchLoad{}
        , _listScratchUnload{}
        , _listScratchLoading{}
        , _listScratchLoadKey{}
        , _listRestoredSlot{}
        , _name{}
        , _placement{}
        , _timeScale{ 1.0f }
        , _memberAnchorFileID{ 0 }
        , _anchorObjectID{ 0 }
    {
    }

    bool SceneStreamingSubsystem::Grid::beginSubLevel( Scene& scene, SubLevelDesc desc )
    {
        // 멤버와 같은 규칙으로 파일 id · 이름을 옮긴다. 파일에 남은 내용은 읽은 뒤 옮긴다(`collectCellContent`)
        const uint64 scope = SceneDocument::computeInstanceIDScope( desc._anchorFileID );
        for ( SceneDocument::StreamingCell& cell : desc._listCell )
        {
            SceneSubLevelSubsystem::rebaseMembers( cell._listGameObjectNode, desc._name, desc._anchorFileID );
            for ( uint64& fileID : cell._listFileID )
            {
                fileID ^= scope;
            }
            if ( cell._hlodFileID != 0 )
                cell._hlodFileID ^= scope;
        }
        _name               = std::move( desc._name );
        _placement          = desc._placement;
        _memberAnchorFileID = desc._anchorFileID;
        _anchorObjectID     = desc._anchorObjectID;
        _timeScale          = desc._timeScale;
        return begin( scene, desc._settings, desc._listCell, desc._contentPath, 0 );
    }

    void SceneStreamingSubsystem::Grid::setSources( const vector<StreamingSource>& listViewer, const bool bGridRadius, const vector<StreamingSource>& listLink )
    {
        _listActiveSource.clear();
        for ( StreamingSource source : listViewer )
        {
            if ( bGridRadius )
                source._loadingRadius = getLoadingRadius();
            source._position = source._position - _placement;
            _listActiveSource.push_back( source );
        }
        for ( StreamingSource source : listLink )
        {
            source._position = source._position - _placement;
            _listActiveSource.push_back( source );
        }
    }

    bool SceneStreamingSubsystem::Grid::begin( Scene& scene, const SceneSettings& settings, const vector<SceneDocument::StreamingCell>& listCell, string_view contentPath, const uint64 maxFileCellFileID )
    {
        SW_ASSERT( isStreaming() == false );
        if ( settings._bStreaming == false || ValidationContext::validateAndReport( settings, scene.getName() ) == false )
        {
            SW_LOG_ERROR_ID( "SceneStreaming.SceneStreamingCellsBut", "Scene '%#' has streaming cells but no usable streaming settings - its cells are not loaded", scene.getName() );
            return false;
        }
        if ( StreamingCellGrid::tryCreate( settings._cellGrid, _cellGrid ) == false )
            return false;

        // 같은 좌표 · 레이어 집합이 두 번 있거나 파일 내용을 읽을 쿠킹본이 없으면 받지 않는다.
        unordered_map<uint64, vector<uint32>> mapSeen;
        mapSeen.reserve( listCell.size() );
        for ( uint32 cellIndex = 0; cellIndex < static_cast<uint32>( listCell.size() ); ++cellIndex )
        {
            const SceneDocument::StreamingCell& cell           = listCell[cellIndex];
            vector<uint32>&                     listSeenIndex  = mapSeen[makeCellKey( cell._cell )];
            const bool                          bRepeated      = ContainerUtil::containsIf( listSeenIndex, [&listCell, &cell]( const uint32 seenIndex )
            { return listCell[seenIndex]._listDataLayer == cell._listDataLayer; } );
            const bool                          bNoContentFile = cell.hasFileContent() && contentPath.empty();
            if ( bRepeated || bNoContentFile )
            {
                SW_LOG_ERROR_ID( "SceneStreaming.SceneListsCellTwice", "Scene '%#' lists cell (%#, %#) twice or without a cooked file for its content - its cells are not loaded", scene.getName(),
                                 cell._cell._x, cell._cell._z );
                return false;
            }
            // 선언하지 않은 레이어의 조각은 켤 수 없어 영영 안 오른다. 쿠킹본만이 아니라 메모리 문서(에디터 · 테스트)의 셀도 여기서 거른다.
            const string* pUndeclared = settings.findUndeclaredDataLayer( cell._listDataLayer );
            if ( pUndeclared != nullptr )
            {
                SW_LOG_ERROR_ID( "SceneStreaming.CellLayerNotDeclared", "Scene '%#' cell (%#, %#) is on data layer '%#' that the scene does not declare - its cells are not loaded", scene.getName(), cell._cell._x,
                                 cell._cell._z, *pUndeclared );
                return false;
            }
            listSeenIndex.push_back( cellIndex );
            StreamingCellBounds bounds = _cellGrid.computeCellBounds( cell._cell );
            bounds.include( cell._contentBounds );
            if ( _cellGrid.countCoveredCells( bounds ) > StreamingCellGrid::kMaxCoveredCells )
            {
                SW_LOG_ERROR_ID( "SceneStreaming.CellBoundsTooLarge", "Scene '%#' cell (%#, %#) claims bounds over more than %# cells - its cells are not loaded, cook the scene again", scene.getName(),
                                 cell._cell._x, cell._cell._z, StreamingCellGrid::kMaxCoveredCells );
                return false;
            }
        }
        _listSourceCell = listCell;
        _settings       = settings;
        _contentPath    = contentPath;
        _pScene         = &scene;
        // 내려간 셀의 씬 오브젝트는 오브젝트가 없다 — 색인만 읽은 셀은 색인의 파일 id 목록과 머리의 최대값, 메모리 문서의 셀은 내용의 파일 id 를 알린다.
        for ( const SceneDocument::StreamingCell& cell : listCell )
        {
            if ( cell.hasFileContent() )
                scene.recordHeldFileIDs( cell._listFileID, maxFileCellFileID );
            else
                scene.recordHeldFileIDs( cell._listGameObjectNode );
        }
        resetCells();
        SW_LOG_INFO_ID( "SceneStreaming.SceneStreamsCellsCell", "Scene '%#' streams %# cells (cell %# m, radius %# m)", scene.getName(), static_cast<uint32>( _listCell.size() ),
                        _settings._cellGrid._cellSize, _settings._cellGrid._loadingRadius );
        return true;
    }

    void SceneStreamingSubsystem::Grid::end()
    {
        if ( _pScene != nullptr )
        {
            for ( unique_ptr<CellSlot>& pSlot : _listCell )
            {
                unloadCell( *pSlot, false ); // 월드를 버린다 — 상태를 뜰 까닭이 없다
            }
        }
        clearSlots();
        _listSourceCell.clear();
        _contentPath.clear();
        _pScene = nullptr;
    }

    void SceneStreamingSubsystem::Grid::onSceneCleared()
    {
        if ( _pScene == nullptr )
            return;
        // 매니저가 오브젝트를 이미 비웠다(세이브 복원). 걸린 읽기를 거두고 조각을 문서 내용으로 되돌린다. 월드는 놓지 않는다. 복원이 세이브의 상태를 얹고(`applySaveState`) 다음 갱신이 다시 짓는다.
        for ( unique_ptr<CellSlot>& pSlot : _listCell )
        {
            if ( pSlot->_state == CellState::Loading )
                (void)pSlot->_readHandle.cancel();
            pSlot->_pBuild.reset(); // 짓던 오브젝트는 매니저가 함께 비웠다 — 배치만 놓는다
        }
        resetCells();
        // 올라 있던 셀이 모두 내려갔다 — 셀 구역을 따라 다시 재는 쪽(내비메시 타일)이 모든 셀을 다시 본다.
        const uint64 changeSerial = takeChangeSerial();
        for ( unique_ptr<CellSlot>& pSlot : _listCell )
        {
            pSlot->_changeSerial = changeSerial;
        }
        // 카메라 원점은 지우지 않는다 — 보는 자리이지 씬 오브젝트가 아니다. 지우면 복원 직후 카메라가 서기 전 프레임에 원점이 없어 복원이 세운 셀을 모두 내렸다
        // (배포 리플레이 재생 tick 1). 다음 `Scene::update` 가 카메라가 서는 대로 원점을 갈아 끼운다.
    }

    void SceneStreamingSubsystem::Grid::abandonBuildingCells()
    {
        for ( unique_ptr<CellSlot>& pSlot : _listCell )
        {
            if ( pSlot->_state == CellState::Building )
                unloadCell( *pSlot, false );
            pSlot->_preload.release(); // 붙든 에셋의 소멸 코드가 내려가는 모듈에 있을 수 있다. 다시 지을 때 다시 읽는다
        }
    }

    void SceneStreamingSubsystem::Grid::clearSlots()
    {
        ++_floorSerial;
        for ( const unique_ptr<CellSlot>& pSlot : _listCell )
        {
            _pScene->getPartMembership().erase( pSlot->_listObjectID );
        }
        _listCell.clear();
        _mapCellIndex.clear();
        _mapCoverIndex.clear();
        _listActive.clear();
        _listHLODDirty.clear();
        _listLayeredHLOD.clear();
        _listRestoredSlot.clear(); // 번호가 가리키던 조각이 사라졌다
    }

    SceneStreamingSubsystem::Grid::CellSlot& SceneStreamingSubsystem::Grid::addSlot( const StreamingCellCoord& cell, const vector<string>& listDataLayer )
    {
        unique_ptr<CellSlot> pSlot = sw::make_unique<CellSlot>();
        pSlot->_cell               = cell;
        pSlot->_listDataLayer      = listDataLayer;
        pSlot->_bounds             = _cellGrid.computeCellBounds( cell );
        pSlot->_slotIndex          = static_cast<uint32>( _listCell.size() );
        _mapCellIndex[makeCellKey( cell )].push_back( pSlot->_slotIndex );
        _listCell.push_back( std::move( pSlot ) );
        return *_listCell.back();
    }

    void SceneStreamingSubsystem::Grid::setSlotState( CellSlot& slot, const CellState state )
    {
        const bool bWasLoaded = slot._state == CellState::Loaded;
        const bool bWasDone   = slot.isDone();
        slot._state           = state;
        if ( bWasDone != slot.isDone() )
            ++_floorSerial;
        if ( slot._hlodFileID != 0 && bWasLoaded != ( state == CellState::Loaded ) )
            _listHLODDirty.push_back( slot._slotIndex );
        const bool bActive = state != CellState::Unloaded && state != CellState::Failed;
        if ( bActive == ( slot._activeIndex != constant::InvalidIndex::kUint32 ) )
            return;
        if ( bActive )
        {
            slot._activeIndex = static_cast<uint32>( _listActive.size() );
            _listActive.push_back( slot._slotIndex );
            return;
        }
        const uint32 movedIndex            = _listActive.back();
        _listActive[slot._activeIndex]     = movedIndex;
        getSlot( movedIndex )._activeIndex = slot._activeIndex;
        slot._activeIndex                  = constant::InvalidIndex::kUint32;
        _listActive.pop_back();
    }

    void SceneStreamingSubsystem::Grid::resetCells()
    {
        clearSlots();
        _listCell.reserve( _listSourceCell.size() );
        _mapCellIndex.reserve( _listSourceCell.size() );
        vector<StreamingCellCoord> listCovered;
        for ( const SceneDocument::StreamingCell& cell : _listSourceCell )
        {
            CellSlot& slot      = addSlot( cell._cell, cell._listDataLayer );
            slot._contentOffset = cell._contentOffset;
            slot._contentSize   = cell._contentSize;
            slot._hlodFileID    = cell._hlodFileID;
            slot._bFromDocument = SW_TRUE;
            // 메모리 문서의 셀(쿠커 · 테스트)은 내용이 이미 있다 — 읽지 않고 짓는다.
            if ( cell.hasFileContent() == false )
            {
                slot._listNode     = cell._listGameObjectNode;
                slot._bContentHeld = SW_TRUE;
            }
            if ( slot._hlodFileID != 0 )
            {
                _listHLODDirty.push_back( slot._slotIndex ); // 처음 갱신이 대리를 맞춘다
                if ( slot._listDataLayer.empty() == false )
                    _listLayeredHLOD.push_back( slot._slotIndex );
            }
            if ( cell._contentBounds.isValid() == false )
                continue;
            slot._bounds.include( cell._contentBounds );
            _cellGrid.collectCoveredCells( slot._bounds, listCovered );
            for ( const StreamingCellCoord& covered : listCovered )
            {
                if ( covered != cell._cell )
                    _mapCoverIndex[makeCellKey( covered )].push_back( slot._slotIndex );
            }
        }
    }

    uint32 SceneStreamingSubsystem::Grid::getOrCreateSlot( const StreamingCellCoord& cell, const vector<string>& listDataLayer )
    {
        const auto    indexIt = _mapCellIndex.find( makeCellKey( cell ) );
        const uint32* pFound  = indexIt != _mapCellIndex.end() ? VectorUtil::findIf( indexIt->second, [this, &listDataLayer]( const uint32 slotIndex )
        { return getSlot( slotIndex )._listDataLayer == listDataLayer; } )
                                                               : nullptr;
        if ( pFound != nullptr )
            return *pFound;
        // 좌표의 끝 조각이다 — 같은 좌표의 문서 조각이 먼저 지어진다(`isEveryEarlierSlotBuilt`). 떠 둔 상태가 빈 목록이라 오를 때 읽지 않는다.
        CellSlot& slot     = addSlot( cell, listDataLayer );
        slot._bContentHeld = SW_TRUE;
        return slot._slotIndex;
    }

    uint32 SceneStreamingSubsystem::Grid::getLoadedCellCount() const
    {
        return static_cast<uint32>( ContainerUtil::countIf( _listActive, [this]( const uint32 slotIndex )
        { return getSlot( slotIndex )._state == CellState::Loaded; } ) );
    }

    uint32 SceneStreamingSubsystem::Grid::getLoadingCellCount() const
    {
        return static_cast<uint32>( ContainerUtil::countIf( _listActive, [this]( const uint32 slotIndex )
        { return getSlot( slotIndex )._state == CellState::Loading; } ) );
    }

    bool SceneStreamingSubsystem::Grid::isCellLoaded( const StreamingCellCoord& cell ) const
    {
        // 좌표의 조각 가운데 하나라도 올라 있으면 올라 있다.
        const auto indexIt = _mapCellIndex.find( makeCellKey( cell ) );
        if ( indexIt == _mapCellIndex.end() )
            return false;
        return ContainerUtil::containsIf( indexIt->second, [this]( const uint32 slotIndex )
        { return getSlot( slotIndex )._state == CellState::Loaded; } );
    }

    void SceneStreamingSubsystem::Grid::releaseObject( const uint32 slotIndex, const uint64 objectID )
    {
        (void)VectorUtil::removeValue( getSlot( slotIndex )._listObjectID, objectID );
    }

    bool SceneStreamingSubsystem::Grid::isCellStreamingCompleted( const StreamingCellCoord& cell ) const
    {
        const auto indexIt = _pScene != nullptr ? _mapCellIndex.find( makeCellKey( cell ) ) : _mapCellIndex.end();
        if ( indexIt == _mapCellIndex.end() )
            return true; // 스트리밍하지 않거나 씬 오브젝트가 없는 셀이다 — 기다릴 것이 없다
        return ContainerUtil::containsIf( indexIt->second, [this]( const uint32 slotIndex )
        { return isSlotUnfinished( getSlot( slotIndex ) ); } ) == false;
    }

    bool SceneStreamingSubsystem::Grid::isSlotUnfinished( const CellSlot& slot ) const
    {
        // 문서(쿠킹본)의 조각만 기다린다 — 바닥이 될 정적 바디가 있을 수 있다. 옮겨 온 오브젝트를 받으려 만든 조각(런타임 스폰 · 걸어 온 NPC)은 바닥이 아니다.
        const bool bPending = slot.isDone() == false;
        return slot._bFromDocument && bPending && isEverySlotLayerActive( slot );
    }

    void SceneStreamingSubsystem::Grid::update()
    {
        if ( _pScene == nullptr )
            return;
        const bool bFinishEachFrame = DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame();

        // 1. 모든 원점에서 (그 원점 반경 + 여유)보다 멀거나 레이어가 꺼진 셀을 되돌린다(읽기 취소 · 상태를 떠 두고 내리기). 내리기 전에 소속을 지금 자리로 다시 정한다(파일 머리말의 셀 경계).
        _listScratchUnload.clear();
        for ( const uint32 slotIndex : _listActive )
        {
            const CellSlot& slot = getSlot( slotIndex );
            if ( isWithinSources( slot._bounds, _settings._unloadMargin ) == false || isEverySlotLayerActive( slot ) == false )
                _listScratchUnload.push_back( slotIndex );
        }
        if ( _listScratchUnload.empty() == false )
        {
            VectorUtil::sort( _listScratchUnload ); // 활성 목록은 차례가 없다 — 내리는 차례는 조각 순서로 결정적이다
            regroupObjects( _listScratchUnload );
            for ( const uint32 slotIndex : _listScratchUnload )
            {
                unloadCell( getSlot( slotIndex ), true );
            }
        }

        // 2. 원점마다 그 반경 안의 셀(합집합) 중 아직 지어지지 않은 것을 모은다.
        //    범위 셀 수가 받은 셀 수보다 많으면(큰 반경) 받은 셀을 훑는다 — 한 원점의 일이 반경이 아니라 받은 셀 수에 묶인다.
        _listScratchLoad.clear();
        const auto collectSlot = [this]( uint32 slotIndex )
        {
            const CellSlot& slot    = getSlot( slotIndex );
            const bool      bStable = slot.isDone() || isEverySlotLayerActive( slot ) == false; // 이미 올라 있거나 짓지 못한 셀이거나 레이어가 꺼졌다
            if ( bStable == false )
                _listScratchLoad.push_back( slotIndex ); // 원점 반경이 겹치면 같은 셀이 여럿 들어온다 — 아래에서 한 번에 거른다
        };
        for ( const StreamingSource& source : getActiveSources() )
        {
            const float32 cellsAcross = 2.0f * source._loadingRadius / _cellGrid.getCellSize() + 1.0f;
            if ( cellsAcross * cellsAcross > static_cast<float32>( _listCell.size() ) )
            {
                for ( uint32 slotIndex = 0; slotIndex < static_cast<uint32>( _listCell.size() ); ++slotIndex )
                {
                    if ( isInSource( getSlot( slotIndex )._bounds, source ) )
                        collectSlot( slotIndex );
                }
                continue;
            }
            _cellGrid.computeCellsInRadius( source._position, source._loadingRadius, _listScratchCell );
            for ( const StreamingCellCoord& cell : _listScratchCell )
            {
                const uint64 cellKey = makeCellKey( cell );
                const auto   indexIt = _mapCellIndex.find( cellKey );
                if ( indexIt != _mapCellIndex.end() )
                {
                    for ( const uint32 slotIndex : indexIt->second )
                    {
                        collectSlot( slotIndex );
                    }
                }
                // 이 셀을 덮는 다른 셀의 조각 — 셀에는 닿아도 몸이 반경 밖일 수 있어 경계로 다시 잰다.
                const auto coverIt = _mapCoverIndex.find( cellKey );
                if ( coverIt == _mapCoverIndex.end() )
                    continue;
                for ( const uint32 slotIndex : coverIt->second )
                {
                    if ( isInSource( getSlot( slotIndex )._bounds, source ) )
                        collectSlot( slotIndex );
                }
            }
        }
        VectorUtil::sortUnique( _listScratchLoad ); // 모양이 `contains` + `push_back` 이면 셀 수의 제곱이 든다
        // 덮는 원점의 우선순위가 급한 셀부터, 같으면 가까운 셀부터. 같은 거리는 셀 순서(z, x, 레이어 조각)로 — 결정적이다. 키는 셀마다 한 번 잰다(비교마다 원점을 훑지 않게).
        _listScratchLoadKey.clear();
        for ( const uint32 slotIndex : _listScratchLoad )
        {
            const StreamingCellBounds& bounds = getSlot( slotIndex )._bounds;
            _listScratchLoadKey.push_back( LoadOrderKey{ computeBoundsPriority( bounds ), computeNearestSourceDistanceSquared( bounds ), slotIndex } );
        }
        VectorUtil::sort( _listScratchLoadKey, []( const LoadOrderKey& lhs, const LoadOrderKey& rhs )
        {
            if ( lhs._priority != rhs._priority )
                return lhs._priority > rhs._priority; // 급한 것(큰 값)부터
            return lhs._distanceSquared != rhs._distanceSquared ? lhs._distanceSquared < rhs._distanceSquared : lhs._slotIndex < rhs._slotIndex;
        } );
        for ( size_t index = 0; index < _listScratchLoadKey.size(); ++index )
        {
            _listScratchLoad[index] = _listScratchLoadKey[index]._slotIndex;
        }

        // 3. 내용이 없는 셀의 읽기를 프레임당 `_maxCellLoadsPerFrame` 개까지 건다. 내용을 든 셀(메모리 문서 · 떠 둔 상태)은 읽지 않고 짓기로 간다.
        uint32 requestCount = 0;
        for ( const uint32 slotIndex : _listScratchLoad )
        {
            CellSlot& slot = getSlot( slotIndex );
            if ( slot._state != CellState::Unloaded )
                continue;
            if ( slot._bContentHeld )
            {
                setSlotState( slot, CellState::Ready );
                continue;
            }
            if ( requestCount >= _settings._maxCellLoadsPerFrame )
                continue;
            requestCount += 1;
            requestCellContent( slot );
        }

        // 4. 끝난 읽기를 거둔다(범위 밖으로 나가 여유 안에 머문 셀의 읽기도). 결정적 실행은 이 프레임에 기다린다.
        // 읽는 중인 조각만 모아 정렬한다 — 프레임마다 활성 목록 전체를 복사 · 정렬하지 않는다(대부분의 프레임에 읽는 조각이 없다).
        _listScratchLoading.clear();
        for ( const uint32 slotIndex : _listActive )
        {
            if ( getSlot( slotIndex )._state == CellState::Loading )
                _listScratchLoading.push_back( slotIndex );
        }
        VectorUtil::sort( _listScratchLoading );
        for ( const uint32 slotIndex : _listScratchLoading )
        {
            CellSlot& slot = getSlot( slotIndex );
            if ( slot._state != CellState::Loading )
                continue; // 앞 조각의 거두기가 이 조각을 바꿀 수 있다
            if ( bFinishEachFrame )
                slot._readHandle.wait();
            collectCellContent( slot );
        }

        // 5. 셀을 지은 뒤 HLOD 대리를 맞춘다 — 이번 프레임에 내린 조각은 대리가 켜지고 다 지은 조각은 꺼진다(같은 프레임, 구멍 · 겹침 없이).
        // 결정적 실행은 미리 읽기를 기다리지 않는다 — 셀이 서는 프레임이 워커의 읽기 순서에 달리지 않게.
        instantiateQueuedCells( bFinishEachFrame == false );
        updateHLODVisibility();
    }

    void SceneStreamingSubsystem::Grid::advancePreload()
    {
        // 앞 셀이 다 읽어야 다음 셀을 시작한다 — 프레임의 요청 수가 세트 하나의 예산(`gv_scenePreloadInFlight`)에 묶이고, 뒤 셀은 앞 셀이 읽은 프리팹을 빼고 모은다.
        for ( const uint32 slotIndex : _listScratchLoad )
        {
            CellSlot& slot = getSlot( slotIndex );
            if ( slot._state == CellState::Ready && slot._preload.update( slot._listNode, {} ) == false )
                return;
        }
    }

    void SceneStreamingSubsystem::Grid::instantiateQueuedCells( const bool bWaitPreload )
    {
        // 셀을 가까운 순으로 시간 예산 안에서 씬 오브젝트 단위로 짓는다(언리얼 AddToWorld 시간 예산). 짓는 중인 셀을 먼저 잇고(반쯤 지은 셀이 쌓이지 않게) 그다음 내용이 온 셀을 시작한다.
        // 씬 오브젝트 하나는 예산과 상관없이 짓는다(씬 오브젝트 하나가 예산보다 커도 멈추지 않게). 결정적 실행이면 예산이 무제한이라 끝까지 짓는다.
        FrameTimeBudget budget = FrameTimeBudget::fromMicroseconds( _settings._addToWorldBudgetMicroseconds );
        budget.start();
        if ( bWaitPreload )
            advancePreload();
        bool bProgressed = false;
        for ( const CellState pass : { CellState::Building, CellState::Ready } )
        {
            for ( const uint32 slotIndex : _listScratchLoad )
            {
                const CellSlot& slot = getSlot( slotIndex );
                if ( slot._state != pass )
                    continue;
                const bool bWaits = pass == CellState::Ready && ( ( bWaitPreload && slot._preload.isReady() == false ) || isEveryEarlierSlotBuilt( slotIndex ) == false );
                if ( bWaits )
                    continue;
                if ( bProgressed && budget.isExhausted() )
                    return; // 남은 셀은 다음 프레임에 잇는다
                const bool bFinished = instantiateCell( slotIndex, budget, bProgressed == false );
                bProgressed          = true;
                if ( bFinished == false )
                    return; // 예산에 닿았다
            }
        }
    }

    void SceneStreamingSubsystem::Grid::updateHLODVisibility()
    {
        // 올라 있지 않은 조각(내려감 · 읽는 중 · 짓는 중 · 실패)은 대리가 그린다 — 실패한 조각도 구멍보다 대리가 낫다.
        const auto refresh = [this]( const uint32 slotIndex ) -> bool
        {
            CellSlot&   slot   = getSlot( slotIndex );
            GameObject* pProxy = resolveHLODObject( slot );
            if ( pProxy == nullptr )
                return false;
            const bool bShow = slot._state != CellState::Loaded;
            if ( pProxy->isActiveSelf() != bShow )
                pProxy->setActive( bShow );
            return true;
        };
        // 대리가 아직 서지 않은 조각(씬이 막 섰다)은 남겨 다음 갱신에 다시 본다. 레이어가 꺼져 대리가 없는 조각은 아래 레이어 목록이 본다.
        VectorUtil::sortUnique( _listHLODDirty );
        (void)VectorUtil::removeIf( _listHLODDirty, [this, &refresh]( const uint32 slotIndex )
        { return refresh( slotIndex ) || getSlot( slotIndex )._listDataLayer.empty() == false; } );
        for ( const uint32 slotIndex : _listLayeredHLOD )
        {
            (void)refresh( slotIndex ); // 레이어가 꺼져 있으면 대리가 없다
        }
    }

    GameObject* SceneStreamingSubsystem::Grid::resolveHLODObject( CellSlot& slot )
    {
        if ( slot._hlodFileID == 0 || _pScene == nullptr )
            return nullptr;
        GameObjectManager& objects = *_pScene->getObjectManager();
        if ( slot._hlodObjectID != 0 )
        {
            GameObject* pProxy = objects.findGameObjectByID( slot._hlodObjectID );
            if ( pProxy != nullptr )
                return pProxy;
            slot._hlodObjectID = 0; // 사라졌다(레이어를 껐거나 매니저를 비웠다) — 다시 서면 아래에서 다시 푼다
        }
        // 대리는 조각의 레이어를 따른다 — 레이어가 꺼져 있으면 대리가 없으니 파일 id 를 찾지 않는다(프레임마다 헛찾기 없이).
        if ( isEverySlotLayerActive( slot ) == false )
            return nullptr;
        slot._hlodObjectID = _pScene->findObjectIDByFileID( slot._hlodFileID );
        return slot._hlodObjectID != 0 ? objects.findGameObjectByID( slot._hlodObjectID ) : nullptr;
    }

    Priority SceneStreamingSubsystem::Grid::computePriorityAt( const float3& position ) const
    {
        if ( _pScene == nullptr )
            return Priority::Normal; // 스트리밍하지 않는다 — 모두 같은 차례(화면 크기만 본다)
        return computeBoundsPriority( _cellGrid.computeCellBounds( _cellGrid.computeCell( toAbsolute( position ) ) ) );
    }

    void SceneStreamingSubsystem::Grid::collectLoadQueue( vector<LoadQueueEntry>& outListEntry ) const
    {
        outListEntry.clear();
        if ( _pScene == nullptr )
            return;
        for ( const LoadOrderKey& key : _listScratchLoadKey )
        {
            if ( key._slotIndex >= _listCell.size() )
                continue; // 그 뒤 월드를 바꿨다(복원이 조각을 다시 만들었다)
            const CellSlot& slot     = getSlot( key._slotIndex );
            const bool      bPending = slot.isDone() == false && isEverySlotLayerActive( slot );
            if ( bPending )
                outListEntry.push_back( LoadQueueEntry{ slot._cell, slot._listDataLayer, MathUtil::sqrt( key._distanceSquared ), key._priority, slot._state } );
        }
    }

    void SceneStreamingSubsystem::Grid::appendBoundsChangedSince( const uint64 serial, vector<StreamingCellBounds>& outListBounds ) const
    {
        for ( const unique_ptr<CellSlot>& pSlot : _listCell )
        {
            if ( pSlot->_changeSerial <= serial )
                continue;
            // 경계는 이 격자를 놓은 자리 기준이다 — 바탕 씬의 절대 좌표로 옮겨 낸다.
            const StreamingCellBounds& local = pSlot->_bounds;
            outListBounds.push_back( StreamingCellBounds{ local._minX + _placement._x, local._minZ + _placement._z, local._maxX + _placement._x, local._maxZ + _placement._z } );
        }
    }

    void SceneStreamingSubsystem::Grid::collectLoadedCellKeysSince( const uint64 serial, vector<uint64>& outListCellKey ) const
    {
        outListCellKey.clear();
        for ( const unique_ptr<CellSlot>& pSlot : _listCell )
        {
            if ( pSlot->_changeSerial > serial && pSlot->_state == CellState::Loaded )
                outListCellKey.push_back( makeCellKey( pSlot->_cell ) );
        }
    }

    uint64 SceneStreamingSubsystem::Grid::makeCellKey( const StreamingCellCoord& cell )
    {
        return MathUtil::packInt32Pair( cell._x, cell._z );
    }

    span<const StreamingSource> SceneStreamingSubsystem::Grid::getActiveSources() const
    {
        return span<const StreamingSource>( _listActiveSource.data(), _listActiveSource.size() );
    }

    float32 SceneStreamingSubsystem::Grid::computeNearestSourceDistanceSquared( const StreamingCellBounds& bounds ) const
    {
        float32 nearest = MathUtil::kMaxFloat;
        for ( const StreamingSource& source : getActiveSources() )
        {
            nearest = MathUtil::min( nearest, bounds.computeDistanceSquared( source._position ) );
        }
        return nearest;
    }

    bool SceneStreamingSubsystem::Grid::isInSource( const StreamingCellBounds& bounds, const StreamingSource& source )
    {
        return StreamingCellGrid::isWithinRadius( bounds.computeDistanceSquared( source._position ), source._loadingRadius );
    }

    Priority SceneStreamingSubsystem::Grid::computeBoundsPriority( const StreamingCellBounds& bounds ) const
    {
        Priority priority = Priority::Lowest;
        for ( const StreamingSource& source : getActiveSources() )
        {
            if ( isInSource( bounds, source ) && source._priority > priority )
                priority = source._priority;
        }
        return priority;
    }

    bool SceneStreamingSubsystem::Grid::isWithinSources( const StreamingCellBounds& bounds, const float32 margin ) const
    {
        return ContainerUtil::containsIf( getActiveSources(), [&bounds, margin]( const StreamingSource& source )
        { return StreamingCellGrid::isWithinRadius( bounds.computeDistanceSquared( source._position ), source._loadingRadius, margin ); } );
    }

    bool SceneStreamingSubsystem::Grid::isEverySlotLayerActive( const CellSlot& slot ) const
    {
        return slot._listDataLayer.empty() || _pScene->getObjectManager()->getSubsystem<SceneDataLayerSubsystem>().isEveryLayerActive( slot._listDataLayer );
    }

    bool SceneStreamingSubsystem::Grid::isEveryEarlierSlotBuilt( const uint32 slotIndex ) const
    {
        const auto indexIt = _mapCellIndex.find( makeCellKey( getSlot( slotIndex )._cell ) );
        if ( indexIt == _mapCellIndex.end() )
            return true;
        for ( const uint32 earlierIndex : indexIt->second )
        {
            if ( earlierIndex == slotIndex )
                return true; // 조각은 문서 순서다 — 여기까지가 앞 조각이다
            const CellSlot& earlier   = getSlot( earlierIndex );
            const bool      bComplete = earlier.isDone() || isEverySlotLayerActive( earlier ) == false;
            if ( bComplete == false )
                return false;
        }
        return true;
    }

    float3 SceneStreamingSubsystem::Grid::toAbsolute( const float3& local ) const
    {
        return _pManager->getWorldOrigin().toAbsolute( local ) - _placement;
    }

    bool SceneStreamingSubsystem::Grid::tryComputeObjectCell( const GameObject& object, StreamingCellCoord& outCell ) const
    {
        const SceneComponent* pRoot = object.getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return false;
        outCell = _cellGrid.computeCell( toAbsolute( pRoot->getWorldPosition() ) );
        return true;
    }

    void SceneStreamingSubsystem::Grid::regroupObjects( const vector<uint32>& listUnloading )
    {
        /** @brief 소속을 바꿀 루트 하나입니다. */
        struct MoveCandidate
        {
            uint64             _objectID{ 0 };
            uint32             _ownerIndex{ kNoSlot };
            StreamingCellCoord _cell{};
        };
        // 순회 안에서는 오브젝트를 지울 수 없다 — 바꿀 것을 모은 뒤 옮긴다.
        // 원점이 하나도 없으면(관찰자 없는 서버) 스폰을 셀에 넣지 않는다 — "반경 밖" 이 월드 전체가 되어 모든 스폰이 내려간다. 원점이 덮지 않는 셀에서만 내린다.
        const bool                     bStreamSpawns = getActiveSources().empty() == false;
        const NetObjectTableSubsystem& netObjects    = _pScene->getObjectManager()->getSubsystem<NetObjectTableSubsystem>();
        vector<MoveCandidate>          listMove;
        _pScene->getObjectManager()->forEachGameObject( SceneIterationKey{}, [this, &listMove, bStreamSpawns, &netObjects]( const GameObject* pObject )
        {
            const bool bDerived = pObject->isTransient() || pObject->isPendingDestroy();
            // 하위 레벨 격자에서는 앵커에 붙은 것이 루트다
            const GameObject* const pParent = pObject->getParent();
            const bool              bChild  = pParent != nullptr && pParent->getObjectID() != _anchorObjectID;
            if ( bChild || bDerived )
                return; // 자식은 루트와 함께 간다 · 파생 오브젝트는 세운 쪽이 다시 세운다
            StreamingCellCoord cell{};
            if ( tryComputeObjectCell( *pObject, cell ) == false )
                return; // 자리가 없다 — 쿠커도 기본 묶음에 둔다
            const uint64             objectID = pObject->getObjectID();
            const Scene::Part* const pPart    = _pScene->getPartMembership().find( objectID );
            const bool               bInGrid  = pPart != nullptr && pPart->_type == Scene::PartType::Cell && pPart->_anchorObjectID == _anchorObjectID;
            if ( bInGrid )
            {
                if ( getSlot( pPart->_index )._cell != cell )
                    listMove.push_back( MoveCandidate{ objectID, pPart->_index, cell } );
                return;
            }
            if ( _anchorObjectID != 0 )
                return; // 하위 레벨 격자는 런타임 스폰을 받지 않는다
            // 셀에 들지 않은 루트 — 늘 올라 있는 것 · 레이어 묶음 · 네트워크로 복제하는 스폰(생성 번호, `NetObjectTableSubsystem::registerSpawned`)은 그대로,
            // 그 밖의 런타임 스폰은 반경 밖이면 그 자리 셀에 든다. 복제 스폰은 서버가 매긴 번호 · 씬 오브젝트 id 가 클라이언트와 이어져 있어 셀과 함께 지우면 복제가 끊긴다 —
            // 보일지 말지는 복제기의 관심 영역(관찰자 반경)이 정한다(언리얼도 복제 액터의 존재는 서버가, 클라이언트 관련성은 Replication Graph 가 정한다).
            // 다른 묶음에 든 것(부모에서 떼어 루트가 된 하위 레벨 멤버 · 그 격자의 셀 오브젝트 · 레이어 묶음에 붙었던 자식)은 그 묶음 몫이다 — 옮기면 그 묶음이 내려갈 때 함께 지워진다.
            const bool bReplicated = ( netObjects.findID( *pObject ) & NetObjectTableSubsystem::kSpawnedBit ) != 0;
            const bool bResident   = pObject->isAlwaysLoaded() || _pScene->findGameObjectDataLayers( objectID ) != nullptr || bReplicated || pPart != nullptr;
            const bool bMayMove    = bStreamSpawns && bResident == false;
            if ( bMayMove && isWithinSources( _cellGrid.computeCellBounds( cell ), _settings._unloadMargin ) == false )
                listMove.push_back( MoveCandidate{ objectID, kNoSlot, cell } );
        } );
        for ( const MoveCandidate& candidate : listMove )
        {
            const bool           bOwned         = candidate._ownerIndex != kNoSlot;
            const bool           bFromUnloading = bOwned == false || VectorUtil::contains( listUnloading, candidate._ownerIndex );
            const vector<string> listDataLayer  = bOwned ? getSlot( candidate._ownerIndex )._listDataLayer : vector<string>{};
            moveObjectGroup( candidate._objectID, candidate._ownerIndex, candidate._cell, listDataLayer, bFromUnloading );
        }
    }

    void SceneStreamingSubsystem::Grid::moveObjectGroup( const uint64 rootObjectID, const uint32 fromIndex, const StreamingCellCoord& cell, const vector<string>& listDataLayer,
                                                         const bool bFromUnloading )
    {
        const GameObjectManager& objects = *_pScene->getObjectManager();
        // 루트와, 같은 조각에 든 자손 씬 오브젝트(씬 오브젝트에 붙은 씬 오브젝트) — 함께 떠야 부착의 파일 id 가 이어진다.
        vector<uint64> listGroup;
        listGroup.push_back( rootObjectID );
        if ( fromIndex != kNoSlot )
        {
            for ( const uint64 objectID : getSlot( fromIndex )._listObjectID )
            {
                const GameObject* pObject = objectID != rootObjectID ? objects.findGameObjectByID( objectID ) : nullptr;
                for ( const GameObject* pParent = pObject != nullptr ? pObject->getParent() : nullptr; pParent != nullptr; pParent = pParent->getParent() )
                {
                    if ( pParent->getObjectID() == rootObjectID )
                    {
                        listGroup.push_back( objectID );
                        break;
                    }
                }
            }
        }

        const uint32 toIndex  = getOrCreateSlot( cell, listDataLayer );
        CellSlot&    to       = getSlot( toIndex );
        const bool   bInRange = isWithinSources( to._bounds, _settings._unloadMargin ) && isEverySlotLayerActive( to );
        // 반경 안의 빈 조각(옮겨 온 것을 받으려 만든 것) — 올라 있는 조각으로 두고 오브젝트를 살려 받는다(사라졌다 나타나지 않게).
        const bool bEmptyAddedSlot = to._bFromDocument == false && to._state == CellState::Unloaded && to._listNode.empty() && to._listArrivedNode.empty() && to._listObjectID.empty();
        if ( bEmptyAddedSlot && bInRange )
        {
            setSlotState( to, CellState::Loaded );
            to._changeSerial = takeChangeSerial();
        }
        const bool bKeepAlive = to._state == CellState::Loaded;
        // 실패한 조각에는 넘기지 않는다(주인과 함께 떠 둔다). 주인이 남고 옮길 조각이 반경 안인데 아직 오르지 않았으면 오른 뒤에 넘긴다.
        const bool bWaitsForLoad = bInRange && bFromUnloading == false;
        const bool bCannotMove   = to._state == CellState::Failed || bWaitsForLoad;
        if ( bKeepAlive == false && bCannotMove )
            return;

        if ( fromIndex != kNoSlot )
        {
            vector<uint64>& listFrom = getSlot( fromIndex )._listObjectID;
            vector<uint64>  listKept;
            listKept.reserve( listFrom.size() );
            for ( const uint64 objectID : listFrom )
            {
                if ( VectorUtil::contains( listGroup, objectID ) == false )
                    listKept.push_back( objectID );
            }
            listFrom = std::move( listKept );
        }
        if ( bKeepAlive )
        {
            if ( fromIndex == kNoSlot )
                (void)_pScene->getOrAssignFileID( rootObjectID ); // 셀에 드는 스폰도 셀 씬 오브젝트처럼 파일 id 를 든다
            to._listObjectID.insert( to._listObjectID.end(), listGroup.begin(), listGroup.end() );
            _pScene->getPartMembership().set( listGroup, makePart( toIndex ) );
            return;
        }

        // 조각이 내려가 있다 — 떠서 그 조각의 상태에 합치고 지운다. 다음에 오를 때 그 조각과 같은 배치로 다시 선다.
        // 런타임 스폰은 여기서 파일 id 를 받는다 — 다른 씬 오브젝트가 가리키던 핸들이 떠 둔 상태에서 이어지고, 세이브 몫이 같은 id 로 싣는다(새 id 는 읽지 않은 셀 내용 위에서 고른다).
        if ( fromIndex == kNoSlot )
            (void)_pScene->getOrAssignFileID( rootObjectID );
        vector<SceneDocument::GameObjectNode> listNode;
        _pScene->captureNodesForUnload( listGroup, listNode );
        _pScene->getPartMembership().erase( listGroup );
        _pScene->unloadCell( listGroup );
        // 짓는 중인 조각은 짓기를 처음으로 되돌린다. 짓기는 시작 때의 `_listNode` 만 지어, 들어온 씬 오브젝트는 조각이 다 지어져도 서지 않는다.
        // 끝난 뒤 따로 지으면 같은 배치가 아니다. 지은 것은 드러난 적이 없어 뜰 상태가 없고, 읽은 내용은 그대로 두어 다시 읽지 않는다(`Ready`).
        if ( to._state == CellState::Building )
        {
            to._pBuild.reset();
            _pScene->unloadCell( to._listObjectID );
            to._listObjectID.clear();
            setSlotState( to, CellState::Ready );
        }
        // 떠 둔 상태를 든 조각이 아직 짓기 전이면 그 상태에, 아니면(쿠킹 내용을 읽는 중 · 짓는 중 · 쿠킹 내용만 듦) 들어온 씬 오브젝트로 둔다.
        const bool                             bIntoContent = to._bContentHeld && ( to._state == CellState::Unloaded || to._state == CellState::Ready );
        vector<SceneDocument::GameObjectNode>& listInto     = bIntoContent ? to._listNode : to._listArrivedNode;
        for ( SceneDocument::GameObjectNode& node : listNode )
        {
            listInto.push_back( std::move( node ) );
        }
    }

    bool SceneStreamingSubsystem::Grid::isFloorMissing( const float3& position ) const
    {
        if ( _pScene == nullptr )
            return false;
        const float3             absolute = toAbsolute( position );
        const StreamingCellCoord cell     = _cellGrid.computeCell( absolute );
        if ( isCellStreamingCompleted( cell ) == false )
            return true;
        // 다른 셀의 조각이어도 경계가 이 자리를 덮으면 그 몸(다리 · 큰 바닥)이 바닥일 수 있다.
        const auto coverIt = _mapCoverIndex.find( makeCellKey( cell ) );
        if ( coverIt == _mapCoverIndex.end() )
            return false;
        return ContainerUtil::containsIf( coverIt->second, [this, &absolute]( const uint32 slotIndex )
        {
            const CellSlot& slot = getSlot( slotIndex );
            return slot._bounds.contains( absolute ) && isSlotUnfinished( slot );
        } );
    }

    void SceneStreamingSubsystem::Grid::requestCellContent( CellSlot& slot )
    {
        // 읽기는 IO 스레드가, 풀기는 완료를 받은 태스크 워커가 한다 — 게임 스레드는 결과의 상태만 본다(`collectCellContent`).
        // 결과 칸과 진단용 경로를 한 공유 칸에 둔다 — 경로 글을 캡처하면 델리게이트 인라인 버퍼를 넘는다. 슬롯은 결과 칸만 가리킨다(별칭 공유 포인터).
        struct CellContentJob
        {
            CellContentRead _read;
            string          _sourcePath;
        };
        const shared_ptr<CellContentJob> pJob = sw::make_shared<CellContentJob>();
        pJob->_sourcePath                     = _contentPath;
        // IO 우선순위는 읽기 차례와 같은 값이다 — 텍스처 밉 구간 읽기와 한 큐에서 같은 규칙으로 앞선다.
        slot._readHandle = AssetIO::readBinaryAssetAsync( AssetID{ _contentPath }, ByteRange{ slot._contentOffset, slot._contentSize }, computeBoundsPriority( slot._bounds ),
                                                          SW_DELEGATE_LAMBDA( AssetReadCompleteDelegate, [pJob]( bool bSuccess, vector<uint8>& bytes )
        {
            const bool bParsed = bSuccess && SceneDocument::readStreamingCellContent( bytes.data(), bytes.size(), pJob->_read.getValueToFill(), pJob->_sourcePath );
            pJob->_read.publish( bParsed ? AsyncLoadState::Ready : AsyncLoadState::Failed );
        } ) );
        const shared_ptr<CellContentRead> pRead( pJob, &pJob->_read );
        if ( slot._readHandle.isValid() == false )
        {
            SW_LOG_ERROR_ID( "SceneStreaming.CellReadNotStarted", "Scene '%#' could not start reading cell (%#, %#) from '%#' - it stays unloaded", _pScene->getName(), slot._cell._x, slot._cell._z,
                             _contentPath );
            setSlotState( slot, CellState::Failed );
            return;
        }
        slot._pRead = pRead;
        setSlotState( slot, CellState::Loading );
    }

    void SceneStreamingSubsystem::Grid::collectCellContent( CellSlot& slot )
    {
        const AsyncLoadState state = slot._pRead->getState();
        if ( state == AsyncLoadState::Pending )
            return;
        if ( state == AsyncLoadState::Ready )
        {
            slot._listNode = std::move( slot._pRead->getValue() );
            if ( _memberAnchorFileID != 0 )
                SceneSubLevelSubsystem::rebaseMembers( slot._listNode, _name, _memberAnchorFileID );
            setSlotState( slot, CellState::Ready );
        }
        else
        {
            SW_LOG_ERROR_ID( "SceneStreaming.CellReadFailed", "Scene '%#' could not read cell (%#, %#) from '%#' - it stays unloaded", _pScene->getName(), slot._cell._x, slot._cell._z, _contentPath );
            setSlotState( slot, CellState::Failed );
        }
        slot._pRead.reset();
        slot._readHandle = AsyncReadHandle{};
    }

    bool SceneStreamingSubsystem::Grid::instantiateCell( const uint32 slotIndex, const FrameTimeBudget& budget, const bool bForceProgress )
    {
        CellSlot& slot = getSlot( slotIndex );
        if ( slot._state == CellState::Ready )
        {
            // 들어온 씬 오브젝트를 내용 뒤에 붙여 같은 배치로 짓는다 — 따로 지으면 먼저 선 쪽이 아직 없는 쪽을 찾는다. 붙인 뒤로는 내용을 든다(짓다 내려도 들어온 씬 오브젝트를 잃지 않게).
            if ( slot._listArrivedNode.empty() == false )
            {
                for ( SceneDocument::GameObjectNode& node : slot._listArrivedNode )
                {
                    slot._listNode.push_back( std::move( node ) );
                }
                slot._listArrivedNode.clear();
                slot._bContentHeld = SW_TRUE;
            }
            slot._listObjectID.clear();
            _pScene->removeLiveNodes( slot._listNode ); // 내렸다 다시 더한 월드는 파일을 새로 읽는다
            slot._pBuild = _pScene->beginCellBuild( slot._listNode );
            setSlotState( slot, CellState::Building );
        }
        const ActionResult result = _pScene->continueCellBuild( *slot._pBuild, budget, bForceProgress, slot._listObjectID );
        if ( result == ActionResult::Running )
            return false;
        slot._pBuild.reset();
        slot.releaseFileContent(); // 파일에서 읽은 내용은 지은 뒤 버린다
        if ( result == ActionResult::Failed )
        {
            SW_LOG_ERROR_ID( "SceneStreaming.SceneCouldNotLoad", "Scene '%#' could not load cell (%#, %#) - it stays unloaded", _pScene->getName(), slot._cell._x, slot._cell._z );
            // 반쯤 지은 것을 남기지 않는다.
            _pScene->unloadCell( slot._listObjectID );
            slot._listObjectID.clear();
            setSlotState( slot, CellState::Failed );
            return true;
        }
        _pScene->getPartMembership().set( slot._listObjectID, makePart( slotIndex ) );
        setSlotState( slot, CellState::Loaded );
        slot._changeSerial = takeChangeSerial();
        if ( slot._heldSince.has_value() )
        {
            const Duration away = _pScene->getWorldTime() - *slot._heldSince;
            slot._heldSince.reset();
            // shortcut: 내려가 있는 동안 다른 셀에서 들어온 오브젝트도 같은 시간을 받는다. 오브젝트마다 내려간 때가 필요해지면 씬 오브젝트에 싣는다
            _pScene->catchUpObjects( slot._listObjectID, GameSeconds{ away.toSecondsFloat32() * _timeScale } );
        }
        return true;
    }

    void SceneStreamingSubsystem::Grid::unloadCell( CellSlot& slot, const bool bKeepState )
    {
        switch ( slot._state )
        {
            case CellState::Loading:
            {
                // 큐에 있으면 OS 에 넘기지 않고, 진행 중이면 읽은 뒤 버린다. 결과는 완료 콜백이 쥔 사본과 함께 사라진다.
                (void)slot._readHandle.cancel();
                slot._pRead.reset();
                slot._readHandle = AsyncReadHandle{};
                break;
            }
            case CellState::Ready:
            {
                slot.releaseFileContent();
                break;
            }
            case CellState::Building:
            {
                // 드러난 적이 없다 — 상태를 뜨지 않는다. 진행을 먼저 버리고(배치를 잇지 않는다, `_listNode` 를 가리킨다) 지은 오브젝트를 지운다.
                slot._pBuild.reset();
                _pScene->unloadCell( slot._listObjectID );
                slot._listObjectID.clear();
                slot.releaseFileContent();
                break;
            }
            case CellState::Loaded:
            {
                // 다시 올릴 때 이 상태로 짓는다 — 내리기 전에 뜬다(언리얼 레벨 스트리밍의 상태 보존 · 세이브 델타).
                if ( bKeepState )
                {
                    _pScene->captureNodesForUnload( slot._listObjectID, slot._listNode );
                    slot._bContentHeld = SW_TRUE;
                    slot._heldSince    = _pScene->getWorldTime();
                }
                else
                {
                    slot._heldSince.reset();
                }
                _pScene->getPartMembership().erase( slot._listObjectID );
                _pScene->unloadCell( slot._listObjectID );
                slot._listObjectID.clear();
                slot._changeSerial = takeChangeSerial();
                break;
            }
            case CellState::Unloaded:
            case CellState::Failed:
            {
                return;
            }
        }
        setSlotState( slot, CellState::Unloaded );
    }

    bool SceneStreamingSubsystem::Grid::captureSaveState( SaveState& outState ) const
    {
        // 문서 내용 그대로인 조각(쿠킹 내용만 들고 들어온 것도 없다)은 싣지 않는다 — 올라 있는 조각은 지금 떠서 싣는다(그동안 바뀌었을 수 있다).
        SaveState& state = outState;
        state            = SaveState{};
        for ( const unique_ptr<CellSlot>& pSlot : _listCell )
        {
            const bool bLoaded     = pSlot->_state == CellState::Loaded;
            const bool bHasContent = bLoaded || pSlot->_bContentHeld || pSlot->_listArrivedNode.empty() == false;
            if ( bHasContent == false )
                continue;
            SavedCell& saved       = state._listCell.emplace_back();
            saved._cell            = pSlot->_cell;
            saved._listDataLayer   = pSlot->_listDataLayer;
            saved._bContentHeld    = bLoaded || pSlot->_bContentHeld;
            saved._bLoaded         = bLoaded;
            saved._listArrivedNode = pSlot->_listArrivedNode;
            if ( bLoaded == false && pSlot->_heldSince.has_value() )
                saved._awayTime = _pScene->getWorldTime() - *pSlot->_heldSince;
            if ( bLoaded && _pScene->captureCellNodes( pSlot->_listObjectID, saved._listNode ) == false )
            {
                state = SaveState{};
                return false;
            }
            if ( bLoaded == false && pSlot->_bContentHeld )
                saved._listNode = pSlot->_listNode; // 내릴 때 상태를 잃은 노드는 담겨 오고 쓰기가 거절한다(`SceneDocument::writeSavedNodes`)
        }
        return true;
    }

    void SceneStreamingSubsystem::Grid::applySaveState( SaveState state )
    {
        if ( _pScene == nullptr )
        {
            if ( state._listCell.empty() == false )
            {
                SW_LOG_ERROR_ID( "SceneStreaming.SaveCellsWithoutStreaming", "The save carries %# streaming cells but the active scene does not stream cells - those objects are not restored",
                                 static_cast<uint32>( state._listCell.size() ) );
            }
            return;
        }
        for ( SavedCell& saved : state._listCell )
        {
            const uint32 slotIndex = getOrCreateSlot( saved._cell, saved._listDataLayer );
            CellSlot&    slot      = getSlot( slotIndex );
            _pScene->recordHeldFileIDs( saved._listNode );
            _pScene->recordHeldFileIDs( saved._listArrivedNode );
            unloadCell( slot, false ); // 복원은 비운 매니저 위다 — 남은 오브젝트가 있으면 세이브의 상태로 갈아 끼운다
            setSlotState( slot, CellState::Unloaded );
            // 메모리 문서의 조각은 늘 내용을 든다 — 든 표시가 없는 세이브라도 문서 내용을 지우지 않는다(읽을 파일 구간이 없다).
            if ( saved._bContentHeld || slot._contentSize == 0 )
            {
                if ( saved._bContentHeld )
                    slot._listNode = std::move( saved._listNode );
                slot._bContentHeld = SW_TRUE;
            }
            else
            {
                slot._listNode.clear();
                slot._bContentHeld = SW_FALSE;
            }
            slot._listArrivedNode = std::move( saved._listArrivedNode );
            // 세계 시계는 실행마다 0 부터라 때가 아니라 떨어져 있던 길이를 싣는다
            slot._heldSince.reset();
            if ( saved._bContentHeld && saved._bLoaded == false )
                slot._heldSince = _pScene->getWorldTime() - saved._awayTime;
            if ( saved._bLoaded )
                _listRestoredSlot.push_back( slotIndex );
        }
    }

    void SceneStreamingSubsystem::Grid::instantiateRestoredCells()
    {
        vector<uint32> listSlot;
        listSlot.swap( _listRestoredSlot );
        if ( _pScene == nullptr )
            return;
        VectorUtil::sortUnique( listSlot ); // 조각 차례 — 같은 좌표의 앞 조각이 먼저 선다(`isEveryEarlierSlotBuilt`)
        const FrameTimeBudget unlimited{};
        for ( const uint32 slotIndex : listSlot )
        {
            CellSlot& slot = getSlot( slotIndex );
            if ( slot._state != CellState::Unloaded || isEverySlotLayerActive( slot ) == false )
                continue;
            setSlotState( slot, CellState::Ready );
            [[maybe_unused]] const bool bFinished = instantiateCell( slotIndex, unlimited, true ); // 예산이 없어 한 번에 끝난다
            SW_ASSERT( bFinished );
        }
    }
} // namespace sw

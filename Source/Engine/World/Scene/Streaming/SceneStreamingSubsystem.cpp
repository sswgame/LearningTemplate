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
    SW_SCENE_SUBSYSTEM( SceneStreamingSubsystem, DestroyPost, SceneFrameAccess::make( SceneDataTypeSet{ SceneDataType::Structure, SceneDataType::Transform }, SceneDataTypeSet{}, SceneDataTypeSet{} ) )

    namespace
    {
        struct SceneStreamingSubsystemInternal
        {
            /** @brief 세이브의 조각 하나가 적어도 쓰는 바이트입니다(좌표 둘 · 레이어 수 · 표시 둘 · 섹션 머리 넷). 깨진 수가 큰 할당이 되지 않게 `StateIO::list` 가 쓴다. */
            static constexpr uint32      kMinBytesPerCell = sizeof( int32 ) * 2 + sizeof( uint32 ) + sizeof( uint8 ) * 2 + sizeof( int64 ) + sizeof( uint32 ) * 4;
            static constexpr const utf8* kSaveSource      = "save game (streaming cells)";
        };
    } // namespace

    SceneStreamingSubsystem::SceneStreamingSubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _pScene{ nullptr }
        , _settings{}
        , _contentPath{}
        , _grid{}
        , _sourceCells{}
        , _cellList{}
        , _cellIndexMap{}
        , _coverIndexMap{}
        , _activeList{}
        , _hlodDirtyList{}
        , _layeredHLODs{}
        , _objectSlots{}
        , _externalSources{}
        , _cameraSources{}
        , _linkSources{}
        , _activeSources{}
        , _bExternalSources{ SW_FALSE }
        , _floorSerial{ 0 }
        , _changeSerial{ 0 }
        , _pChangeSerialOwner{ this }
        , _scratchCells{}
        , _scratchLoads{}
        , _scratchUnloads{}
        , _scratchLoadingList{}
        , _scratchLoadKeys{}
        , _restoredSlots{}
        , _worlds{}
        , _worldName{}
    {
    }

    bool SceneStreamingSubsystem::addSubLevel( Scene& scene, SubLevelDesc desc )
    {
        removeSubLevel( desc._name );
        // 멤버와 같은 규칙으로 파일 id · 이름을 옮긴다. 파일에 남은 내용은 읽은 뒤 옮긴다(`collectCellContent`)
        const uint64 scope = SceneDocument::computeInstanceIDScope( desc._anchorFileID );
        for ( SceneDocument::StreamingCell& cell : desc._cellList )
        {
            SceneSubLevelSubsystem::rebaseMembers( cell._gameObjectNodes, desc._name, desc._anchorFileID );
            for ( uint64& fileID : cell._fileIDs )
            {
                fileID ^= scope;
            }
            if ( cell._hlodFileID != 0 )
                cell._hlodFileID ^= scope;
        }
        unique_ptr<SceneStreamingSubsystem> pWorld = sw::make_unique<SceneStreamingSubsystem>( *_pManager );
        pWorld->_pChangeSerialOwner                = this;
        pWorld->_worldName                         = desc._name;
        pWorld->_placement                         = desc._placement;
        pWorld->_memberAnchorFileID                = desc._anchorFileID;
        pWorld->_anchorObjectID                    = desc._anchorObjectID;
        pWorld->_timeScale                         = desc._timeScale;
        if ( pWorld->beginSubLevel( scene, desc._settings, desc._cellList, desc._contentPath, 0 ) == false )
            return false;
        _worlds.push_back( std::move( pWorld ) );
        ++_floorSerial;
        return true;
    }

    void SceneStreamingSubsystem::removeSubLevel( string_view name )
    {
        (void)VectorUtil::removeIf( _worlds, [this, name]( const unique_ptr<SceneStreamingSubsystem>& pWorld )
        {
            if ( pWorld->_worldName != name )
                return false;
            pWorld->endSubLevel();
            _floorSerial += pWorld->_floorSerial + 1; // 바닥 번호는 줄지 않는다
            return true;
        } );
    }

    void SceneStreamingSubsystem::clearWorlds()
    {
        for ( unique_ptr<SceneStreamingSubsystem>& pWorld : _worlds )
        {
            pWorld->onSceneCleared(); // 걸린 읽기를 취소한다
            _floorSerial += pWorld->_floorSerial + 1;
        }
        _worlds.clear();
    }

    SceneStreamingSubsystem* SceneStreamingSubsystem::findWorld( string_view name )
    {
        for ( const unique_ptr<SceneStreamingSubsystem>& pWorld : _worlds )
        {
            if ( pWorld->_worldName == name )
                return pWorld.get();
        }
        return nullptr;
    }

    void SceneStreamingSubsystem::takeSourcesFrom( const SceneStreamingSubsystem& host )
    {
        _activeSources.clear();
        const bool bExternal = host._bExternalSources;
        for ( StreamingSource source : bExternal ? host._externalSources : host._cameraSources )
        {
            if ( bExternal == false )
                source._loadingRadius = _settings._cellGrid._loadingRadius;
            source._position = source._position - _placement;
            _activeSources.push_back( source );
        }
        for ( StreamingSource source : host._linkSources )
        {
            source._position = source._position - _placement;
            _activeSources.push_back( source );
        }
    }

    bool SceneStreamingSubsystem::beginSubLevel( Scene& scene, const SceneSettings& settings, const vector<SceneDocument::StreamingCell>& cells, string_view contentPath,
                                                 const uint64 maxFileCellFileID )
    {
        endSubLevel();
        if ( settings._bStreaming == false || ValidationContext::validateAndReport( settings, scene.getName() ) == false )
        {
            SW_LOG_ERROR_ID( "SceneStreaming.SceneStreamingCellsBut", "Scene '%#' has streaming cells but no usable streaming settings - its cells are not loaded", scene.getName() );
            return false;
        }
        if ( StreamingCellGrid::tryCreate( settings._cellGrid, _grid ) == false )
            return false;

        // 같은 좌표 · 레이어 집합이 두 번 있거나 파일 내용을 읽을 쿠킹본이 없으면 받지 않는다.
        unordered_map<uint64, vector<uint32>> seenMap;
        seenMap.reserve( cells.size() );
        for ( uint32 cellIndex = 0; cellIndex < static_cast<uint32>( cells.size() ); ++cellIndex )
        {
            const SceneDocument::StreamingCell& cell           = cells[cellIndex];
            vector<uint32>&                     seenIndices    = seenMap[makeCellKey( cell._cell )];
            const bool                          bRepeated      = ContainerUtil::containsIf( seenIndices, [&cells, &cell]( const uint32 seenIndex )
            { return cells[seenIndex]._dataLayerList == cell._dataLayerList; } );
            const bool                          bNoContentFile = cell.hasFileContent() && contentPath.empty();
            if ( bRepeated || bNoContentFile )
            {
                SW_LOG_ERROR_ID( "SceneStreaming.SceneListsCellTwice", "Scene '%#' lists cell (%#, %#) twice or without a cooked file for its content - its cells are not loaded", scene.getName(),
                                 cell._cell._x, cell._cell._z );
                return false;
            }
            // 선언하지 않은 레이어의 조각은 켤 수 없어 영영 안 오른다. 쿠킹본만이 아니라 메모리 문서(에디터 · 테스트)의 셀도 여기서 거른다.
            const string* pUndeclared = settings.findUndeclaredDataLayer( cell._dataLayerList );
            if ( pUndeclared != nullptr )
            {
                SW_LOG_ERROR_ID( "SceneStreaming.CellLayerNotDeclared", "Scene '%#' cell (%#, %#) is on data layer '%#' that the scene does not declare - its cells are not loaded", scene.getName(), cell._cell._x,
                                 cell._cell._z, *pUndeclared );
                return false;
            }
            seenIndices.push_back( cellIndex );
            StreamingCellBounds bounds = _grid.computeCellBounds( cell._cell );
            bounds.include( cell._contentBounds );
            if ( _grid.countCoveredCells( bounds ) > StreamingCellGrid::kMaxCoveredCells )
            {
                SW_LOG_ERROR_ID( "SceneStreaming.CellBoundsTooLarge", "Scene '%#' cell (%#, %#) claims bounds over more than %# cells - its cells are not loaded, cook the scene again", scene.getName(),
                                 cell._cell._x, cell._cell._z, StreamingCellGrid::kMaxCoveredCells );
                return false;
            }
        }
        _sourceCells = cells;
        _settings    = settings;
        _cameraSources.clear(); // 지난 월드의 반경을 지닌 원점을 남기지 않는다
        _linkSources.clear();
        rebuildActiveSources();
        _contentPath = contentPath;
        _pScene      = &scene;
        // 내려간 셀의 씬 오브젝트는 오브젝트가 없다 — 색인만 읽은 셀은 색인의 파일 id 목록과 머리의 최대값, 메모리 문서의 셀은 내용의 파일 id 를 알린다.
        for ( const SceneDocument::StreamingCell& cell : cells )
        {
            if ( cell.hasFileContent() )
                scene.recordHeldFileIDs( cell._fileIDs, maxFileCellFileID );
            else
                scene.recordHeldFileIDs( cell._gameObjectNodes );
        }
        resetCells();
        SW_LOG_INFO_ID( "SceneStreaming.SceneStreamsCellsCell", "Scene '%#' streams %# cells (cell %# m, radius %# m)", scene.getName(), static_cast<uint32>( _cellList.size() ),
                        _settings._cellGrid._cellSize, _settings._cellGrid._loadingRadius );
        return true;
    }

    void SceneStreamingSubsystem::endSubLevel()
    {
        for ( unique_ptr<SceneStreamingSubsystem>& pWorld : _worlds )
        {
            pWorld->endSubLevel();
        }
        _worlds.clear();
        if ( _pScene != nullptr )
        {
            for ( unique_ptr<CellSlot>& pSlot : _cellList )
            {
                unloadCell( *pSlot, false ); // 월드를 버린다 — 상태를 뜰 까닭이 없다
            }
        }
        clearSlots();
        _sourceCells.clear();
        _contentPath.clear();
        _pScene = nullptr;
    }

    void SceneStreamingSubsystem::onSceneCleared()
    {
        clearWorlds(); // 하위 레벨은 복원이 다시 더한다
        if ( _pScene == nullptr )
            return;
        // 매니저가 오브젝트를 이미 비웠다(세이브 복원). 걸린 읽기를 거두고 조각을 문서 내용으로 되돌린다. 월드는 놓지 않는다. 복원이 세이브의 상태를 얹고(`applySaveState`) 다음 갱신이 다시 짓는다.
        for ( unique_ptr<CellSlot>& pSlot : _cellList )
        {
            if ( pSlot->_state == CellState::Loading )
                (void)pSlot->_readHandle.cancel();
            pSlot->_pBuild.reset(); // 짓던 오브젝트는 매니저가 함께 비웠다 — 배치만 놓는다
        }
        resetCells();
        // 올라 있던 셀이 모두 내려갔다 — 셀 구역을 따라 다시 재는 쪽(내비메시 타일)이 모든 셀을 다시 본다.
        const uint64 changeSerial = takeChangeSerial();
        for ( unique_ptr<CellSlot>& pSlot : _cellList )
        {
            pSlot->_changeSerial = changeSerial;
        }
        // 카메라 원점은 지우지 않는다 — 보는 자리이지 씬 오브젝트가 아니다. 지우면 복원 직후 카메라가 서기 전 프레임에 원점이 없어 복원이 세운 셀을 모두 내렸다
        // (배포 리플레이 재생 tick 1). 다음 `Scene::update` 가 카메라가 서는 대로 원점을 갈아 끼운다.
    }

    void SceneStreamingSubsystem::onModuleUnloading( string_view moduleName )
    {
        for ( unique_ptr<SceneStreamingSubsystem>& pWorld : _worlds )
        {
            pWorld->onModuleUnloading( moduleName );
        }
        // 숨긴 오브젝트의 형식을 하나씩 보지 않고 모두 버린다 — 모듈 내리기는 드물고, 다시 짓는 값이 싸다
        if ( _pScene == nullptr )
            return;
        for ( unique_ptr<CellSlot>& pSlot : _cellList )
        {
            if ( pSlot->_state == CellState::Building )
                unloadCell( *pSlot, false );
        }
    }

    void SceneStreamingSubsystem::clearSlots()
    {
        ++_floorSerial;
        _cellList.clear();
        _cellIndexMap.clear();
        _coverIndexMap.clear();
        _activeList.clear();
        _hlodDirtyList.clear();
        _layeredHLODs.clear();
        _objectSlots.clear();
        _restoredSlots.clear(); // 번호가 가리키던 조각이 사라졌다
    }

    SceneStreamingSubsystem::CellSlot& SceneStreamingSubsystem::addSlot( const StreamingCellCoord& cell, const vector<string>& dataLayers )
    {
        unique_ptr<CellSlot> pSlot = sw::make_unique<CellSlot>();
        pSlot->_cell               = cell;
        pSlot->_dataLayerList      = dataLayers;
        pSlot->_bounds             = _grid.computeCellBounds( cell );
        pSlot->_slotIndex          = static_cast<uint32>( _cellList.size() );
        _cellIndexMap[makeCellKey( cell )].push_back( pSlot->_slotIndex );
        _cellList.push_back( std::move( pSlot ) );
        return *_cellList.back();
    }

    void SceneStreamingSubsystem::setSlotState( CellSlot& slot, const CellState state )
    {
        const bool bWasLoaded = slot._state == CellState::Loaded;
        const bool bWasDone   = slot.isDone();
        slot._state           = state;
        if ( bWasDone != slot.isDone() )
            ++_floorSerial;
        if ( slot._hlodFileID != 0 && bWasLoaded != ( state == CellState::Loaded ) )
            _hlodDirtyList.push_back( slot._slotIndex );
        const bool bActive = state != CellState::Unloaded && state != CellState::Failed;
        if ( bActive == ( slot._activeIndex != constant::invalid_index::kUint32 ) )
            return;
        if ( bActive )
        {
            slot._activeIndex = static_cast<uint32>( _activeList.size() );
            _activeList.push_back( slot._slotIndex );
            return;
        }
        const uint32 movedIndex            = _activeList.back();
        _activeList[slot._activeIndex]     = movedIndex;
        getSlot( movedIndex )._activeIndex = slot._activeIndex;
        slot._activeIndex                  = constant::invalid_index::kUint32;
        _activeList.pop_back();
    }

    void SceneStreamingSubsystem::resetCells()
    {
        clearSlots();
        _cellList.reserve( _sourceCells.size() );
        _cellIndexMap.reserve( _sourceCells.size() );
        vector<StreamingCellCoord> coveredList;
        for ( const SceneDocument::StreamingCell& cell : _sourceCells )
        {
            CellSlot& slot      = addSlot( cell._cell, cell._dataLayerList );
            slot._contentOffset = cell._contentOffset;
            slot._contentSize   = cell._contentSize;
            slot._hlodFileID    = cell._hlodFileID;
            slot._bFromDocument = SW_TRUE;
            // 메모리 문서의 셀(쿠커 · 테스트)은 내용이 이미 있다 — 읽지 않고 짓는다.
            if ( cell.hasFileContent() == false )
            {
                slot._nodes        = cell._gameObjectNodes;
                slot._bContentHeld = SW_TRUE;
            }
            if ( slot._hlodFileID != 0 )
            {
                _hlodDirtyList.push_back( slot._slotIndex ); // 처음 갱신이 대리를 맞춘다
                if ( slot._dataLayerList.empty() == false )
                    _layeredHLODs.push_back( slot._slotIndex );
            }
            if ( cell._contentBounds.isValid() == false )
                continue;
            slot._bounds.include( cell._contentBounds );
            _grid.collectCoveredCells( slot._bounds, coveredList );
            for ( const StreamingCellCoord& covered : coveredList )
            {
                if ( covered != cell._cell )
                    _coverIndexMap[makeCellKey( covered )].push_back( slot._slotIndex );
            }
        }
    }

    uint32 SceneStreamingSubsystem::getOrCreateSlot( const StreamingCellCoord& cell, const vector<string>& dataLayers )
    {
        const auto    indexIt = _cellIndexMap.find( makeCellKey( cell ) );
        const uint32* pFound  = indexIt != _cellIndexMap.end() ? VectorUtil::findIf( indexIt->second, [this, &dataLayers]( const uint32 slotIndex )
        { return getSlot( slotIndex )._dataLayerList == dataLayers; } )
                                                               : nullptr;
        if ( pFound != nullptr )
            return *pFound;
        // 좌표의 끝 조각이다 — 같은 좌표의 문서 조각이 먼저 지어진다(`isEveryEarlierSlotBuilt`). 떠 둔 상태가 빈 목록이라 오를 때 읽지 않는다.
        CellSlot& slot     = addSlot( cell, dataLayers );
        slot._bContentHeld = SW_TRUE;
        return slot._slotIndex;
    }

    bool SceneStreamingSubsystem::setCameraSources( span<const float3> positions )
    {
        StreamingSource source{};
        source._loadingRadius = _settings._cellGrid._loadingRadius;
        // 하나라도 틀리면 지난 원점을 그대로 둔다 — 먼저 모두 거른다.
        for ( const float3& position : positions )
        {
            source._position = toAbsolute( position ); // 격자는 절대 좌표다 — 원점을 옮긴 클라이언트의 카메라도 같은 셀을 본다
            if ( source.validate() == false )
                return false;
        }
        _cameraSources.clear();
        for ( const float3& position : positions )
        {
            source._position = toAbsolute( position );
            _cameraSources.push_back( source );
        }
        rebuildActiveSources();
        return true;
    }

    bool SceneStreamingSubsystem::setExternalSources( span<const StreamingSource> sources )
    {
        const bool bAllValid = VectorUtil::allOf( sources, []( const StreamingSource& source )
        { return source.validate(); } );
        if ( bAllValid == false )
            return false;
        _externalSources.assign( sources.begin(), sources.end() );
        _bExternalSources = SW_TRUE;
        rebuildActiveSources();
        return true;
    }

    void SceneStreamingSubsystem::clearExternalSources()
    {
        _externalSources.clear();
        _bExternalSources = SW_FALSE;
        rebuildActiveSources();
    }

    bool SceneStreamingSubsystem::setLinkSources( span<const StreamingSource> sources )
    {
        const bool bAllValid = VectorUtil::allOf( sources, []( const StreamingSource& source )
        { return source.validate(); } );
        if ( bAllValid == false )
            return false;
        _linkSources.assign( sources.begin(), sources.end() );
        rebuildActiveSources();
        return true;
    }

    void SceneStreamingSubsystem::rebuildActiveSources()
    {
        const vector<StreamingSource>& viewers = _bExternalSources ? _externalSources : _cameraSources;
        _activeSources.assign( viewers.begin(), viewers.end() );
        _activeSources.insert( _activeSources.end(), _linkSources.begin(), _linkSources.end() );
    }

    uint32 SceneStreamingSubsystem::getLoadedCellCount() const
    {
        return static_cast<uint32>( ContainerUtil::countIf( _activeList, [this]( const uint32 slotIndex )
        { return getSlot( slotIndex )._state == CellState::Loaded; } ) );
    }

    uint32 SceneStreamingSubsystem::getLoadingCellCount() const
    {
        return static_cast<uint32>( ContainerUtil::countIf( _activeList, [this]( const uint32 slotIndex )
        { return getSlot( slotIndex )._state == CellState::Loading; } ) );
    }

    bool SceneStreamingSubsystem::isCellLoaded( const StreamingCellCoord& cell ) const
    {
        // 좌표의 조각 가운데 하나라도 올라 있으면 올라 있다.
        const auto indexIt = _cellIndexMap.find( makeCellKey( cell ) );
        if ( indexIt == _cellIndexMap.end() )
            return false;
        return ContainerUtil::containsIf( indexIt->second, [this]( const uint32 slotIndex )
        { return getSlot( slotIndex )._state == CellState::Loaded; } );
    }

    bool SceneStreamingSubsystem::isListedObject( const uint64 objectID ) const
    {
        const bool bHere = _objectSlots.contains( objectID );
        return bHere || ContainerUtil::containsIf( _worlds, [objectID]( const unique_ptr<SceneStreamingSubsystem>& pWorld )
        { return pWorld->isListedObject( objectID ); } );
    }

    void SceneStreamingSubsystem::releaseObject( const uint64 objectID )
    {
        for ( unique_ptr<SceneStreamingSubsystem>& pWorld : _worlds )
        {
            pWorld->releaseObject( objectID );
        }
        const optional<uint32> slotIndex = _objectSlots.take( objectID );
        if ( slotIndex.has_value() )
            (void)VectorUtil::removeValue( getSlot( *slotIndex )._objectIDs, objectID );
    }

    bool SceneStreamingSubsystem::isCellObject( const uint64 objectID ) const
    {
        const bool bHere = _pScene != nullptr && _objectSlots.findInChain( _pScene->getObjectManager()->findGameObjectByID( objectID ) ) != nullptr;
        return bHere || ContainerUtil::containsIf( _worlds, [objectID]( const unique_ptr<SceneStreamingSubsystem>& pWorld )
        { return pWorld->isCellObject( objectID ); } );
    }

    bool SceneStreamingSubsystem::isCellStreamingCompleted( const StreamingCellCoord& cell ) const
    {
        const auto indexIt = _pScene != nullptr ? _cellIndexMap.find( makeCellKey( cell ) ) : _cellIndexMap.end();
        if ( indexIt == _cellIndexMap.end() )
            return true; // 스트리밍하지 않거나 씬 오브젝트가 없는 셀이다 — 기다릴 것이 없다
        return ContainerUtil::containsIf( indexIt->second, [this]( const uint32 slotIndex )
        { return isSlotUnfinished( getSlot( slotIndex ) ); } ) == false;
    }

    bool SceneStreamingSubsystem::isSlotUnfinished( const CellSlot& slot ) const
    {
        // 문서(쿠킹본)의 조각만 기다린다 — 바닥이 될 정적 바디가 있을 수 있다. 옮겨 온 오브젝트를 받으려 만든 조각(런타임 스폰 · 걸어 온 NPC)은 바닥이 아니다.
        const bool bPending = slot.isDone() == false;
        return slot._bFromDocument && bPending && isEverySlotLayerActive( slot );
    }

    void SceneStreamingSubsystem::update( GameSeconds deltaTime )
    {
        for ( unique_ptr<SceneStreamingSubsystem>& pWorld : _worlds )
        {
            pWorld->takeSourcesFrom( *this );
            pWorld->update( deltaTime );
        }
        if ( _pScene == nullptr )
            return;
        const bool bFinishEachFrame = DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame();

        // 1. 모든 원점에서 (그 원점 반경 + 여유)보다 멀거나 레이어가 꺼진 셀을 되돌린다(읽기 취소 · 상태를 떠 두고 내리기). 내리기 전에 소속을 지금 자리로 다시 정한다(파일 머리말의 셀 경계).
        _scratchUnloads.clear();
        for ( const uint32 slotIndex : _activeList )
        {
            const CellSlot& slot = getSlot( slotIndex );
            if ( isWithinSources( slot._bounds, _settings._unloadMargin ) == false || isEverySlotLayerActive( slot ) == false )
                _scratchUnloads.push_back( slotIndex );
        }
        if ( _scratchUnloads.empty() == false )
        {
            VectorUtil::sort( _scratchUnloads ); // 활성 목록은 차례가 없다 — 내리는 차례는 조각 순서로 결정적이다
            regroupObjects( _scratchUnloads );
            for ( const uint32 slotIndex : _scratchUnloads )
            {
                unloadCell( getSlot( slotIndex ), true );
            }
        }

        // 2. 원점마다 그 반경 안의 셀(합집합) 중 아직 지어지지 않은 것을 모은다.
        //    범위 셀 수가 받은 셀 수보다 많으면(큰 반경) 받은 셀을 훑는다 — 한 원점의 일이 반경이 아니라 받은 셀 수에 묶인다.
        _scratchLoads.clear();
        const auto collectSlot = [this]( uint32 slotIndex )
        {
            const CellSlot& slot    = getSlot( slotIndex );
            const bool      bStable = slot.isDone() || isEverySlotLayerActive( slot ) == false; // 이미 올라 있거나 짓지 못한 셀이거나 레이어가 꺼졌다
            if ( bStable == false )
                _scratchLoads.push_back( slotIndex ); // 원점 반경이 겹치면 같은 셀이 여럿 들어온다 — 아래에서 한 번에 거른다
        };
        for ( const StreamingSource& source : getActiveSources() )
        {
            const float32 cellsAcross = 2.0f * source._loadingRadius / _grid.getCellSize() + 1.0f;
            if ( cellsAcross * cellsAcross > static_cast<float32>( _cellList.size() ) )
            {
                for ( uint32 slotIndex = 0; slotIndex < static_cast<uint32>( _cellList.size() ); ++slotIndex )
                {
                    if ( isInSource( getSlot( slotIndex )._bounds, source ) )
                        collectSlot( slotIndex );
                }
                continue;
            }
            _grid.computeCellsInRadius( source._position, source._loadingRadius, _scratchCells );
            for ( const StreamingCellCoord& cell : _scratchCells )
            {
                const uint64 cellKey = makeCellKey( cell );
                const auto   indexIt = _cellIndexMap.find( cellKey );
                if ( indexIt != _cellIndexMap.end() )
                {
                    for ( const uint32 slotIndex : indexIt->second )
                    {
                        collectSlot( slotIndex );
                    }
                }
                // 이 셀을 덮는 다른 셀의 조각 — 셀에는 닿아도 몸이 반경 밖일 수 있어 경계로 다시 잰다.
                const auto coverIt = _coverIndexMap.find( cellKey );
                if ( coverIt == _coverIndexMap.end() )
                    continue;
                for ( const uint32 slotIndex : coverIt->second )
                {
                    if ( isInSource( getSlot( slotIndex )._bounds, source ) )
                        collectSlot( slotIndex );
                }
            }
        }
        VectorUtil::sortUnique( _scratchLoads ); // 모양이 `contains` + `push_back` 이면 셀 수의 제곱이 든다
        // 덮는 원점의 우선순위가 급한 셀부터, 같으면 가까운 셀부터. 같은 거리는 셀 순서(z, x, 레이어 조각)로 — 결정적이다. 키는 셀마다 한 번 잰다(비교마다 원점을 훑지 않게).
        _scratchLoadKeys.clear();
        for ( const uint32 slotIndex : _scratchLoads )
        {
            const StreamingCellBounds& bounds = getSlot( slotIndex )._bounds;
            _scratchLoadKeys.push_back( LoadOrderKey{ computeBoundsPriority( bounds ), computeNearestSourceDistanceSquared( bounds ), slotIndex } );
        }
        VectorUtil::sort( _scratchLoadKeys, []( const LoadOrderKey& lhs, const LoadOrderKey& rhs )
        {
            if ( lhs._priority != rhs._priority )
                return lhs._priority > rhs._priority; // 급한 것(큰 값)부터
            return lhs._distanceSquared != rhs._distanceSquared ? lhs._distanceSquared < rhs._distanceSquared : lhs._slotIndex < rhs._slotIndex;
        } );
        for ( size_t index = 0; index < _scratchLoadKeys.size(); ++index )
        {
            _scratchLoads[index] = _scratchLoadKeys[index]._slotIndex;
        }

        // 3. 내용이 없는 셀의 읽기를 프레임당 `_maxCellLoadsPerFrame` 개까지 건다. 내용을 든 셀(메모리 문서 · 떠 둔 상태)은 읽지 않고 짓기로 간다.
        uint32 requestCount = 0;
        for ( const uint32 slotIndex : _scratchLoads )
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
        _scratchLoadingList.clear();
        for ( const uint32 slotIndex : _activeList )
        {
            if ( getSlot( slotIndex )._state == CellState::Loading )
                _scratchLoadingList.push_back( slotIndex );
        }
        VectorUtil::sort( _scratchLoadingList );
        for ( const uint32 slotIndex : _scratchLoadingList )
        {
            CellSlot& slot = getSlot( slotIndex );
            if ( slot._state != CellState::Loading )
                continue; // 앞 조각의 거두기가 이 조각을 바꿀 수 있다
            if ( bFinishEachFrame )
                slot._readHandle.wait();
            collectCellContent( slot );
        }

        // 5. 셀을 지은 뒤 HLOD 대리를 맞춘다 — 이번 프레임에 내린 조각은 대리가 켜지고 다 지은 조각은 꺼진다(같은 프레임, 구멍 · 겹침 없이).
        instantiateQueuedCells();
        updateHLODVisibility();
    }

    void SceneStreamingSubsystem::instantiateQueuedCells()
    {
        // 셀을 가까운 순으로 시간 예산 안에서 씬 오브젝트 단위로 짓는다(언리얼 AddToWorld 시간 예산). 짓는 중인 셀을 먼저 잇고(반쯤 지은 셀이 쌓이지 않게) 그다음 내용이 온 셀을 시작한다.
        // 씬 오브젝트 하나는 예산과 상관없이 짓는다(씬 오브젝트 하나가 예산보다 커도 멈추지 않게). 결정적 실행이면 예산이 무제한이라 끝까지 짓는다.
        FrameTimeBudget budget = FrameTimeBudget::fromMicroseconds( _settings._addToWorldBudgetMicroseconds );
        budget.start();
        bool bProgressed = false;
        for ( const CellState pass : { CellState::Building, CellState::Ready } )
        {
            for ( const uint32 slotIndex : _scratchLoads )
            {
                const CellSlot& slot             = getSlot( slotIndex );
                const bool      bWaitsForEarlier = slot._state == pass && pass == CellState::Ready && isEveryEarlierSlotBuilt( slotIndex ) == false;
                if ( slot._state != pass || bWaitsForEarlier )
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

    void SceneStreamingSubsystem::updateHLODVisibility()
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
        VectorUtil::sortUnique( _hlodDirtyList );
        (void)VectorUtil::removeIf( _hlodDirtyList, [this, &refresh]( const uint32 slotIndex )
        { return refresh( slotIndex ) || getSlot( slotIndex )._dataLayerList.empty() == false; } );
        for ( const uint32 slotIndex : _layeredHLODs )
        {
            (void)refresh( slotIndex ); // 레이어가 꺼져 있으면 대리가 없다
        }
    }

    GameObject* SceneStreamingSubsystem::resolveHLODObject( CellSlot& slot )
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

    Priority SceneStreamingSubsystem::computePriorityAt( const float3& position ) const
    {
        if ( _pScene == nullptr )
            return Priority::Normal; // 스트리밍하지 않는다 — 모두 같은 차례(화면 크기만 본다)
        return computeBoundsPriority( _grid.computeCellBounds( _grid.computeCell( toAbsolute( position ) ) ) );
    }

    void SceneStreamingSubsystem::collectLoadQueue( vector<LoadQueueEntry>& outEntries ) const
    {
        outEntries.clear();
        if ( _pScene == nullptr )
            return;
        for ( const LoadOrderKey& key : _scratchLoadKeys )
        {
            if ( key._slotIndex >= _cellList.size() )
                continue; // 그 뒤 월드를 바꿨다(복원이 조각을 다시 만들었다)
            const CellSlot& slot     = getSlot( key._slotIndex );
            const bool      bPending = slot.isDone() == false && isEverySlotLayerActive( slot );
            if ( bPending )
                outEntries.push_back( LoadQueueEntry{ slot._cell, slot._dataLayerList, key._priority, MathUtil::sqrt( key._distanceSquared ), slot._state } );
        }
    }

    uint32 SceneStreamingSubsystem::getHLODCount() const
    {
        return static_cast<uint32>( ContainerUtil::countIf( _cellList, []( const unique_ptr<CellSlot>& pSlot )
        { return pSlot->_hlodFileID != 0; } ) );
    }

    uint32 SceneStreamingSubsystem::getShownHLODCount() const
    {
        return static_cast<uint32>( ContainerUtil::countIf( _cellList, [this]( const unique_ptr<CellSlot>& pSlot )
        {
            const GameObject* pProxy = pSlot->_hlodObjectID != 0 && _pScene != nullptr ? _pScene->getObjectManager()->findGameObjectByID( pSlot->_hlodObjectID ) : nullptr;
            return pProxy != nullptr && pProxy->isActiveSelf();
        } ) );
    }

    void SceneStreamingSubsystem::collectBoundsChangedSince( const uint64 serial, vector<StreamingCellBounds>& outBoundsList ) const
    {
        outBoundsList.clear();
        for ( const unique_ptr<CellSlot>& pSlot : _cellList )
        {
            if ( pSlot->_changeSerial > serial )
                outBoundsList.push_back( pSlot->_bounds );
        }
        // 하위 레벨 격자의 경계는 놓은 자리 기준이다 — 호스트의 절대 좌표로 옮겨 낸다.
        for ( const unique_ptr<SceneStreamingSubsystem>& pWorld : _worlds )
        {
            for ( const unique_ptr<CellSlot>& pSlot : pWorld->_cellList )
            {
                if ( pSlot->_changeSerial <= serial )
                    continue;
                const StreamingCellBounds& local = pSlot->_bounds;
                const float3&              at    = pWorld->_placement;
                outBoundsList.push_back( StreamingCellBounds{ local._minX + at._x, local._minZ + at._z, local._maxX + at._x, local._maxZ + at._z } );
            }
        }
    }

    void SceneStreamingSubsystem::collectLoadedCellKeysSince( const uint64 serial, vector<uint64>& outCellKeys ) const
    {
        outCellKeys.clear();
        for ( const unique_ptr<CellSlot>& pSlot : _cellList )
        {
            if ( pSlot->_changeSerial > serial && pSlot->_state == CellState::Loaded )
                outCellKeys.push_back( makeCellKey( pSlot->_cell ) );
        }
    }

    uint64 SceneStreamingSubsystem::makeCellKey( const StreamingCellCoord& cell )
    {
        return MathUtil::packInt32Pair( cell._x, cell._z );
    }

    span<const StreamingSource> SceneStreamingSubsystem::getActiveSources() const
    {
        return span<const StreamingSource>( _activeSources.data(), _activeSources.size() );
    }

    float32 SceneStreamingSubsystem::computeNearestSourceDistanceSquared( const StreamingCellBounds& bounds ) const
    {
        float32 nearest = MathUtil::kMaxFloat;
        for ( const StreamingSource& source : getActiveSources() )
        {
            nearest = MathUtil::min( nearest, bounds.computeDistanceSquared( source._position ) );
        }
        return nearest;
    }

    bool SceneStreamingSubsystem::isInSource( const StreamingCellBounds& bounds, const StreamingSource& source )
    {
        return StreamingCellGrid::isWithinRadius( bounds.computeDistanceSquared( source._position ), source._loadingRadius );
    }

    Priority SceneStreamingSubsystem::computeBoundsPriority( const StreamingCellBounds& bounds ) const
    {
        Priority priority = Priority::Lowest;
        for ( const StreamingSource& source : getActiveSources() )
        {
            if ( isInSource( bounds, source ) && source._priority > priority )
                priority = source._priority;
        }
        return priority;
    }

    bool SceneStreamingSubsystem::isWithinSources( const StreamingCellBounds& bounds, const float32 margin ) const
    {
        return ContainerUtil::containsIf( getActiveSources(), [&bounds, margin]( const StreamingSource& source )
        { return StreamingCellGrid::isWithinRadius( bounds.computeDistanceSquared( source._position ), source._loadingRadius, margin ); } );
    }

    bool SceneStreamingSubsystem::isEverySlotLayerActive( const CellSlot& slot ) const
    {
        return slot._dataLayerList.empty() || _pScene->getObjectManager()->getSubsystem<SceneDataLayerSubsystem>().isEveryLayerActive( slot._dataLayerList );
    }

    bool SceneStreamingSubsystem::isEveryEarlierSlotBuilt( const uint32 slotIndex ) const
    {
        const auto indexIt = _cellIndexMap.find( makeCellKey( getSlot( slotIndex )._cell ) );
        if ( indexIt == _cellIndexMap.end() )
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

    float3 SceneStreamingSubsystem::toAbsolute( const float3& local ) const
    {
        return _pManager->getWorldOrigin().toAbsolute( local ) - _placement;
    }

    bool SceneStreamingSubsystem::computeObjectCell( const GameObject& object, StreamingCellCoord& outCell ) const
    {
        const SceneComponent* pRoot = object.getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return false;
        outCell = _grid.computeCell( toAbsolute( pRoot->getWorldPosition() ) );
        return true;
    }

    void SceneStreamingSubsystem::regroupObjects( const vector<uint32>& unloadingList )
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
        const SceneSubLevelSubsystem&  subLevels     = _pScene->getObjectManager()->getSubsystem<SceneSubLevelSubsystem>();
        vector<MoveCandidate>          moves;
        _pScene->getObjectManager()->forEachGameObject( SceneIterationKey{}, [this, &moves, bStreamSpawns, &netObjects, &subLevels]( const GameObject* pObject )
        {
            const bool bDerived = pObject->isTransient() || pObject->isPendingDestroy();
            // 하위 레벨 격자에서는 앵커에 붙은 것이 루트다
            const GameObject* const pParent = pObject->getParent();
            const bool              bChild  = pParent != nullptr && pParent->getObjectID() != _anchorObjectID;
            if ( bChild || bDerived )
                return; // 자식은 루트와 함께 간다 · 파생 오브젝트는 세운 쪽이 다시 세운다
            StreamingCellCoord cell{};
            if ( computeObjectCell( *pObject, cell ) == false )
                return; // 자리가 없다 — 쿠커도 기본 묶음에 둔다
            const uint64        objectID   = pObject->getObjectID();
            const uint32* const pOwnerSlot = _objectSlots.find( objectID );
            if ( pOwnerSlot != nullptr )
            {
                if ( getSlot( *pOwnerSlot )._cell != cell )
                    moves.push_back( MoveCandidate{ objectID, *pOwnerSlot, cell } );
                return;
            }
            if ( _anchorObjectID != 0 )
                return; // 하위 레벨 격자는 런타임 스폰을 받지 않는다
            // 셀에 들지 않은 루트 — 늘 올라 있는 것 · 레이어 묶음 · 네트워크로 복제하는 스폰(생성 번호, `NetObjectTableSubsystem::registerSpawned`)은 그대로,
            // 그 밖의 런타임 스폰은 반경 밖이면 그 자리 셀에 든다. 복제 스폰은 서버가 매긴 번호 · 씬 오브젝트 id 가 클라이언트와 이어져 있어 셀과 함께 지우면 복제가 끊긴다 —
            // 보일지 말지는 복제기의 관심 영역(관찰자 반경)이 정한다(언리얼도 복제 액터의 존재는 서버가, 클라이언트 관련성은 Replication Graph 가 정한다).
            // 하위 레벨 멤버는 앵커에서 떼어 루트가 되어도 하위 레벨 몫이다. 셀에 넣으면 두 묶음에 들어 셀과 함께 지워지고 세이브에 두 번 실린다(`Scene::collectCellGroup` 과 같은 규칙).
            const bool bReplicated = ( netObjects.findID( *pObject ) & NetObjectTableSubsystem::kSpawnedBit ) != 0;
            const bool bResident   = pObject->isAlwaysLoaded() || _pScene->findGameObjectDataLayers( objectID ) != nullptr || bReplicated || subLevels.isSubLevelObject( objectID );
            const bool bMayMove    = bStreamSpawns && bResident == false;
            if ( bMayMove && isWithinSources( _grid.computeCellBounds( cell ), _settings._unloadMargin ) == false )
                moves.push_back( MoveCandidate{ objectID, kNoSlot, cell } );
        } );
        for ( const MoveCandidate& candidate : moves )
        {
            const bool           bOwned         = candidate._ownerIndex != kNoSlot;
            const bool           bFromUnloading = bOwned == false || VectorUtil::contains( unloadingList, candidate._ownerIndex );
            const vector<string> dataLayers     = bOwned ? getSlot( candidate._ownerIndex )._dataLayerList : vector<string>{};
            moveObjectGroup( candidate._objectID, candidate._ownerIndex, candidate._cell, dataLayers, bFromUnloading );
        }
    }

    void SceneStreamingSubsystem::moveObjectGroup( const uint64 rootObjectID, const uint32 fromIndex, const StreamingCellCoord& cell, const vector<string>& dataLayers,
                                                   const bool bFromUnloading )
    {
        const GameObjectManager& objects = *_pScene->getObjectManager();
        // 루트와, 같은 조각에 든 자손 씬 오브젝트(씬 오브젝트에 붙은 씬 오브젝트) — 함께 떠야 부착의 파일 id 가 이어진다.
        vector<uint64> groups;
        groups.push_back( rootObjectID );
        if ( fromIndex != kNoSlot )
        {
            for ( const uint64 objectID : getSlot( fromIndex )._objectIDs )
            {
                const GameObject* pObject = objectID != rootObjectID ? objects.findGameObjectByID( objectID ) : nullptr;
                for ( const GameObject* pParent = pObject != nullptr ? pObject->getParent() : nullptr; pParent != nullptr; pParent = pParent->getParent() )
                {
                    if ( pParent->getObjectID() == rootObjectID )
                    {
                        groups.push_back( objectID );
                        break;
                    }
                }
            }
        }

        const uint32 toIndex  = getOrCreateSlot( cell, dataLayers );
        CellSlot&    to       = getSlot( toIndex );
        const bool   bInRange = isWithinSources( to._bounds, _settings._unloadMargin ) && isEverySlotLayerActive( to );
        // 반경 안의 빈 조각(옮겨 온 것을 받으려 만든 것) — 올라 있는 조각으로 두고 오브젝트를 살려 받는다(사라졌다 나타나지 않게).
        const bool bEmptyAddedSlot = to._bFromDocument == false && to._state == CellState::Unloaded && to._nodes.empty() && to._arrivedNodes.empty() && to._objectIDs.empty();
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
            vector<uint64>& fromList = getSlot( fromIndex )._objectIDs;
            vector<uint64>  keptList;
            keptList.reserve( fromList.size() );
            for ( const uint64 objectID : fromList )
            {
                if ( VectorUtil::contains( groups, objectID ) == false )
                    keptList.push_back( objectID );
            }
            fromList = std::move( keptList );
        }
        if ( bKeepAlive )
        {
            if ( fromIndex == kNoSlot )
                (void)_pScene->getOrAssignFileID( rootObjectID ); // 셀에 드는 스폰도 셀 씬 오브젝트처럼 파일 id 를 든다
            for ( const uint64 objectID : groups )
            {
                to._objectIDs.push_back( objectID );
                _objectSlots.set( objectID, toIndex );
            }
            return;
        }

        // 조각이 내려가 있다 — 떠서 그 조각의 상태에 합치고 지운다. 다음에 오를 때 그 조각과 같은 배치로 다시 선다.
        // 런타임 스폰은 여기서 파일 id 를 받는다 — 다른 씬 오브젝트가 가리키던 핸들이 떠 둔 상태에서 이어지고, 세이브 몫이 같은 id 로 싣는다(새 id 는 읽지 않은 셀 내용 위에서 고른다).
        if ( fromIndex == kNoSlot )
            (void)_pScene->getOrAssignFileID( rootObjectID );
        vector<SceneDocument::GameObjectNode> nodes;
        _pScene->captureNodesForUnload( groups, nodes );
        for ( const uint64 objectID : groups )
        {
            _objectSlots.erase( objectID );
        }
        _pScene->unloadCell( groups );
        // 짓는 중인 조각은 짓기를 처음으로 되돌린다. 짓기는 시작 때의 `_nodes` 만 지어, 들어온 씬 오브젝트는 조각이 다 지어져도 서지 않는다.
        // 끝난 뒤 따로 지으면 같은 배치가 아니다. 지은 것은 드러난 적이 없어 뜰 상태가 없고, 읽은 내용은 그대로 두어 다시 읽지 않는다(`Ready`).
        if ( to._state == CellState::Building )
        {
            to._pBuild.reset();
            _pScene->unloadCell( to._objectIDs );
            to._objectIDs.clear();
            setSlotState( to, CellState::Ready );
        }
        // 떠 둔 상태를 든 조각이 아직 짓기 전이면 그 상태에, 아니면(쿠킹 내용을 읽는 중 · 짓는 중 · 쿠킹 내용만 듦) 들어온 씬 오브젝트로 둔다.
        const bool                             bIntoContent = to._bContentHeld && ( to._state == CellState::Unloaded || to._state == CellState::Ready );
        vector<SceneDocument::GameObjectNode>& intoList     = bIntoContent ? to._nodes : to._arrivedNodes;
        for ( SceneDocument::GameObjectNode& node : nodes )
        {
            intoList.push_back( std::move( node ) );
        }
    }

    uint64 SceneStreamingSubsystem::getFloorSerial() const
    {
        uint64 serial = _pScene != nullptr ? _floorSerial + _pScene->getObjectManager()->getSubsystem<SceneDataLayerSubsystem>().getActiveSerial() : _floorSerial;
        for ( const unique_ptr<SceneStreamingSubsystem>& pWorld : _worlds )
        {
            serial += pWorld->_floorSerial;
        }
        return serial;
    }

    bool SceneStreamingSubsystem::isFloorMissing( const float3& position ) const
    {
        const bool bWorldMissing = ContainerUtil::containsIf( _worlds, [&position]( const unique_ptr<SceneStreamingSubsystem>& pWorld )
        { return pWorld->isFloorMissing( position ); } );
        if ( bWorldMissing )
            return true;
        if ( _pScene == nullptr )
            return false;
        const float3             absolute = toAbsolute( position );
        const StreamingCellCoord cell     = _grid.computeCell( absolute );
        if ( isCellStreamingCompleted( cell ) == false )
            return true;
        // 다른 셀의 조각이어도 경계가 이 자리를 덮으면 그 몸(다리 · 큰 바닥)이 바닥일 수 있다.
        const auto coverIt = _coverIndexMap.find( makeCellKey( cell ) );
        if ( coverIt == _coverIndexMap.end() )
            return false;
        return ContainerUtil::containsIf( coverIt->second, [this, &absolute]( const uint32 slotIndex )
        {
            const CellSlot& slot = getSlot( slotIndex );
            return slot._bounds.contains( absolute ) && isSlotUnfinished( slot );
        } );
    }

    void SceneStreamingSubsystem::requestCellContent( CellSlot& slot )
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

    void SceneStreamingSubsystem::collectCellContent( CellSlot& slot )
    {
        const AsyncLoadState state = slot._pRead->getState();
        if ( state == AsyncLoadState::Pending )
            return;
        if ( state == AsyncLoadState::Ready )
        {
            slot._nodes = std::move( slot._pRead->getValue() );
            if ( _memberAnchorFileID != 0 )
                SceneSubLevelSubsystem::rebaseMembers( slot._nodes, _worldName, _memberAnchorFileID );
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

    bool SceneStreamingSubsystem::instantiateCell( const uint32 slotIndex, const FrameTimeBudget& budget, const bool bForceProgress )
    {
        CellSlot& slot = getSlot( slotIndex );
        if ( slot._state == CellState::Ready )
        {
            // 들어온 씬 오브젝트를 내용 뒤에 붙여 같은 배치로 짓는다 — 따로 지으면 먼저 선 쪽이 아직 없는 쪽을 찾는다. 붙인 뒤로는 내용을 든다(짓다 내려도 들어온 씬 오브젝트를 잃지 않게).
            if ( slot._arrivedNodes.empty() == false )
            {
                for ( SceneDocument::GameObjectNode& node : slot._arrivedNodes )
                {
                    slot._nodes.push_back( std::move( node ) );
                }
                slot._arrivedNodes.clear();
                slot._bContentHeld = SW_TRUE;
            }
            slot._objectIDs.clear();
            _pScene->removeLiveNodes( slot._nodes ); // 내렸다 다시 더한 월드는 파일을 새로 읽는다
            slot._pBuild = _pScene->beginCellBuild( slot._nodes );
            setSlotState( slot, CellState::Building );
        }
        const Scene::CellBuildResult result = _pScene->continueCellBuild( *slot._pBuild, budget, bForceProgress, slot._objectIDs );
        if ( result == Scene::CellBuildResult::InProgress )
            return false;
        slot._pBuild.reset();
        slot.releaseFileContent(); // 파일에서 읽은 내용은 지은 뒤 버린다
        if ( result == Scene::CellBuildResult::Failed )
        {
            SW_LOG_ERROR_ID( "SceneStreaming.SceneCouldNotLoad", "Scene '%#' could not load cell (%#, %#) - it stays unloaded", _pScene->getName(), slot._cell._x, slot._cell._z );
            // 반쯤 지은 것을 남기지 않는다.
            _pScene->unloadCell( slot._objectIDs );
            slot._objectIDs.clear();
            setSlotState( slot, CellState::Failed );
            return true;
        }
        for ( const uint64 objectID : slot._objectIDs )
        {
            _objectSlots.set( objectID, slotIndex );
        }
        setSlotState( slot, CellState::Loaded );
        slot._changeSerial = takeChangeSerial();
        if ( slot._heldSince.has_value() )
        {
            const Duration away = _pScene->getWorldTime() - *slot._heldSince;
            slot._heldSince.reset();
            // shortcut: 내려가 있는 동안 다른 셀에서 들어온 오브젝트도 같은 시간을 받는다. 오브젝트마다 내려간 때가 필요해지면 씬 오브젝트에 싣는다
            _pScene->catchUpObjects( slot._objectIDs, GameSeconds{ away.toSecondsFloat32() * _timeScale } );
        }
        return true;
    }

    void SceneStreamingSubsystem::unloadCell( CellSlot& slot, const bool bKeepState )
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
                // 드러난 적이 없다 — 상태를 뜨지 않는다. 진행을 먼저 버리고(배치를 잇지 않는다, `_nodes` 를 가리킨다) 지은 오브젝트를 지운다.
                slot._pBuild.reset();
                _pScene->unloadCell( slot._objectIDs );
                slot._objectIDs.clear();
                slot.releaseFileContent();
                break;
            }
            case CellState::Loaded:
            {
                // 다시 올릴 때 이 상태로 짓는다 — 내리기 전에 뜬다(언리얼 레벨 스트리밍의 상태 보존 · 세이브 델타).
                if ( bKeepState )
                {
                    _pScene->captureNodesForUnload( slot._objectIDs, slot._nodes );
                    slot._bContentHeld = SW_TRUE;
                    slot._heldSince    = _pScene->getWorldTime();
                }
                else
                {
                    slot._heldSince.reset();
                }
                for ( const uint64 objectID : slot._objectIDs )
                {
                    _objectSlots.erase( objectID );
                }
                _pScene->unloadCell( slot._objectIDs );
                slot._objectIDs.clear();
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

    void SceneStreamingSubsystem::SavedCell::serializeState( StateIO& io )
    {
        io.value( _cell._x );
        io.value( _cell._z );
        io.list( _dataLayerList );
        io.flag( _bContentHeld );
        io.flag( _bLoaded );
        io.value( _awayTime );
        SceneDocument::serializeSavedNodes( io, _nodes, SceneStreamingSubsystemInternal::kSaveSource );
        SceneDocument::serializeSavedNodes( io, _arrivedNodes, SceneStreamingSubsystemInternal::kSaveSource );
    }

    void SceneStreamingSubsystem::SaveState::serializeState( StateIO& io )
    {
        serializeCells( io );
        io.end();
    }

    void SceneStreamingSubsystem::SaveState::serializeCells( StateIO& io )
    {
        io.list( _cellList, SceneStreamingSubsystemInternal::kMinBytesPerCell, [&io]( SavedCell& cell )
        { io.value( cell ); } );
    }

    bool SceneStreamingSubsystem::captureSaveState( SaveState& outState ) const
    {
        // 문서 내용 그대로인 조각(쿠킹 내용만 들고 들어온 것도 없다)은 싣지 않는다 — 올라 있는 조각은 지금 떠서 싣는다(그동안 바뀌었을 수 있다).
        SaveState& state = outState;
        state            = SaveState{};
        for ( const unique_ptr<CellSlot>& pSlot : _cellList )
        {
            const bool bLoaded     = pSlot->_state == CellState::Loaded;
            const bool bHasContent = bLoaded || pSlot->_bContentHeld || pSlot->_arrivedNodes.empty() == false;
            if ( bHasContent == false )
                continue;
            SavedCell& saved     = state._cellList.emplace_back();
            saved._cell          = pSlot->_cell;
            saved._dataLayerList = pSlot->_dataLayerList;
            saved._bContentHeld  = bLoaded || pSlot->_bContentHeld;
            saved._bLoaded       = bLoaded;
            saved._arrivedNodes  = pSlot->_arrivedNodes;
            if ( bLoaded == false && pSlot->_heldSince.has_value() )
                saved._awayTime = _pScene->getWorldTime() - *pSlot->_heldSince;
            if ( bLoaded && _pScene->captureCellNodes( pSlot->_objectIDs, saved._nodes ) == false )
            {
                state = SaveState{};
                return false;
            }
            if ( bLoaded == false && pSlot->_bContentHeld )
                saved._nodes = pSlot->_nodes; // 내릴 때 상태를 잃은 노드는 담겨 오고 쓰기가 거절한다(`SceneDocument::writeSavedNodes`)
        }
        return true;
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

    void SceneStreamingSubsystem::applySaveState( SaveState state )
    {
        if ( _pScene == nullptr )
        {
            if ( state._cellList.empty() == false )
            {
                SW_LOG_ERROR_ID( "SceneStreaming.SaveCellsWithoutStreaming", "The save carries %# streaming cells but the active scene does not stream cells - those objects are not restored",
                                 static_cast<uint32>( state._cellList.size() ) );
            }
            return;
        }
        for ( SavedCell& saved : state._cellList )
        {
            const uint32 slotIndex = getOrCreateSlot( saved._cell, saved._dataLayerList );
            CellSlot&    slot      = getSlot( slotIndex );
            _pScene->recordHeldFileIDs( saved._nodes );
            _pScene->recordHeldFileIDs( saved._arrivedNodes );
            unloadCell( slot, false ); // 복원은 비운 매니저 위다 — 남은 오브젝트가 있으면 세이브의 상태로 갈아 끼운다
            setSlotState( slot, CellState::Unloaded );
            // 메모리 문서의 조각은 늘 내용을 든다 — 든 표시가 없는 세이브라도 문서 내용을 지우지 않는다(읽을 파일 구간이 없다).
            if ( saved._bContentHeld || slot._contentSize == 0 )
            {
                if ( saved._bContentHeld )
                    slot._nodes = std::move( saved._nodes );
                slot._bContentHeld = SW_TRUE;
            }
            else
            {
                slot._nodes.clear();
                slot._bContentHeld = SW_FALSE;
            }
            slot._arrivedNodes = std::move( saved._arrivedNodes );
            // 세계 시계는 실행마다 0 부터라 때가 아니라 떨어져 있던 길이를 싣는다
            slot._heldSince.reset();
            if ( saved._bContentHeld && saved._bLoaded == false )
                slot._heldSince = _pScene->getWorldTime() - saved._awayTime;
            if ( saved._bLoaded )
                _restoredSlots.push_back( slotIndex );
        }
    }

    void SceneStreamingSubsystem::instantiateRestoredCells()
    {
        vector<uint32> slots;
        slots.swap( _restoredSlots );
        if ( _pScene == nullptr )
            return;
        VectorUtil::sortUnique( slots ); // 조각 차례 — 같은 좌표의 앞 조각이 먼저 선다(`isEveryEarlierSlotBuilt`)
        const FrameTimeBudget unlimited{};
        for ( const uint32 slotIndex : slots )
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

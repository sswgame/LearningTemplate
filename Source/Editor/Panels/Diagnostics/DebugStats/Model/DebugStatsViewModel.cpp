#include "pch.h"

#include "Editor/Panels/Diagnostics/DebugStats/Model/DebugStatsViewModel.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"
#include "Dev/Tools/Console/DebugLevelMapData.h"
#include "Dev/Tools/Console/DebugStatHistory.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Panels/Level/Scene/Model/SceneViewModel.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct DebugStatsViewModelInternal
        {
            /** @brief 섹션 본문을 다시 부르는 간격입니다(게임 HUD 와 같은 4 Hz). */
            static constexpr Duration kRefreshInterval = Duration::fromMilliseconds( 250 );
            static constexpr float32  kFocusRadius     = 2.0f;
        };
    } // namespace

    DebugStatsViewModel::DebugStatsViewModel()
        : _pWriter{ make_unique<DebugHUDSectionWriter>( DevSceneIterationAccess::getKey() ) }
        , _listRowObject{}
        , _listMapPosition{}
        , _listMapObject{}
        , _filter{}
        , _pHistory{ make_unique<DebugStatHistory>() }
        , _listRowLabel{}
        , _sectionName{}
        , _selectedLabel{}
        , _exportStatus{}
        , _profilerRequest{}
        , _exportCount{ 0 }
        , _refreshTimer{}
        , _sectionIndex{ 0 }
        , _sortColumn{ kUnsorted }
        , _sortOrder{ SortOrder::Ascending }
        , _bDirty{ SW_TRUE }
    {
        _pWriter->showAllLines();
    }

    DebugStatsViewModel::~DebugStatsViewModel() = default;

    void DebugStatsViewModel::gather( DebugStatsViewState& outState, float32 deltaSeconds )
    {
        _refreshTimer -= Duration::fromSeconds( deltaSeconds );
        const bool bDue = _refreshTimer <= Duration::zero();
        if ( _bDirty == SW_FALSE && bDue == false )
            return;
        rebuild( outState, bDue );
        if ( bDue )
            _refreshTimer = DebugStatsViewModelInternal::kRefreshInterval;
        _bDirty = SW_FALSE;
    }

    void DebugStatsViewModel::selectSection( uint32 index )
    {
        _sectionIndex = index;
        _selectedLabel.clear();
        _pHistory->clear();
        _bDirty = SW_TRUE;
    }

    void DebugStatsViewModel::clearSort()
    {
        _sortColumn = kUnsorted;
        _bDirty     = SW_TRUE;
    }

    void DebugStatsViewModel::setFilter( string_view filter )
    {
        _filter.assign( filter.data(), filter.size() );
        _bDirty = SW_TRUE;
    }

    void DebugStatsViewModel::setSort( uint32 column, SortOrder order )
    {
        _sortColumn = column;
        _sortOrder  = order;
        _bDirty     = SW_TRUE;
    }

    bool DebugStatsViewModel::selectRow( uint32 row )
    {
        if ( row >= _listRowObject.size() )
            return false;
        _selectedLabel = _listRowLabel[row];
        _bDirty        = SW_TRUE;
        return selectObject( _listRowObject[row] );
    }

    void DebugStatsViewModel::exportCSV()
    {
        string fileName = _sectionName;
        fileName += ".csv";
        finishExport( DebugHUDSectionLines::makeTable( _sectionName, *_pWriter, _filter ), fileName );
    }

    void DebugStatsViewModel::exportHistoryCSV()
    {
        string fileName = _sectionName;
        fileName += "-history.csv";
        finishExport( _pHistory->makeTable(), fileName );
    }

    void DebugStatsViewModel::finishExport( const CSVTable& table, string_view fileName )
    {
        const expected<string> path = DebugHUDSectionLines::writeCSVFile( _sectionName, table, fileName );
        if ( path.has_value() )
        {
            _exportStatus = *path;
        }
        else
        {
            SW_LOG_ERROR_ID( "DebugStats.CSVFailed", "%#", path.error() );
            _exportStatus = path.error().messageText();
        }
        ++_exportCount;
        _bDirty = SW_TRUE;
    }

    void DebugStatsViewModel::releaseProfiler()
    {
        _profilerRequest.set( editor::EditorSubsystem::getSubsystem<FrameProfilerSubsystem>(), false );
    }

    bool DebugStatsViewModel::selectMapPoint( const float2& target, float32 maxDistance )
    {
        const uint32 index = DebugLevelMapData::findNearest( _listMapPosition, target, maxDistance );
        return index != DebugLevelMapBounds::kNoPoint && selectObject( _listMapObject[index] );
    }

    bool DebugStatsViewModel::selectObject( GameObjectHandle handle )
    {
        if ( handle.isValid() == false )
            return false;
        GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
        GameObject* const        pObject  = pManager != nullptr ? pManager->resolveGameObject( handle ) : nullptr;
        if ( pObject == nullptr )
            return false;
        editor::EditorFocusUtil::getMainSceneSelection().selectObject( pObject );
        editor::EditorSubsystem::getSubsystem<DebugHUDRegistrySubsystem>().setTarget( handle );
        const SceneComponent* const pRoot = pObject->getPrimarySceneComponent();
        if ( pRoot != nullptr )
            (void)SceneViewModel::requestFocus( pRoot->getWorldPosition(), DebugStatsViewModelInternal::kFocusRadius ); // 씬 뷰가 없으면 고르기만 한다
        return true;
    }

    void DebugStatsViewModel::rebuild( DebugStatsViewState& outState, bool bSample )
    {
        outState._listSection.clear();
        outState._listRow.clear();
        outState._listMapDot.clear();
        outState._warningCount = 0;
        outState._exportStatus = _exportStatus;
        _listRowObject.clear();
        _listRowLabel.clear();
        _listMapPosition.clear();
        _listMapObject.clear();
        vector<const DebugHUDSectionRegistration*> listSection;
        for ( const DebugHUDSectionRegistration* pSection : editor::EditorSubsystem::getSubsystem<DebugHUDRegistrySubsystem>().getSections() )
        {
            if ( pSection->_pFunc == nullptr || pSection->isUserSection() == false )
                continue;
            listSection.push_back( pSection );
            outState._listSection.push_back( pSection->_pName );
        }
        if ( listSection.empty() )
            return;
        if ( _sectionIndex >= listSection.size() )
            _sectionIndex = 0;
        outState._sectionIndex = _sectionIndex;
        if ( outState._listSection[_sectionIndex] == "map" )
            rebuildMap( outState );

        const DebugHUDSectionRegistration& section = *listSection[_sectionIndex];
        _sectionName                               = section._pName;
        _profilerRequest.set( editor::EditorSubsystem::getSubsystem<FrameProfilerSubsystem>(), section.hasFlag( DebugHUDSectionFlag::UsesFrameProfiler ) );

        _pWriter->reset();
        DebugHUDSectionLines::write( section, *_pWriter );
        // 거르기 · 정렬을 바꿔 다시 지은 것은 표본이 아니다 — 시간 간격이 일정해야 한다.
        if ( bSample )
            _pHistory->record( *_pWriter );
        rebuildGraph( outState );
        DebugHUDRowSort sort = DebugHUDRowSort::None;
        if ( _sortColumn != kUnsorted )
            sort = _sortColumn == 0 ? DebugHUDRowSort::Label : DebugHUDRowSort::Value;
        for ( const DebugHUDSectionLines::Row& row : DebugHUDSectionLines::makeRows( *_pWriter, _filter, sort, _sortOrder ) )
        {
            const uint8 bLinked   = row._object.isValid() ? SW_TRUE : SW_FALSE;
            const uint8 bSelected = row._label == _selectedLabel ? SW_TRUE : SW_FALSE;
            outState._listRow.push_back( { row._label, row._value, row._bWarning, bLinked, bSelected } );
            _listRowObject.push_back( row._object );
            _listRowLabel.push_back( row._label );
            if ( row._bWarning != SW_FALSE )
                ++outState._warningCount;
        }
    }

    void DebugStatsViewModel::rebuildGraph( DebugStatsViewState& outState )
    {
        outState._graphTitle = _selectedLabel;
        outState._listGraph.clear();
        outState._graphMin     = 0.0f;
        outState._graphMax     = 0.0f;
        outState._graphAverage = 0.0f;
        if ( _selectedLabel.empty() )
            outState._listGraph = _pWriter->getGraph();
        else
            (void)_pHistory->collectSeries( _selectedLabel, outState._listGraph );
        if ( outState._listGraph.empty() )
            return;
        float32 sum        = 0.0f;
        outState._graphMin = outState._listGraph[0];
        outState._graphMax = outState._listGraph[0];
        for ( const float32 value : outState._listGraph )
        {
            sum += value;
            outState._graphMin = MathUtil::min( outState._graphMin, value );
            outState._graphMax = MathUtil::max( outState._graphMax, value );
        }
        outState._graphAverage = sum / static_cast<float32>( outState._listGraph.size() );
    }

    void DebugStatsViewModel::rebuildMap( DebugStatsViewState& outState )
    {
        const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
        if ( pManager == nullptr )
            return;
        DebugLevelMapData data;
        data.collect( _pWriter->getSceneIterationKey(), *pManager );
        const DebugLevelMapBounds bounds = DebugLevelMapBounds::compute( data._listPoint, DebugLevelMapBounds::kNoPoint );
        for ( const DebugLevelMapPoint& point : data._listPoint )
        {
            const float2 position = bounds.toMapPosition( point._position );
            outState._listMapDot.push_back( { position, point._levelIndex } );
            _listMapPosition.push_back( position );
            _listMapObject.push_back( point._object );
        }
    }
} // namespace sw::editor

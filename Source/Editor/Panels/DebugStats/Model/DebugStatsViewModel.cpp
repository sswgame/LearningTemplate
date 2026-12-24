#include "pch.h"

#include "Editor/Panels/DebugStats/Model/DebugStatsViewModel.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"
#include "Dev/Tools/Console/DebugLevelMapData.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Panels/Scene/Model/SceneViewModel.h"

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
        , _refreshTimer{}
        , _sectionIndex{ 0 }
        , _sortColumn{ kUnsorted }
        , _sortOrder{ SortOrder::Ascending }
        , _bDirty{ SW_TRUE }
    {
    }

    DebugStatsViewModel::~DebugStatsViewModel() = default;

    void DebugStatsViewModel::gather( DebugStatsViewState& outState, float32 deltaSeconds )
    {
        _refreshTimer -= Duration::fromSeconds( deltaSeconds );
        const bool bDue = _refreshTimer <= Duration::zero();
        if ( _bDirty == SW_FALSE && bDue == false )
            return;
        rebuild( outState );
        _refreshTimer = DebugStatsViewModelInternal::kRefreshInterval;
        _bDirty       = SW_FALSE;
    }

    void DebugStatsViewModel::selectSection( uint32 index )
    {
        _sectionIndex = index;
        _bDirty       = SW_TRUE;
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
        return row < _listRowObject.size() && selectObject( _listRowObject[row] );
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
        GameObjectManager* const pManager = engine::findActiveObjectManager();
        GameObject* const        pObject  = pManager != nullptr ? pManager->resolveGameObject( handle ) : nullptr;
        if ( pObject == nullptr )
            return false;
        editor::getMainSceneSelection().selectObject( pObject );
        editor::getSubsystem<DebugHUDRegistrySubsystem>().setTarget( handle );
        const SceneComponent* const pRoot = pObject->getPrimarySceneComponent();
        if ( pRoot != nullptr )
            (void)SceneViewModel::requestFocus( pRoot->getWorldPosition(), DebugStatsViewModelInternal::kFocusRadius ); // 씬 뷰가 없으면 고르기만 한다
        return true;
    }

    void DebugStatsViewModel::rebuild( DebugStatsViewState& outState )
    {
        outState._listSection.clear();
        outState._listRow.clear();
        outState._listMapDot.clear();
        _listRowObject.clear();
        _listMapPosition.clear();
        _listMapObject.clear();
        vector<const DebugHUDSectionRegistration*> listSection;
        for ( const DebugHUDSectionRegistration* pSection : editor::getSubsystem<DebugHUDRegistrySubsystem>().getSections() )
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

        _pWriter->reset();
        DebugHUDSectionLines::write( *listSection[_sectionIndex], *_pWriter );
        DebugHUDRowSort sort = DebugHUDRowSort::None;
        if ( _sortColumn != kUnsorted )
            sort = _sortColumn == 0 ? DebugHUDRowSort::Label : DebugHUDRowSort::Value;
        for ( const DebugHUDRow& row : DebugHUDSectionLines::makeRows( *_pWriter, _filter, sort, _sortOrder ) )
        {
            const uint8 bLinked = row._object.isValid() ? SW_TRUE : SW_FALSE;
            outState._listRow.push_back( { row._label, row._value, row._bWarning, bLinked } );
            _listRowObject.push_back( row._object );
        }
    }

    void DebugStatsViewModel::rebuildMap( DebugStatsViewState& outState )
    {
        const GameObjectManager* const pManager = engine::findActiveObjectManager();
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

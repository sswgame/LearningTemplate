#include "pch.h"

#include "Engine/World/Scene/SceneDataLayerSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Scene/Scene.h"

namespace sw
{
    // 짓는 일은 파괴를 처리한 뒤(`DestroyPost`)다 — 스트리밍 셀과 같은 자리다. 만든 오브젝트는 다음 프레임 병합에서 틱에 든다.
    // 레이어 오브젝트를 지으며 자리를 놓으므로 Transform 도 쓰기다(하위 레벨 · 스트리밍과 같은 선언).
    SW_SCENE_SUBSYSTEM( SceneDataLayerSubsystem, DestroyPost, SceneFrameAccess::make( SceneDataTypeSet{ SceneDataType::Structure, SceneDataType::Transform }, SceneDataTypeSet{}, SceneDataTypeSet{} ) )

    SceneDataLayerSubsystem::SceneDataLayerSubsystem( GameObjectManager& /*manager*/ )
        : _pScene{ nullptr }
        , _settings{}
        , _groupList{}
        , _activeLayerSet{}
        , _objectGroups{}
        , _layerTags{}
        , _activeSerial{ 0 }
        , _groupSerial{ 0 }
        , _bDirty{ SW_FALSE }
    {
    }

    void SceneDataLayerSubsystem::beginScene( Scene& scene, const SceneSettings& settings, vector<SceneDocument::GameObjectNode> layeredNodes, const bool bActivateAll )
    {
        _pScene   = &scene;
        _settings = settings;
        scene.recordHeldFileIDs( layeredNodes ); // 켜지 않은 레이어의 씬 오브젝트는 오브젝트가 없다
        _groupList.clear();
        _activeLayerSet.clear();
        _objectGroups.clear();
        for ( const SceneDataLayerDef& layer : settings._dataLayerList )
        {
            if ( bActivateAll || layer._bInitiallyActive )
                _activeLayerSet.insert( layer._name );
        }
        for ( SceneDocument::GameObjectNode& node : layeredNodes )
        {
            // 메모리에서 만든 문서는 문서 읽기의 검사를 거치지 않는다. 선언하지 않은 레이어의 묶음은 켤 수 없어 영영 안 오르고, 레이어가 없는 묶음은 묶음의 이름(`_layers[0]`)이 없다.
            const string* pUndeclared = settings.findUndeclaredDataLayer( node._dataLayerList );
            if ( node._dataLayerList.empty() || pUndeclared != nullptr )
            {
                SW_LOG_ERROR_ID( "SceneDataLayers.NodeLayerNotDeclared", "Scene '%#' entity '%#' is on data layer '%#' that the scene does not declare (or on none) - it is not loaded", scene.getName(), node._name,
                                 pUndeclared != nullptr ? *pUndeclared : string{} );
                continue;
            }
            Group* pGroup = VectorUtil::findIf( _groupList, [&node]( const Group& group )
            { return group._layers == node._dataLayerList; } );
            if ( pGroup == nullptr )
            {
                pGroup          = &_groupList.emplace_back();
                pGroup->_layers = node._dataLayerList;
            }
            pGroup->_nodes.push_back( std::move( node ) );
        }
        // 대상의 레이어 ⊆ 가리키는 쪽의 레이어이므로(쿠커가 검사한다) 집합이 작은 묶음이 먼저 올라야 한다. 이름 순서는 결정성을 위해서다.
        VectorUtil::sort( _groupList, []( const Group& lhs, const Group& rhs )
        { return lhs._layers.size() != rhs._layers.size() ? lhs._layers.size() < rhs._layers.size() : lhs._layers < rhs._layers; } );
        _bDirty = SW_FALSE;
        publishActiveLayers();
        applyGroups();
    }

    void SceneDataLayerSubsystem::publishActiveLayers()
    {
        ++_activeSerial;
        vector<string> activeList;
        collectActiveLayers( activeList );
        // 새 몫을 건 뒤 앞 몫이 풀린다 — 그대로 켜진 레이어의 태그는 꺼졌다 켜지지 않는다. '.' 이 든 레이어 이름은 태그가 될 수 없다(`AssetTags` 가 오류로 남긴다).
        _layerTags = engine::getSubsystem<AssetTags>().addAxisValues( AssetTags::kLayerAxis, activeList );
    }

    void SceneDataLayerSubsystem::update( GameSeconds /*deltaTime*/ )
    {
        if ( _bDirty == SW_FALSE || _pScene == nullptr )
            return;
        _bDirty = SW_FALSE;
        applyGroups();
    }

    void SceneDataLayerSubsystem::endScene()
    {
        if ( _pScene == nullptr )
            return;
        _groupList.clear();
        _activeLayerSet.clear();
        _objectGroups.clear();
        _pScene = nullptr;
        _bDirty = SW_FALSE;
        publishActiveLayers();
    }

    void SceneDataLayerSubsystem::onSceneCleared()
    {
        // 매니저가 오브젝트를 비웠다(세이브 복원) — 묶음 · 켜진 레이어 · 떠 둔 상태는 지키고 지은 표시만 지운다. 다음 갱신이 켜진 묶음을 다시 짓는다(스트리밍 셀과 같다).
        // 씬을 받지 않은 매니저(소멸 · 미리보기)는 지킬 것이 없다.
        for ( Group& group : _groupList )
        {
            group._objectIDs.clear();
            group._bBuilt  = SW_FALSE;
            group._bFailed = SW_FALSE;
        }
        _objectGroups.clear();
        _bDirty = _pScene != nullptr ? SW_TRUE : SW_FALSE;
    }

    bool SceneDataLayerSubsystem::setLayerActive( string_view name, const bool bActive )
    {
        if ( _settings.findDataLayer( name ) == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneDataLayers.LayerNotDeclared", "Data layer '%#' is not declared by this scene", name );
            return false;
        }
        const string key{ name };
        if ( bActive )
            _activeLayerSet.insert( key );
        else
            _activeLayerSet.erase( key );
        _bDirty = SW_TRUE;
        publishActiveLayers();
        return true;
    }

    bool SceneDataLayerSubsystem::isLayerActive( string_view name ) const
    {
        return ContainerUtil::contains( _activeLayerSet, name );
    }

    bool SceneDataLayerSubsystem::isEveryLayerActive( const vector<string>& layers ) const
    {
        for ( const string& layer : layers )
        {
            if ( _activeLayerSet.find( layer ) == _activeLayerSet.end() )
                return false;
        }
        return true;
    }

    void SceneDataLayerSubsystem::collectActiveLayers( vector<string>& outLayers ) const
    {
        outLayers.clear();
        for ( const string& layer : _activeLayerSet )
        {
            outLayers.push_back( layer );
        }
        VectorUtil::sort( outLayers );
    }

    SceneDataLayerSubsystem::State SceneDataLayerSubsystem::captureState() const
    {
        State state{};
        state._groupList = _groupList;
        collectActiveLayers( state._activeLayers );
        return state;
    }

    void SceneDataLayerSubsystem::restoreState( Scene& scene, const SceneSettings& settings, State state )
    {
        _pScene    = &scene;
        _settings  = settings;
        _groupList = std::move( state._groupList );
        _activeLayerSet.clear();
        for ( const string& layer : state._activeLayers )
        {
            _activeLayerSet.insert( layer );
        }
        rebuildObjectGroupMap();
        _bDirty = SW_FALSE;
        publishActiveLayers();
    }

    void SceneDataLayerSubsystem::rebuildObjectGroupMap()
    {
        _objectGroups.clear();
        for ( uint32 groupIndex = 0; groupIndex < static_cast<uint32>( _groupList.size() ); ++groupIndex )
        {
            for ( const uint64 objectID : _groupList[groupIndex]._objectIDs )
            {
                _objectGroups.set( objectID, groupIndex );
            }
        }
    }

    bool SceneDataLayerSubsystem::isListedObject( const uint64 objectID ) const
    {
        return _objectGroups.contains( objectID );
    }

    void SceneDataLayerSubsystem::releaseObject( const uint64 objectID )
    {
        const optional<uint32> groupIndex = _objectGroups.take( objectID );
        if ( groupIndex.has_value() )
            (void)VectorUtil::removeValue( _groupList[*groupIndex]._objectIDs, objectID );
    }

    bool SceneDataLayerSubsystem::isGroupObject( const uint64 objectID ) const
    {
        return _pScene != nullptr && _objectGroups.findInChain( _pScene->getObjectManager()->findGameObjectByID( objectID ) ) != nullptr;
    }

    void SceneDataLayerSubsystem::SavedGroup::serializeState( StateIO& io )
    {
        io.list( _layers );
        io.flag( _bStateHeld );
        SceneDocument::serializeSavedNodes( io, _heldNodes, "save game (data layers)" );
    }

    void SceneDataLayerSubsystem::SaveState::serializeState( StateIO& io )
    {
        io.list( _activeLayers );
        io.list( _groupList, sizeof( uint32 ) * 2 + sizeof( uint8 ), [&io]( SavedGroup& group )
        { io.value( group ); } );
        io.end();
    }

    bool SceneDataLayerSubsystem::captureSaveState( SaveState& outState ) const
    {
        SaveState& state = outState;
        state            = SaveState{};
        if ( _pScene != nullptr )
        {
            collectActiveLayers( state._activeLayers );
            state._groupList.reserve( _groupList.size() );
            for ( const Group& group : _groupList )
            {
                // 지은 묶음은 지금 떠서 싣는다(그동안 바뀌었을 수 있다). 내려간 묶음은 떠 둔 상태가 있으면 그것을, 없으면 문서 그대로라 싣지 않는다.
                SavedGroup& saved = state._groupList.emplace_back();
                saved._layers     = group._layers;
                saved._bStateHeld = group._bBuilt || group._bStateHeld;
                if ( group._bBuilt && _pScene->captureCellNodes( group._objectIDs, saved._heldNodes ) == false )
                {
                    state = SaveState{};
                    return false;
                }
                if ( group._bBuilt == false && group._bStateHeld )
                    saved._heldNodes = group._heldNodes; // 내릴 때 상태를 잃은 노드는 담겨 오고 쓰기가 거절한다(`SceneDocument::writeSavedNodes`)
            }
        }
        return true;
    }

    bool SceneDataLayerSubsystem::readSaveState( const uint8* pData, const size_t size, SaveState& outState )
    {
        if ( StateIO::readBytes( pData, size, outState ) )
            return true;
        if ( pData == nullptr )
            return false;
        SW_LOG_ERROR_ID( "SceneDataLayers.SaveGroupsCorrupted", "Save game data layer groups could not be read - the save is not used" );
        return false;
    }

    void SceneDataLayerSubsystem::applySaveState( SaveState state )
    {
        if ( _pScene == nullptr )
        {
            if ( state._activeLayers.empty() == false || state._groupList.empty() == false )
                SW_LOG_ERROR_ID( "SceneDataLayers.SaveWithoutLayers", "The save carries data layer state but the active scene has no data layers - it is not restored" );
            return;
        }
        _activeLayerSet.clear();
        for ( const string& layer : state._activeLayers )
        {
            if ( _settings.findDataLayer( layer ) == nullptr )
            {
                SW_LOG_ERROR_ID( "SceneDataLayers.SaveLayerNotDeclared", "The save turns on data layer '%#' that this scene does not declare - it stays off", layer );
                continue;
            }
            _activeLayerSet.insert( layer );
        }
        for ( SavedGroup& saved : state._groupList )
        {
            Group* pGroup = nullptr;
            for ( Group& group : _groupList )
            {
                pGroup = pGroup == nullptr && group._layers == saved._layers ? &group : pGroup;
            }
            if ( pGroup == nullptr )
            {
                SW_LOG_ERROR_ID( "SceneDataLayers.SaveGroupUnknown", "The save carries a data layer group ('%#' first) this scene does not have - its entities are not restored",
                                 saved._layers.empty() ? string{} : saved._layers[0] );
                continue;
            }
            if ( pGroup->_bBuilt )
            {
                _pScene->unloadCell( pGroup->_objectIDs ); // 복원은 비운 매니저 위다 — 남은 오브젝트가 있으면 세이브의 상태로 갈아 끼운다
                pGroup->_objectIDs.clear();
                pGroup->_bBuilt = SW_FALSE;
                ++_groupSerial;
            }
            _pScene->recordHeldFileIDs( saved._heldNodes );
            pGroup->_heldNodes  = std::move( saved._heldNodes );
            pGroup->_bStateHeld = saved._bStateHeld;
            pGroup->_bFailed    = SW_FALSE;
        }
        rebuildObjectGroupMap();
        _bDirty = SW_TRUE;
        publishActiveLayers();
    }

    void SceneDataLayerSubsystem::applyGroups()
    {
        for ( size_t index = _groupList.size(); index > 0; --index )
        {
            Group& group = _groupList[index - 1];
            if ( group._bBuilt == SW_FALSE || isEveryLayerActive( group._layers ) )
                continue;
            // 다시 켤 때 이 상태로 짓는다 — 내리기 전에 뜬다(런타임 칸까지, 스트리밍 셀과 같다). 문서(`_nodes`)는 저장이 다시 쓰도록 그대로 둔다.
            _pScene->captureNodesForUnload( group._objectIDs, group._heldNodes );
            group._bStateHeld = SW_TRUE;
            for ( const uint64 objectID : group._objectIDs )
            {
                _objectGroups.erase( objectID );
            }
            _pScene->unloadCell( group._objectIDs );
            group._objectIDs.clear();
            group._bBuilt = SW_FALSE;
            ++_groupSerial;
        }
        for ( Group& group : _groupList )
        {
            const bool bStable = group._bBuilt || group._bFailed || isEveryLayerActive( group._layers ) == false;
            if ( bStable )
                continue;
            group._objectIDs.clear();
            if ( _pScene->instantiateLayerNodes( group._bStateHeld ? group._heldNodes : group._nodes, group._objectIDs ) )
            {
                group._bBuilt = SW_TRUE;
                ++_groupSerial;
                for ( const uint64 objectID : group._objectIDs )
                {
                    _objectGroups.set( objectID, static_cast<uint32>( &group - _groupList.data() ) );
                }
                continue;
            }
            // 묶음은 레이어가 하나 이상이다 — `beginScene` 이 레이어 없는 씬 오브젝트를 받지 않고, `restoreState` 는 그 묶음을 뜬 것이다.
            SW_LOG_ERROR_ID( "SceneDataLayers.GroupNotBuilt", "Scene '%#' could not load the entities of a data layer group ('%#' first) - they stay unloaded", _pScene->getName(), group._layers[0] );
            // 반쯤 지은 것을 남기지 않는다.
            _pScene->unloadCell( group._objectIDs );
            group._objectIDs.clear();
            group._bFailed = SW_TRUE;
        }
    }
} // namespace sw

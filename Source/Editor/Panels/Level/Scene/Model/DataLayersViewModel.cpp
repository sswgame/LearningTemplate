#include "pch.h"

#include "Editor/Panels/Level/Scene/Model/DataLayersViewModel.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/Commands/Scene/EditorSceneSettingsCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
#include "Engine/World/Scene/SceneSettings.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw::editor
{
    DataLayersViewModel::DataLayersViewModel()
        : _layerCoveredMap{}
        , _layerObjectCountMap{}
        , _countedRevision{ 0 }
        , _layerHiddenIDs{}
        , _sceneGeneration{ 0 }
    {
    }

    void DataLayersViewModel::gather( DataLayersViewState& outState )
    {
        outState._rows.clear();
        outState._content   = DataLayersContent::NoActiveScene;
        Scene* const pScene = editor::EditorSceneUtil::getActiveScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        const uint64 sceneGeneration = editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getSceneGeneration();
        if ( _sceneGeneration != sceneGeneration )
        {
            _sceneGeneration = sceneGeneration;
            _layerCoveredMap.clear();
            _layerHiddenIDs.clear();
            _countedRevision = 0; // 다른 씬의 번호와 견주지 않는다
        }
        collectRows( *pScene, outState._rows );
        outState._content = outState._rows.empty() ? DataLayersContent::NoLayers : DataLayersContent::Layers;
    }

    void DataLayersViewModel::collectRows( const Scene& scene, vector<DataLayerRow>& outRows )
    {
        outRows.clear();
        const SceneDataLayerSubsystem& layers   = scene.getObjectManager()->getSubsystem<SceneDataLayerSubsystem>();
        const uint64                   revision = scene.getObjectDataLayerRevision();
        if ( _countedRevision != revision )
        {
            scene.countObjectsPerDataLayer( _layerObjectCountMap ); // 레이어마다 씬 전체를 훑지 않고 한 번에 센다
            _countedRevision = revision;
        }
        for ( const SceneDataLayerDef& layer : scene.getSceneSettings()._dataLayers )
        {
            const auto   countIter = _layerObjectCountMap.find( layer._name );
            DataLayerRow row{};
            row._name             = layer._name;
            row._objectCount      = countIter != _layerObjectCountMap.end() ? countIter->second : 0u;
            row._bShown           = layers.isLayerActive( layer._name ) && ContainerUtil::contains( _layerCoveredMap, layer._name ) == false;
            row._bInitiallyActive = layer._bInitiallyActive;
            outRows.push_back( std::move( row ) );
        }
    }

    void DataLayersViewModel::setLayerShown( const string& name, const bool bShown )
    {
        Scene* const pScene = editor::EditorSceneUtil::getActiveScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        SceneDataLayerSubsystem& layers = pScene->getObjectManager()->getSubsystem<SceneDataLayerSubsystem>();
        if ( EditorPlaySessionSubsystem::getUIState().isStopped() == false )
        {
            (void)layers.setLayerActive( name, bShown ); // 선언한 이름만 줄로 그린다
            return;
        }
        GameObjectManager&  manager = *pScene->getObjectManager();
        vector<GameObject*> objects;
        if ( bShown )
        {
            (void)layers.setLayerActive( name, true );
            showLayerObjects( name, manager );
            return;
        }
        if ( ContainerUtil::contains( _layerCoveredMap, name ) )
            return; // 이미 감췄다 — 오브젝트를 다시 모을 까닭이 없다
        vector<uint64> objectIDs;
        pScene->collectObjectsOnDataLayer( name, objectIDs );
        editor::EditorSceneUtil::collectObjectsByID( manager, objectIDs, objects );
        hideLayerObjects( name, objects );
    }

    void DataLayersViewModel::hideLayerObjects( const string& name, const vector<GameObject*>& objects )
    {
        if ( ContainerUtil::contains( _layerCoveredMap, name ) )
            return;
        vector<uint64>&     coveredIDs  = _layerCoveredMap[name];
        vector<GameObject*> pendingList = objects;
        vector<GameObject*> children;
        while ( pendingList.empty() == false )
        {
            GameObject* const pObject = pendingList.back();
            pendingList.pop_back();
            pObject->getChildren( children );
            pendingList.insert( pendingList.end(), children.begin(), children.end() );
            coveredIDs.push_back( pObject->getObjectID() );
            if ( pObject->isRenderHidden() )
                continue; // 눈 토글이나 다른 레이어가 이미 숨겼다. 눈으로 숨긴 것은 레이어를 켜도 되살리지 않는다
            EditorSceneCommands::setHiddenInEditor( pObject, true, EditorHiddenScope::ObjectOnly );
            _layerHiddenIDs.push_back( pObject->getObjectID() );
        }
    }

    void DataLayersViewModel::showLayerObjects( const string& name, GameObjectManager& manager )
    {
        const auto coveredIter = _layerCoveredMap.find( name );
        if ( coveredIter == _layerCoveredMap.end() )
            return;
        const vector<uint64> coveredIDs = std::move( coveredIter->second );
        _layerCoveredMap.erase( coveredIter );
        // 아직 감춘 다른 레이어에도 드는 오브젝트는 그 레이어를 켤 때 보인다. 오브젝트마다 모든 레이어를 훑지 않고 한 번에 모은다.
        unordered_set<uint64> stillCoveredSet;
        for ( const auto& [layerName, otherIDs] : _layerCoveredMap )
        {
            for ( const uint64 otherID : otherIDs )
            {
                stillCoveredSet.insert( otherID );
            }
        }
        unordered_set<uint64> releasedSet;
        for ( const uint64 objectID : coveredIDs )
        {
            if ( stillCoveredSet.count( objectID ) == 0 )
                releasedSet.insert( objectID );
        }
        // 레이어가 숨긴 오브젝트만 되살린다(눈으로 숨긴 것은 `_layerHiddenIDs` 에 없다).
        vector<uint64> restoreIDs;
        VectorUtil::removeIf( _layerHiddenIDs, [&releasedSet, &restoreIDs]( uint64 objectID )
        {
            if ( releasedSet.count( objectID ) == 0 )
                return false;
            restoreIDs.push_back( objectID );
            return true;
        } );
        for ( const uint64 objectID : restoreIDs )
        {
            GameObject* const pObject = manager.findGameObjectByID( objectID );
            if ( pObject != nullptr )
                EditorSceneCommands::setHiddenInEditor( pObject, false, EditorHiddenScope::ObjectOnly );
        }
    }

    void DataLayersViewModel::setLayerInitiallyActive( const string& name, const bool bInitiallyActive )
    {
        Scene* const pScene = editor::EditorSceneUtil::getActiveScene();
        if ( pScene == nullptr )
            return;
        SceneSettings sceneSettings = pScene->getSceneSettings();
        for ( SceneDataLayerDef& layer : sceneSettings._dataLayers )
        {
            if ( layer._name == name )
                layer._bInitiallyActive = bInitiallyActive;
        }
        (void)EditorSceneSettingsCommands::apply( *pScene, sceneSettings, "Set Data Layer On At Load" );
    }
} // namespace sw::editor

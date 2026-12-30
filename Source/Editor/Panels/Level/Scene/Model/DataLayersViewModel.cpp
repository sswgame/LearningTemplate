#include "pch.h"

#include "Editor/Panels/Level/Scene/Model/DataLayersViewModel.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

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
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kDataLayersSceneField{};
        template <>
        constexpr PrivateField<&Scene::_assembly> kDataLayersSceneField<struct SceneAssembly>{};
    } // namespace

    DataLayersViewModel::DataLayersViewModel()
        : _mapLayerCovered{}
        , _mapLayerObjectCount{}
        , _countedRevision{ 0 }
        , _listLayerHiddenID{}
        , _sceneGeneration{ 0 }
    {
    }

    void DataLayersViewModel::gather( State& outState )
    {
        outState._listRow.clear();
        outState._content   = DataLayersContent::NoActiveScene;
        Scene* const pScene = editor::EditorSceneUtil::getActiveScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        const uint64 sceneGeneration = editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getSceneGeneration();
        if ( _sceneGeneration != sceneGeneration )
        {
            _sceneGeneration = sceneGeneration;
            _mapLayerCovered.clear();
            _listLayerHiddenID.clear();
            _countedRevision = 0; // 다른 씬의 번호와 견주지 않는다
        }
        collectRows( *pScene, outState._listRow );
        outState._content = outState._listRow.empty() ? DataLayersContent::NoLayers : DataLayersContent::Layers;
    }

    void DataLayersViewModel::collectRows( const Scene& scene, vector<DataLayerRow>& outListRow )
    {
        outListRow.clear();
        const SceneDataLayerSubsystem&  layers     = scene.getObjectManager()->getSubsystem<SceneDataLayerSubsystem>();
        const GameObjectDataLayerTable& layerTable = kDataLayersSceneField<SceneAssembly>.read( scene )._objectDataLayerTable;
        const uint64                    revision   = layerTable.getRevision();
        if ( _countedRevision != revision )
        {
            // 레이어마다 씬 전체를 훑지 않고 한 번에 센다
            _mapLayerObjectCount.clear();
            for ( const auto& [objectID, listLayer] : layerTable )
            {
                for ( const string& layer : listLayer )
                {
                    ++_mapLayerObjectCount[layer];
                }
            }
            _countedRevision = revision;
        }
        for ( const SceneDataLayerDef& layer : scene.getSceneSettings()._listDataLayer )
        {
            const auto   countIter = _mapLayerObjectCount.find( layer._name );
            DataLayerRow row{};
            row._name             = layer._name;
            row._objectCount      = countIter != _mapLayerObjectCount.end() ? countIter->second : 0u;
            row._bShown           = layers.isLayerActive( layer._name ) && ContainerUtil::contains( _mapLayerCovered, layer._name ) == false;
            row._bInitiallyActive = layer._bInitiallyActive;
            outListRow.push_back( std::move( row ) );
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
        vector<GameObject*> listObject;
        if ( bShown )
        {
            (void)layers.setLayerActive( name, true );
            showLayerObjects( name, manager );
            return;
        }
        if ( ContainerUtil::contains( _mapLayerCovered, name ) )
            return; // 이미 감췄다 — 오브젝트를 다시 모을 까닭이 없다
        vector<uint64> listObjectID;
        for ( const auto& [objectID, listLayer] : kDataLayersSceneField<SceneAssembly>.read( *pScene )._objectDataLayerTable )
        {
            if ( VectorUtil::contains( listLayer, name ) )
                listObjectID.push_back( objectID );
        }
        editor::EditorSceneUtil::collectObjectsByID( manager, listObjectID, listObject );
        hideLayerObjects( name, listObject );
    }

    void DataLayersViewModel::hideLayerObjects( const string& name, const vector<GameObject*>& listObject )
    {
        if ( ContainerUtil::contains( _mapLayerCovered, name ) )
            return;
        vector<uint64>&     listCoveredID = _mapLayerCovered[name];
        vector<GameObject*> listPending   = listObject;
        vector<GameObject*> listChild;
        while ( listPending.empty() == false )
        {
            GameObject* const pObject = listPending.back();
            listPending.pop_back();
            pObject->getChildren( listChild );
            listPending.insert( listPending.end(), listChild.begin(), listChild.end() );
            listCoveredID.push_back( pObject->getObjectID() );
            if ( pObject->isRenderHidden() )
                continue; // 눈 토글이나 다른 레이어가 이미 숨겼다. 눈으로 숨긴 것은 레이어를 켜도 되살리지 않는다
            EditorSceneCommands::setHiddenInEditor( pObject, true, EditorHiddenScope::ObjectOnly );
            _listLayerHiddenID.push_back( pObject->getObjectID() );
        }
    }

    void DataLayersViewModel::showLayerObjects( const string& name, GameObjectManager& manager )
    {
        const auto coveredIter = _mapLayerCovered.find( name );
        if ( coveredIter == _mapLayerCovered.end() )
            return;
        const vector<uint64> listCoveredID = std::move( coveredIter->second );
        _mapLayerCovered.erase( coveredIter );
        // 아직 감춘 다른 레이어에도 드는 오브젝트는 그 레이어를 켤 때 보인다. 오브젝트마다 모든 레이어를 훑지 않고 한 번에 모은다.
        unordered_set<uint64> uniqueStillCovered;
        for ( const auto& [layerName, listOtherID] : _mapLayerCovered )
        {
            for ( const uint64 otherID : listOtherID )
            {
                uniqueStillCovered.insert( otherID );
            }
        }
        unordered_set<uint64> uniqueReleased;
        for ( const uint64 objectID : listCoveredID )
        {
            if ( uniqueStillCovered.count( objectID ) == 0 )
                uniqueReleased.insert( objectID );
        }
        // 레이어가 숨긴 오브젝트만 되살린다(눈으로 숨긴 것은 `_listLayerHiddenID` 에 없다).
        vector<uint64> listRestoreID;
        VectorUtil::removeIf( _listLayerHiddenID, [&uniqueReleased, &listRestoreID]( uint64 objectID )
        {
            if ( uniqueReleased.count( objectID ) == 0 )
                return false;
            listRestoreID.push_back( objectID );
            return true;
        } );
        for ( const uint64 objectID : listRestoreID )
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
        for ( SceneDataLayerDef& layer : sceneSettings._listDataLayer )
        {
            if ( layer._name == name )
                layer._bInitiallyActive = bInitiallyActive;
        }
        (void)EditorSceneSettingsCommands::apply( *pScene, sceneSettings, "Set Data Layer On At Load" );
    }
} // namespace sw::editor

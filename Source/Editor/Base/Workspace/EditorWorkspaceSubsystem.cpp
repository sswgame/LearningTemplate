#include "pch.h"

#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditorUndoHistorySubsystem.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentAssetPathUtil.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 창 제목 끝의 에디터 이름입니다. */
        constexpr const utf8* kEditorName = "SW Editor";
        /** @brief 제목 조각 사이의 구분입니다(UTF-8 em dash). */
        constexpr string_view kEditorWorkspaceSubsystemSeparator = " \xE2\x80\x94 ";
        /** @brief 씬이 없을 때 씬 이름 위치에 쓰는 글입니다. */
        constexpr string_view kNoScene = "(no scene)";
    } // namespace

    span<const utf8* const> EditorWorkspaceSubsystem::getSubsystemDependencies() const
    {
        // 플레이 세션 — 초기화가 이어받는 씬 로드 요청은 정지 중일 때만 편집 씬의 기준이다(`onSceneLoadRequested`). 리로드 너머로 이어진 플레이면 그쪽이 먼저 서 있어야 안다.
        static constexpr const utf8* kArrDependency[] = { EditorSelectionSubsystem::kSubsystemName, EditorPlaySessionSubsystem::kSubsystemName };
        return kArrDependency;
    }

    // ------------------------------------------------------------------------------
    // 생성자
    // ------------------------------------------------------------------------------
    EditorWorkspaceSubsystem::EditorWorkspaceSubsystem( EditorSelectionSubsystem& editorSelection, const UndoBufferLimit& undoLimit )
        : _editorSelection{ editorSelection }
        , _selectedComponentID{ 0 }
        , _observedSceneGeneration{ 0 }
        , _scrollToComponentID{ 0 }
        , _selectedComponentKey{}
        , _focusedAssetPath{}
        , _assetsMoved{}
        , _openPanelRequestQueue{}
        , _sceneFileRequestQueue{}
        , _pendingSceneActionPath{}
        , _copiedComponentXML{}
        , _copiedComponentTypeName{}
        , _sceneDocument{ undoLimit }
        , _requestedSceneBaseline{}
        , _sceneLoadRequestedSubscription{}
        , _prefabApplyWriter{ AssetWriteBaseline::Captured }
        , _arrCameraBookmark{}
        , _uniqueLockedObjectID{}
        , _gizmoOperation{ GizmoOperation::Translate }
        , _pendingSceneAction{ EditorPendingSceneAction::None }
        , _bGizmoLocalSpace{ SW_TRUE }
        , _reservedWorkspace{ 0 }
        , _sceneEditSerial{ 0 }
    {
    }

    // ------------------------------------------------------------------------------
    // 멤버 함수
    // ------------------------------------------------------------------------------
    uint64 EditorWorkspaceSubsystem::getSelectedObjectID() const
    {
        return _editorSelection.getPrimaryObjectID();
    }

    GameObject* EditorWorkspaceSubsystem::getSelectedObject() const
    {
        return _editorSelection.getPrimaryObject();
    }

    string EditorWorkspaceSubsystem::getSelectedObjectName() const
    {
        const GameObject* pSelected = getSelectedObject();
        if ( pSelected != nullptr )
            return string{ pSelected->getName().c_str() };
        return {};
    }

    void EditorWorkspaceSubsystem::clearSelection()
    {
        _editorSelection.clearAll();
        _selectedComponentID = 0;
        _selectedComponentKey.clear();
    }

    bool EditorWorkspaceSubsystem::applySceneGeneration( uint64 generation )
    {
        if ( generation == _observedSceneGeneration )
            return false;
        _observedSceneGeneration = generation;
        clearSelection();
        getSceneDocument().getStack().clear(); // 플레이 중이면 맡긴 편집 씬의 내역 · 저장 지점은 그대로다(`CommandStack::isAtSavePoint`)
        return true;
    }

    void EditorWorkspaceSubsystem::resetToFreshEditor()
    {
        // 씬 세대 · 편집 번호는 활성 씬을 따라가는 값이라 둔다(낮추면 지켜보는 쪽이 바뀜을 놓친다).
        clearSelection();
        clearPendingSceneAction();
        markSceneSaved();
        _scrollToComponentID = 0;
        _focusedAssetPath.clear();
        _copiedComponentXML.clear();
        _copiedComponentTypeName.clear();
        _prefabApplyWriter = AssetWriter{ AssetWriteBaseline::Captured };
        _arrCameraBookmark = array<CameraBookmark, 9>{};
        _uniqueLockedObjectID.clear();
        _gizmoOperation   = GizmoOperation::Translate;
        _bGizmoLocalSpace = SW_TRUE;
        _openPanelRequestQueue.clear();
        _sceneFileRequestQueue.clear();
    }

    void EditorWorkspaceSubsystem::selectGameObject( GameObject* pSelected, SelectionMode mode )
    {
        _editorSelection.selectObject( pSelected, mode );
        _selectedComponentID = 0;
        _selectedComponentKey.clear();
    }

    void EditorWorkspaceSubsystem::selectGameObjects( const vector<GameObject*>& listObject, SelectionMode mode )
    {
        _editorSelection.selectObjects( listObject, mode );
        _selectedComponentID = 0;
        _selectedComponentKey.clear();
    }

    void EditorWorkspaceSubsystem::selectComponent( GameObject* pSelected, Component* pComp )
    {
        _editorSelection.selectObject( pSelected, SelectionMode::Replace );

        if ( pComp != nullptr )
            _selectedComponentID = pComp->getComponentID();
        else
            _selectedComponentID = 0;

        // 씬 파일의 부착 대상과 같은 키(`ComponentStableKey`)다. 소유자가 다른 컴포넌트는 되찾을 수 없으니 비운다.
        const bool bComponentBelongsToObject = pSelected != nullptr && pComp != nullptr && &pComp->getOwner() == pSelected;
        if ( bComponentBelongsToObject )
            _selectedComponentKey = ComponentStableKey::makeKey( pComp );
        else
            _selectedComponentKey.clear();

        _scrollToComponentID = _selectedComponentID;
    }

    SubsystemInitResult EditorWorkspaceSubsystem::initializeSubsystem()
    {
        SceneSubsystem* const pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>(); // 씬 없는 호스트(도구 · 테스트)는 열 씬도 없다
        if ( pSceneManager != nullptr )
        {
            _sceneLoadRequestedSubscription = pSceneManager->onSceneLoadRequested().add( SW_DELEGATE_METHOD( SceneLoadRequestedHandler, &EditorWorkspaceSubsystem::onSceneLoadRequested, this ) );
            // 에디터가 서기 전에 시작한 로드는 읽는 도중일 수 있다. 지금 재는 것이 에디터가 볼 수 있는 가장 이른 내용이다.
            pSceneManager->replayPendingLoadRequests( SW_DELEGATE_METHOD( SceneLoadRequestedHandler, &EditorWorkspaceSubsystem::onSceneLoadRequested, this ) );
        }
        return SubsystemInitResult::Succeeded;
    }

    void EditorWorkspaceSubsystem::onSceneLoadRequested( const string& scenePath, SceneLoadType /*type*/, const TaskFuture<SceneHandle>& /*future*/ )
    {
        if ( EditorPlaySessionSubsystem::isStopped() == false )
            return;
        // 뒤 요청이 앞 요청을 밀어낸다(`SceneSubsystem::loadSceneAsync`) — 마지막 것 하나만 든다.
        const optional<DiskPath> path = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( scenePath );
        if ( path.has_value() )
            _requestedSceneBaseline.emplace( *path );
        else
            _requestedSceneBaseline.reset();
    }

    optional<DiskPath> EditorWorkspaceSubsystem::findActiveSceneFile()
    {
        const Scene* const pScene = editor::EditorSceneUtil::getActiveScene();
        if ( pScene == nullptr || pScene->getSourcePath().empty() )
            return nullopt;
        return editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( pScene->getSourcePath() );
    }

    void EditorWorkspaceSubsystem::captureWrittenScene()
    {
        const optional<DiskPath> path = findActiveSceneFile();
        if ( path.has_value() )
            _sceneDocument.getWriter().captureWritten( *path );
    }

    void EditorWorkspaceSubsystem::acceptOpenedScene()
    {
        const optional<DiskPath> path = findActiveSceneFile();
        if ( path.has_value() == false )
            return; // 빈 새 씬이다 — 도는 로드가 있으면 그 기준은 남긴다
        const bool bRequested = _requestedSceneBaseline.has_value() && _requestedSceneBaseline->getPath().isSamePath( *path );
        if ( bRequested )
            _sceneDocument.getWriter().acceptRead( *_requestedSceneBaseline );
        else
            restoreSceneBaseline( 0 ); // 요청 없이 활성이 된 씬(에디터가 서기 전에 열린 씬)이다
        if ( bRequested )
            _requestedSceneBaseline.reset();
    }

    uint64 EditorWorkspaceSubsystem::getSceneBaselineHash() const
    {
        const optional<DiskPath> path = findActiveSceneFile();
        return path.has_value() ? _sceneDocument.getWriter().getBaselineHash( *path ) : 0;
    }

    void EditorWorkspaceSubsystem::restoreSceneBaseline( uint64 storedHash )
    {
        const optional<DiskPath> path = findActiveSceneFile();
        if ( path.has_value() )
            _sceneDocument.getWriter().acceptRead( storedHash != 0 ? AssetReadBaseline{ *path, storedHash } : AssetReadBaseline{ *path } );
    }

    void EditorWorkspaceSubsystem::refreshSelectionAfterRestore()
    {
        // 오브젝트는 원래 id 로 돌아왔다 — 선택(핸들)은 그대로 맞고, 플레이 중에 생긴 것만 빠진다. 컴포넌트는 다시 만들어져 번호가 바뀌었을 수 있어 씬 파일과 같은 키로 다시 찾는다.
        _editorSelection.pruneInvalid();
        GameObject* const pPrimary = _editorSelection.getPrimaryObject();
        Component* const  pResolved =
            ( pPrimary != nullptr && _selectedComponentKey.empty() == false ) ? ComponentStableKey::findComponent( pPrimary, _selectedComponentKey ) : nullptr;
        _selectedComponentID = pResolved != nullptr ? pResolved->getComponentID() : 0;
        if ( pResolved == nullptr )
            _selectedComponentKey.clear();
    }

    void EditorWorkspaceSubsystem::notifyAssetsMoved( const EditorAssetMoveEvent& event )
    {
        // 옛 id → 새 id 를 한 번 색인하고 받는 쪽마다 찾기만 한다(옮긴 수 × 받는 쪽 칸 수로 훑지 않는다 — 언리얼 리다이렉터 고치기도 옛 경로 → 새 경로 맵이다).
        unordered_map<string, string> mapOldToNew;
        mapOldToNew.reserve( event._listMove.size() );
        for ( const EditorAssetMoveEvent::IDMove& move : event._listMove )
        {
            mapOldToNew.insert_or_assign( move._oldID, move._newID );
        }

        const auto itFocused = mapOldToNew.find( _focusedAssetPath );
        if ( itFocused != mapOldToNew.end() )
            _focusedAssetPath = itFocused->second;
        Scene* const pScene = editor::EditorSceneUtil::getActiveScene();
        if ( pScene != nullptr )
        {
            const auto itScene = mapOldToNew.find( pScene->getSourcePath() );
            if ( itScene != mapOldToNew.end() )
                pScene->setSourcePath( itScene->second ); // 다음 저장(Ctrl+S)이 새 자리에 쓴다 — 옛 자리에 파일을 다시 만들지 않는다
            // 씬이 든 참조(컴포넌트 칸 · 씬 오브젝트 프리팹 · 중첩 부품)를 새 id 로 바꿔 끼운다 — 다시 읽지 않아 되돌리기 · 선택이 그대로이고, 디스크 글은 이미 고쳤으니 dirty 로 만들지 않는다.
            (void)EditorWorkspaceSubsystem::remapSceneAssetPaths( *pScene, mapOldToNew );
            // 옮긴 씬 파일 · 글을 고친 참조 씬의 디스크는 편집기가 바꾼 것이다(미저장 참조 씬은 계획이 거절했다).
            if ( itScene != mapOldToNew.end() || VectorUtil::contains( event._listRewrittenID, pScene->getSourcePath() ) )
                captureWrittenScene();
        }
        // 미리보기 씬(프리팹 · 캐릭터 창)도 같은 참조를 든다 — 옛 경로로 남으면 그 창의 다음 저장이 정체성을 찾지 못해 없는 경로를 적는다.
        SceneSubsystem* const pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
        if ( pSceneManager != nullptr )
        {
            for ( const SceneSubsystem::PreviewEntry& preview : pSceneManager->getPreviewScenes() )
            {
                (void)EditorWorkspaceSubsystem::remapSceneAssetPaths( *preview._scene, mapOldToNew );
            }
        }
        _editorSelection.remapAssets( mapOldToNew ); // 고른 에셋 경로도 글이다 — 옛 id 로 남으면 인스펙터 · 명령이 없는 파일을 가리킨다
        for ( EditorSelectionSubsystem* const pPreviewSelection : editor::EditorFocusUtil::getPreviewSelections() )
        {
            pPreviewSelection->remapAssets( mapOldToNew ); // 미리보기 창의 선택도 같은 글이다(창마다 선택이 따로다)
        }
        _assetsMoved.broadcast( event );
    }

    void EditorWorkspaceSubsystem::setFocusedAssetPath( const utf8* pPath )
    {
        _focusedAssetPath = ( pPath != nullptr ) ? pPath : "";
        if ( StringUtil::isNullOrEmpty( pPath ) == false )
            _editorSelection.selectAsset( pPath, SelectionMode::Replace );
    }

    void EditorWorkspaceSubsystem::requestOpenPanelByID( string_view panelID )
    {
        _openPanelRequestQueue.push( EditorPanelOpenRequest{ string{ panelID }, EditorAssetType{} } );
    }

    void EditorWorkspaceSubsystem::requestFloatPanelByID( string_view panelID )
    {
        _openPanelRequestQueue.push( EditorPanelOpenRequest{ string{ panelID }, EditorAssetType{}, true } );
    }

    void EditorWorkspaceSubsystem::requestOpenDocumentPanel( const EditorAssetType& type )
    {
        _openPanelRequestQueue.push( EditorPanelOpenRequest{ string{}, type } );
    }

    void EditorWorkspaceSubsystem::requestOpenPanelForDocument( string_view assetPath )
    {
        _openPanelRequestQueue.push( EditorPanelOpenRequest{ string{}, EditorAssetType{}, SW_FALSE, string{ assetPath } } );
    }

    bool EditorWorkspaceSubsystem::takeOpenPanelRequests( vector<EditorPanelOpenRequest>& outListRequest )
    {
        return _openPanelRequestQueue.takeAll( outListRequest );
    }

    void EditorWorkspaceSubsystem::requestLoadScene( string_view path )
    {
        _sceneFileRequestQueue.push( SceneFileRequest{ string{ path }, EditorSceneFileRequestType::Open } );
    }

    void EditorWorkspaceSubsystem::requestSaveSceneAs( string_view absPath )
    {
        _sceneFileRequestQueue.push( SceneFileRequest{ string{ absPath }, EditorSceneFileRequestType::SaveAs } );
    }

    void EditorWorkspaceSubsystem::requestUnsavedSceneChoice( EditorUnsavedChoice choice )
    {
        _sceneFileRequestQueue.push( SceneFileRequest{ string{}, EditorSceneFileRequestType::UnsavedChoice, choice } );
    }

    bool EditorWorkspaceSubsystem::takeSceneFileRequests( vector<SceneFileRequest>& outListRequest )
    {
        return _sceneFileRequestQueue.takeAll( outListRequest );
    }

    void EditorWorkspaceSubsystem::setPendingSceneAction( EditorPendingSceneAction action, string_view loadPath )
    {
        _pendingSceneAction     = action;
        _pendingSceneActionPath = string{ loadPath };
    }

    void EditorWorkspaceSubsystem::clearPendingSceneAction()
    {
        _pendingSceneAction = EditorPendingSceneAction::None;
        _pendingSceneActionPath.clear();
    }

    void EditorWorkspaceSubsystem::setPlacedPrefabPath( const GameObject& object, string_view prefabPath, uint64 sourceHash, string_view loadedOverrideXML )
    {
        Scene* pScene = editor::EditorSceneUtil::findSceneOf( object.getMutableManager() );
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ID( "EditorWorkspaceSubsystem.PrefabPathNotRecorded", "Prefab path of '%#' is not recorded: its scene is neither the active scene nor an open preview scene", object.getName().c_str() );
            return;
        }
        pScene->setGameObjectPrefab( object.getObjectID(), Scene::PlacedPrefab{ string{ prefabPath }, sourceHash, string{ loadedOverrideXML } } );
    }

    string_view EditorWorkspaceSubsystem::getPlacedPrefabPath( const GameObject& object ) const
    {
        const Scene* pScene = editor::EditorSceneUtil::findSceneOf( object.getMutableManager() );
        if ( pScene == nullptr )
            return {};
        return pScene->getGameObjectPrefabPath( object.getObjectID() );
    }

    string_view EditorWorkspaceSubsystem::getPlacedPrefabOverrideXML( const GameObject& object ) const
    {
        const Scene*                     pScene  = editor::EditorSceneUtil::findSceneOf( object.getMutableManager() );
        const Scene::PlacedPrefab* const pPlaced = pScene != nullptr ? pScene->findGameObjectPrefab( object.getObjectID() ) : nullptr;
        return pPlaced != nullptr ? string_view{ pPlaced->_loadedOverrideXML } : string_view{};
    }

    string_view EditorWorkspaceSubsystem::findPrefabPath( const GameObject* pObject ) const
    {
        if ( pObject == nullptr )
            return {};
        if ( isNestedPrefabPart( pObject ) )
            return pObject->getMutableManager()->getSubsystem<PrefabInstanceRegistrySubsystem>().findNestedPart( pObject->getObjectID() )->_prefabPath; // 붙은 부품이면 기록이 있다
        return getPlacedPrefabPath( *pObject );
    }

    bool EditorWorkspaceSubsystem::isNestedPrefabPart( const GameObject* pObject ) const
    {
        GameObjectManager* pManager = pObject != nullptr ? pObject->getMutableManager() : nullptr;
        return pManager != nullptr && pManager->getSubsystem<PrefabInstanceRegistrySubsystem>().isAttachedNestedPart( pObject );
    }

    uint64 EditorWorkspaceSubsystem::findPrefabSourceHash( const GameObject& object )
    {
        GameObjectManager* const pManager = object.getMutableManager();
        if ( pManager == nullptr )
            return 0;
        const PrefabInstanceRegistrySubsystem& prefabs = pManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
        if ( prefabs.isAttachedNestedPart( &object ) )
            return prefabs.findNestedPart( object.getObjectID() )->_sourceHash; // 붙은 부품이면 기록이 있다
        const Scene* const               pScene  = editor::EditorSceneUtil::findSceneOf( pManager );
        const Scene::PlacedPrefab* const pPlaced = pScene != nullptr ? pScene->findGameObjectPrefab( object.getObjectID() ) : nullptr;
        return pPlaced != nullptr ? pPlaced->_sourceHash : 0;
    }

    void EditorWorkspaceSubsystem::setPrefabSourceHash( const GameObject& object, uint64 sourceHash )
    {
        GameObjectManager* const pManager = object.getMutableManager();
        if ( pManager == nullptr )
            return;
        const uint64                     objectID = object.getObjectID();
        PrefabInstanceRegistrySubsystem& prefabs  = pManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
        if ( prefabs.isAttachedNestedPart( &object ) )
        {
            PrefabNestedPart part = *prefabs.findNestedPart( objectID ); // 붙은 부품이면 기록이 있다
            part._sourceHash      = sourceHash;
            prefabs.restoreNestedPart( objectID, part ); // 기록 순서를 지킨다
            return;
        }
        Scene* const                     pScene  = editor::EditorSceneUtil::findSceneOf( pManager );
        const Scene::PlacedPrefab* const pPlaced = pScene != nullptr ? pScene->findGameObjectPrefab( objectID ) : nullptr;
        if ( pPlaced != nullptr )
        {
            Scene::PlacedPrefab placed = *pPlaced;
            placed._sourceHash         = sourceHash;
            pScene->setGameObjectPrefab( objectID, std::move( placed ) );
        }
    }

    void EditorWorkspaceSubsystem::setCameraBookmark( uint32 slot, const CameraBookmark& bookmark )
    {
        if ( slot < _arrCameraBookmark.size() )
        {
            _arrCameraBookmark[slot]         = bookmark;
            _arrCameraBookmark[slot]._bValid = true;
        }
    }

    const CameraBookmark* EditorWorkspaceSubsystem::getCameraBookmark( uint32 slot ) const
    {
        if ( slot < _arrCameraBookmark.size() && _arrCameraBookmark[slot]._bValid == true )
            return &_arrCameraBookmark[slot];
        return nullptr;
    }

    void EditorWorkspaceSubsystem::copyComponent( const Component* pComp )
    {
        if ( pComp == nullptr || pComp->getTypeInfo() == nullptr )
            return;

        _copiedComponentTypeName = pComp->getTypeName().c_str();
        _copiedComponentXML      = XMLSerializer::serialize( pComp, *pComp->getTypeInfo() );
    }

    bool EditorWorkspaceSubsystem::hasCopiedComponent() const
    {
        return _copiedComponentXML.empty() == false;
    }

    bool EditorWorkspaceSubsystem::isObjectLocked( uint64 objectID ) const
    {
        return ContainerUtil::contains( _uniqueLockedObjectID, objectID );
    }

    void EditorWorkspaceSubsystem::setObjectLocked( uint64 objectID, bool bLocked )
    {
        if ( bLocked )
            _uniqueLockedObjectID.insert( objectID );
        else
            _uniqueLockedObjectID.erase( objectID );
    }

    void EditorWorkspaceSubsystem::notifySceneEdited()
    {
        if ( EditorPlaySessionSubsystem::isSceneEditLocked() )
        {
            SW_LOG_ERROR_ID( "EditorWorkspaceSubsystem.SceneEditedWhileScene", "The scene was edited while scene edits are held (a light probe bake) - the edit path did not ask EditorPlaySessionSubsystem::allowsSceneEdits" );
            EditorPlaySessionSubsystem::recordSceneEditWhileHeld();
        }
        ++_sceneEditSerial;
    }

    void EditorWorkspaceSubsystem::markSceneUnsaved()
    {
        notifySceneEdited();
        _sceneDocument.markUnsaved();
    }

    uint32 EditorWorkspaceSubsystem::remapComponentAssetPaths( Component& component, const unordered_map<string, string>& mapOldToNew, vector<hashed_string>& outListChanged )
    {
        if ( mapOldToNew.empty() )
            return 0;
        uint32 changedCount{ 0 };
        // 순회는 핫 리로드 · 프리로드와 같은 도우미 하나다 — 상속 칸 · 시퀀스 원소 · 중첩 구조체 안의 경로까지 내려간다.
        ComponentAssetPathUtil::forEachAssetPath( component, SW_DELEGATE_LAMBDA( ComponentAssetPathUtil::Visitor, [&mapOldToNew, &outListChanged, &changedCount]( const ComponentAssetPathUtil::Value& value )
        {
            const string_view path = value.getPath();
            const auto        it   = path.empty() ? mapOldToNew.end() : ContainerUtil::find( mapOldToNew, path );
            if ( it == mapOldToNew.end() || value.assign( it->second ) == false )
                return;
            ++changedCount;
            VectorUtil::addUnique( outListChanged, value._pTopProperty->_name ); // 알림은 맨 위 칸 하나에 한 번
        } ) );
        return changedCount;
    }

    uint32 EditorWorkspaceSubsystem::remapSceneAssetPaths( Scene& scene, const unordered_map<string, string>& mapOldToNew )
    {
        GameObjectManager* const pObjects = scene.getObjectManager();
        if ( pObjects == nullptr || mapOldToNew.empty() )
            return 0;
        PrefabInstanceRegistrySubsystem& prefabs      = pObjects->getSubsystem<PrefabInstanceRegistrySubsystem>();
        uint32                           changedCount = scene.remapAssetPaths( mapOldToNew ); // 조립 기록(부모 씬 · 인스턴스 씬 · 씬 오브젝트 프리팹) — 다음 저장이 새 id 를 쓴다
        pObjects->forEachGameObject( DevSceneIterationAccess::getKey(), [&mapOldToNew, &prefabs, &changedCount]( GameObject* pObject )
        {
            const uint64                  objectID = pObject->getObjectID();
            const PrefabNestedPart* const pPart    = prefabs.findNestedPart( objectID );
            const auto                    itPart   = pPart != nullptr ? mapOldToNew.find( pPart->_prefabPath ) : mapOldToNew.end();
            if ( pPart != nullptr && itPart != mapOldToNew.end() )
            {
                PrefabNestedPart part = *pPart;
                part._prefabPath      = itPart->second;
                prefabs.restoreNestedPart( objectID, part ); // 기록 순서를 지킨다(새로 등록하면 부품 순서가 바뀐다)
                ++changedCount;
            }
            for ( Component* pComponent : pObject->getComponents() )
            {
                if ( pComponent == nullptr || pComponent->isPendingDestroy() )
                    continue;
                vector<hashed_string> listChanged;
                changedCount += remapComponentAssetPaths( *pComponent, mapOldToNew, listChanged );
                for ( const hashed_string& propertyName : listChanged )
                {
                    pComponent->onPropertyChanged( PropertyName::fromData( propertyName ) ); // 자원을 새 id 로 다시 잡는다(인스펙터 편집과 같은 알림)
                }
            }
        } );
        return changedCount;
    }

    string EditorWorkspaceSubsystem::makeWindowTitle( string_view gameName, string_view scenePath, bool bDirty, const utf8* pPlayState )
    {
        // 경로의 마지막 조각(`/` · `\` 뒤)에서 씬 접미사를 제거한다.
        string_view       sceneName = PathUtil::getFileNamePart( scenePath );
        const string_view stem      = SceneDocument::kAssetType.findStem( sceneName, { AssetSuffixRole::CookSource } );
        if ( stem.empty() == false )
            sceneName = stem;

        string title;
        title.append( gameName );
        title.append( kEditorWorkspaceSubsystemSeparator );
        if ( sceneName.empty() )
            title.append( kNoScene );
        else
            title.append( sceneName );
        if ( bDirty )
            title.append( "*" );
        title.append( kEditorWorkspaceSubsystemSeparator );
        title.append( kEditorName );
        if ( StringUtil::isNullOrEmpty( pPlayState ) == false )
        {
            title.append( " (" );
            title.append( pPlayState );
            title.append( ")" );
        }
        return title;
    }

    bool EditorWorkspaceSubsystem::isDirtyWindowTitle( string_view title )
    {
        // `*` 는 씬 이름 바로 뒤, 에디터 이름 앞의 구분 앞에만 붙는다.
        string marker{ "*" };
        marker.append( kEditorWorkspaceSubsystemSeparator );
        marker.append( kEditorName );
        return title.find( string_view{ marker } ) != string_view::npos;
    }

    SW_EDITOR_SUBSYSTEM( EditorWorkspaceSubsystem, []( SubsystemCollection& scope )
    {
        // 도구 기본값은 셸이 서브시스템보다 먼저 이 범위에 건다 — 아직 활성 범위가 아니라 `editor::EditorSubsystem::getSubsystem` 으로는 찾지 못한다.
        EditorSelectionSubsystem&   selection   = EditorSubsystemRegistration::getOrCreate<EditorSelectionSubsystem>( scope );
        EditorWorkspaceSubsystem&   workspace   = scope.emplaceSubsystem<EditorWorkspaceSubsystem>( selection, EditorUndoHistorySubsystem::makeConfiguredLimit( scope.get<EditorToolDefaults>() ) );
        [[maybe_unused]] const bool bStackBound = scope.exposeMember( workspace, workspace.getSceneDocument().getStack() ); // `findSubsystem<CommandStack>()` 이 찾는다 — 주인과 함께 지워진다
        SW_ASSERT( bStackBound );
    } );
} // namespace sw::editor

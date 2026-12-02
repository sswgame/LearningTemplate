#include "pch.h"

#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/EditorSceneIterationAccess.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"

#include "Engine/Content/AssetPaths.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/ComponentAssetPathUtil.h"
#include "Engine/Object/Component/ComponentStableKey.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/Reflection/PropertyInfo.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Renderer/Frame/FrameRenderer.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"

namespace sw::editor
{
    namespace
    {
        struct EditorWorkspaceInternal
        {
            /** @brief 창 제목 끝의 에디터 이름입니다. */
            static constexpr const utf8* kEditorName = "SW Editor";
            /** @brief 씬 파일 접미사입니다. 제목에는 이것을 제거한 이름을 씁니다. */
            static constexpr const utf8* kSceneSuffix = ".scene.xml";
            /** @brief 제목 조각 사이의 구분입니다(UTF-8 em dash). */
            static constexpr string_view kSeparator = " \xE2\x80\x94 ";
            /** @brief 씬이 없을 때 씬 이름 위치에 쓰는 글입니다. */
            static constexpr string_view kNoScene = "(no scene)";
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    span<const utf8* const> EditorWorkspaceSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { EditorSelectionSubsystem::kSubsystemName };
        return kArrDependency;
    }

    // ------------------------------------------------------------------------------
    // 생성자
    // ------------------------------------------------------------------------------
    EditorWorkspaceSubsystem::EditorWorkspaceSubsystem( EditorSelectionSubsystem* pEditorSelection, const UndoBufferLimit& undoLimit )
        : _pEditorSelection{ pEditorSelection }
        , _selectedComponentID{ 0 }
        , _observedSceneGeneration{ 0 }
        , _scrollToComponentID{ 0 }
        , _selectedComponentKey{}
        , _focusedAssetPath{}
        , _assetsMoved{}
        , _pendingOpenPanel{}
        , _listSceneFileRequest{}
        , _pendingSceneActionPath{}
        , _copiedComponentXML{}
        , _copiedComponentTypeName{}
        , _pendingSceneMutex{}
        , _sceneDocument{ undoLimit }
        , _arrCameraBookmark{}
        , _uniqueLockedObjectID{}
        , _gizmoOperation{ GizmoOperation::Translate }
        , _pendingSceneAction{ EditorPendingSceneAction::None }
        , _sceneEditSerial{ 0 }
        , _bGizmoLocalSpace{ SW_TRUE }
        , _reservedWorkspace{ 0 }
    {
    }

    // ------------------------------------------------------------------------------
    // 멤버 함수
    // ------------------------------------------------------------------------------
    uint64 EditorWorkspaceSubsystem::getSelectedObjectID() const
    {
        if ( _pEditorSelection != nullptr )
            return _pEditorSelection->getPrimaryObjectID();
        return 0;
    }

    GameObject* EditorWorkspaceSubsystem::getSelectedObject() const
    {
        if ( _pEditorSelection != nullptr )
            return _pEditorSelection->getPrimaryObject();
        return nullptr;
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
        if ( _pEditorSelection != nullptr )
            _pEditorSelection->clearAll();
        _selectedComponentID = 0;
        _selectedComponentKey.clear();
    }

    void EditorWorkspaceSubsystem::resetToFreshEditor()
    {
        // 씬 세대 · 편집 번호는 활성 씬을 따라가는 값이라 둔다(낮추면 지켜보는 쪽이 바뀜을 놓친다).
        clearSelection();
        clearPendingSceneAction();
        markSceneSaved();
        _scrollToComponentID = 0;
        _focusedAssetPath.clear();
        _pendingOpenPanel = EditorPanelOpenRequest{};
        _copiedComponentXML.clear();
        _copiedComponentTypeName.clear();
        _arrCameraBookmark = array<CameraBookmark, 9>{};
        _uniqueLockedObjectID.clear();
        _gizmoOperation   = GizmoOperation::Translate;
        _bGizmoLocalSpace = SW_TRUE;
        // 씬 뷰 보기 모드는 렌더러가 원본이라 패널을 새로 만들어도 남는다 — viewmodes 가 둔 Normals 를 다음 단계가 찍었다. 새 렌더러의 값(Lit)으로 둔다.
        if ( FrameRenderer* const pRenderer = editor::findSubsystem<FrameRenderer>() ) // 선택: 렌더러 없는 테스트 호스트에는 없다
            pRenderer->setSceneViewMode( RenderViewMode::Lit );
        ScopedLock<mutex> lock{ _pendingSceneMutex };
        _listSceneFileRequest.clear();
    }

    void EditorWorkspaceSubsystem::selectGameObject( GameObject* pSelected, SelectionMode mode )
    {
        if ( _pEditorSelection != nullptr )
            _pEditorSelection->selectObject( pSelected, mode );
        _selectedComponentID = 0;
        _selectedComponentKey.clear();
    }

    void EditorWorkspaceSubsystem::selectGameObjects( const vector<GameObject*>& listObject, SelectionMode mode )
    {
        if ( _pEditorSelection != nullptr )
            _pEditorSelection->selectObjects( listObject, mode );
        _selectedComponentID = 0;
        _selectedComponentKey.clear();
    }

    void EditorWorkspaceSubsystem::selectComponent( GameObject* pSelected, Component* pComp )
    {
        if ( _pEditorSelection != nullptr )
            _pEditorSelection->selectObject( pSelected, SelectionMode::Replace );

        if ( pComp != nullptr )
            _selectedComponentID = pComp->getComponentID();
        else
            _selectedComponentID = 0;

        // 씬 파일의 부착 대상과 같은 키(`ComponentStableKey`)다. 소유자가 다른 컴포넌트는 되찾을 수 없으니 비운다.
        const bool bComponentBelongsToObject = pSelected != nullptr && pComp != nullptr && pComp->getOwner() == pSelected;
        if ( bComponentBelongsToObject )
            _selectedComponentKey = ComponentStableKey::makeKey( pComp );
        else
            _selectedComponentKey.clear();

        _scrollToComponentID = _selectedComponentID;
    }

    void EditorWorkspaceSubsystem::captureSceneDiskBaseline()
    {
        const Scene* const pScene = editor::getActiveScene();
        if ( pScene == nullptr || pScene->getSourcePath().empty() )
            return;
        const optional<DiskPath> path = editor::getSubsystem<AssetPaths>().toDiskPath( pScene->getSourcePath() );
        if ( path.has_value() )
            _sceneDocument.getWriter().capture( *path );
    }

    void EditorWorkspaceSubsystem::refreshSelectionAfterRestore()
    {
        if ( _pEditorSelection == nullptr )
            return;
        // 오브젝트는 원래 id 로 돌아왔다 — 선택(핸들)은 그대로 맞고, 플레이 중에 생긴 것만 빠진다. 컴포넌트는 다시 만들어져 번호가 바뀌었을 수 있어 씬 파일과 같은 키로 다시 찾는다.
        _pEditorSelection->pruneInvalid();
        GameObject* const pPrimary = _pEditorSelection->getPrimaryObject();
        Component* const  pResolved =
            ( pPrimary != nullptr && _selectedComponentKey.empty() == false ) ? ComponentStableKey::findComponent( pPrimary, _selectedComponentKey ) : nullptr;
        _selectedComponentID = pResolved != nullptr ? pResolved->getComponentID() : 0;
        if ( pResolved == nullptr )
            _selectedComponentKey.clear();
    }

    void EditorWorkspaceSubsystem::notifyAssetsMoved( const EditorAssetMoveEvent& event )
    {
        const vector<string>& listOldID = event._listOldID;
        const vector<string>& listNewID = event._listNewID;
        SW_ASSERT( listOldID.size() == listNewID.size() );
        // 옛 id → 새 id 를 한 번 색인하고 받는 쪽마다 찾기만 한다(옮긴 수 × 받는 쪽 칸 수로 훑지 않는다 — 언리얼 리다이렉터 고치기도 옛 경로 → 새 경로 맵이다).
        unordered_map<string, string> mapOldToNew;
        mapOldToNew.reserve( listOldID.size() );
        for ( size_t index = 0; index < listOldID.size(); ++index )
        {
            mapOldToNew.insert_or_assign( listOldID[index], listNewID[index] );
        }

        const auto itFocused = mapOldToNew.find( _focusedAssetPath );
        if ( itFocused != mapOldToNew.end() )
            _focusedAssetPath = itFocused->second;
        Scene* const pScene = editor::getActiveScene();
        if ( pScene != nullptr )
        {
            const auto itScene = mapOldToNew.find( pScene->getSourcePath() );
            if ( itScene != mapOldToNew.end() )
                pScene->setSourcePath( itScene->second ); // 다음 저장(Ctrl+S)이 새 자리에 쓴다 — 옛 자리에 파일을 다시 만들지 않는다
            // 씬이 든 참조(컴포넌트 칸 · 씬 오브젝트 프리팹 · 중첩 부품)를 새 id 로 바꿔 끼운다 — 다시 읽지 않아 되돌리기 · 선택이 그대로이고, 디스크 글은 이미 고쳤으니 dirty 로 만들지 않는다.
            (void)EditorWorkspaceSubsystem::remapSceneAssetPaths( *pScene, mapOldToNew );
            // 옮긴 씬 파일 · 글을 고친 참조 씬의 디스크는 편집기가 바꾼 것이다(미저장 참조 씬은 계획이 거절했다).
            if ( itScene != mapOldToNew.end() || VectorUtil::contains( event._listRewrittenID, pScene->getSourcePath() ) )
                captureSceneDiskBaseline();
        }
        // 미리보기 씬(프리팹 · 캐릭터 창)도 같은 참조를 든다 — 옛 경로로 남으면 그 창의 다음 저장이 정체성을 찾지 못해 없는 경로를 적는다.
        SceneSubsystem* const pSceneManager = editor::findSubsystem<SceneSubsystem>();
        if ( pSceneManager != nullptr )
        {
            for ( const PreviewSceneEntry& preview : pSceneManager->getPreviewScenes() )
            {
                (void)EditorWorkspaceSubsystem::remapSceneAssetPaths( *preview._scene, mapOldToNew );
            }
        }
        if ( _pEditorSelection != nullptr )
            _pEditorSelection->remapAssets( mapOldToNew ); // 고른 에셋 경로도 글이다 — 옛 id 로 남으면 인스펙터 · 명령이 없는 파일을 가리킨다
        for ( EditorSelectionSubsystem* const pPreviewSelection : editor::getPreviewSelections() )
        {
            pPreviewSelection->remapAssets( mapOldToNew ); // 미리보기 창의 선택도 같은 글이다(창마다 선택이 따로다)
        }
        _assetsMoved.broadcast( event );
    }

    void EditorWorkspaceSubsystem::setFocusedAssetPath( const utf8* pPath )
    {
        _focusedAssetPath = ( pPath != nullptr ) ? pPath : "";
        if ( StringUtil::isNullOrEmpty( pPath ) == false )
        {
            if ( _pEditorSelection != nullptr )
                _pEditorSelection->selectAsset( pPath, SelectionMode::Replace );
        }
    }

    void EditorWorkspaceSubsystem::requestOpenPanelByID( string_view panelID )
    {
        _pendingOpenPanel = EditorPanelOpenRequest{ string{ panelID }, EditorAssetType{} };
    }

    void EditorWorkspaceSubsystem::requestFloatPanelByID( string_view panelID )
    {
        _pendingOpenPanel = EditorPanelOpenRequest{ string{ panelID }, EditorAssetType{}, true };
    }

    void EditorWorkspaceSubsystem::requestOpenDocumentPanel( const EditorAssetType& kind )
    {
        _pendingOpenPanel = EditorPanelOpenRequest{ string{}, kind };
    }

    bool EditorWorkspaceSubsystem::consumeOpenPanel( EditorPanelOpenRequest& outRequest )
    {
        if ( _pendingOpenPanel._panelID.empty() && _pendingOpenPanel._documentKind.isUnknown() )
            return false;
        outRequest        = std::move( _pendingOpenPanel );
        _pendingOpenPanel = EditorPanelOpenRequest{};
        return true;
    }

    void EditorWorkspaceSubsystem::requestLoadScene( string_view path )
    {
        ScopedLock<mutex> lock{ _pendingSceneMutex };
        _listSceneFileRequest.push_back( EditorSceneFileRequest{ EditorSceneFileRequestKind::Open, string{ path } } );
    }

    void EditorWorkspaceSubsystem::requestSaveSceneAs( string_view absPath )
    {
        ScopedLock<mutex> lock{ _pendingSceneMutex };
        _listSceneFileRequest.push_back( EditorSceneFileRequest{ EditorSceneFileRequestKind::SaveAs, string{ absPath } } );
    }

    void EditorWorkspaceSubsystem::requestUnsavedSceneChoice( EditorUnsavedChoice choice )
    {
        ScopedLock<mutex> lock{ _pendingSceneMutex };
        _listSceneFileRequest.push_back( EditorSceneFileRequest{ EditorSceneFileRequestKind::UnsavedChoice, string{}, choice } );
    }

    bool EditorWorkspaceSubsystem::takeSceneFileRequests( vector<EditorSceneFileRequest>& outListRequest )
    {
        outListRequest.clear();
        ScopedLock<mutex> lock{ _pendingSceneMutex };
        if ( _listSceneFileRequest.empty() )
            return false;
        outListRequest.swap( _listSceneFileRequest );
        return true;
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

    void EditorWorkspaceSubsystem::setPlacedPrefabPath( const GameObject& object, string_view prefabPath )
    {
        Scene* pScene = editor::findSceneOf( object.getMutableManager() );
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ID( "EditorWorkspaceSubsystem.PrefabPathNotRecorded", "Prefab path of '%#' is not recorded: its scene is neither the active scene nor an open preview scene", object.getName().c_str() );
            return;
        }
        pScene->setSceneObjectPrefabPath( object.getObjectID(), prefabPath );
    }

    string_view EditorWorkspaceSubsystem::getPlacedPrefabPath( const GameObject& object ) const
    {
        const Scene* pScene = editor::findSceneOf( object.getMutableManager() );
        if ( pScene == nullptr )
            return {};
        return pScene->getSceneObjectPrefabPath( object.getObjectID() );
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

    bool EditorWorkspaceSubsystem::hasCameraBookmark( uint32 slot ) const
    {
        return slot < _arrCameraBookmark.size() && _arrCameraBookmark[slot]._bValid == true;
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
        if ( EditorPlaySessionSubsystem::isSceneEditHeld() )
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
        ComponentAssetPathUtil::forEachAssetPath( component, SW_DELEGATE_LAMBDA( AssetPathVisitor, [&mapOldToNew, &outListChanged, &changedCount]( const AssetPathValue& value )
        {
            const string_view path = value.getPath();
            const auto        it   = path.empty() ? mapOldToNew.end() : mapOldToNew.find( string{ path } );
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
        pObjects->forEachGameObject( editor::EditorSceneIterationAccess::getKey(), [&mapOldToNew, &prefabs, &changedCount]( GameObject* pObject )
        {
            const uint64                  objectID = pObject->getObjectID();
            const PrefabNestedPart* const pPart    = prefabs.findNestedPart( objectID );
            const auto                    itPart   = pPart != nullptr ? mapOldToNew.find( pPart->_prefabPath ) : mapOldToNew.end();
            if ( itPart != mapOldToNew.end() )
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
                    pComponent->onPropertyChanged( propertyName ); // 자원을 새 id 로 다시 잡는다(인스펙터 편집과 같은 알림)
                }
            }
        } );
        return changedCount;
    }

    string EditorWorkspaceSubsystem::makeWindowTitle( string_view gameName, string_view scenePath, bool bDirty, const utf8* pPlayState )
    {
        // 경로의 마지막 조각(`/` · `\` 뒤)에서 씬 접미사를 제거한다.
        string_view sceneName = PathText::getFileNamePart( scenePath );
        if ( StringUtil::endsWith( sceneName, EditorWorkspaceInternal::kSceneSuffix, TextCase::IgnoreCase ) )
            sceneName = sceneName.substr( 0, sceneName.size() - string_view{ EditorWorkspaceInternal::kSceneSuffix }.size() );

        string title;
        title.append( gameName );
        title.append( EditorWorkspaceInternal::kSeparator );
        if ( sceneName.empty() )
            title.append( EditorWorkspaceInternal::kNoScene );
        else
            title.append( sceneName );
        if ( bDirty )
            title.append( "*" );
        title.append( EditorWorkspaceInternal::kSeparator );
        title.append( EditorWorkspaceInternal::kEditorName );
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
        marker.append( EditorWorkspaceInternal::kSeparator );
        marker.append( EditorWorkspaceInternal::kEditorName );
        return title.find( string_view{ marker } ) != string_view::npos;
    }
} // namespace sw::editor

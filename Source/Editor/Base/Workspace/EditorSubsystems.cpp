#include "pch.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/IEditorPanelSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw::editor
{
    /**
     * @class EditorFocusSubsystem
     * @brief 에디터가 지금 겨누는 대상(초점 Undo 스택 · 초점 선택)과 미리보기 씬의 선택 목록입니다 — `EditorFocusUtil::getFocusedCommandStack` · `EditorFocusUtil::getFocusedSelection` · `EditorFocusUtil::registerPreviewSelection` 의 상태.
     * @details 에디터 서브시스템이라 컨텍스트와 함께 생기고 사라진다(정적 칸에 두지 않는다 — 범위마다 새로 선다). 이 파일의 함수만 찾으므로 헤더를 두지 않는다.
     *          미리보기 패널이 포커스를 얻으면 자기 스택 · 선택을 걸고 잃으면 푼다. 빌린 포인터만 든다. 에디터 UI 스레드에서만 쓴다.
     */
    class EditorFocusSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EditorFocusSubsystem", MemoryTag::Editor );

        string                            _focusedPanelID;               ///< 앞 포커스 패널의 등록 id(Ctrl+Z 를 그 패널의 지금 스택으로 보낸다). 비면 메인 스택
        EditorSelectionSubsystem*         _pFocusedSelection{ nullptr }; ///< 겨누는 미리보기 선택(목록에 오른 것만 — 그 구독이 풀리면 비운다). nullptr 이면 메인 선택
        vector<EditorSelectionSubsystem*> _listPreviewSelection;         ///< 미리보기 씬에 묶인 선택(빌림 — 구독이 사는 동안만 오른다)
        vector<EditorPanelCommandStack>   _listPanelStackScratch;        ///< `getFocusedCommandStack` 이 부를 때마다 다시 채우는 버퍼(프레임마다 불린다). 부르는 동안만 유효하다
        /** @brief 미리보기 선택의 등록을 구독으로 내준다. 구독이 풀리면 `releasePreviewSelection` 이 목록 · 대상에서 뺀다. 소멸이 남은 구독을 무효로 만든다. */
        Subscription::Target<EditorSelectionSubsystem> _previewSubscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<EditorSelectionSubsystem>::ReleaseFunction, &EditorFocusSubsystem::releasePreviewSelection, this ) };
        /** @brief 겨누는 대상을 메인으로 돌립니다. 미리보기 선택 목록은 그 창의 구독이 풀릴 때 빠진다. */
        void resetToFreshEditor() override
        {
            _focusedPanelID.clear();
            _pFocusedSelection = nullptr;
        }

        /** @brief 미리보기 선택 @p pSelection 의 등록이 풀렸습니다. 목록에서 빼고, 대상 선택이었으면 메인으로 돌린다. */
        void releasePreviewSelection( EditorSelectionSubsystem* pSelection )
        {
            VectorUtil::removeValue( _listPreviewSelection, pSelection );
            if ( _pFocusedSelection == pSelection )
                _pFocusedSelection = nullptr;
        }
    };

    namespace
    {
        const ISubsystemLocator* s_pHostSubsystems{ nullptr }; ///< App 이 넘긴 호스트 서브시스템 범위
    } // namespace

    void EditorSubsystem::linkEditorSubsystems( const ISubsystemLocator& hostServices )
    {
        s_pHostSubsystems = &hostServices;
    }

    void EditorSubsystem::unlinkEditorSubsystems()
    {
        s_pHostSubsystems = nullptr;
    }

    const ISubsystemLocator* EditorSubsystem::findHostSubsystems()
    {
        return s_pHostSubsystems;
    }

    Scene* EditorSceneUtil::getActiveScene()
    {
        SceneSubsystem* pSceneManager = EditorSubsystem::findSubsystem<SceneSubsystem>();
        return pSceneManager != nullptr ? pSceneManager->getActiveScene() : nullptr;
    }

    Scene* EditorFocusUtil::getFocusedScene()
    {
        SceneSubsystem* pSceneManager = EditorSubsystem::findSubsystem<SceneSubsystem>();
        return pSceneManager != nullptr ? pSceneManager->getFocusedScene() : nullptr;
    }

    CommandStack* EditorFocusUtil::getFocusedCommandStack()
    {
        EditorFocusSubsystem* const        pFocus  = EditorSubsystem::findSubsystem<EditorFocusSubsystem>();
        CommandStack* const                pMain   = EditorSubsystem::findSubsystem<CommandStack>();
        const IEditorPanelSubsystem* const pPanels = EditorSubsystem::findSubsystem<IEditorPanelSubsystem>(); // 셸 없는 테스트 호스트에는 패널이 없다
        if ( pPanels == nullptr || pFocus == nullptr )
            return pMain;
        uint32 focusedWindowID{ 0 };
        pPanels->collectPanelCommandStacks( focusedWindowID, pFocus->_listPanelStackScratch );
        return IEditorPanelSubsystem::chooseFocusedCommandStack( focusedWindowID, pFocus->_listPanelStackScratch, pFocus->_focusedPanelID, pMain );
    }

    void EditorFocusUtil::setFocusedPanel( string_view panelID )
    {
        EditorFocusSubsystem* const pFocus = EditorSubsystem::findSubsystem<EditorFocusSubsystem>(); // 에디터 범위가 내려간 뒤(종료 중 패널 소멸)에는 걸 곳이 없다
        if ( pFocus != nullptr && pFocus->_focusedPanelID != panelID )
            pFocus->_focusedPanelID = string{ panelID };
    }

    EditorSelectionSubsystem* EditorFocusUtil::getFocusedSelection()
    {
        const EditorFocusSubsystem* const pFocus = EditorSubsystem::findSubsystem<EditorFocusSubsystem>();
        if ( pFocus != nullptr && pFocus->_pFocusedSelection != nullptr )
            return pFocus->_pFocusedSelection;
        return EditorFocusUtil::findMainSceneSelection();
    }

    vector<GameObject*> EditorFocusUtil::getFocusedSelectedObjects()
    {
        vector<GameObject*>             listObject;
        const EditorSelectionSubsystem* pSelection = EditorFocusUtil::getFocusedSelection();
        if ( pSelection != nullptr )
            pSelection->getSelectedObjects( listObject );
        return listObject;
    }

    void EditorFocusUtil::setFocusedSelection( EditorSelectionSubsystem* pSelection )
    {
        EditorFocusSubsystem* const pFocus = EditorSubsystem::findSubsystem<EditorFocusSubsystem>();
        if ( pFocus == nullptr )
            return;
        // 목록에 오른(구독이 사는) 미리보기 선택만 대상이 된다 — 풀린 선택을 가리키는 길이 없다.
        pFocus->_pFocusedSelection = pSelection != nullptr && VectorUtil::contains( pFocus->_listPreviewSelection, pSelection ) ? pSelection : nullptr;
    }

    EditorSelectionSubsystem* EditorFocusUtil::findMainSceneSelection()
    {
        // 타입 조회(`EditorSubsystem::findSubsystem<EditorSelectionSubsystem>`)는 막혀 있다 — 범위를 직접 본다. 이 파일만 메인 선택이 어디 있는지 안다.
        return EditorSubsystem::findInEditorScope<EditorSelectionSubsystem>();
    }

    EditorSelectionSubsystem& EditorFocusUtil::getMainSceneSelection()
    {
        return ::sw::internal::LowLevelReportUtil::requireNonNull( EditorFocusUtil::findMainSceneSelection(), SW_FUNCTION_SIGNATURE );
    }

    EditorSelectionSubsystem* EditorFocusUtil::findSelectionOf( const GameObjectManager& manager )
    {
        for ( EditorSelectionSubsystem* pSelection : EditorFocusUtil::getPreviewSelections() )
        {
            const Scene* pScene = pSelection->getScene();
            if ( pScene != nullptr && pScene->getObjectManager() == &manager )
                return pSelection;
        }
        return EditorSceneUtil::getActiveObjectManager() == &manager ? EditorFocusUtil::findMainSceneSelection() : nullptr;
    }

    const vector<EditorSelectionSubsystem*>& EditorFocusUtil::getPreviewSelections()
    {
        static const vector<EditorSelectionSubsystem*> s_listEmpty; // 에디터 범위가 없을 때(테스트 · 종료)의 빈 목록
        const EditorFocusSubsystem* const              pFocus = EditorSubsystem::findSubsystem<EditorFocusSubsystem>();
        return pFocus != nullptr ? pFocus->_listPreviewSelection : s_listEmpty;
    }

    Subscription EditorFocusUtil::registerPreviewSelection( EditorSelectionSubsystem& selection )
    {
        EditorFocusSubsystem* const pFocus = EditorSubsystem::findSubsystem<EditorFocusSubsystem>();
        if ( pFocus == nullptr )
            return Subscription{};
        VectorUtil::addUnique( pFocus->_listPreviewSelection, &selection );
        return pFocus->_previewSubscriptionTarget.makeSubscription( &selection );
    }

    GameObjectManager* EditorSceneUtil::getActiveObjectManager()
    {
        const SceneSubsystem* pSceneManager = EditorSubsystem::findSubsystem<SceneSubsystem>();
        return pSceneManager != nullptr ? pSceneManager->findActiveObjectManager() : nullptr;
    }

    Scene* EditorSceneUtil::findSceneOf( const GameObjectManager* pManager )
    {
        const SceneSubsystem* pSceneManager = EditorSubsystem::findSubsystem<SceneSubsystem>();
        if ( pSceneManager == nullptr || pManager == nullptr )
            return nullptr;
        Scene* pActive = pSceneManager->getActiveScene();
        if ( pActive != nullptr && pActive->getObjectManager() == pManager )
            return pActive;
        for ( const SceneSubsystem::PreviewEntry& entry : pSceneManager->getPreviewScenes() )
        {
            if ( entry._scene->getObjectManager() == pManager )
                return entry._scene.get();
        }
        return nullptr;
    }

    Scene* EditorSceneUtil::findSceneByKey( const SceneKey sceneKey )
    {
        const SceneSubsystem* pSceneManager = EditorSubsystem::findSubsystem<SceneSubsystem>();
        return pSceneManager != nullptr ? pSceneManager->findScene( sceneKey ) : nullptr;
    }

    GameObject* EditorSceneUtil::findObjectInScene( const Scene* pScene, uint64 objectID )
    {
        GameObjectManager* pManager = Scene::findObjectManager( pScene );
        return ( pManager != nullptr && objectID != 0 ) ? pManager->findGameObjectByID( objectID ) : nullptr;
    }

    GameObject* EditorSceneUtil::findObjectInScene( const Scene* pScene, GameObjectHandle handle )
    {
        GameObjectManager* pManager = Scene::findObjectManager( pScene );
        return ( pManager != nullptr && handle.isValid() ) ? pManager->resolveGameObject( handle ) : nullptr;
    }

    GameObject* EditorSceneUtil::findActiveObject( uint64 objectID )
    {
        return EditorSceneUtil::findObjectInScene( EditorSceneUtil::getActiveScene(), objectID );
    }

    GameObject* EditorSceneUtil::spawnPreviewSubject( Scene& scene )
    {
        GameObjectManager* pManager = scene.getObjectManager();
        return pManager != nullptr ? pManager->createGameObject( hashed_string( "PreviewSubject" ) ) : nullptr;
    }

    void EditorSceneUtil::collectObjectsByID( GameObjectManager& manager, span<const uint64> listObjectID, vector<GameObject*>& outListObject )
    {
        outListObject.clear();
        outListObject.reserve( listObjectID.size() );
        for ( const uint64 objectID : listObjectID )
        {
            GameObject* pObject = objectID != 0 ? manager.findGameObjectByID( objectID ) : nullptr;
            if ( pObject != nullptr )
                outListObject.push_back( pObject );
        }
    }

    GameObject* EditorSceneUtil::findGameObject( GameObjectHandle handle )
    {
        GameObjectManager* pManager = EditorSceneUtil::getActiveObjectManager();
        return ( pManager != nullptr && handle.isValid() ) ? pManager->resolveGameObject( handle ) : nullptr;
    }

    void EditorSceneUtil::setPlacedPrefabPath( const GameObject& object, string_view prefabPath, uint64 sourceHash, string_view loadedOverrideXML )
    {
        Scene* pScene = EditorSceneUtil::findSceneOf( object.getMutableManager() );
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ID( "EditorSceneUtil.PrefabPathNotRecorded", "Prefab path of '%#' is not recorded: its scene is neither the active scene nor an open preview scene", object.getName().c_str() );
            return;
        }
        pScene->setGameObjectPrefab( object.getObjectID(), Scene::PlacedPrefab{ string{ prefabPath }, sourceHash, string{ loadedOverrideXML } } );
    }

    string_view EditorSceneUtil::getPlacedPrefabPath( const GameObject& object )
    {
        const Scene* pScene = EditorSceneUtil::findSceneOf( object.getMutableManager() );
        if ( pScene == nullptr )
            return {};
        return pScene->getGameObjectPrefabPath( object.getObjectID() );
    }

    string_view EditorSceneUtil::getPlacedPrefabOverrideXML( const GameObject& object )
    {
        const Scene*                     pScene  = EditorSceneUtil::findSceneOf( object.getMutableManager() );
        const Scene::PlacedPrefab* const pPlaced = pScene != nullptr ? pScene->findGameObjectPrefab( object.getObjectID() ) : nullptr;
        return pPlaced != nullptr ? string_view{ pPlaced->_loadedOverrideXML } : string_view{};
    }

    string_view EditorSceneUtil::findPrefabPath( const GameObject* pObject )
    {
        if ( pObject == nullptr )
            return {};
        if ( isNestedPrefabPart( pObject ) )
            return pObject->getMutableManager()->getSubsystem<PrefabInstanceRegistrySubsystem>().findNestedPart( pObject->getObjectID() )->_prefabPath; // 붙은 부품이면 기록이 있다
        return getPlacedPrefabPath( *pObject );
    }

    bool EditorSceneUtil::isNestedPrefabPart( const GameObject* pObject )
    {
        GameObjectManager* pManager = pObject != nullptr ? pObject->getMutableManager() : nullptr;
        return pManager != nullptr && pManager->getSubsystem<PrefabInstanceRegistrySubsystem>().isAttachedNestedPart( pObject );
    }

    uint64 EditorSceneUtil::findPrefabSourceHash( const GameObject& object )
    {
        GameObjectManager* const pManager = object.getMutableManager();
        if ( pManager == nullptr )
            return 0;
        const PrefabInstanceRegistrySubsystem& prefabs = pManager->getSubsystem<PrefabInstanceRegistrySubsystem>();
        if ( prefabs.isAttachedNestedPart( &object ) )
            return prefabs.findNestedPart( object.getObjectID() )->_sourceHash; // 붙은 부품이면 기록이 있다
        const Scene* const               pScene  = EditorSceneUtil::findSceneOf( pManager );
        const Scene::PlacedPrefab* const pPlaced = pScene != nullptr ? pScene->findGameObjectPrefab( object.getObjectID() ) : nullptr;
        return pPlaced != nullptr ? pPlaced->_sourceHash : 0;
    }

    void EditorSceneUtil::setPrefabSourceHash( const GameObject& object, uint64 sourceHash )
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
        Scene* const                     pScene  = EditorSceneUtil::findSceneOf( pManager );
        const Scene::PlacedPrefab* const pPlaced = pScene != nullptr ? pScene->findGameObjectPrefab( objectID ) : nullptr;
        if ( pPlaced != nullptr )
        {
            Scene::PlacedPrefab placed = *pPlaced;
            placed._sourceHash         = sourceHash;
            pScene->setGameObjectPrefab( objectID, std::move( placed ) );
        }
    }

    SW_EDITOR_SUBSYSTEM( EditorFocusSubsystem );
} // namespace sw::editor

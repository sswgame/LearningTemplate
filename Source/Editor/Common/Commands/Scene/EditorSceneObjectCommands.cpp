/**
 * @file EditorSceneObjectCommands.cpp
 * @brief 씬 오브젝트 · 컴포넌트 대상 명령의 등록 줄과 동작입니다. 계층 창 · 씬 뷰 맥락 메뉴(R4 · R5)와 `editor.input.xml` 의 단축키가 같은 명령을 부릅니다.
 * @details 메뉴의 대상은 선택 전체다(R3). 대상이 없으면(메뉴바 · 단축키) 메인 씬의 지금 선택이다. 한 오브젝트에만 뜻이 있는 명령(자식 만들기 · 형제 옮기기)은
 *          누른 항목(없으면 주 선택)에 작동한다. ImGui 를 쓰지 않는다 — 하위 메뉴(Add Component · Select All With)는 그리는 패널 파일에 있다.
 */
#include "pch.h"

#include "Editor/Common/Commands/Scene/EditorSceneObjectCommands.h"

#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Common/Commands/EditorCommandIDs.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Common/Commands/Scene/EditorSiblingOrder.h"
#include "Editor/Common/Commands/Scene/EditorTransformCommands.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/EditorSceneIterationAccess.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"
#include "Editor/Common/Workspace/View/EditorCamera.h"

#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/Scene.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        struct EditorSceneObjectCommandsInternal
        {
            static void runCreate( const EditorCommandTarget& /*target*/, EditorTransaction& transaction )
            {
                (void)EditorSceneCommands::create( transaction, editor::getActiveObjectManager(), nullptr ); // 만든 것을 선택한다 — 실패는 편집이 막힌 것이다
            }

            static void runCreateChild( const EditorCommandTarget& target, EditorTransaction& transaction )
            {
                (void)EditorSceneCommands::create( transaction, editor::getActiveObjectManager(), EditorSceneObjectCommands::findTargetObject( target ) ); // 위와 같다
            }

            static void runCreateFolder( const EditorCommandTarget& /*target*/, EditorTransaction& /*transaction*/ )
            {
                GameObjectManager* pManager = editor::getActiveObjectManager();
                if ( pManager != nullptr )
                    (void)EditorSiblingOrder::createFolder( *pManager, nullptr ); // 편집이 막혔으면 nullptr 이고 아무것도 바뀌지 않는다
            }

            static void runCreateFolderInside( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ )
            {
                GameObjectManager* pManager = editor::getActiveObjectManager();
                if ( pManager != nullptr )
                    (void)EditorSiblingOrder::createFolder( *pManager, EditorSceneObjectCommands::findTargetObject( target ) ); // 위와 같다
            }

            static void runMoveUp( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ ) { EditorSceneObjectCommands::moveTargetStep( target, StepDirection::Previous ); }
            static void runMoveDown( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ ) { EditorSceneObjectCommands::moveTargetStep( target, StepDirection::Next ); }

            static void runDuplicate( const EditorCommandTarget& target, EditorTransaction& transaction )
            {
                vector<GameObject*> listObject;
                EditorSceneObjectCommands::collectTargetObjects( target, listObject );
                vector<GameObject*> listCreated;
                EditorSceneCommands::duplicateObjects( transaction, editor::getActiveObjectManager(), listObject, listCreated ); // 되돌리기 한 단계
                if ( listCreated.empty() == false )
                    editor::getMainSceneSelection().selectObjects( listCreated, SelectionMode::Replace );
            }

            static void runCopy( const EditorCommandTarget& target )
            {
                vector<GameObject*> listObject;
                EditorSceneObjectCommands::collectTargetObjects( target, listObject );
                (void)EditorSceneCommands::copyObjects( listObject ); // 복사한 수는 붙여 넣을 때 확인할 수 있다
            }

            static void runPaste( const EditorCommandTarget& /*target*/, EditorTransaction& transaction )
            {
                vector<GameObject*> listPasted;
                EditorSceneCommands::pasteObjects( transaction, editor::getActiveObjectManager(), listPasted ); // 되돌리기 한 단계이고, 붙여 넣은 것을 선택한다
            }

            static bool canPaste( const EditorCommandTarget& /*target*/ ) { return EditorSceneCommands::hasCopiedObjects(); }

            static void runUnparent( const EditorCommandTarget& target, EditorTransaction& transaction )
            {
                vector<GameObject*> listObject;
                EditorSceneObjectCommands::collectTargetObjects( target, listObject );
                for ( GameObject* pObject : listObject )
                {
                    if ( pObject->getParent() != nullptr )
                        (void)EditorSceneCommands::unparent( transaction, pObject ); // 부모가 없으면 아무것도 하지 않는다
                }
            }

            static bool hasParentedTarget( const EditorCommandTarget& target )
            {
                vector<GameObject*> listObject;
                EditorSceneObjectCommands::collectTargetObjects( target, listObject );
                for ( const GameObject* pObject : listObject )
                {
                    if ( pObject->getParent() != nullptr )
                        return true;
                }
                return false;
            }

            static void runDestroy( const EditorCommandTarget& target, EditorTransaction& transaction )
            {
                vector<GameObject*> listObject;
                EditorSceneObjectCommands::collectTargetObjects( target, listObject );
                (void)EditorSceneCommands::destroyObjects( transaction, editor::getActiveObjectManager(), listObject ); // 되돌리기 한 단계
                editor::getMainSceneSelection().clearObjectSelection();
            }

            static bool hasSingleTargetObject( const EditorCommandTarget& target ) { return EditorSceneObjectCommands::findTargetObject( target ) != nullptr; }

            static void runCreateHere( const EditorCommandTarget& target, EditorTransaction& transaction )
            {
                GameObject* pCreated = EditorSceneCommands::create( transaction, editor::getActiveObjectManager(), nullptr );
                if ( pCreated != nullptr && target._bHasWorldPosition )
                    EditorSceneCommands::applyLocalTransform( pCreated, target._worldPosition, float3{}, float3{ 1.0f, 1.0f, 1.0f } );
            }

            static void runSelectOwner( const EditorCommandTarget& target )
            {
                GameObject* pOwner = nullptr;
                if ( EditorSceneObjectCommands::findTargetComponent( target, pOwner ) != nullptr )
                    editor::getMainSceneSelection().selectObject( pOwner, SelectionMode::Replace );
            }

            static void runRemoveComponent( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ )
            {
                GameObject* pOwner     = nullptr;
                Component*  pComponent = EditorSceneObjectCommands::findTargetComponent( target, pOwner );
                if ( pComponent != nullptr )
                    EditorSceneObjectCommands::removeComponent( pOwner, pComponent );
            }

            static bool hasTargetComponent( const EditorCommandTarget& target )
            {
                GameObject* pOwner = nullptr;
                return EditorSceneObjectCommands::findTargetComponent( target, pOwner ) != nullptr;
            }

            static EditorWorkspaceSubsystem& getWorkspace() { return editor::getSubsystem<EditorWorkspaceSubsystem>(); }

            static void runCopyComponent( const EditorCommandTarget& target )
            {
                GameObject*      pOwner     = nullptr;
                const Component* pComponent = EditorSceneObjectCommands::findTargetComponent( target, pOwner );
                if ( pComponent != nullptr )
                    getWorkspace().copyComponent( pComponent );
            }

            /** @brief 복사한 컴포넌트가 대상과 같은 타입이면 true 입니다(값 붙여 넣기). */
            static bool canPasteComponentValues( const EditorCommandTarget& target )
            {
                GameObject*                     pOwner     = nullptr;
                const Component*                pComponent = EditorSceneObjectCommands::findTargetComponent( target, pOwner );
                const EditorWorkspaceSubsystem& workspace  = getWorkspace();
                if ( pComponent == nullptr || workspace.hasCopiedComponent() == false )
                    return false;
                return workspace.getCopiedComponentTypeName() == pComponent->getTypeName().c_str();
            }

            static void runPasteComponentValues( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ )
            {
                GameObject* pOwner     = nullptr;
                Component*  pComponent = EditorSceneObjectCommands::findTargetComponent( target, pOwner );
                if ( pComponent != nullptr )
                    (void)EditorTransformCommands::pasteCopiedComponentValues( getWorkspace(), pComponent ); // 실패는 붙여넣기가 로그로 알린다
            }

            static bool canPasteComponentAsNew( const EditorCommandTarget& target ) { return hasTargetComponent( target ) && getWorkspace().hasCopiedComponent(); }

            static void runPasteComponentAsNew( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ )
            {
                GameObject* pOwner = nullptr;
                if ( EditorSceneObjectCommands::findTargetComponent( target, pOwner ) != nullptr )
                    (void)EditorTransformCommands::pasteCopiedComponentAsNew( getWorkspace(), pOwner ); // 실패는 붙여넣기가 로그로 알린다
            }

            /** @brief 컴포넌트를 @p direction(-1 위 · +1 아래) 칸 옮길 수 있으면 true 입니다. 주 씬 컴포넌트(루트 트랜스폼)는 옮기지 않고 그 자리로 옮겨 들어가지도 않는다. */
            static bool canMoveComponent( const EditorCommandTarget& target, int32 direction )
            {
                GameObject*      pOwner     = nullptr;
                const Component* pComponent = EditorSceneObjectCommands::findTargetComponent( target, pOwner );
                if ( pComponent == nullptr )
                    return false;
                const auto& listComponent = pOwner->getComponents();
                size_t      index         = 0;
                while ( index < listComponent.size() && listComponent[index] != pComponent )
                {
                    ++index;
                }
                const Component* pPrimary  = pOwner->getPrimarySceneComponent();
                const bool       bMovable  = index < listComponent.size() && pComponent != pPrimary;
                const bool       bHasOther = direction < 0 ? index > 0 : index + 1 < listComponent.size();
                if ( ( bMovable && bHasOther ) == false )
                    return false;
                return listComponent[direction < 0 ? index - 1 : index + 1] != pPrimary;
            }

            static void runMoveComponent( const EditorCommandTarget& target, int32 direction )
            {
                EditorTransaction transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
                GameObject*       pOwner     = nullptr;
                Component*        pComponent = EditorSceneObjectCommands::findTargetComponent( target, pOwner );
                if ( pComponent == nullptr )
                    return;
                // 정지면 되돌리기 기록과 dirty, 플레이 중이면 사본을 바로 바꾸고, 베이크 잠금 중이면 바꾸지 않는다.
                const EditorSceneEditRoute route = EditorPlaySessionSubsystem::routeSceneEdit( "Move component" );
                if ( route == EditorSceneEditRoute::Refused )
                    return;
                // 끝 · 주 씬 컴포넌트면 그대로 — 켜짐 조건이 이미 막는다
                if ( route == EditorSceneEditRoute::PlayCopy )
                {
                    (void)pOwner->moveComponent( pComponent, direction );
                    return;
                }
                const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pOwner );
                (void)pOwner->moveComponent( pComponent, direction );
                EditorSceneCommands::commitModify( transaction, pOwner, beforeSnapshot, direction < 0 ? "Move Component Up" : "Move Component Down" );
            }

            static bool canMoveComponentUp( const EditorCommandTarget& target ) { return canMoveComponent( target, -1 ); }
            static bool canMoveComponentDown( const EditorCommandTarget& target ) { return canMoveComponent( target, 1 ); }
            static void runMoveComponentUp( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ ) { runMoveComponent( target, -1 ); }
            static void runMoveComponentDown( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ ) { runMoveComponent( target, 1 ); }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    void EditorSceneObjectCommands::collectTargetObjects( const EditorCommandTarget& target, vector<GameObject*>& outListObject )
    {
        outListObject.clear();
        GameObjectManager* pManager = editor::getActiveObjectManager();
        if ( pManager == nullptr )
            return;
        if ( target._listSelectedID.empty() )
        {
            editor::getMainSceneSelection().getSelectedObjects( outListObject );
            return;
        }
        for ( const uint64 objectID : target._listSelectedID )
        {
            GameObject* pObject = pManager->findGameObjectByID( objectID );
            if ( pObject != nullptr )
                outListObject.push_back( pObject );
        }
    }

    GameObject* EditorSceneObjectCommands::findTargetObject( const EditorCommandTarget& target )
    {
        GameObjectManager* pManager = editor::getActiveObjectManager();
        if ( pManager == nullptr )
            return nullptr;
        if ( target._hoveredID != 0 )
            return pManager->findGameObjectByID( target._hoveredID );
        return editor::getMainSceneSelection().getPrimaryObject();
    }

    const GameObject* EditorSceneObjectCommands::findEditorCameraObject()
    {
        const CameraComponent* pEditorCamera = EditorCamera::find( editor::getActiveScene() );
        return pEditorCamera != nullptr ? pEditorCamera->getOwner() : nullptr;
    }

    void EditorSceneObjectCommands::moveTargetStep( const EditorCommandTarget& target, StepDirection direction )
    {
        GameObjectManager* pManager = editor::getActiveObjectManager();
        GameObject*        pObject  = findTargetObject( target );
        if ( pManager != nullptr && pObject != nullptr )
            (void)EditorSiblingOrder::moveStep( *pManager, pObject, direction, findEditorCameraObject() ); // 끝이면 아무것도 하지 않는다
    }

    Component* EditorSceneObjectCommands::findTargetComponent( const EditorCommandTarget& target, GameObject*& pOutOwner )
    {
        pOutOwner = nullptr;
        if ( target._hoveredID == 0 )
            return nullptr;
        // 컴포넌트 id 만 든다(포인터를 프레임 넘어 들지 않는다) — 메뉴를 고르는 순간 주인을 찾는다.
        // 메뉴는 대개 인스펙터가 보이는 오브젝트(메인 선택)의 컴포넌트다. 거기서 먼저 찾는다 — 켜짐 검사가 메뉴가 열린 동안 프레임마다 명령 수만큼 불러 씬 전체 훑기가 곱해진다.
        vector<GameObject*> listSelected;
        editor::getMainSceneSelection().getSelectedObjects( listSelected );
        for ( GameObject* pObject : listSelected )
        {
            Component* const pSelectedComponent = pObject != nullptr ? pObject->findComponentByID( target._hoveredID ) : nullptr;
            if ( pSelectedComponent == nullptr )
                continue;
            pOutOwner = pObject;
            return pSelectedComponent;
        }
        // 메인 씬 다음에 인스펙터가 겨눈 씬(미리보기 창)을 본다 — 미리보기 카드도 같은 컴포넌트 메뉴다.
        const Scene*             pFocusedScene = editor::getFocusedScene();
        GameObjectManager* const arrManager[]  = { editor::getActiveObjectManager(), pFocusedScene != nullptr ? pFocusedScene->getObjectManager() : nullptr };
        Component*               pFound        = nullptr;
        for ( GameObjectManager* pManager : arrManager )
        {
            if ( pManager == nullptr || pFound != nullptr )
                continue;
            pManager->forEachGameObject( editor::EditorSceneIterationAccess::getKey(), [&]( GameObject* pObject )
            {
                if ( pFound != nullptr )
                    return;
                pFound = pObject->findComponentByID( target._hoveredID );
                if ( pFound != nullptr )
                    pOutOwner = pObject;
            } );
        }
        return pFound;
    }

    void EditorSceneObjectCommands::removeComponent( GameObject* pOwner, Component* pComponent )
    {
        EditorTransaction  transaction; // 씬을 바꾸는 기록은 거래 구간 안에서만 한다(`EditorTransaction` 의 기록 함수는 인스턴스 멤버다)
        GameObjectManager* pManager = pOwner->getMutableManager();
        if ( pManager == nullptr )
        {
            (void)pOwner->removeComponent( pComponent ); // 실패는 removeComponent 가 알리고 카드가 남는다
            return;
        }
        switch ( EditorPlaySessionSubsystem::routeSceneEdit( "Remove component" ) )
        {
            case EditorSceneEditRoute::Record:
                (void)EditorSceneCommands::destroyComponent( transaction, pManager, pOwner, pComponent ); // 기록과 dirty 를 남긴다. 지울 수 없으면 그대로다
                break;
            case EditorSceneEditRoute::PlayCopy:
                pManager->destroyComponent( pComponent ); // 플레이 사본이므로 Stop 이 되돌린다
                break;
            case EditorSceneEditRoute::Refused:
                break; // 베이크 잠금 중 — 이유는 routeSceneEdit 가 남겼다
        }
    }

    bool EditorSceneObjectCommands::hasTargetObjects( const EditorCommandTarget& target )
    {
        vector<GameObject*> listObject;
        collectTargetObjects( target, listObject );
        return listObject.empty() == false;
    }

    // 오브젝트 메뉴(계층 창의 행 · 빈 곳, 씬 뷰에서 오브젝트 위). 100 단위가 바뀌는 자리에 구분선이 들어간다.
    SW_EDITOR_COMMAND( ObjectCreate, editorcommand::kSceneObjectCreate, &EditorSceneObjectCommandsInternal::runCreate, nullptr, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectCreateChild, "scene.object.createChild", &EditorSceneObjectCommandsInternal::runCreateChild, &EditorSceneObjectCommandsInternal::hasSingleTargetObject, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectCreateFolder, "scene.object.createFolder", &EditorSceneObjectCommandsInternal::runCreateFolder, nullptr, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectCreateFolderInside, "scene.object.createFolderInside", &EditorSceneObjectCommandsInternal::runCreateFolderInside, &EditorSceneObjectCommandsInternal::hasSingleTargetObject, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectMoveUp, "scene.object.moveUp", &EditorSceneObjectCommandsInternal::runMoveUp, &EditorSceneObjectCommandsInternal::hasSingleTargetObject, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectMoveDown, "scene.object.moveDown", &EditorSceneObjectCommandsInternal::runMoveDown, &EditorSceneObjectCommandsInternal::hasSingleTargetObject, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectDuplicate, "scene.duplicate", &EditorSceneObjectCommandsInternal::runDuplicate, &EditorSceneObjectCommands::hasTargetObjects, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectCopy, "scene.copy", &EditorSceneObjectCommandsInternal::runCopy, &EditorSceneObjectCommands::hasTargetObjects, NoScene, nullptr );
    SW_EDITOR_COMMAND( ObjectPaste, "scene.paste", &EditorSceneObjectCommandsInternal::runPaste, &EditorSceneObjectCommandsInternal::canPaste, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectUnparent, "scene.object.unparent", &EditorSceneObjectCommandsInternal::runUnparent, &EditorSceneObjectCommandsInternal::hasParentedTarget, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectDestroy, "scene.delete", &EditorSceneObjectCommandsInternal::runDestroy, &EditorSceneObjectCommands::hasTargetObjects, Scene, nullptr );

    // 씬 뷰의 빈 곳 메뉴(R6 — 코어 항목은 확장이 없어도 열린다).
    SW_EDITOR_COMMAND( ViewportCreateHere, "scene.viewport.createHere", &EditorSceneObjectCommandsInternal::runCreateHere, nullptr, Scene, nullptr );
    SW_EDITOR_COMMAND( ViewportPaste, "scene.viewport.paste", &EditorSceneObjectCommandsInternal::runPaste, &EditorSceneObjectCommandsInternal::canPaste, Scene, nullptr );

    // 컴포넌트 메뉴 — 계층 창의 컴포넌트 행 · 인스펙터의 메인 카드 · 미리보기 카드가 같은 메뉴다. 프리셋 하위 메뉴(400)는 인스펙터 파일에 있다.
    // 지우기 · 옮기기 · 붙여넣기는 플레이 중에도 된다(사본을 바로 바꾸고 Stop 이 되돌린다 — 인스펙터 편집 규칙). 그래서 편집 칸이 SceneDuringPlay 다(거래는 받는다).
    SW_EDITOR_COMMAND( ComponentSelectOwner, "scene.component.selectOwner", &EditorSceneObjectCommandsInternal::runSelectOwner, &EditorSceneObjectCommandsInternal::hasTargetComponent, NoScene, nullptr );
    SW_EDITOR_COMMAND( ComponentCopy, "scene.component.copy", &EditorSceneObjectCommandsInternal::runCopyComponent, &EditorSceneObjectCommandsInternal::hasTargetComponent, NoScene, nullptr );
    SW_EDITOR_COMMAND( ComponentPasteValues, "scene.component.pasteValues", &EditorSceneObjectCommandsInternal::runPasteComponentValues, &EditorSceneObjectCommandsInternal::canPasteComponentValues, SceneDuringPlay, nullptr );
    SW_EDITOR_COMMAND( ComponentPasteAsNew, "scene.component.pasteAsNew", &EditorSceneObjectCommandsInternal::runPasteComponentAsNew, &EditorSceneObjectCommandsInternal::canPasteComponentAsNew, SceneDuringPlay, nullptr );
    SW_EDITOR_COMMAND( ComponentMoveUp, "scene.component.moveUp", &EditorSceneObjectCommandsInternal::runMoveComponentUp, &EditorSceneObjectCommandsInternal::canMoveComponentUp, SceneDuringPlay, nullptr );
    SW_EDITOR_COMMAND( ComponentMoveDown, "scene.component.moveDown", &EditorSceneObjectCommandsInternal::runMoveComponentDown, &EditorSceneObjectCommandsInternal::canMoveComponentDown, SceneDuringPlay, nullptr );
    SW_EDITOR_COMMAND( ComponentRemove, "scene.component.remove", &EditorSceneObjectCommandsInternal::runRemoveComponent, &EditorSceneObjectCommandsInternal::hasTargetComponent, SceneDuringPlay, nullptr );
} // namespace sw::editor

namespace sw::editor
{
    // 콘솔 명령 — 시나리오 · 콘솔 입력 줄이 부른다(`DevCommandRegistrySubsystem`). 그 기능 옆에 둔다(언리얼 Exec 명령이 그 시스템 파일에 있는 것과 같다).
    namespace
    {
        struct EditorSceneObjectConsoleInternal
        {
            static DevCommandResult runSelectType( const vector<string>& listArgument )
            {
                GameObjectManager* pManager               = editor::getActiveObjectManager();
                const bool         bInvalidSpawnArguments = pManager == nullptr;
                if ( bInvalidSpawnArguments )
                    return DevCommandFailure::invalidArguments();
                const TypeInfo* pType = editor::getSubsystem<TypeRegistry>().findType( hashed_string( listArgument[0] ) );
                if ( pType == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "unknown type '%#'", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                vector<GameObject*> listObject;
                EditorSceneCommands::collectObjectsWithComponent( *pManager, pType, listObject );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "selected %#", EditorSceneCommands::selectObjects( listObject ) );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 고른 오브젝트마다 컴포넌트 하나를 추가하고 되돌리기를 하나씩 남깁니다. 시나리오가 테스트 컴포넌트를 추가하므로 "Add Component" 메뉴에서 숨긴 타입(`HideInMenu`)도 받습니다. */
            static DevCommandResult runAddComponent( const vector<string>& listArgument )
            {
                // 사람이 인스펙터의 "Add Component" 로 하는 일과 같다. 대상 창의 선택에 추가하고, 미리보기 창이면 기록도 그 창의 스택에 남긴다.
                const EditorSelectionSubsystem* pSelection = editor::getFocusedSelection();
                if ( pSelection == nullptr )
                    return DevCommandFailure::invalidArguments();
                vector<GameObject*> listSelected;
                pSelection->getSelectedObjects( listSelected );
                uint32            addedCount{ 0 };
                EditorTransaction transaction; // 선택 모두에 더한 것이 되돌리기 한 단계다(이름은 더하기 기록의 것)
                for ( GameObject* pObject : listSelected )
                {
                    if ( EditorSceneCommands::addComponent( transaction, pObject, hashed_string( listArgument[0] ) ) != nullptr )
                        ++addedCount;
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "added %# to %# object(s)", listArgument[0], addedCount );
                if ( addedCount == 0 )
                    return DevCommandFailure::make( replyBuilder.view() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static DevCommandResult runSelectTag( const vector<string>& listArgument )
            {
                GameObjectManager* pManager = editor::getActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::invalidArguments();
                // 선언되지 않은 태그는 어느 오브젝트에도 붙을 수 없다 — 아무것도 고르지 않고(고른 것을 비운다) 답에 그 까닭을 적는다.
                const optional<TagID> tag = TagRegistry::find( listArgument[0] );
                vector<GameObject*>   listObject;
                if ( tag.has_value() )
                    EditorSceneCommands::collectObjectsWithTag( *pManager, *tag, listObject );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "selected %#", EditorSceneCommands::selectObjects( listObject ) );
                if ( tag.has_value() == false )
                    replyBuilder.appendFormat( " (tag '%#' is not declared in the tag table)", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( SelectType, "select.type", "select.type <ComponentType>", "Select every object with that component type (or a derived one)",
                    &EditorSceneObjectConsoleInternal::runSelectType );
    SW_DEV_COMMAND( AddComponent, "component.add", "component.add <ComponentType>", "Add a component to every selected object (hidden test types too)",
                    &EditorSceneObjectConsoleInternal::runAddComponent );
    SW_DEV_COMMAND( SelectTag, "select.tag", "select.tag <Tag>", "Select every object with that tag (or a child tag)", &EditorSceneObjectConsoleInternal::runSelectTag );
} // namespace sw::editor

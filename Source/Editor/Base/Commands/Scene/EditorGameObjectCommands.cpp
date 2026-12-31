/**
 * @file EditorGameObjectCommands.cpp
 * @brief 씬 오브젝트 · 컴포넌트 대상 명령의 등록 줄과 동작입니다. 계층 창 · 씬 뷰 맥락 메뉴(R4 · R5)와 단축키가 같은 명령을 부릅니다.
 * @details 메뉴의 대상은 선택 전체다(R3). 대상이 없으면(메뉴바 · 단축키) 메인 씬의 지금 선택이다. 한 오브젝트에만 뜻이 있는 명령(자식 만들기 · 형제 옮기기)은
 *          누른 항목(없으면 주 선택)에 작동한다. ImGui 를 쓰지 않는다 — 하위 메뉴(Add Component · Select All With)는 그리는 패널 파일에 있다.
 */
#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorGameObjectCommands.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Commands/EditorCommandIDs.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/Commands/Scene/EditorSiblingOrder.h"
#include "Editor/Base/Commands/Scene/EditorTransformCommands.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Selection/ObjectClipboardSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Base/Workspace/View/EditorCamera.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        struct EditorGameObjectCommandsInternal
        {
            static constexpr int32 kMoveUp   = -1; ///< 컴포넌트 목록에서 한 칸 위로
            static constexpr int32 kMoveDown = 1;

            static void runCreate( const EditorCommandTarget& /*target*/, EditorTransaction& transaction )
            {
                (void)EditorSceneCommands::create( transaction, editor::EditorSceneUtil::getActiveObjectManager(), nullptr ); // 만든 것을 선택한다 — 실패는 편집이 막힌 것이다
            }

            static void runCreateChild( const EditorCommandTarget& target, EditorTransaction& transaction )
            {
                (void)EditorSceneCommands::create( transaction, editor::EditorSceneUtil::getActiveObjectManager(), EditorGameObjectCommands::findTargetObject( target ) ); // 위와 같다
            }

            static void runCreateFolder( const EditorCommandTarget& /*target*/, EditorTransaction& /*transaction*/ )
            {
                GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                if ( pManager != nullptr )
                    (void)EditorSiblingOrder::createFolder( *pManager, nullptr ); // 편집이 막혔으면 nullptr 이고 아무것도 바뀌지 않는다
            }

            static void runCreateFolderInside( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ )
            {
                GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                if ( pManager != nullptr )
                    (void)EditorSiblingOrder::createFolder( *pManager, EditorGameObjectCommands::findTargetObject( target ) ); // 위와 같다
            }

            static void runMoveUp( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ ) { EditorGameObjectCommands::moveTargetStep( target, StepDirection::Previous ); }
            static void runMoveDown( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ ) { EditorGameObjectCommands::moveTargetStep( target, StepDirection::Next ); }

            static void runDuplicate( const EditorCommandTarget& target, EditorTransaction& transaction )
            {
                vector<GameObject*> listObject;
                EditorGameObjectCommandsInternal::collectTargetObjects( target, listObject );
                vector<GameObject*> listCreated;
                EditorSceneCommands::duplicateObjects( transaction, editor::EditorSceneUtil::getActiveObjectManager(), listObject, listCreated ); // 되돌리기 한 단계
                if ( listCreated.empty() == false )
                    editor::EditorFocusUtil::getMainSceneSelection().selectObjects( listCreated, SelectionMode::Replace );
            }

            static void runCopy( const EditorCommandTarget& target )
            {
                vector<GameObject*> listObject;
                EditorGameObjectCommandsInternal::collectTargetObjects( target, listObject );
                (void)EditorSceneCommands::copyObjects( listObject ); // 복사한 수는 붙여 넣을 때 확인할 수 있다
            }

            static void runPaste( const EditorCommandTarget& /*target*/, EditorTransaction& transaction )
            {
                vector<GameObject*> listPasted;
                EditorSceneCommands::pasteObjects( transaction, editor::EditorSceneUtil::getActiveObjectManager(), listPasted ); // 되돌리기 한 단계이고, 붙여 넣은 것을 선택한다
            }

            static bool canPaste( const EditorCommandTarget& /*target*/ ) { return EditorSceneCommands::hasCopiedObjects(); }

            static void runUnparent( const EditorCommandTarget& target, EditorTransaction& transaction )
            {
                vector<GameObject*> listObject;
                EditorGameObjectCommandsInternal::collectTargetObjects( target, listObject );
                for ( GameObject* pObject : listObject )
                {
                    if ( pObject->getParent() != nullptr )
                        (void)EditorSceneCommands::unparent( transaction, pObject ); // 부모가 없으면 아무것도 하지 않는다
                }
            }

            static bool hasParentedTarget( const EditorCommandTarget& target )
            {
                // 지금 선택이면 목록을 만들지 않고 캐시한 답을 쓴다 — 켜짐 검사는 프레임마다 돈다
                if ( target._listSelectedID.empty() )
                    return editor::EditorSceneUtil::getActiveObjectManager() != nullptr && editor::EditorFocusUtil::getMainSceneSelection().hasParentedSelectedObject();
                vector<GameObject*> listObject;
                EditorGameObjectCommandsInternal::collectTargetObjects( target, listObject );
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
                EditorGameObjectCommandsInternal::collectTargetObjects( target, listObject );
                (void)EditorSceneCommands::destroyObjects( transaction, editor::EditorSceneUtil::getActiveObjectManager(), listObject ); // 되돌리기 한 단계
                editor::EditorFocusUtil::getMainSceneSelection().clearObjectSelection();
            }

            static bool hasSingleTargetObject( const EditorCommandTarget& target ) { return EditorGameObjectCommands::findTargetObject( target ) != nullptr; }

            static void runCreateHere( const EditorCommandTarget& target, EditorTransaction& transaction )
            {
                GameObject* pCreated = EditorSceneCommands::create( transaction, editor::EditorSceneUtil::getActiveObjectManager(), nullptr );
                if ( pCreated != nullptr && target._bHasWorldPosition )
                    EditorSceneCommands::applyLocalTransform( pCreated, target._worldPosition, float3{}, float3{ 1.0f, 1.0f, 1.0f } );
            }

            static void runSelectOwner( const EditorCommandTarget& target )
            {
                GameObject* pOwner = nullptr;
                if ( EditorGameObjectCommands::findTargetComponent( target, pOwner ) != nullptr )
                    editor::EditorFocusUtil::getMainSceneSelection().selectObject( pOwner, SelectionMode::Replace );
            }

            static void runRemoveComponent( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ )
            {
                GameObject* pOwner     = nullptr;
                Component*  pComponent = EditorGameObjectCommands::findTargetComponent( target, pOwner );
                if ( pComponent != nullptr )
                    EditorGameObjectCommands::removeComponent( pOwner, pComponent );
            }

            static bool hasTargetComponent( const EditorCommandTarget& target )
            {
                GameObject* pOwner = nullptr;
                return EditorGameObjectCommands::findTargetComponent( target, pOwner ) != nullptr;
            }

            static void runCopyComponent( const EditorCommandTarget& target )
            {
                GameObject*      pOwner     = nullptr;
                const Component* pComponent = EditorGameObjectCommands::findTargetComponent( target, pOwner );
                if ( pComponent != nullptr )
                    editor::EditorSubsystem::getSubsystem<ObjectClipboardSubsystem>().copyComponent( pComponent );
            }

            /** @brief 복사한 컴포넌트가 대상과 같은 타입이면 true 입니다(값 붙여 넣기). */
            static bool canPasteComponentValues( const EditorCommandTarget& target )
            {
                GameObject*                     pOwner     = nullptr;
                const Component*                pComponent = EditorGameObjectCommands::findTargetComponent( target, pOwner );
                const ObjectClipboardSubsystem& clipboard  = editor::EditorSubsystem::getSubsystem<ObjectClipboardSubsystem>();
                if ( pComponent == nullptr || clipboard.hasCopiedComponent() == false )
                    return false;
                return clipboard.getCopiedComponentTypeName() == pComponent->getTypeName().c_str();
            }

            static void runPasteComponentValues( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ )
            {
                GameObject* pOwner     = nullptr;
                Component*  pComponent = EditorGameObjectCommands::findTargetComponent( target, pOwner );
                if ( pComponent != nullptr )
                    (void)EditorTransformCommands::pasteCopiedComponentValues( editor::EditorSubsystem::getSubsystem<ObjectClipboardSubsystem>(), pComponent ); // 실패는 붙여넣기가 로그로 알린다
            }

            static bool canPasteComponentAsNew( const EditorCommandTarget& target ) { return hasTargetComponent( target ) && editor::EditorSubsystem::getSubsystem<ObjectClipboardSubsystem>().hasCopiedComponent(); }

            static void runPasteComponentAsNew( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ )
            {
                GameObject* pOwner = nullptr;
                if ( EditorGameObjectCommands::findTargetComponent( target, pOwner ) != nullptr )
                    (void)EditorTransformCommands::pasteCopiedComponentAsNew( editor::EditorSubsystem::getSubsystem<ObjectClipboardSubsystem>(), pOwner ); // 실패는 붙여넣기가 로그로 알린다
            }

            /** @brief 컴포넌트를 @p direction(-1 위 · +1 아래) 칸 옮길 수 있으면 true 입니다. 주 씬 컴포넌트(루트 트랜스폼)는 옮기지 않고 그 자리로 옮겨 들어가지도 않는다. */
            static bool canMoveComponent( const EditorCommandTarget& target, int32 direction )
            {
                GameObject*      pOwner     = nullptr;
                const Component* pComponent = EditorGameObjectCommands::findTargetComponent( target, pOwner );
                if ( pComponent == nullptr )
                    return false;
                const ComponentList& listComponent = pOwner->getComponents();
                size_t               index         = 0;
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
                EditorTransaction transaction;
                GameObject*       pOwner     = nullptr;
                Component*        pComponent = EditorGameObjectCommands::findTargetComponent( target, pOwner );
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
                transaction.modify( pOwner, direction < 0 ? "Move Component Up" : "Move Component Down", [pOwner, pComponent, direction]
                { return pOwner->moveComponent( pComponent, direction ); } );
            }

            static bool canMoveComponentUp( const EditorCommandTarget& target ) { return canMoveComponent( target, kMoveUp ); }
            static bool canMoveComponentDown( const EditorCommandTarget& target ) { return canMoveComponent( target, kMoveDown ); }
            static void runMoveComponentUp( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ ) { runMoveComponent( target, kMoveUp ); }
            static void runMoveComponentDown( const EditorCommandTarget& target, EditorTransaction& /*transaction*/ ) { runMoveComponent( target, kMoveDown ); }

            static DevCommandResult runSelectType( const vector<string>& listArgument )
            {
                GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::invalidArguments();
                const TypeInfo* pType = editor::EditorSubsystem::getSubsystem<TypeRegistry>().findType( hashed_string( listArgument[0] ) );
                if ( pType == nullptr )
                    return DevCommandFailure::makeFormat( "unknown type '%#'", listArgument[0] );
                vector<GameObject*> listObject;
                EditorSceneCommands::collectObjectsWithComponent( *pManager, pType, listObject );
                return DevCommandReply::okFormat( "selected %#", EditorSceneCommands::selectObjects( listObject ) );
            }

            /** @brief 고른 오브젝트가 저마다 자신을 넣어 `count` 개가 되게 복제하고(되돌리기 한 단계) 원본과 사본을 모두 고릅니다. 큰 씬을 명령으로 짓는 부하 시나리오의 입력입니다. */
            static DevCommandResult runSelectMultiply( const vector<string>& listArgument )
            {
                GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                int32              count    = 0;
                if ( pManager == nullptr || DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 2, MathUtil::kMaxInt32, count ) == false )
                    return DevCommandFailure::invalidArguments();
                vector<GameObject*> listSource;
                editor::EditorFocusUtil::getMainSceneSelection().getSelectedObjects( listSource );
                vector<GameObject*> listObject = listSource;
                vector<GameObject*> listCreated;
                EditorTransaction   transaction;
                for ( int32 copyIndex = 1; copyIndex < count; ++copyIndex )
                {
                    EditorSceneCommands::duplicateObjects( transaction, pManager, listSource, listCreated );
                    listObject.insert( listObject.end(), listCreated.begin(), listCreated.end() );
                }
                return DevCommandReply::okOrFailureFormat( listObject.size() > listSource.size(), "selected %#", EditorSceneCommands::selectObjects( listObject ) );
            }

            /** @brief 고른 오브젝트마다 컴포넌트 하나를 추가하고 되돌리기를 하나씩 남깁니다. 시나리오가 테스트 컴포넌트를 추가하므로 "Add Component" 메뉴에서 숨긴 타입(`HideInMenu`)도 받습니다. */
            static DevCommandResult runAddComponent( const vector<string>& listArgument )
            {
                // 사람이 인스펙터의 "Add Component" 로 하는 일과 같다. 대상 창의 선택에 추가하고, 미리보기 창이면 기록도 그 창의 스택에 남긴다.
                uint32            addedCount{ 0 };
                EditorTransaction transaction; // 선택 모두에 더한 것이 되돌리기 한 단계다(이름은 더하기 기록의 것). 고른 것이 없으면 0 개라 실패로 답한다
                for ( GameObject* pObject : editor::EditorFocusUtil::getFocusedSelectedObjects() )
                {
                    if ( EditorSceneCommands::addComponent( transaction, pObject, hashed_string( listArgument[0] ) ) != nullptr )
                        ++addedCount;
                }
                return DevCommandReply::okOrFailureFormat( addedCount != 0, "added %# to %# object(s)", listArgument[0], addedCount );
            }

            static DevCommandResult runSelectTag( const vector<string>& listArgument )
            {
                GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::invalidArguments();
                // 선언되지 않은 태그는 어느 오브젝트에도 붙을 수 없다 — 아무것도 고르지 않고(고른 것을 비운다) 답에 그 까닭을 적는다.
                const optional<TagID> tag = TagRegistry::find( listArgument[0] );
                vector<GameObject*>   listObject;
                if ( tag.has_value() == false )
                    return DevCommandReply::okFormat( "selected %# (tag '%#' is not declared in the tag table)", EditorSceneCommands::selectObjects( listObject ), listArgument[0] );
                EditorSceneCommands::collectObjectsWithTag( *pManager, *tag, listObject );
                return DevCommandReply::okFormat( "selected %#", EditorSceneCommands::selectObjects( listObject ) );
            }

            /** @brief 대상의 선택 스냅숏(없으면 메인 선택)을 메인 씬 오브젝트로 @p outListObject 에 담습니다. 사라진 id 는 건너뜁니다. */
            static void collectTargetObjects( const EditorCommandTarget& target, vector<GameObject*>& outListObject )
            {
                outListObject.clear();
                GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                if ( pManager == nullptr )
                    return;
                if ( target._listSelectedID.empty() )
                {
                    editor::EditorFocusUtil::getMainSceneSelection().getSelectedObjects( outListObject );
                    return;
                }
                editor::EditorSceneUtil::collectObjectsByID( *pManager, target._listSelectedID, outListObject );
            }

            /** @brief 대상 오브젝트가 하나 이상이면 true 입니다(복제 · 복사 · 지우기의 켜짐). */
            static bool hasTargetObjects( const EditorCommandTarget& target )
            {
                // 켜짐 검사는 메뉴 · 단축키 표가 프레임마다 부른다. 대상이 지금 선택이면 목록을 만들지 않고 묻는다(`collectTargetObjects` 와 같은 판정).
                if ( target._listSelectedID.empty() )
                    return editor::EditorSceneUtil::getActiveObjectManager() != nullptr && editor::EditorFocusUtil::getMainSceneSelection().hasLiveSelectedObject();
                vector<GameObject*> listObject;
                collectTargetObjects( target, listObject );
                return listObject.empty() == false;
            }
        };
    } // namespace

    GameObject* EditorGameObjectCommands::findTargetObject( const EditorCommandTarget& target )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager == nullptr )
            return nullptr;
        if ( target._hoveredID != 0 )
            return pManager->findGameObjectByID( target._hoveredID );
        return editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject();
    }

    const GameObject* EditorGameObjectCommands::findEditorCameraObject()
    {
        const CameraComponent* pEditorCamera = EditorCamera::find( editor::EditorSceneUtil::getActiveScene() );
        return pEditorCamera != nullptr ? &pEditorCamera->getOwner() : nullptr;
    }

    void EditorGameObjectCommands::moveTargetStep( const EditorCommandTarget& target, StepDirection direction )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        GameObject*        pObject  = findTargetObject( target );
        if ( pManager != nullptr && pObject != nullptr )
            (void)EditorSiblingOrder::moveStep( *pManager, pObject, direction, findEditorCameraObject() ); // 끝이면 아무것도 하지 않는다
    }

    Component* EditorGameObjectCommands::findTargetComponent( const EditorCommandTarget& target, GameObject*& pOutOwner )
    {
        pOutOwner = nullptr;
        if ( target._hoveredID == 0 )
            return nullptr;
        // 컴포넌트 id 만 든다(포인터를 프레임 넘어 들지 않는다) — 메뉴를 고르는 순간 주인을 찾는다.
        // 메뉴는 대개 인스펙터가 보이는 오브젝트(메인 선택)의 컴포넌트다. 거기서 먼저 찾는다 — 켜짐 검사가 메뉴가 열린 동안 프레임마다 명령 수만큼 불러 씬 전체 훑기가 곱해진다.
        Component* pSelectedComponent = nullptr;
        pOutOwner                     = editor::EditorFocusUtil::getMainSceneSelection().findSelectedObject( [&]( const GameObject& object )
        {
            pSelectedComponent = object.findComponentByID( target._hoveredID );
            return pSelectedComponent != nullptr;
        } );
        if ( pOutOwner != nullptr )
            return pSelectedComponent;
        // 메인 씬 다음에 인스펙터가 겨눈 씬(미리보기 창)을 본다 — 미리보기 카드도 같은 컴포넌트 메뉴다.
        const Scene*             pFocusedScene = editor::EditorFocusUtil::getFocusedScene();
        GameObjectManager* const arrManager[]  = { editor::EditorSceneUtil::getActiveObjectManager(), Scene::findObjectManager( pFocusedScene ) };
        Component*               pFound        = nullptr;
        for ( GameObjectManager* pManager : arrManager )
        {
            if ( pManager == nullptr || pFound != nullptr )
                continue;
            pManager->forEachGameObject( DevSceneIterationAccess::getKey(), [&]( GameObject* pObject )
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

    void EditorGameObjectCommands::removeComponent( GameObject* pOwner, Component* pComponent )
    {
        EditorTransaction  transaction;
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

    // 오브젝트 메뉴(계층 창의 행 · 빈 곳, 씬 뷰에서 오브젝트 위). 100 단위가 바뀌는 자리에 구분선이 들어간다.
    SW_EDITOR_COMMAND( ObjectCreate, EditorCommandIDs::kGameObjectCreate, "Create GameObject", "Creates an empty object at the scene root",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "GameObject" ) ).inContextMenu( EditorCommandTargetType::GameObject, 100 ),
                       &EditorGameObjectCommandsInternal::runCreate, nullptr, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectCreateChild, "scene.object.createChild", "Create Child GameObject", "Creates an empty object under this object",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "GameObject" ) ).inContextMenu( EditorCommandTargetType::GameObject, 110 ),
                       &EditorGameObjectCommandsInternal::runCreateChild, &EditorGameObjectCommandsInternal::hasSingleTargetObject, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectCreateFolder, "scene.object.createFolder", "Create Folder", "Creates an organizing folder at the scene root",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Folder" ) ).inContextMenu( EditorCommandTargetType::GameObject, 120 ),
                       &EditorGameObjectCommandsInternal::runCreateFolder, nullptr, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectCreateFolderInside, "scene.object.createFolderInside", "Create Folder Inside", "Creates an organizing folder under this object",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Folder" ) ).inContextMenu( EditorCommandTargetType::GameObject, 130 ),
                       &EditorGameObjectCommandsInternal::runCreateFolderInside, &EditorGameObjectCommandsInternal::hasSingleTargetObject, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectMoveUp, "scene.object.moveUp", "Move Up", "Moves this object up one place among its siblings",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "GameObject" ) ).inContextMenu( EditorCommandTargetType::GameObject, 200 ),
                       &EditorGameObjectCommandsInternal::runMoveUp, &EditorGameObjectCommandsInternal::hasSingleTargetObject, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectMoveDown, "scene.object.moveDown", "Move Down", "Moves this object down one place among its siblings",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "GameObject" ) ).inContextMenu( EditorCommandTargetType::GameObject, 210 ),
                       &EditorGameObjectCommandsInternal::runMoveDown, &EditorGameObjectCommandsInternal::hasSingleTargetObject, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectDuplicate, "scene.duplicate", "Duplicate", "Copies the selected objects with their children and selects the copies",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Copy" ) ).inContextMenu( EditorCommandTargetType::GameObject, 300 ).inScope( EditorKeyScope::panel( editorpanel::kHierarchy ) ).withKey( Key::D, ModifierKey::Ctrl ),
                       &EditorGameObjectCommandsInternal::runDuplicate, &EditorGameObjectCommandsInternal::hasTargetObjects, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectCopy, "scene.copy", "Copy", "Copies the selected objects to the clipboard",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Copy" ) ).inContextMenu( EditorCommandTargetType::GameObject, 310 ).inScope( EditorKeyScope::panel( editorpanel::kHierarchy ) ).withKey( Key::C, ModifierKey::Ctrl ),
                       &EditorGameObjectCommandsInternal::runCopy, &EditorGameObjectCommandsInternal::hasTargetObjects, NoScene, nullptr );
    SW_EDITOR_COMMAND( ObjectPaste, "scene.paste", "Paste", "Pastes the copied objects into the scene",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Plus" ) ).inContextMenu( EditorCommandTargetType::GameObject, 320 ).inScope( EditorKeyScope::panel( editorpanel::kHierarchy ) ).withKey( Key::V, ModifierKey::Ctrl ),
                       &EditorGameObjectCommandsInternal::runPaste, &EditorGameObjectCommandsInternal::canPaste, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectUnparent, "scene.object.unparent", "Unparent", "Moves the selected objects out of their parent to the scene root",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "GameObject" ) ).inContextMenu( EditorCommandTargetType::GameObject, 500 ),
                       &EditorGameObjectCommandsInternal::runUnparent, &EditorGameObjectCommandsInternal::hasParentedTarget, Scene, nullptr );
    SW_EDITOR_COMMAND( ObjectDestroy, "scene.delete", "Delete", "Deletes the selected objects and their children",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Trash" ) ).inContextMenu( EditorCommandTargetType::GameObject, 900 ).inScope( EditorKeyScope::panel( editorpanel::kHierarchy ) ).withKey( Key::Delete ),
                       &EditorGameObjectCommandsInternal::runDestroy, &EditorGameObjectCommandsInternal::hasTargetObjects, Scene, nullptr );

    // 씬 뷰의 빈 곳 메뉴(R6 — 코어 항목은 확장이 없어도 열린다).
    SW_EDITOR_COMMAND( ViewportCreateHere, "scene.viewport.createHere", "Create Empty Here", "Creates an empty object at the point that was clicked",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "GameObject" ) ).inContextMenu( EditorCommandTargetType::Viewport, 100 ),
                       &EditorGameObjectCommandsInternal::runCreateHere, nullptr, Scene, nullptr );
    SW_EDITOR_COMMAND( ViewportPaste, "scene.viewport.paste", "Paste", "Pastes the copied objects into the scene",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Plus" ) ).inContextMenu( EditorCommandTargetType::Viewport, 110 ),
                       &EditorGameObjectCommandsInternal::runPaste, &EditorGameObjectCommandsInternal::canPaste, Scene, nullptr );

    // 컴포넌트 메뉴 — 계층 창의 컴포넌트 행 · 인스펙터의 메인 카드 · 미리보기 카드가 같은 메뉴다. 프리셋 하위 메뉴(400)는 인스펙터 파일에 있다.
    // 지우기 · 옮기기 · 붙여넣기는 플레이 중에도 된다(사본을 바로 바꾸고 Stop 이 되돌린다 — 인스펙터 편집 규칙). 그래서 편집 칸이 SceneDuringPlay 다(거래는 받는다).
    SW_EDITOR_COMMAND( ComponentSelectOwner, "scene.component.selectOwner", "Select Owner GameObject", "Selects the object that owns this component",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "GameObject" ) ).inContextMenu( EditorCommandTargetType::Component, 100 ),
                       &EditorGameObjectCommandsInternal::runSelectOwner, &EditorGameObjectCommandsInternal::hasTargetComponent, NoScene, nullptr );
    SW_EDITOR_COMMAND( ComponentCopy, "scene.component.copy", "Copy Component", "Copies this component and its values to the clipboard",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Copy" ) ).inContextMenu( EditorCommandTargetType::Component, 200 ),
                       &EditorGameObjectCommandsInternal::runCopyComponent, &EditorGameObjectCommandsInternal::hasTargetComponent, NoScene, nullptr );
    SW_EDITOR_COMMAND( ComponentPasteValues, "scene.component.pasteValues", "Paste Component Values", "Overwrites this component with the copied values",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Plus" ) ).inContextMenu( EditorCommandTargetType::Component, 210 ),
                       &EditorGameObjectCommandsInternal::runPasteComponentValues, &EditorGameObjectCommandsInternal::canPasteComponentValues, SceneDuringPlay, nullptr );
    SW_EDITOR_COMMAND( ComponentPasteAsNew, "scene.component.pasteAsNew", "Paste as New Component", "Adds the copied component to the object that owns this component",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Plus" ) ).inContextMenu( EditorCommandTargetType::Component, 220 ),
                       &EditorGameObjectCommandsInternal::runPasteComponentAsNew, &EditorGameObjectCommandsInternal::canPasteComponentAsNew, SceneDuringPlay, nullptr );
    SW_EDITOR_COMMAND( ComponentMoveUp, "scene.component.moveUp", "Move Up", "Moves this component up in the component list",
                       EditorCommandInfo( "Scene" ).inContextMenu( EditorCommandTargetType::Component, 300 ),
                       &EditorGameObjectCommandsInternal::runMoveComponentUp, &EditorGameObjectCommandsInternal::canMoveComponentUp, SceneDuringPlay, nullptr );
    SW_EDITOR_COMMAND( ComponentMoveDown, "scene.component.moveDown", "Move Down", "Moves this component down in the component list",
                       EditorCommandInfo( "Scene" ).inContextMenu( EditorCommandTargetType::Component, 310 ),
                       &EditorGameObjectCommandsInternal::runMoveComponentDown, &EditorGameObjectCommandsInternal::canMoveComponentDown, SceneDuringPlay, nullptr );
    SW_EDITOR_COMMAND( ComponentRemove, "scene.component.remove", "Remove Component", "Removes this component from its object",
                       EditorCommandInfo( "Scene", SW_EDITOR_ICON_NAME( "Trash" ) ).inContextMenu( EditorCommandTargetType::Component, 900 ),
                       &EditorGameObjectCommandsInternal::runRemoveComponent, &EditorGameObjectCommandsInternal::hasTargetComponent, SceneDuringPlay, nullptr );

    // 콘솔 명령 — 시나리오 · 콘솔 입력 줄이 부른다(`DevCommandRegistrySubsystem`). 그 기능 옆에 둔다(언리얼 Exec 명령이 그 시스템 파일에 있는 것과 같다).

    SW_DEV_COMMAND( SelectType, "select.type", "select.type <ComponentType>", "Select every object with that component type (or a derived one)",
                    &EditorGameObjectCommandsInternal::runSelectType );
    SW_DEV_COMMAND( SelectMultiply, "select.multiply", "select.multiply <count>", "Duplicate every selected object until each has count copies (itself included) and select them all",
                    &EditorGameObjectCommandsInternal::runSelectMultiply );
    SW_DEV_COMMAND( AddComponent, "component.add", "component.add <ComponentType>", "Add a component to every selected object (hidden test types too)",
                    &EditorGameObjectCommandsInternal::runAddComponent );
    SW_DEV_COMMAND( SelectTag, "select.tag", "select.tag <Tag>", "Select every object with that tag (or a child tag)", &EditorGameObjectCommandsInternal::runSelectTag );
} // namespace sw::editor

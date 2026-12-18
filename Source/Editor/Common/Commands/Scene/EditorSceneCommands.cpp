#include "pch.h"

#include "Editor/Common/Commands/Scene/EditorSceneCommands.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/map.h"
#include "Core/Math/AABB.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Commands/Scene/EditorSiblingOrder.h"
#include "Editor/Common/EditorSceneIterationAccess.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Selection/ObjectClipboardSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/ComponentStableKey.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct EditorSceneCommandsInternal
        {
            /** @brief 서브트리를 자식부터(후위 순서) 모읍니다. 마지막이 pObject 입니다. */
            static void collectSubtreeChildFirst( GameObject* pObject, vector<GameObject*>& outListObject )
            {
                vector<GameObject*> listChild;
                pObject->getChildren( listChild );
                for ( GameObject* pChild : listChild )
                {
                    if ( pChild != nullptr )
                        collectSubtreeChildFirst( pChild, outListObject );
                }
                outListObject.push_back( pObject );
            }

            /** @brief 지울 오브젝트를 그 씬의 선택에서 한 번에 뺍니다. 미리보기 창의 오브젝트면 창의 선택에서 뺍니다(`findSelectionOf`). */
            static void removeFromSelection( GameObjectManager& manager, const vector<GameObject*>& listPendingDestroy )
            {
                EditorSelectionSubsystem* pSelection = editor::findSelectionOf( manager );
                if ( pSelection != nullptr )
                    pSelection->selectObjects( listPendingDestroy, SelectionMode::Remove );
            }

            /**
             * @brief `collectSubtreeChildFirst` 로 모은 서브트리 [@p first, @p last) 의 삭제를 한 배치로 기록하고 그 루트(마지막 칸)를 지웁니다.
             * @details 삭제는 자식까지 지운다(`destroyGameObject` 기본). 그래서 기록도 서브트리 전체를 남긴다. 루트 하나의 스냅샷만 남기면 되돌릴 때 부모만
             *          돌아오고 자식은 영영 사라진다. 자식부터 기록하므로 배치의 되돌리기(역순)는 부모를 원래 id 로 먼저 복원하고 자식이 그 id 로 다시 붙는다.
             */
            static void recordAndDestroySubtree( EditorTransaction& transaction, GameObjectManager& manager, const vector<GameObject*>& listPendingDestroy, size_t first, size_t last )
            {
                {
                    const EditorTransaction group( "Destroy GameObject" );
                    for ( size_t index = first; index < last; ++index )
                    {
                        transaction.recordDestruction( listPendingDestroy[index], "Destroy GameObject" );
                    }
                }
                manager.destroyGameObject( listPendingDestroy[last - 1] );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    GameObject* EditorSceneCommands::create( EditorTransaction& transaction, GameObjectManager* pManager, GameObject* pParent )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Create GameObject" ) == false )
            return nullptr;
        if ( pManager == nullptr )
            return nullptr;

        GameObject* pCreated = pManager->createGameObject( hashed_string( GameObject::kDefaultName ) );
        if ( pCreated == nullptr )
            return nullptr;

        pCreated->addComponent<SceneComponent>();
        if ( pParent != nullptr && pCreated->attachToParent( pParent ) == false )
            SW_LOG_WARNING_ID( "EditorSceneCommands.NewObjectCouldNot", "New object could not be put under '%#' - it is created at the root", pParent->getName().c_str() );

        transaction.recordCreation( pCreated, "Create GameObject" );
        select( pCreated, SelectionMode::Replace );
        return pCreated;
    }

    GameObject* EditorSceneCommands::duplicate( EditorTransaction& transaction, GameObjectManager* pManager, GameObject* pOriginal )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Duplicate GameObject" ) == false )
            return nullptr;
        if ( pManager == nullptr || pOriginal == nullptr )
            return nullptr;

        // 서브트리 전체를 복제한다(유니티 Ctrl+D, 언리얼 Duplicate). 씬은 자식을 별도 씬 오브젝트로 저장하므로, 선택한 것만 복제하면
        // 자식은 원본 밑에 남는다. 부모부터 모은다. 되돌리기 배치의 다시 하기가 부모를 먼저 복원하기 때문이다.
        vector<GameObject*> listSource;
        EditorSceneCommandsInternal::collectSubtreeChildFirst( pOriginal, listSource );
        VectorUtil::reverse( listSource );

        vector<vector<uint8>> listState( listSource.size() );
        for ( size_t sourceIndex = 0; sourceIndex < listSource.size(); ++sourceIndex )
        {
            if ( ObjectStateSerializer::save( listSource[sourceIndex], listState[sourceIndex], ObjectSaveParams{ SerializePurpose::Authoring } ) == false )
                return nullptr;
        }

        // 복제본끼리의 부착(자식에서 복제된 부모로, 또는 한 오브젝트 안)은 배치가 원본 id 로 연결한다. 복제한 루트의 부모는 배치 밖에 있으므로
        // 같은 실행의 id 로 원본과 같은 부모, 같은 소켓에 붙는다. 이름으로 찾으면 안 된다. 이름이 유일하게 바뀐 복제본(`Rig` 에서 `Rig_2`)의
        // 메시가 원본의 루트에 붙고, 루트는 원본 부모의 primary 에 다시 붙어 소켓을 잃는다.
        ObjectStateBatch    batch( ObjectIDSpace::Live );
        vector<GameObject*> listCopy;
        listCopy.reserve( listSource.size() );
        bool bAllLoaded = true;
        for ( size_t sourceIndex = 0; sourceIndex < listSource.size(); ++sourceIndex )
        {
            GameObject* pCopy = pManager->createGameObject( listSource[sourceIndex]->getName() );
            if ( pCopy == nullptr )
            {
                bAllLoaded = false;
                break;
            }
            listCopy.push_back( pCopy );
            ObjectLoadContext context{ SerializePurpose::Authoring };
            context._pBatch            = &batch;
            context._savedID           = listSource[sourceIndex]->getObjectID();
            const vector<uint8>& state = listState[sourceIndex];
            if ( ObjectStateSerializer::load( pCopy, state.data(), state.size(), context ) == 0 )
            {
                bAllLoaded = false;
                break;
            }
        }
        // `Live` 배치는 런타임 id 가 맞아 옮기지 못한 핸들을 실패로 치지 않는다. 늘 true 다.
        [[maybe_unused]] const bool bLinked = batch.finish();
        SW_ASSERT( bLinked );
        if ( bAllLoaded == false )
        {
            SW_LOG_WARNING_ID( "EditorSceneCommands.DuplicateFailedReadCopied", "Duplicate of '%#' failed to read a copied state - nothing was duplicated", pOriginal->getName().c_str() );
            for ( GameObject* pCopy : listCopy )
            {
                pManager->destroyGameObject( pCopy );
            }
            return nullptr;
        }

        GameObject*                              pNewObject = listCopy.front();
        StringBuilder<constant::buffer::kMax256> newName;
        newName.appendFormat( "%#_Copy", pOriginal->getName().c_str() );
        pNewObject->setName( hashed_string( newName.c_str() ) );

        const bool bEditorActive = editor::isEditorShellActive();
        {
            const EditorTransaction group( "Duplicate GameObject" );
            for ( size_t copyIndex = 0; copyIndex < listCopy.size(); ++copyIndex )
            {
                const string prefabPath{ ( bEditorActive ) ? editor::getSubsystem<EditorWorkspaceSubsystem>().getPlacedPrefabPath( *listSource[copyIndex] )
                                                           : string_view{} };
                if ( prefabPath.empty() == false && bEditorActive )
                    editor::getSubsystem<EditorWorkspaceSubsystem>().setPlacedPrefabPath( *listCopy[copyIndex], prefabPath );
                transaction.recordCreation( listCopy[copyIndex], "Duplicate GameObject" );
            }
        }
        select( pNewObject, SelectionMode::Replace );
        return pNewObject;
    }

    bool EditorSceneCommands::reparent( EditorTransaction& transaction, GameObject* pChild, GameObject* pNewParent, string_view undoLabel )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Reparent GameObject" ) == false )
            return false;
        const bool bInvalidReparentTarget = pChild == nullptr || pNewParent == nullptr || pChild == pNewParent;
        if ( bInvalidReparentTarget )
            return false;
        if ( wouldCreateParentCycle( pChild, pNewParent ) )
            return false;

        const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pChild );
        // 끌어 놓은 위치에 그대로 있도록 월드 트랜스폼을 유지한다(유니티 계층 창, 언리얼 아웃라이너와 같다). 로컬을 유지하면 새 부모만큼 튄다.
        if ( pChild->attachToParent( pNewParent, AttachRule::KeepWorld ) == false )
            return false;

        const expected<ObjectSnapshot> afterSnapshot = EditorTransaction::captureSnapshot( pChild );
        transaction.recordModify( pChild, beforeSnapshot, afterSnapshot, undoLabel );
        select( pChild, SelectionMode::Replace );
        return true;
    }

    bool EditorSceneCommands::unparent( EditorTransaction& transaction, GameObject* pObject, string_view undoLabel )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Unparent GameObject" ) == false )
            return false;
        if ( pObject == nullptr || pObject->getParent() == nullptr )
            return false;

        const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pObject );
        pObject->detachFromParent( AttachRule::KeepWorld );
        const expected<ObjectSnapshot> afterSnapshot = EditorTransaction::captureSnapshot( pObject );
        transaction.recordModify( pObject, beforeSnapshot, afterSnapshot, undoLabel );
        select( pObject, SelectionMode::Replace );
        return true;
    }

    uint32 EditorSceneCommands::destroyObjects( EditorTransaction& transaction, GameObjectManager* pManager, const vector<GameObject*>& listObject )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Destroy GameObjects" ) == false || pManager == nullptr )
            return 0;
        // 고른 조상이 있으면 건너뛴다. 조상을 지우면 자식도 지워지므로, 먼저 지운 자식을 다시 지우지 않는다.
        const vector<GameObject*> listRoot = EditorSelectionSubsystem::filterTopLevel( listObject );
        if ( listRoot.empty() )
            return 0;

        // 모든 서브트리를 한 목록에 모아 선택에서 한 번에 뺀다 — 루트마다 빼면 루트 수 × 선택 수다.
        vector<GameObject*> listPendingDestroy;
        vector<size_t>      listSubtreeEnd;
        listSubtreeEnd.reserve( listRoot.size() );
        for ( GameObject* pObject : listRoot )
        {
            EditorSceneCommandsInternal::collectSubtreeChildFirst( pObject, listPendingDestroy );
            listSubtreeEnd.push_back( listPendingDestroy.size() );
        }
        EditorSceneCommandsInternal::removeFromSelection( *pManager, listPendingDestroy );

        fixed_string<constant::buffer::kMax64> transactionLabel;
        if ( listRoot.size() == 1 )
            transactionLabel = "Destroy GameObject";
        else
            transactionLabel.assignFormat( "Destroy %# GameObjects", listRoot.size() );
        const EditorTransaction group( transactionLabel );
        size_t                  first = 0;
        for ( const size_t last : listSubtreeEnd )
        {
            EditorSceneCommandsInternal::recordAndDestroySubtree( transaction, *pManager, listPendingDestroy, first, last );
            first = last;
        }
        return static_cast<uint32>( listRoot.size() );
    }

    void EditorSceneCommands::collectRootsInOrder( GameObjectManager& manager, vector<GameObject*>& outListRoot )
    {
        outListRoot.clear();
        manager.forEachGameObject( editor::EditorSceneIterationAccess::getKey(), [&outListRoot]( GameObject* pObject )
        {
            const bool bRootObject = pObject != nullptr && pObject->getParent() == nullptr && pObject->isPendingDestroy() == false;
            if ( bRootObject )
                outListRoot.push_back( pObject );
        } );
        EditorSiblingOrder::sortSiblings( outListRoot );
    }

    void EditorSceneCommands::duplicateObjects( EditorTransaction& transaction, GameObjectManager* pManager, const vector<GameObject*>& listObject, vector<GameObject*>& outListCreated )
    {
        outListCreated.clear();
        // 고른 조상이 있으면 건너뛴다. 조상의 복제가 서브트리째 자식을 복제하므로, 자식을 따로 또 복제하면 사본이 둘이 된다.
        const vector<GameObject*> listRoot            = EditorSelectionSubsystem::filterTopLevel( listObject );
        const bool                bNothingToDuplicate = EditorPlaySessionSubsystem::validateSceneEdit( "Duplicate GameObjects" ) == false || pManager == nullptr || listRoot.empty();
        if ( bNothingToDuplicate )
            return;
        fixed_string<constant::buffer::kMax64> transactionLabel;
        if ( listRoot.size() == 1 )
            transactionLabel = "Duplicate GameObject";
        else
            transactionLabel.assignFormat( "Duplicate %# GameObjects", listRoot.size() );
        const EditorTransaction group( transactionLabel );
        for ( GameObject* pSource : listRoot )
        {
            GameObject* pCopy = duplicate( transaction, pManager, pSource );
            if ( pCopy != nullptr )
                outListCreated.push_back( pCopy );
        }
    }

    bool EditorSceneCommands::destroy( EditorTransaction& transaction, GameObjectManager* pManager, GameObject* pObject )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Destroy GameObject" ) == false )
            return false;
        if ( pManager == nullptr || pObject == nullptr )
            return false;

        vector<GameObject*> listSubtree;
        EditorSceneCommandsInternal::collectSubtreeChildFirst( pObject, listSubtree );
        EditorSceneCommandsInternal::removeFromSelection( *pManager, listSubtree );
        EditorSceneCommandsInternal::recordAndDestroySubtree( transaction, *pManager, listSubtree, 0, listSubtree.size() );
        return true;
    }

    bool EditorSceneCommands::rename( EditorTransaction& transaction, GameObject* pObject, const utf8* pNewName )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Rename GameObject" ) == false )
            return false;
        if ( pObject == nullptr || StringUtil::isNullOrEmpty( pNewName ) )
            return false;

        const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pObject );
        pObject->setName( hashed_string( pNewName ) );
        const expected<ObjectSnapshot> afterSnapshot = EditorTransaction::captureSnapshot( pObject );
        transaction.recordModify( pObject, beforeSnapshot, afterSnapshot, "Rename GameObject" );
        return true;
    }

    void EditorSceneCommands::setActive( EditorTransaction& transaction, GameObject* pObject, bool bActive )
    {
        if ( pObject == nullptr || pObject->isActiveSelf() == bActive )
            return;
        const EditorSceneEditRoute route = EditorPlaySessionSubsystem::routeSceneEdit( "Set active" );
        if ( route == EditorSceneEditRoute::Refused )
            return;
        if ( route == EditorSceneEditRoute::PlayCopy )
        {
            pObject->setActive( bActive ); // 플레이 중에는 기록 없이 켜고 끈다(실행 중 객체 확인용)
            return;
        }
        const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pObject );
        pObject->setActive( bActive );
        commitModify( transaction, pObject, beforeSnapshot, bActive ? "Activate GameObject" : "Deactivate GameObject" );
    }

    Component* EditorSceneCommands::addComponent( EditorTransaction& transaction, GameObject* pObject, const hashed_string& typeName )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Add component" ) == false )
            return nullptr;
        const bool bInvalidComponentTarget = pObject == nullptr || pObject->getMutableManager() == nullptr || typeName.empty();
        if ( bInvalidComponentTarget )
            return nullptr;

        const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pObject );
        Component*                     pComp          = pObject->getMutableManager()->addComponentByName( pObject, typeName );
        if ( pComp == nullptr )
            return nullptr;
        // 저작으로 더한 컴포넌트는 새 고정 지역 id 를 받는다(이름으로 만드는 길은 직렬화와 같이 주지 않는다 — `GameObject::addComponentForReflection`).
        ComponentStableKey::assignFreshLocalID( pComp );
        pComp->onPostLoad();
        commitModify( transaction, pObject, beforeSnapshot, "Add Component" );
        return pComp;
    }

    bool EditorSceneCommands::destroyComponent( EditorTransaction& transaction, GameObjectManager* pManager, GameObject* pObject, Component* pComp )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Remove component" ) == false )
            return false;
        const bool bInvalidRemoveArguments = pManager == nullptr || pObject == nullptr || pComp == nullptr;
        if ( bInvalidRemoveArguments )
            return false;

        const bool bEditorActive = editor::isEditorShellActive();
        if ( bEditorActive )
        {
            EditorWorkspaceSubsystem& ws = editor::getSubsystem<EditorWorkspaceSubsystem>();
            if ( ws.getSelectedObjectID() == pObject->getObjectID() &&
                 ws.getSelectedComponentID() == pComp->getComponentID() )
            {
                ws.setSelectedComponentID( 0 );
                ws.setSelectedComponentKey( "" );
            }
        }

        // 기록을 남긴다. 기록도 dirty 도 없으면 되돌릴 수 없고, 그대로 다른 씬을 열면 묻지도 않고 사라진다. 삭제 대기 컴포넌트는
        // 스냅샷에 들어가지 않으므로 지우기 전과 후의 스냅샷이 다르다. 그래서 되돌리면 그 컴포넌트가 원래 id 로 돌아온다.
        const expected<ObjectSnapshot> beforeSnapshot = EditorTransaction::captureSnapshot( pObject );
        pManager->destroyComponent( pComp );
        commitModify( transaction, pObject, beforeSnapshot, "Remove Component" );
        return true;
    }

    void EditorSceneCommands::select( GameObject* pObject, SelectionMode mode )
    {
        if ( pObject == nullptr )
            return;

        // 컨텍스트 없이 도는 명령(테스트 · 헤드리스 복제)은 고를 창이 없다 — 선택은 편집 창이 있을 때의 덧붙임이다.
        const bool bEditorActive = editor::isEditorShellActive();
        if ( bEditorActive == false )
            return;

        editor::getSubsystem<EditorWorkspaceSubsystem>().selectGameObject( pObject, mode );
    }

    void EditorSceneCommands::collectObjectsWithComponent( GameObjectManager& manager, const TypeInfo* pComponentType, vector<GameObject*>& outListObject )
    {
        outListObject.clear();
        if ( pComponentType == nullptr )
            return;
        manager.forEachGameObject( editor::EditorSceneIterationAccess::getKey(), [pComponentType, &outListObject]( GameObject* pObject )
        {
            if ( pObject == nullptr || pObject->isPendingDestroy() )
                return;
            for ( const Component* pComponent : pObject->getComponents() )
            {
                const TypeInfo* pType = pComponent != nullptr && pComponent->isPendingDestroy() == false ? pComponent->getTypeInfo() : nullptr;
                if ( pType != nullptr && pType->isDerivedFrom( pComponentType ) )
                {
                    outListObject.push_back( pObject );
                    return;
                }
            }
        } );
    }

    void EditorSceneCommands::collectObjectsWithTag( GameObjectManager& manager, TagID tag, vector<GameObject*>& outListObject )
    {
        outListObject.clear();
        if ( tag.isValid() == false )
            return;
        manager.forEachGameObject( editor::EditorSceneIterationAccess::getKey(), [tag, &outListObject]( GameObject* pObject )
        {
            const bool bMatchingLiveObject = pObject != nullptr && pObject->isPendingDestroy() == false && pObject->getTags().hasTag( tag );
            if ( bMatchingLiveObject )
                outListObject.push_back( pObject );
        } );
    }

    uint32 EditorSceneCommands::selectObjects( const vector<GameObject*>& listObject )
    {
        EditorWorkspaceSubsystem& workspace = editor::getSubsystem<EditorWorkspaceSubsystem>();
        // 바꾸기 선택이므로 대상이 없으면 기존 선택도 비운다(언리얼 "같은 클래스 모두 선택" 과 같다).
        if ( listObject.empty() )
        {
            workspace.clearSelection();
            return 0;
        }
        workspace.selectGameObjects( listObject, SelectionMode::Replace );
        return static_cast<uint32>( listObject.size() );
    }

    bool EditorSceneCommands::wouldCreateParentCycle( GameObject* pChild, GameObject* pNewParent )
    {
        if ( pChild == nullptr || pNewParent == nullptr )
            return true;
        return pNewParent->isDescendantOf( pChild );
    }

    void EditorSceneCommands::applyLocalTransform( GameObject* pObject, const float3& translation, const float3& rotationRad,
                                                   const float3& scale )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Apply local transform" ) == false )
            return;
        if ( pObject == nullptr )
            return;

        SceneComponent* pSceneComp = pObject->getPrimarySceneComponent();
        if ( pSceneComp == nullptr )
            return;

        pSceneComp->setLocalPosition( translation );
        pSceneComp->setLocalRotation( rotationRad );
        pSceneComp->setLocalScale( scale );
    }

    void EditorSceneCommands::applyWorldTransform( GameObject* pObject, const float4x4& worldMatrix )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Apply world transform" ) == false )
            return;
        if ( pObject == nullptr )
            return;

        SceneComponent* pSceneComp = pObject->getPrimarySceneComponent();
        if ( pSceneComp != nullptr )
            pSceneComp->setWorldTransform( worldMatrix );
    }

    void EditorSceneCommands::snapTranslationToSurface( GameObject* pObject, float3& translation )
    {
        if ( pObject == nullptr )
            return;

        // 크기는 월드 상자 하나로 측정한다(`GameObject::getWorldBox`). 기준점(primary 의 월드 위치)에서 바닥까지의 거리를 지금 상자에서 얻는다.
        float32               bottomOffset = 0.0f;
        const SceneComponent* pMyScene     = pObject->getPrimarySceneComponent();
        AABB                  myBox{};
        if ( pMyScene != nullptr && pObject->getWorldBox( myBox ) )
            bottomOffset = pMyScene->getWorldPosition()._y - myBox._min._y;

        Scene* pScene = editor::getActiveScene();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
        {
            translation._y = bottomOffset;
            return;
        }

        GameObjectManager* pManager = pScene->getObjectManager();
        float32            hitY     = 0.0f;
        bool               bHit     = false;
        // 바닥은 모든 오브젝트의 월드 상자 윗면으로 찾는다. 편집 중에는 물리 바디가 없고, 콜라이더도 플레이 중에만 2D 씬에 들어간다.

        // 반환값을 const& 로 받으면 복사가 없어 보이지만, 값으로 반환하는 함수라 그때마다 벡터를 하나 할당한다. 그래서
        // 채워 넣는 쪽 오버로드를 쓴다.
        vector<GameObject*> listAll;
        pManager->getAllGameObjects( editor::EditorSceneIterationAccess::getKey(), listAll );
        for ( const GameObject* pOther : listAll )
        {
            if ( pOther == nullptr || pOther == pObject )
                continue;

            // 다른 오브젝트의 윗면과 바닥 면적도 월드 상자로 본다. 메시의 로컬 스케일에 단위 상자를 곱해 계산하면, 부모가 키운 바닥이나
            // 단위 상자가 아닌 메시(평면, 구)의 윗면을 틀리게 잡는다.
            AABB otherBox{};
            if ( pOther->isActiveInHierarchy() && pOther->getWorldBox( otherBox ) )
            {
                const float32 topY                    = otherBox._max._y;
                const bool    bSupportsPlacementOnTop = topY <= translation._y + 10.0f && ( topY > hitY || bHit == false ) && otherBox._min._x <= translation._x &&
                                                     translation._x <= otherBox._max._x && otherBox._min._z <= translation._z && translation._z <= otherBox._max._z;
                if ( bSupportsPlacementOnTop )
                {
                    hitY = topY;
                    bHit = true;
                }
            }
        }

        translation._y = ( bHit ? hitY : 0.0f ) + bottomOffset;
    }

    void EditorSceneCommands::commitModify( EditorTransaction& transaction, GameObject* pObject, const expected<ObjectSnapshot>& before, string_view undoLabel )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Commit modify" ) == false )
            return;
        if ( pObject == nullptr )
            return;

        const expected<ObjectSnapshot> afterSnapshot = EditorTransaction::captureSnapshot( pObject );
        transaction.recordModify( pObject, before, afterSnapshot, undoLabel );
    }

    EditorSceneCommands::SceneStatistics EditorSceneCommands::collectSceneStatistics( GameObjectManager* pManager )
    {
        SceneStatistics stats{};
        if ( pManager == nullptr )
            return stats;

        // 타입 이름에서 인스턴스 수로의 대응이다. 이름으로 묶으므로 게임과 키트의 것을 포함해 등록된 모든 컴포넌트가 잡힌다.
        map<string, uint32> mapTypeToCount;

        pManager->forEachGameObject( editor::EditorSceneIterationAccess::getKey(), [&]( GameObject* pObject )
        {
            if ( pObject == nullptr )
                return;

            ++stats._objectCount;
            if ( pObject->getParent() == nullptr )
                ++stats._rootCount;

            pObject->forEachComponent( [&]( Component* pComp )
            {
                if ( pComp == nullptr )
                    return;

                ++stats._componentCount;

                const TypeInfo* pTypeInfo = pComp->getTypeInfo();
                if ( pTypeInfo == nullptr )
                    return;

                // 인스턴스마다 센다. 한 오브젝트에 같은 타입이 여럿이면 그 수만큼 센다.
                ++mapTypeToCount[string{ pTypeInfo->_name.c_str() }];
            } );
        } );

        stats._listDistribution.reserve( mapTypeToCount.size() );
        for ( const auto& [typeName, count] : mapTypeToCount )
        {
            stats._listDistribution.push_back( ComponentDistributionRow{ typeName, count } );
        }

        // 많은 것부터 보여 주는 편이 읽기 쉽다. 수가 같으면 이름순으로 안정화한다.
        VectorUtil::sort( stats._listDistribution, []( const ComponentDistributionRow& lhs, const ComponentDistributionRow& rhs )
        {
            if ( lhs._instanceCount != rhs._instanceCount )
                return lhs._instanceCount > rhs._instanceCount;
            return lhs._typeName < rhs._typeName;
        } );

        return stats;
    }

    void EditorSceneCommands::setHiddenInEditor( GameObject* pObject, bool bHidden, EditorHiddenScope scope )
    {
        if ( pObject == nullptr )
            return;
        pObject->setRenderHidden( bHidden );
        for ( Component* pComponent : pObject->getComponents() )
        {
            if ( pComponent != nullptr && isA<MeshComponent>( pComponent ) )
                static_cast<MeshComponent*>( pComponent )->markRenderStateDirty();
        }
        if ( scope == EditorHiddenScope::ObjectOnly )
            return;
        vector<GameObject*> listChild;
        pObject->getChildren( listChild );
        for ( GameObject* pChild : listChild )
        {
            setHiddenInEditor( pChild, bHidden, scope );
        }
    }

    uint32 EditorSceneCommands::copyObjects( const vector<GameObject*>& listObject )
    {
        vector<ObjectClipboardEntry> listCopied;
        const bool                   bEditorActive = editor::isEditorShellActive();
        uint32                       rootCount{ 0 };
        for ( GameObject* pRoot : EditorSelectionSubsystem::filterTopLevel( listObject ) ) // 선택한 것 안의 자손은 조상의 서브트리로 한 번만 복사한다
        {
            vector<GameObject*> listSubtree;
            EditorSceneCommandsInternal::collectSubtreeChildFirst( pRoot, listSubtree );
            VectorUtil::reverse( listSubtree ); // 부모부터 둔다. 붙여 넣을 때 자식이 먼저 만든 부모에 붙는다
            for ( GameObject* pObject : listSubtree )
            {
                ObjectClipboardEntry copied{};
                copied._name    = pObject->getName();
                copied._savedID = pObject->getObjectID();
                copied._bRoot   = pObject == pRoot;
                if ( ObjectStateSerializer::save( pObject, copied._stateBytes, ObjectSaveParams{ SerializePurpose::Authoring } ) == false )
                    return 0;
                if ( bEditorActive )
                    copied._prefabPath = editor::getSubsystem<EditorWorkspaceSubsystem>().getPlacedPrefabPath( *pObject );
                listCopied.push_back( std::move( copied ) );
            }
            ++rootCount;
        }
        if ( rootCount > 0 )
            editor::getSubsystem<ObjectClipboardSubsystem>().setEntries( std::move( listCopied ) );
        return rootCount;
    }

    bool EditorSceneCommands::hasCopiedObjects()
    {
        return editor::getSubsystem<ObjectClipboardSubsystem>().getEntries().empty() == false;
    }

    void EditorSceneCommands::pasteObjects( EditorTransaction& transaction, GameObjectManager* pManager, vector<GameObject*>& outListCreated )
    {
        outListCreated.clear();
        const vector<ObjectClipboardEntry>& listCopied      = editor::getSubsystem<ObjectClipboardSubsystem>().getEntries();
        const bool                          bNothingToPaste = EditorPlaySessionSubsystem::validateSceneEdit( "Paste GameObjects" ) == false || pManager == nullptr || listCopied.empty();
        if ( bNothingToPaste )
            return;
        // 복제와 같은 경로다. 배치가 복사할 때의 id 로 사본끼리 연결한다. 루트는 씬의 루트로 둔다. 다른 씬에는 원래 부모가 없기 때문이다.
        ObjectStateBatch    batch( ObjectIDSpace::Live );
        vector<GameObject*> listCopy;
        listCopy.reserve( listCopied.size() );
        bool bAllLoaded = true;
        for ( const ObjectClipboardEntry& copied : listCopied )
        {
            // 같은 씬에 붙이면 이름이 겹치므로 저장소가 번호를 붙인다(`<이름>_2`, 유니티의 붙여 넣기와 같다).
            GameObject* pCopy = pManager->createGameObject( copied._name );
            if ( pCopy == nullptr )
            {
                bAllLoaded = false;
                break;
            }
            listCopy.push_back( pCopy );
            ObjectLoadContext context{ SerializePurpose::Authoring };
            context._pBatch  = &batch;
            context._savedID = copied._savedID;
            bAllLoaded       = ObjectStateSerializer::load( pCopy, copied._stateBytes.data(), copied._stateBytes.size(), context ) != 0;
            if ( bAllLoaded == false )
                break;
        }
        // `Live` 배치는 런타임 id 가 맞아 옮기지 못한 핸들을 실패로 치지 않는다. 늘 true 다.
        [[maybe_unused]] const bool bLinked = batch.finish();
        SW_ASSERT( bLinked );
        if ( bAllLoaded == false )
        {
            SW_LOG_WARNING_ID( "EditorSceneCommands.PasteFailedReadCopied", "Paste failed to read a copied object - nothing was pasted" );
            for ( GameObject* pCopy : listCopy )
            {
                pManager->destroyGameObject( pCopy );
            }
            return;
        }
        const bool                               bEditorActive = editor::isEditorShellActive();
        StringBuilder<constant::buffer::kMax256> labelBuilder;
        labelBuilder.appendFormat( "Paste %# GameObject(s)", listCopy.size() );
        const string label{ labelBuilder.view() };
        {
            const EditorTransaction group( label );
            for ( size_t copyIndex = 0; copyIndex < listCopy.size(); ++copyIndex )
            {
                GameObject* pCopy = listCopy[copyIndex];
                if ( listCopied[copyIndex]._bRoot )
                {
                    if ( pCopy->getParent() != nullptr )
                        pCopy->detachFromParent();
                    outListCreated.push_back( pCopy );
                }
                if ( listCopied[copyIndex]._prefabPath.empty() == false && bEditorActive )
                    editor::getSubsystem<EditorWorkspaceSubsystem>().setPlacedPrefabPath( *pCopy, listCopied[copyIndex]._prefabPath );
                transaction.recordCreation( pCopy, label );
            }
        }
        // 붙여 넣은 것은 그 씬의 선택에 놓는다. 미리보기 창에 붙이면 창의 선택에 놓는다.
        EditorSelectionSubsystem* pSelection = editor::findSelectionOf( *pManager );
        if ( pSelection != nullptr )
            pSelection->selectObjects( outListCreated, SelectionMode::Replace );
    }
} // namespace sw::editor

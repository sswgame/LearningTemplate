#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/AABB.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/FormatString.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Commands/Scene/EditorSiblingOrder.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorObjectRemoval.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Selection/ObjectClipboardSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ComponentStableKey.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct EditorSceneCommandsInternal
        {
            static constexpr float32 kPlacementTopReach = 10.0f; ///< 놓을 자리 위로 이만큼까지의 윗면을 받침으로 본다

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

            /** @brief 서브트리 @p pRoot 의 상태를 부모부터 @p inoutListEntry 에 담습니다(복사 · 복제). 상태를 쓰지 못하면 false 입니다. */
            static bool appendSubtreeEntries( GameObject* pRoot, const EditorWorkspaceSubsystem* pWorkspace, vector<ObjectClipboardSubsystem::Entry>& inoutListEntry )
            {
                vector<GameObject*> listSubtree;
                collectSubtreeChildFirst( pRoot, listSubtree );
                VectorUtil::reverse( listSubtree ); // 부모부터 둔다. 되돌리기 배치의 다시 하기와 붙여 넣기가 부모를 먼저 만든다
                for ( GameObject* pObject : listSubtree )
                {
                    ObjectClipboardSubsystem::Entry entry{};
                    entry._name    = pObject->getName();
                    entry._savedID = pObject->getObjectID();
                    entry._bRoot   = pObject == pRoot;
                    if ( ObjectStateSerializer::save( pObject, entry._stateBytes, ObjectSaveParams{ SerializePurpose::Authoring } ) == false )
                        return false;
                    if ( pWorkspace != nullptr )
                    {
                        entry._prefabPath        = pWorkspace->getPlacedPrefabPath( *pObject );
                        entry._prefabSourceHash  = EditorWorkspaceSubsystem::findPrefabSourceHash( *pObject );
                        entry._prefabOverrideXML = pWorkspace->getPlacedPrefabOverrideXML( *pObject );
                    }
                    inoutListEntry.push_back( std::move( entry ) );
                }
                return true;
            }

            /**
             * @brief @p listEntry 를 새 오브젝트로 읽습니다(복제 · 붙여 넣기). 하나라도 못 읽으면 만든 것을 모두 지우고 false 입니다.
             * @details 사본끼리의 부착 · 핸들은 배치가 저장한 id 로 잇는다. 배치 밖(복제한 루트의 부모)은 같은 실행의 id 라 원본과 같은 부모 · 소켓에 붙는다.
             *          이름으로 찾으면 이름이 유일하게 바뀐 사본(`Rig` 에서 `Rig_2`)의 메시가 원본의 루트에 붙는다.
             */
            static bool loadObjectCopies( GameObjectManager& manager, const vector<ObjectClipboardSubsystem::Entry>& listEntry, vector<GameObject*>& outListCopy )
            {
                outListCopy.clear();
                outListCopy.reserve( listEntry.size() );
                ObjectStateBatch batch( ObjectIDSpace::Live );
                bool             bAllLoaded = true;
                for ( const ObjectClipboardSubsystem::Entry& entry : listEntry )
                {
                    // 같은 씬에 만들면 이름이 겹치므로 저장소가 번호를 붙인다(`<이름>_2`, 유니티의 붙여 넣기와 같다).
                    GameObject* pCopy = manager.createGameObject( entry._name );
                    if ( pCopy == nullptr )
                    {
                        bAllLoaded = false;
                        break;
                    }
                    outListCopy.push_back( pCopy );
                    ObjectLoadContext context{ SerializePurpose::Authoring };
                    context._pBatch  = &batch;
                    context._savedID = entry._savedID;
                    bAllLoaded       = ObjectStateSerializer::load( pCopy, entry._stateBytes.data(), entry._stateBytes.size(), context ) != 0;
                    if ( bAllLoaded == false )
                        break;
                }
                batch.finishLive();
                if ( bAllLoaded )
                    return true;
                for ( GameObject* pCopy : outListCopy )
                {
                    manager.destroyGameObject( pCopy );
                }
                outListCopy.clear();
                return false;
            }

            /** @brief 읽은 사본 @p listCopy 를 되돌리기 묶음 @p label 하나로 기록합니다. 프리팹 인스턴스였던 것은 그 경로를 다시 단다. */
            static void recordCopies( EditorTransaction& transaction, string_view label, const vector<ObjectClipboardSubsystem::Entry>& listEntry, const vector<GameObject*>& listCopy, EditorWorkspaceSubsystem* pWorkspace )
            {
                const EditorTransaction group( label );
                for ( size_t copyIndex = 0; copyIndex < listCopy.size(); ++copyIndex )
                {
                    const bool bPrefab = pWorkspace != nullptr && listEntry[copyIndex]._prefabPath.empty() == false;
                    if ( bPrefab )
                        pWorkspace->setPlacedPrefabPath( *listCopy[copyIndex], listEntry[copyIndex]._prefabPath, listEntry[copyIndex]._prefabSourceHash, listEntry[copyIndex]._prefabOverrideXML );
                    transaction.recordCreation( listCopy[copyIndex], label );
                }
            }

            /** @brief 지울 오브젝트를 그 씬의 선택에서 한 번에 뺍니다. 미리보기 창의 오브젝트면 창의 선택에서 뺍니다(`EditorFocusUtil::findSelectionOf`). */
            static void removeFromSelection( GameObjectManager& manager, const vector<GameObject*>& listPendingDestroy )
            {
                EditorSelectionSubsystem* pSelection = editor::EditorFocusUtil::findSelectionOf( manager );
                if ( pSelection != nullptr )
                    pSelection->selectObjects( listPendingDestroy, SelectionMode::Remove );
            }

            /**
             * @brief `collectSubtreeChildFirst` 로 모은 서브트리 [@p first, @p last) 의 삭제를 한 배치로 기록하고 그 루트(마지막 칸)를 지웁니다.
             * @details 삭제는 자식까지 지운다(`removeGameObject` 기본). 그래서 기록도 서브트리 전체를 남긴다. 루트 하나의 스냅샷만 남기면 되돌릴 때 부모만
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
                EditorObjectRemoval::remove( manager, listPendingDestroy[last - 1] );
            }

            /** @brief XML 스냅샷으로 복제해 같은 부모 아래에 붙입니다. */
            static GameObject* duplicate( EditorTransaction& transaction, GameObjectManager* pManager, GameObject* pOriginal )
            {
                if ( EditorPlaySessionSubsystem::validateSceneEdit( "Duplicate GameObject" ) == false )
                    return nullptr;
                if ( pManager == nullptr || pOriginal == nullptr )
                    return nullptr;

                // 서브트리 전체를 복제한다(유니티 Ctrl+D, 언리얼 Duplicate). 씬은 자식을 별도 씬 오브젝트로 저장하므로, 선택한 것만 복제하면
                // 자식은 원본 밑에 남는다. 복사 · 붙여 넣기와 같은 길이다(상태를 담고 배치로 읽는다).
                using Internal                                     = EditorSceneCommandsInternal;
                EditorWorkspaceSubsystem* const         pWorkspace = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>();
                vector<ObjectClipboardSubsystem::Entry> listEntry;
                if ( Internal::appendSubtreeEntries( pOriginal, pWorkspace, listEntry ) == false )
                    return nullptr;
                vector<GameObject*> listCopy;
                if ( Internal::loadObjectCopies( *pManager, listEntry, listCopy ) == false )
                {
                    SW_LOG_WARNING_ID( "EditorSceneCommands.DuplicateFailedReadCopied", "Duplicate of '%#' failed to read a copied state - nothing was duplicated", pOriginal->getName().c_str() );
                    return nullptr;
                }

                GameObject*                              pNewObject = listCopy.front();
                StringBuilder<constant::buffer::kMax256> newName;
                newName.appendFormat( "%#_Copy", pOriginal->getName().c_str() );
                pNewObject->setName( hashed_string( newName.c_str() ) );
                Internal::recordCopies( transaction, "Duplicate GameObject", listEntry, listCopy, pWorkspace );
                EditorSceneCommands::select( pNewObject, SelectionMode::Replace );
                return pNewObject;
            }
        };
    } // namespace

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

    bool EditorSceneCommands::reparent( EditorTransaction& transaction, GameObject* pChild, GameObject* pNewParent, string_view undoLabel )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Reparent GameObject" ) == false )
            return false;
        const bool bInvalidReparentTarget = pChild == nullptr || pNewParent == nullptr || pChild == pNewParent;
        if ( bInvalidReparentTarget )
            return false;
        if ( wouldCreateParentCycle( pChild, pNewParent ) )
            return false;

        // 끌어 놓은 위치에 그대로 있도록 월드 트랜스폼을 유지한다(유니티 계층 창, 언리얼 아웃라이너와 같다). 로컬을 유지하면 새 부모만큼 튄다.
        if ( transaction.modify( pChild, undoLabel, [pChild, pNewParent]
        { return pChild->attachToParent( pNewParent, AttachRule::KeepWorld ); } ) == false )
            return false;
        select( pChild, SelectionMode::Replace );
        return true;
    }

    bool EditorSceneCommands::unparent( EditorTransaction& transaction, GameObject* pObject, string_view undoLabel )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Unparent GameObject" ) == false )
            return false;
        if ( pObject == nullptr || pObject->getParent() == nullptr )
            return false;

        transaction.modify( pObject, undoLabel, [pObject]
        {
            pObject->detachFromParent( AttachRule::KeepWorld );
            return true;
        } );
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
            formatstring( transactionLabel, "Destroy %# GameObjects", listRoot.size() );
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
        manager.forEachGameObject( DevSceneIterationAccess::getKey(), [&outListRoot]( GameObject* pObject )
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
            formatstring( transactionLabel, "Duplicate %# GameObjects", listRoot.size() );
        const EditorTransaction group( transactionLabel );
        for ( GameObject* pSource : listRoot )
        {
            GameObject* pCopy = EditorSceneCommandsInternal::duplicate( transaction, pManager, pSource );
            if ( pCopy != nullptr )
                outListCreated.push_back( pCopy );
        }
    }

    bool EditorSceneCommands::rename( EditorTransaction& transaction, GameObject* pObject, const utf8* pNewName )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Rename GameObject" ) == false )
            return false;
        if ( pObject == nullptr || StringUtil::isNullOrEmpty( pNewName ) )
            return false;

        transaction.modify( pObject, "Rename GameObject", [pObject, pNewName]
        {
            pObject->setName( hashed_string( pNewName ) );
            return true;
        } );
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
        transaction.modify( pObject, bActive ? "Activate GameObject" : "Deactivate GameObject", [pObject, bActive]
        {
            pObject->setActive( bActive );
            return true;
        } );
    }

    Component* EditorSceneCommands::addComponent( EditorTransaction& transaction, GameObject* pObject, const hashed_string& typeName )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Add component" ) == false )
            return nullptr;
        const bool bInvalidComponentTarget = pObject == nullptr || pObject->getMutableManager() == nullptr || typeName.empty();
        if ( bInvalidComponentTarget )
            return nullptr;

        Component* pComp = nullptr;
        transaction.modify( pObject, "Add Component", [pObject, &typeName, &pComp]
        {
            pComp = pObject->getMutableManager()->addComponentByName( pObject, typeName );
            if ( pComp == nullptr )
                return false;
            // 저작으로 더한 컴포넌트는 새 고정 지역 id 를 받는다(이름으로 만드는 길은 직렬화와 같이 주지 않는다 — `GameObject::addComponentForReflection`).
            ComponentStableKey::assignFreshLocalID( pComp );
            pComp->onPostLoad();
            return true;
        } );
        return pComp;
    }

    bool EditorSceneCommands::destroyComponent( EditorTransaction& transaction, GameObjectManager* pManager, GameObject* pObject, Component* pComp )
    {
        if ( EditorPlaySessionSubsystem::validateSceneEdit( "Remove component" ) == false )
            return false;
        const bool bInvalidRemoveArguments = pManager == nullptr || pObject == nullptr || pComp == nullptr;
        if ( bInvalidRemoveArguments )
            return false;

        EditorWorkspaceSubsystem* const pWorkspace = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>();
        const bool                      bSelected  = pWorkspace != nullptr && pWorkspace->getSelectedObjectID() == pObject->getObjectID() &&
                                                     pWorkspace->getSelectedComponentID() == pComp->getComponentID();
        if ( bSelected )
        {
            pWorkspace->setSelectedComponentID( 0 );
            pWorkspace->setSelectedComponentKey( "" );
        }

        // 이 컴포넌트에 붙은 다른 오브젝트는 컴포넌트가 사라질 때 떨어진다 — 그 부착은 자식 쪽 상태라 자식의 편집으로 먼저 기록한다. 되돌리기는 거꾸로 돌므로
        // 컴포넌트가 원래 id 로 돌아온 뒤에 자식이 그 id 로 다시 붙는다. 기록하지 않으면 되돌려도 자식이 루트에 남는다.
        if ( pComp->isSceneComponent() )
        {
            const vector<SceneComponent*> listChild = static_cast<SceneComponent*>( pComp )->getChildren(); // 떼면 원래 목록이 줄어든다
            for ( SceneComponent* const pChild : listChild )
            {
                if ( pChild == nullptr || &pChild->getOwner() == pObject )
                    continue; // 같은 오브젝트의 컴포넌트는 아래 스냅샷이 담는다
                transaction.modify( &pChild->getOwner(), "Remove Component", [pChild]
                {
                    pChild->detachFromComponent( AttachRule::KeepWorld );
                    return true;
                } );
            }
        }

        // 기록을 남긴다. 기록도 dirty 도 없으면 되돌릴 수 없고, 그대로 다른 씬을 열면 묻지도 않고 사라진다. 삭제 대기 컴포넌트는
        // 스냅샷에 들어가지 않으므로 지우기 전과 후의 스냅샷이 다르다. 그래서 되돌리면 그 컴포넌트가 원래 id 로 돌아온다.
        transaction.modify( pObject, "Remove Component", [pManager, pComp]
        {
            pManager->destroyComponent( pComp );
            return true;
        } );
        return true;
    }

    void EditorSceneCommands::select( GameObject* pObject, SelectionMode mode )
    {
        if ( pObject == nullptr )
            return;

        // 컨텍스트 없이 도는 명령(테스트 · 헤드리스 복제)은 고를 창이 없다 — 선택은 편집 창이 있을 때의 덧붙임이다.
        EditorWorkspaceSubsystem* const pWorkspace = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>();
        if ( pWorkspace == nullptr )
            return;

        pWorkspace->selectGameObject( pObject, mode );
    }

    void EditorSceneCommands::collectObjectsWithComponent( GameObjectManager& manager, const TypeInfo* pComponentType, vector<GameObject*>& outListObject )
    {
        outListObject.clear();
        if ( pComponentType == nullptr )
            return;
        manager.forEachGameObject( DevSceneIterationAccess::getKey(), [pComponentType, &outListObject]( GameObject* pObject )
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
        manager.forEachGameObject( DevSceneIterationAccess::getKey(), [tag, &outListObject]( GameObject* pObject )
        {
            const bool bMatchingLiveObject = pObject != nullptr && pObject->isPendingDestroy() == false && pObject->getTags().hasTag( tag );
            if ( bMatchingLiveObject )
                outListObject.push_back( pObject );
        } );
    }

    uint32 EditorSceneCommands::selectObjects( const vector<GameObject*>& listObject )
    {
        EditorWorkspaceSubsystem& workspace = editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>();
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

        // 크기는 월드 상자 하나로 측정한다(`GameObject::tryGetWorldBox`). 기준점(primary 의 월드 위치)에서 바닥까지의 거리를 지금 상자에서 얻는다.
        float32               bottomOffset = 0.0f;
        const SceneComponent* pMyScene     = pObject->getPrimarySceneComponent();
        AABB                  myBox{};
        if ( pMyScene != nullptr && pObject->tryGetWorldBox( myBox ) )
            bottomOffset = pMyScene->getWorldPosition()._y - myBox._min._y;

        Scene* pScene = editor::EditorSceneUtil::getActiveScene();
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
        pManager->getAllGameObjects( DevSceneIterationAccess::getKey(), listAll );
        for ( const GameObject* pOther : listAll )
        {
            if ( pOther == nullptr || pOther == pObject )
                continue;

            // 다른 오브젝트의 윗면과 바닥 면적도 월드 상자로 본다. 메시의 로컬 스케일에 단위 상자를 곱해 계산하면, 부모가 키운 바닥이나
            // 단위 상자가 아닌 메시(평면, 구)의 윗면을 틀리게 잡는다.
            AABB otherBox{};
            if ( pOther->isActiveInHierarchy() && pOther->tryGetWorldBox( otherBox ) )
            {
                const float32 topY                    = otherBox._max._y;
                const bool    bSupportsPlacementOnTop = topY <= translation._y + EditorSceneCommandsInternal::kPlacementTopReach && ( topY > hitY || bHit == false ) && otherBox._min._x <= translation._x &&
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

    void EditorSceneCommands::setHiddenInEditor( GameObject* pObject, bool bHidden, EditorHiddenScope scope )
    {
        if ( pObject == nullptr )
            return;
        pObject->setRenderHidden( bHidden );
        for ( Component* pComponent : pObject->getComponents() )
        {
            if ( pComponent != nullptr && TypeCastUtil::isA<MeshComponent>( pComponent ) )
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
        vector<ObjectClipboardSubsystem::Entry> listCopied;
        EditorWorkspaceSubsystem* const         pWorkspace = editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>();
        uint32                                  rootCount{ 0 };
        for ( GameObject* pRoot : EditorSelectionSubsystem::filterTopLevel( listObject ) ) // 선택한 것 안의 자손은 조상의 서브트리로 한 번만 복사한다
        {
            if ( EditorSceneCommandsInternal::appendSubtreeEntries( pRoot, pWorkspace, listCopied ) == false )
                return 0;
            ++rootCount;
        }
        if ( rootCount > 0 )
            editor::EditorSubsystem::getSubsystem<ObjectClipboardSubsystem>().setEntries( std::move( listCopied ) );
        return rootCount;
    }

    bool EditorSceneCommands::hasCopiedObjects()
    {
        return editor::EditorSubsystem::getSubsystem<ObjectClipboardSubsystem>().getEntries().empty() == false;
    }

    void EditorSceneCommands::pasteObjects( EditorTransaction& transaction, GameObjectManager* pManager, vector<GameObject*>& outListCreated )
    {
        outListCreated.clear();
        const vector<ObjectClipboardSubsystem::Entry>& listCopied      = editor::EditorSubsystem::getSubsystem<ObjectClipboardSubsystem>().getEntries();
        const bool                                     bNothingToPaste = EditorPlaySessionSubsystem::validateSceneEdit( "Paste GameObjects" ) == false || pManager == nullptr || listCopied.empty();
        if ( bNothingToPaste )
            return;
        // 복제와 같은 경로다. 루트는 씬의 루트로 둔다. 다른 씬에는 원래 부모가 없기 때문이다.
        vector<GameObject*> listCopy;
        if ( EditorSceneCommandsInternal::loadObjectCopies( *pManager, listCopied, listCopy ) == false )
        {
            SW_LOG_WARNING_ID( "EditorSceneCommands.PasteFailedReadCopied", "Paste failed to read a copied object - nothing was pasted" );
            return;
        }
        for ( size_t copyIndex = 0; copyIndex < listCopy.size(); ++copyIndex )
        {
            GameObject* pCopy = listCopy[copyIndex];
            if ( listCopied[copyIndex]._bRoot == false )
                continue;
            if ( pCopy->getParent() != nullptr )
                pCopy->detachFromParent();
            outListCreated.push_back( pCopy );
        }
        StringBuilder<constant::buffer::kMax256> labelBuilder;
        labelBuilder.appendFormat( "Paste %# GameObject(s)", listCopy.size() );
        EditorSceneCommandsInternal::recordCopies( transaction, labelBuilder.view(), listCopied, listCopy, editor::EditorSubsystem::findSubsystem<EditorWorkspaceSubsystem>() );
        // 붙여 넣은 것은 그 씬의 선택에 놓는다. 미리보기 창에 붙이면 창의 선택에 놓는다.
        EditorSelectionSubsystem* pSelection = editor::EditorFocusUtil::findSelectionOf( *pManager );
        if ( pSelection != nullptr )
            pSelection->selectObjects( outListCreated, SelectionMode::Replace );
    }
} // namespace sw::editor

/**
 * @file TestEditorSelectionUpdateQueue.cpp
 * @brief 선택이 되돌리기 기록 밖인지 봅니다 — 선택을 바꿔도 스택에 단계가 생기지 않고, 되돌리기 알림(`CommandStack::ObjectEditEvent`)은 선택을 바로 고치지 않고
 *        고칠 일만 남겨 UI 가 입힐 때(`EditorSelectionUpdateQueue::applyTo`) 선택이 바뀐다.
 * @details 미리보기 씬에 묶은 선택으로 본다(서비스 없음 — `TestEditorSelectionBatch` 와 같은 틀).
 */
#include "pch.h"

#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionUpdateQueue.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestEditorSelectionUpdateQueue )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorSelectionUpdateQueueTestAccess @brief `EditorSelectionUpdateQueue` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorSelectionUpdateQueueTestAccess
    {
        static constexpr const utf8* kListPendingField = "_listPending";

        static bool isEmpty( const EditorSelectionUpdateQueue& self ) { return test::ReflectedFieldRead::readReference<vector<CommandStack::ObjectEditEvent>>( self, kListPendingField ).empty(); }
    };
} // namespace

/**
 * @brief [EditorSelectionUpdateQueueTest] 선택을 바꿔도 되돌리기 스택에는 아무것도 오르지 않는다 — Ctrl+Z 가 클릭을 되감지 않는다
 */
SW_TEST_CASE( EditorSelectionUpdateQueueTest, SelectionIsOutsideUndoHistory )
{
    sw::Scene        scene( "SelectionHistoryProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem selection;
    selection.linkPreviewScope( scene, stack );

    sw::GameObject* pFirst  = scene.getObjectManager()->createGameObject( sw::hashed_string( "First" ) );
    sw::GameObject* pSecond = scene.getObjectManager()->createGameObject( sw::hashed_string( "Second" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );

    selection.selectObject( pFirst, sw::SelectionMode::Replace );
    selection.selectObject( pSecond, sw::SelectionMode::Add );
    selection.selectObject( pFirst, sw::SelectionMode::Remove );
    SW_EXPECT_TRUE( selection.getPrimaryObject() == pSecond );
    SW_EXPECT_EQUAL( size_t{ 0 }, stack.getCommandCount() );
    SW_EXPECT_FALSE( stack.canUndo() );
}

/**
 * @brief [EditorSelectionUpdateQueueTest] 되돌리기 알림은 선택을 바로 고치지 않는다 — 줄에 남은 고칠 일을 UI 가 입힐 때 지운 오브젝트가 빠지고 되살린 오브젝트만 골라진다
 * @details 결함이면 기록 · 되돌리기 실행(게임 단계)이 UI 상태인 선택을 바로 쓴다. `Modified` 알림은 선택에 할 일이 없어 줄에 들지 않는다.
 */
SW_TEST_CASE( EditorSelectionUpdateQueueTest, UndoNotificationsWaitForTheUI )
{
    sw::Scene        scene( "SelectionUpdateProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem selection;
    selection.linkPreviewScope( scene, stack );

    sw::GameObject* pKept     = scene.getObjectManager()->createGameObject( sw::hashed_string( "Kept" ) );
    sw::GameObject* pRemoved  = scene.getObjectManager()->createGameObject( sw::hashed_string( "Removed" ) );
    sw::GameObject* pRestored = scene.getObjectManager()->createGameObject( sw::hashed_string( "Restored" ) );
    SW_REQUIRE_NOT_NULL( pKept );
    SW_REQUIRE_NOT_NULL( pRemoved );
    SW_REQUIRE_NOT_NULL( pRestored );
    selection.selectObjects( { pKept, pRemoved }, sw::SelectionMode::Replace );

    sw::editor::EditorSelectionUpdateQueue updates;
    updates.push( sw::CommandStack::ObjectEditEvent{ pKept->getObjectID(), sw::ObjectEditType::Modified } );
    SW_EXPECT_TRUE( EditorSelectionUpdateQueueTestAccess::isEmpty( updates ) );
    updates.push( sw::CommandStack::ObjectEditEvent{ pRemoved->getObjectID(), sw::ObjectEditType::Destroyed } );
    SW_EXPECT_FALSE( EditorSelectionUpdateQueueTestAccess::isEmpty( updates ) );
    SW_EXPECT_TRUE( selection.hasObject( pRemoved ) ); // 아직 UI 가 입히지 않았다
    SW_EXPECT_EQUAL( size_t{ 2 }, selection.getSelectedObjectCount() );

    updates.applyTo( selection );
    SW_EXPECT_TRUE( EditorSelectionUpdateQueueTestAccess::isEmpty( updates ) );
    SW_EXPECT_FALSE( selection.hasObject( pRemoved ) );
    SW_EXPECT_TRUE( selection.getPrimaryObject() == pKept );

    updates.push( sw::CommandStack::ObjectEditEvent{ pRestored->getObjectID(), sw::ObjectEditType::Recreated } );
    SW_EXPECT_FALSE( selection.hasObject( pRestored ) );
    updates.applyTo( selection );
    SW_EXPECT_TRUE( selection.getPrimaryObject() == pRestored );
    SW_EXPECT_EQUAL( size_t{ 1 }, selection.getSelectedObjectCount() );
    SW_EXPECT_EQUAL( size_t{ 0 }, stack.getCommandCount() ); // 선택을 고친 것도 기록이 아니다
}

/**
 * @brief [EditorSelectionUpdateQueueTest] 여러 오브젝트를 한 번에 되살리면 모두 골라지고 선택은 한 번만 바뀐다. 한 오브젝트의 알림은 마지막 것이 이긴다
 * @details 결함이면 되살린 알림마다 바꾸기로 골라 마지막 하나만 남고(오브젝트 수천 개를 되돌리면 알림 수만큼 선택이 바뀌는 제곱 비용),
 *          같은 오브젝트를 지웠다 되살린 알림은 순서를 잃으면 되살린 것이 빠진다.
 */
SW_TEST_CASE( EditorSelectionUpdateQueueTest, BatchedRecreateSelectsAllOnce )
{
    sw::Scene        scene( "SelectionBatchProbe" );
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::EditorSelectionSubsystem selection;
    selection.linkPreviewScope( scene, stack );

    sw::GameObject* pFirst  = scene.getObjectManager()->createGameObject( sw::hashed_string( "First" ) );
    sw::GameObject* pSecond = scene.getObjectManager()->createGameObject( sw::hashed_string( "Second" ) );
    sw::GameObject* pThird  = scene.getObjectManager()->createGameObject( sw::hashed_string( "Third" ) );
    sw::GameObject* pKept   = scene.getObjectManager()->createGameObject( sw::hashed_string( "Kept" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_REQUIRE_NOT_NULL( pThird );
    SW_REQUIRE_NOT_NULL( pKept );
    selection.selectObject( pKept, sw::SelectionMode::Replace );

    sw::editor::EditorSelectionUpdateQueue updates;
    updates.push( sw::CommandStack::ObjectEditEvent{ pFirst->getObjectID(), sw::ObjectEditType::Recreated } );
    updates.push( sw::CommandStack::ObjectEditEvent{ pSecond->getObjectID(), sw::ObjectEditType::Recreated } );
    updates.push( sw::CommandStack::ObjectEditEvent{ pThird->getObjectID(), sw::ObjectEditType::Destroyed } );
    updates.push( sw::CommandStack::ObjectEditEvent{ pThird->getObjectID(), sw::ObjectEditType::Recreated } );
    const uint64 revisionBefore = selection.getRevision();
    updates.applyTo( selection );
    SW_EXPECT_EQUAL( size_t{ 3 }, selection.getSelectedObjectCount() );
    SW_EXPECT_TRUE( selection.hasObject( pFirst ) );
    SW_EXPECT_TRUE( selection.hasObject( pSecond ) );
    SW_EXPECT_TRUE( selection.hasObject( pThird ) );
    SW_EXPECT_FALSE( selection.hasObject( pKept ) );
    SW_EXPECT_EQUAL( revisionBefore + 1, selection.getRevision() );
}

SW_TEST_FILE_END()

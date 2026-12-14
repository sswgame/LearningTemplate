/**
 * @file TestCommandStackOwner.cpp
 * @brief 기록기(`UndoRecorder` — 코드 단계의 주인을 든다)가 사라지거나 비우면 그 명령이 스택에서 빠지는지, 스택이 먼저 사라져도 안전한지 봅니다.
 */
#include "pch.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/UndoRecorder.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCommandStackOwner )

namespace
{
    bool applyAlways()
    {
        return true;
    }

    void pushOwnedCommand( sw::editor::UndoRecorder& recorder )
    {
        const sw::Delegate<bool()> step = SW_DELEGATE_FUNCTION( sw::Delegate<bool()>, &applyAlways );
        recorder.push( "owned", step, step, 0u );
    }
} // namespace

/** @brief [CommandStackOwnerTest] 기록기가 사라지면 그 기록기의 명령이 스택에서 빠진다(전역 스택 목록 없이 구독으로) */
SW_TEST_CASE( CommandStackOwnerTest, OwnerReleaseDropsItsCommands )
{
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    {
        sw::editor::UndoRecorder recorder{ stack };
        pushOwnedCommand( recorder );
        pushOwnedCommand( recorder );
        SW_EXPECT_TRUE( stack.getCommandCount() == 2u );
    }
    SW_EXPECT_TRUE( stack.getCommandCount() == 0u );
}

/** @brief [CommandStackOwnerTest] 비우기(`UndoRecorder::clear`)는 자기 명령만 빼고 같은 스택의 다른 기록기 명령은 남긴다 */
SW_TEST_CASE( CommandStackOwnerTest, ClearDropsOnlyItsOwnCommands )
{
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::UndoRecorder first{ stack };
    sw::editor::UndoRecorder second{ stack };
    pushOwnedCommand( first );
    pushOwnedCommand( second );
    pushOwnedCommand( first );
    first.clear();
    SW_EXPECT_TRUE( stack.getCommandCount() == 1u );
    pushOwnedCommand( first ); // 비운 뒤의 명령은 새 주인의 것이다
    SW_EXPECT_TRUE( stack.getCommandCount() == 2u );
}

/**
 * @brief [CommandStackOwnerTest] 한 스택을 쓰는 파일 둘(캐릭터 편집 창) 중 하나만 저장한 뒤 되돌리면, 미저장은 파일마다 자기 편집 단계로 갈린다
 * @details 스택 저장 지점 하나로는 두 파일을 가를 수 없다. 저장한 A 의 편집이 맨 위가 아니어도 A 는 저장된 상태이고, A 의 편집을 되돌리면 그때 미저장이다.
 */
SW_TEST_CASE( CommandStackOwnerTest, PartialSaveThenUndoKeepsUnsavedPerFile )
{
    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::editor::UndoRecorder fileA{ stack };
    sw::editor::UndoRecorder fileB{ stack };
    pushOwnedCommand( fileA );
    pushOwnedCommand( fileB );
    fileA.markSaved(); // A 만 저장했다
    SW_EXPECT_FALSE( fileA.isUnsaved() );
    SW_EXPECT_TRUE( fileB.isUnsaved() );
    SW_EXPECT_FALSE( stack.isAtSavePoint() );

    SW_REQUIRE_TRUE( stack.undo() ); // B 의 편집을 되돌린다
    SW_EXPECT_FALSE( fileA.isUnsaved() );
    SW_EXPECT_FALSE( fileB.isUnsaved() ); // 읽은 상태로 돌아왔다

    SW_REQUIRE_TRUE( stack.undo() ); // A 의 편집을 되돌린다 — 저장한 판에서 멀어졌다
    SW_EXPECT_TRUE( fileA.isUnsaved() );
    SW_EXPECT_FALSE( fileB.isUnsaved() );

    SW_REQUIRE_TRUE( stack.redo() );
    SW_EXPECT_FALSE( fileA.isUnsaved() );
    SW_EXPECT_FALSE( fileB.isUnsaved() );
}

/** @brief [CommandStackOwnerTest] 스택이 기록기보다 먼저 사라져도 주인의 사라짐 알림이 사라진 스택을 부르지 않는다 */
SW_TEST_CASE( CommandStackOwnerTest, StackReleasedBeforeOwner )
{
    sw::unique_ptr<sw::editor::UndoRecorder> pRecorder;
    {
        sw::CommandStack stack{
            sw::UndoBufferLimit{ 128u, 1ull << 20 }
        };
        pRecorder = sw::make_unique<sw::editor::UndoRecorder>( stack );
        pushOwnedCommand( *pRecorder );
        SW_EXPECT_TRUE( stack.getCommandCount() == 1u );
    }
    pRecorder.reset(); // 주인이 사라질 때 풀린 구독은 부르지 않는다 — 터지지 않으면 통과다
    SW_EXPECT_TRUE( pRecorder == nullptr );
}

SW_TEST_FILE_END()

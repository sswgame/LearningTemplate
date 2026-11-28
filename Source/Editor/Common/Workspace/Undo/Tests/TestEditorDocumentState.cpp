#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/EditorDocumentState.h"

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 테스트마다 새로 만드는 스택의 한도입니다. */
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 };

    /** @brief 값 하나가 문서인 테스트용 모델입니다. 생성자에서 기록에 지금 값을 만들고 넣는 법을 준다. */
    template <typename T>
    struct StateProbe
    {
        T                         _current;
        EditorDocumentState<T, T> _state;

        StateProbe( CommandStack& stack, T initial )
            : _current{ initial }
            , _state{ stack, initial }
        {
            _state.bind( SW_DELEGATE_LAMBDA( Delegate<T()>, [this]()
            { return _current; } ),
                         SW_DELEGATE_LAMBDA( Delegate<void( const T& )>, [this]( const T& snapshot )
            { _current = snapshot; } ) );
        }
        void edit( T value, string_view key = {} )
        {
            _state.record( _current, key );
            _current = value;
        }
    };
} // namespace

/** @brief [EditorDocumentStateTest] 새로 읽으면 저장 값과 기록이 함께 바뀌고, 저장은 기록을 남기며, 저장한 단계로 되돌아오면 깨끗하다 */
SW_TEST_CASE( EditorDocumentStateTest, ResetClearsHistoryAndSaveKeepsIt )
{
    CommandStack       stack{ kTestLimit };
    StateProbe<string> probe{ stack, string{ "a" } };
    SW_EXPECT_FALSE( probe._state.isUnsaved() );

    probe.edit( "b" );
    SW_EXPECT_TRUE( probe._state.isUnsaved() );
    SW_EXPECT_TRUE( probe._state.canUndo() );

    probe._state.markSaved( probe._current );
    SW_EXPECT_FALSE( probe._state.isUnsaved() );
    SW_EXPECT_TRUE( probe._state.canUndo() ); // 저장 뒤에도 되돌릴 수 있다

    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_EQUAL( string{ "a" }, probe._current );
    SW_EXPECT_TRUE( probe._state.isUnsaved() ); // 저장한 단계는 "b" 다
    SW_REQUIRE_TRUE( stack.redo() );
    SW_EXPECT_EQUAL( string{ "b" }, probe._current );
    SW_EXPECT_FALSE( probe._state.isUnsaved() );

    probe._state.reset( string{ "c" } );
    SW_EXPECT_FALSE( probe._state.canUndo() );
    SW_EXPECT_FALSE( probe._state.canRedo() );
    SW_EXPECT_FALSE( probe._state.isUnsaved() );
    SW_EXPECT_EQUAL( string{ "c" }, probe._state.getSaved() );
}

/**
 * @brief [EditorDocumentStateTest] 한 스택을 나눠 쓰는 두 문서(캐릭터 편집 창의 파일들)는 저장 지점을 따로 든다 — 하나를 저장 · 다시 읽어도 다른 하나의 미저장은 그대로다
 * @details 저장 지점을 스택 판 번호로 두면 한 파일의 저장이 다른 파일까지 깨끗하게 찍는다. 언리얼 패키지마다 dirty · Godot history 마다 저장한 판과 같은 자리다.
 */
SW_TEST_CASE( EditorDocumentStateTest, SharedStackKeepsSavePointPerDocument )
{
    CommandStack      stack{ kTestLimit };
    StateProbe<int32> sockets{ stack, 0 };
    StateProbe<int32> pose{ stack, 0 };
    sockets.edit( 1 );
    pose.edit( 7 );
    pose._state.markSaved( pose._current ); // 포즈 파일만 저장했다
    SW_EXPECT_TRUE( sockets._state.isUnsaved() );
    SW_EXPECT_FALSE( pose._state.isUnsaved() );

    SW_REQUIRE_TRUE( stack.undo() ); // 창의 Ctrl+Z 는 맨 위(포즈 편집)부터 되돌린다
    SW_EXPECT_EQUAL( 0, pose._current );
    SW_EXPECT_EQUAL( 1, sockets._current );
    SW_EXPECT_TRUE( pose._state.isUnsaved() );
    SW_REQUIRE_TRUE( stack.redo() );
    SW_EXPECT_FALSE( pose._state.isUnsaved() );

    pose._state.reset( 9 ); // 포즈 파일을 다시 읽었다
    SW_EXPECT_TRUE( sockets._state.isUnsaved() );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_EQUAL( 0, sockets._current );
    SW_EXPECT_FALSE( sockets._state.isUnsaved() );

    // 비동기 저장은 맡길 때의 단계를 저장 지점으로 삼는다 — 그 사이 편집은 미저장이다.
    sockets.edit( 2 );
    const uint64 submitted = sockets._state.getEditStep();
    sockets.edit( 3 );
    sockets._state.markSavedAt( 2, submitted );
    SW_EXPECT_TRUE( sockets._state.isUnsaved() );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_FALSE( sockets._state.isUnsaved() );
}

/** @brief [EditorDocumentStateTest] 같은 키의 연속 편집은 한 명령으로 합쳐지고, 합치기를 끝내면 새 명령이다 */
SW_TEST_CASE( EditorDocumentStateTest, CoalesceKeyMergesOneDrag )
{
    CommandStack      stack{ kTestLimit };
    StateProbe<int32> probe{ stack, 0 };
    probe.edit( 1, "drag" );
    probe.edit( 2, "drag" );
    probe._state.endCoalescing();
    probe.edit( 3, "drag" );

    SW_EXPECT_EQUAL( size_t{ 2 }, probe._state.getStack().getCommandCount() );
    SW_REQUIRE_TRUE( probe._state.undo() );
    SW_EXPECT_EQUAL( 2, probe._current );
    SW_REQUIRE_TRUE( probe._state.undo() );
    SW_EXPECT_EQUAL( 0, probe._current );
    SW_EXPECT_FALSE( probe._state.undo() );
}

/** @brief [EditorDocumentStateTest] 기록은 받은 명령 스택이다 — 그 스택의 Ctrl+Z(스택 undo)가 모델을 되돌리고, 열린 상호작용 동안은 거절하며, 거절한 편집은 다시 하기에도 남지 않는다 */
SW_TEST_CASE( EditorDocumentStateTest, TheHistoryIsTheGivenCommandStack )
{
    CommandStack      stack{ kTestLimit };
    StateProbe<int32> probe{ stack, 0 };
    probe.edit( 1 );
    probe.edit( 2 );
    SW_REQUIRE_EQUAL( size_t{ 2 }, stack.getCommandCount() );

    {
        const CommandStackInteractionScope interaction = stack.openInteraction();
        SW_EXPECT_FALSE( probe._state.undo() ); // 끄는 중에는 되돌리지 않는다
    }
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_EQUAL( 1, probe._current );
    SW_REQUIRE_TRUE( stack.redo() );
    SW_EXPECT_EQUAL( 2, probe._current );

    probe.edit( 3 );
    probe._state.cancelLast(); // 편집을 거절했다
    SW_EXPECT_EQUAL( 2, probe._current );
    SW_EXPECT_FALSE( stack.canRedo() );
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCommandCount() );
}

/** @brief [EditorDocumentStateTest] 모델이 사라지거나 문서를 다시 읽으면 그 명령만 묶은 스택에서 빠진다 — 다른 모델의 명령은 남는다 */
SW_TEST_CASE( EditorDocumentStateTest, ReleasedHistoryLeavesOtherCommands )
{
    CommandStack      stack{ kTestLimit };
    StateProbe<int32> kept{ stack, 0 };
    kept.edit( 1 );
    {
        StateProbe<int32> gone{ stack, 0 };
        gone.edit( 5 );
        SW_REQUIRE_EQUAL( size_t{ 2 }, stack.getCommandCount() );
    }
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCommandCount() );
    kept._state.reset( 1 );
    SW_EXPECT_EQUAL( size_t{ 0 }, stack.getCommandCount() );
}

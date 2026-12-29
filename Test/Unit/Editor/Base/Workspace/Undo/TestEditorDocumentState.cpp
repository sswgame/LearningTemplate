#include "pch.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"
#include "Editor/Base/Workspace/Undo/EditorDocumentState.h"

#include "Framework/TestCaseRegistration.h"

#include <utility>

namespace sw::editor
{
    /** @struct EditSnapshotHistoryTestAccess @brief `EditSnapshotHistory` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditSnapshotHistoryTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) cancelLast( Object& self, Args&&... args )
        {
            return self.cancelLast( std::forward<Args>( args )... );
        }
    };
} // namespace sw::editor

SW_TEST_FILE_BEGIN( TestEditorDocumentState )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 테스트마다 새로 만드는 스택의 한도입니다. */
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 };

    /** @brief 값 하나가 문서인 테스트용 모델입니다. 생성자에서 기록에 지금 값을 만들고 넣는 법, 위젯 상호작용(`_interaction`)을 읽는 법을 준다. */
    template <typename T>
    struct DocumentStateTestState
    {
        using InteractionDelegate = typename EditorDocumentState<T, T>::InteractionDelegate; // 매크로 인자 안의 쉼표를 피한다

        T                         _current;
        EditInteraction           _interaction; ///< 창의 `EditorWidgets::getEditInteraction` 자리 — 테스트가 끌기를 정한다
        EditorDocumentState<T, T> _state;

        DocumentStateTestState( CommandStack& stack, const T& initial )
            : _current{ initial }
            , _interaction{ EditInteraction::Commit }
            , _state{ stack, initial }
        {
            _state.bind( SW_DELEGATE_LAMBDA( Delegate<T()>, [this]()
            { return _current; } ),
                         SW_DELEGATE_LAMBDA( Delegate<bool( const T& )>, [this]( const T& snapshot )
            {
                _current = snapshot;
                return true;
            } ),
                         SW_DELEGATE_LAMBDA( InteractionDelegate, [this]()
            { return _interaction; } ) );
        }
        /** @brief 모델의 편집 함수 꼴입니다 — 창구가 mutate 앞에서 전 값을 잡고, 같은 값이면 단계를 남기지 않는다. */
        bool edit( T value )
        {
            return _state.getEditRecorder().edit( "Edit", [this, &value]()
            {
                if ( _current == value )
                    return false;
                _current = std::move( value );
                return true;
            } );
        }
    };
} // namespace

/** @brief [EditorDocumentStateTest] 새로 읽으면 저장 값과 기록이 함께 바뀌고, 저장은 기록을 남기며, 저장한 단계로 되돌아오면 깨끗하다 */
SW_TEST_CASE( EditorDocumentStateTest, ResetClearsHistoryAndSaveKeepsIt )
{
    CommandStack       stack{ kTestLimit };
    DocumentStateTestState<string> testState{ stack, string{ "a" } };
    SW_EXPECT_FALSE( testState._state.isUnsaved() );

    testState.edit( "b" );
    SW_EXPECT_TRUE( testState._state.isUnsaved() );
    SW_EXPECT_TRUE( stack.canUndo() );

    testState._state.markSaved( testState._current );
    SW_EXPECT_FALSE( testState._state.isUnsaved() );
    SW_EXPECT_TRUE( stack.canUndo() ); // 저장 뒤에도 되돌릴 수 있다

    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_EQUAL( string{ "a" }, testState._current );
    SW_EXPECT_TRUE( testState._state.isUnsaved() ); // 저장한 단계는 "b" 다
    SW_REQUIRE_TRUE( stack.redo() );
    SW_EXPECT_EQUAL( string{ "b" }, testState._current );
    SW_EXPECT_FALSE( testState._state.isUnsaved() );

    testState._state.reset( string{ "c" } );
    SW_EXPECT_FALSE( stack.canUndo() );
    SW_EXPECT_FALSE( stack.canRedo() );
    SW_EXPECT_FALSE( testState._state.isUnsaved() );
    SW_EXPECT_EQUAL( string{ "c" }, testState._state.getSaved() );
}

/**
 * @brief [EditorDocumentStateTest] 한 스택을 나눠 쓰는 두 문서(캐릭터 편집 창의 파일들)는 저장 지점을 따로 든다 — 하나를 저장 · 다시 읽어도 다른 하나의 미저장은 그대로다
 * @details 저장 지점을 스택 판 번호로 두면 한 파일의 저장이 다른 파일까지 깨끗하게 찍는다. 언리얼 패키지마다 dirty · Godot history 마다 저장한 판과 같은 자리다.
 */
SW_TEST_CASE( EditorDocumentStateTest, SharedStackKeepsSavePointPerDocument )
{
    CommandStack      stack{ kTestLimit };
    DocumentStateTestState<int32> sockets{ stack, 0 };
    DocumentStateTestState<int32> pose{ stack, 0 };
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

/**
 * @brief [EditorDocumentStateTest] 끄는 구간(Continuous) 안 여러 편집은 구간 첫 편집의 전 값으로 한 단계이고, 놓은 뒤 `flush` 가 올린다. 쥔 동안은 되돌리기를 거절하고, 같은 값은 단계를 남기지 않는다
 * @details 언리얼이 누를 때 `FScopedTransaction` 을 열고 뗄 때 닫는 것, Godot `MERGE_ENDS` 와 같은 자리다.
 */
SW_TEST_CASE( EditorDocumentStateTest, InteractionSpanMergesOneDrag )
{
    CommandStack      stack{ kTestLimit };
    DocumentStateTestState<int32> testState{ stack, 0 };
    SW_EXPECT_FALSE( testState.edit( 0 ) ); // 같은 값 — 단계가 없다
    SW_EXPECT_EQUAL( size_t{ 0 }, stack.getCommandCount() );

    testState._interaction = EditInteraction::Continuous;
    SW_EXPECT_TRUE( testState.edit( 1 ) );
    SW_EXPECT_TRUE( testState.edit( 2 ) );
    SW_EXPECT_TRUE( testState._state.isHolding() );
    SW_EXPECT_EQUAL( size_t{ 0 }, stack.getCommandCount() );
    SW_EXPECT_FALSE( stack.undo() ); // 쥔 동안은 거절한다
    testState._state.flush();            // 아직 끄는 중이다
    SW_EXPECT_TRUE( testState._state.isHolding() );

    testState._interaction = EditInteraction::Commit; // 놓았다
    testState._state.flush();
    SW_EXPECT_FALSE( testState._state.isHolding() );
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCommandCount() );
    SW_EXPECT_TRUE( testState.edit( 3 ) ); // 놓은 뒤의 편집은 새 단계다
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCommandCount() );

    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_EQUAL( 2, testState._current );
    SW_REQUIRE_TRUE( stack.undo() ); // 끌기 한 번이 되돌리기 한 번이다
    SW_EXPECT_EQUAL( 0, testState._current );
    SW_EXPECT_FALSE( stack.undo() );
    SW_REQUIRE_TRUE( stack.redo() );
    SW_EXPECT_EQUAL( 2, testState._current );
}

/** @brief [EditorDocumentStateTest] 구간을 쥔 채 문서를 다시 읽으면 쥔 구간을 버린다 — 옛 문서의 전 값이 새 문서의 단계로 오르지 않고, 스택도 되돌리기를 다시 받는다 */
SW_TEST_CASE( EditorDocumentStateTest, ResetDropsHeldSpan )
{
    CommandStack      stack{ kTestLimit };
    DocumentStateTestState<int32> testState{ stack, 0 };
    testState._interaction = EditInteraction::Continuous;
    SW_EXPECT_TRUE( testState.edit( 1 ) );
    testState._current = 5;
    testState._state.reset( 5 );
    SW_EXPECT_FALSE( testState._state.isHolding() );
    SW_EXPECT_FALSE( stack.isEditOpen() );
    testState._interaction = EditInteraction::Commit;
    testState._state.flush();
    SW_EXPECT_EQUAL( size_t{ 0 }, stack.getCommandCount() );
}

/** @brief [EditorDocumentStateTest] 기록은 받은 명령 스택이다 — 그 스택의 Ctrl+Z(스택 undo)가 모델을 되돌리고, 열린 상호작용 동안은 거절하며, 거절한 편집은 다시 하기에도 남지 않는다 */
SW_TEST_CASE( EditorDocumentStateTest, TheHistoryIsTheGivenCommandStack )
{
    CommandStack      stack{ kTestLimit };
    DocumentStateTestState<int32> testState{ stack, 0 };
    testState.edit( 1 );
    testState.edit( 2 );
    SW_REQUIRE_EQUAL( size_t{ 2 }, stack.getCommandCount() );

    {
        const ScopedCommandStackInteraction interaction = stack.openInteraction();
        SW_EXPECT_FALSE( stack.undo() ); // 끄는 중에는 되돌리지 않는다
    }
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_EQUAL( 1, testState._current );
    SW_REQUIRE_TRUE( stack.redo() );
    SW_EXPECT_EQUAL( 2, testState._current );

    testState.edit( 3 );
    EditSnapshotHistoryTestAccess::cancelLast( testState._state ); // 편집을 거절했다
    SW_EXPECT_EQUAL( 2, testState._current );
    SW_EXPECT_FALSE( stack.canRedo() );
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCommandCount() );
}

/** @brief [EditorDocumentStateTest] 모델이 사라지거나 문서를 다시 읽으면 그 명령만 묶은 스택에서 빠진다 — 다른 모델의 명령은 남는다 */
SW_TEST_CASE( EditorDocumentStateTest, ReleasedHistoryLeavesOtherCommands )
{
    CommandStack      stack{ kTestLimit };
    DocumentStateTestState<int32> kept{ stack, 0 };
    kept.edit( 1 );
    {
        DocumentStateTestState<int32> gone{ stack, 0 };
        gone.edit( 5 );
        SW_REQUIRE_EQUAL( size_t{ 2 }, stack.getCommandCount() );
    }
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCommandCount() );
    kept._state.reset( 1 );
    SW_EXPECT_EQUAL( size_t{ 0 }, stack.getCommandCount() );
}

SW_TEST_FILE_END()

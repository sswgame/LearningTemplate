// 손잡이 명령 순서(`EditorHandleDragTracker`) — 누름은 잡기, 끄는 동안 레이마다 끌기, 놓으면 커밋하는 놓기, 대상이 사라지면 커밋 없는 놓기.
// 손잡이 값 형식은 틀이 보지 않으므로 자리 하나만 든 시험용 형식을 넣는다.
#include "pch.h"

#include "Editor/Viewport/Model/Gizmo/EditorHandleDragTracker.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorHandleDragTracker )

namespace
{
    struct TestDragHandle
    {
        uint32 _index{ 0 };
    };

    using TestDragCommand = sw::editor::EditorHandleDragCommand<TestDragHandle>;
    using TestDragTracker = sw::editor::EditorHandleDragTracker<TestDragHandle>;
    using sw::editor::EditorDragCommandKind;

    bool isKind( const sw::vector<TestDragCommand>& listCommand, size_t index, EditorDragCommandKind kind )
    {
        return index < listCommand.size() && listCommand[index]._kind == kind;
    }
} // namespace

SW_TEST_CASE( EditorHandleDragTrackerTest, PressDragReleaseIsCaptureDragCommittedEnd )
{
    TestDragTracker             tracker;
    sw::vector<TestDragCommand> listCommand;
    TestDragHandle              handle{};
    handle._index = 2;
    tracker.press( sw::GameObjectHandle::make( 7, 0 ), handle, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCommand.size() );
    SW_EXPECT_TRUE( isKind( listCommand, 0, EditorDragCommandKind::Capture ) );
    SW_EXPECT_TRUE( tracker.isDragging() );

    listCommand.clear();
    const sw::Ray ray{};
    SW_EXPECT_TRUE( tracker.step( true, true, &ray, listCommand ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCommand.size() );
    SW_EXPECT_TRUE( isKind( listCommand, 0, EditorDragCommandKind::Drag ) );
    SW_EXPECT_EQUAL( uint32{ 2 }, listCommand[0]._handle._index );
    SW_EXPECT_EQUAL( uint64{ 7 }, listCommand[0]._object.objectID() );

    listCommand.clear();
    SW_EXPECT_FALSE( tracker.step( true, false, &ray, listCommand ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCommand.size() );
    SW_EXPECT_TRUE( isKind( listCommand, 0, EditorDragCommandKind::End ) );
    SW_EXPECT_TRUE( listCommand[0]._bCommit );
    SW_EXPECT_FALSE( tracker.isDragging() );
}

SW_TEST_CASE( EditorHandleDragTrackerTest, LostTargetEndsWithoutCommit )
{
    TestDragTracker             tracker;
    sw::vector<TestDragCommand> listCommand;
    tracker.press( sw::GameObjectHandle::make( 3, 0 ), TestDragHandle{}, listCommand );
    listCommand.clear();
    SW_EXPECT_FALSE( tracker.step( false, true, nullptr, listCommand ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCommand.size() );
    SW_EXPECT_TRUE( isKind( listCommand, 0, EditorDragCommandKind::End ) );
    SW_EXPECT_FALSE( listCommand[0]._bCommit );
}

SW_TEST_CASE( EditorHandleDragTrackerTest, IdleStepSendsNothing )
{
    TestDragTracker             tracker;
    sw::vector<TestDragCommand> listCommand;
    SW_EXPECT_TRUE( tracker.step( true, true, nullptr, listCommand ) );
    SW_EXPECT_FALSE( tracker.step( false, false, nullptr, listCommand ) );
    SW_EXPECT_TRUE( listCommand.empty() );
}

SW_TEST_FILE_END()

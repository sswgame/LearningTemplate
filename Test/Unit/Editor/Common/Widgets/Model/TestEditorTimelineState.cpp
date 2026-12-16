// EditorTimelineStateTest — 시간축 위젯의 프레임 사이 값(ImGui 없음).
#include "pch.h"

#include "Editor/Common/Widgets/Model/EditorTimelineState.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorTimelineState )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorTimelineStateTest] 끌던 행이 사라져 놓기가 오지 않아도 왼쪽 단추를 떼면 끌기가 옮기지 않고 끝난다 — 남으면 키 끌기가 영영 이어져 다른 행의 키를 비켜 그렸다
 */
SW_TEST_CASE( EditorTimelineStateTest, AnOrphanedDragEndsWhenTheButtonIsUp )
{
    EditorTimelineState state;
    state._dragItemID = 42;
    state._dragTarget = EditorTimelineDragTarget::Keys;
    state._dragDelta  = 0.5;
    SW_REQUIRE_TRUE( state.isDraggingKeys() );

    state.finishOrphanedDrag( true ); // 아직 누르고 있다 — 행이 다시 보이면 그 행이 놓기를 받는다
    SW_EXPECT_TRUE( state.isDraggingKeys() );

    state.finishOrphanedDrag( false );
    SW_EXPECT_FALSE( state.isDraggingKeys() );
    SW_EXPECT_EQUAL( 0.0, state._dragDelta );
}

SW_TEST_FILE_END()

// EditorViewStateSubsystemTest — 새로 띄운 에디터로 되돌리면 앞 단계의 기즈모 · 잠금 · 북마크가 남지 않는지 봅니다(nogpu).
#include "pch.h"

#include "Editor/Base/Workspace/View/EditorViewStateSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorViewStateSubsystem )

/** @brief [EditorViewStateSubsystemTest] 기즈모 도구 · 선택 잠금 · 카메라 북마크가 처음 값으로 돌아간다 */
SW_TEST_CASE( EditorViewStateSubsystemTest, ResetForgetsViewState )
{
    sw::editor::EditorViewStateSubsystem viewState;
    const sw::editor::GizmoToolState     freshTool = viewState.getGizmoTool();
    viewState.setGizmoOperation( freshTool._operation == sw::editor::GizmoOperation::Scale ? sw::editor::GizmoOperation::Rotate : sw::editor::GizmoOperation::Scale );
    sw::editor::GizmoToolState changedTool = viewState.getGizmoTool();
    changedTool._bLocalSpace               = freshTool._bLocalSpace == false;
    viewState.setGizmoTool( changedTool );
    viewState.setObjectLocked( 7, true );
    sw::editor::CameraBookmark bookmark;
    bookmark._bValid = true;
    viewState.setCameraBookmark( 0, bookmark );
    SW_REQUIRE_NOT_NULL( viewState.getCameraBookmark( 0 ) );

    viewState.resetToFreshEditor();

    SW_EXPECT_EQUAL( freshTool._operation, viewState.getGizmoOperation() );
    SW_EXPECT_TRUE( viewState.isGizmoLocalSpace() == freshTool._bLocalSpace );
    SW_EXPECT_FALSE( viewState.isObjectLocked( 7 ) );
    SW_EXPECT_TRUE( viewState.getCameraBookmark( 0 ) == nullptr );
}

SW_TEST_FILE_END()

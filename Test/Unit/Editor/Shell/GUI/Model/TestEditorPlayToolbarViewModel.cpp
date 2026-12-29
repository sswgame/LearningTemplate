// EditorPlayToolbarViewModelTest — Step N 칸의 프레임 수는 1 과 세션 상한 사이로 자른다(nogpu).
#include "pch.h"

#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Shell/GUI/Model/EditorPlayToolbarViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Shell/GUI/Model/EditorPlayToolbarViewModelTestAccess.h"

SW_TEST_FILE_BEGIN( TestEditorPlayToolbarViewModel )

using namespace sw;
using namespace sw::editor;

/** @brief [EditorPlayToolbarViewModelTest] 0 · 음수는 1 로, 상한을 넘으면 상한으로 자르고 범위 안의 값은 그대로다 */
SW_TEST_CASE( EditorPlayToolbarViewModelTest, StepFrameCountIsClamped )
{
    const int32                maxFrameCount = static_cast<int32>( EditorPlaySessionSubsystem::kMaxStepFrameCount );
    EditorPlayToolbarViewModel model;
    model.editUIState()._stepFrameCount = -3;
    model.clampStepFrameCount();
    SW_EXPECT_EQUAL( 1, EditorPlayToolbarViewModelTestAccess::getUIState( model )._stepFrameCount );
    model.editUIState()._stepFrameCount = maxFrameCount + 1;
    model.clampStepFrameCount();
    SW_EXPECT_EQUAL( maxFrameCount, EditorPlayToolbarViewModelTestAccess::getUIState( model )._stepFrameCount );
    model.editUIState()._stepFrameCount = 25;
    model.clampStepFrameCount();
    SW_EXPECT_EQUAL( 25, EditorPlayToolbarViewModelTestAccess::getUIState( model )._stepFrameCount );
}

SW_TEST_FILE_END()

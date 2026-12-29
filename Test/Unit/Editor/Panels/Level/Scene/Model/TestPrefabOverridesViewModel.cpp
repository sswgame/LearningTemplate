// 프리팹 오버라이드 도구 모델(`PrefabOverridesViewModel`) — 되돌리기 명령의 자리 검사와 결과.
#include "pch.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Panels/Level/Scene/Model/PrefabOverridesViewModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPrefabOverridesViewModel )

/**
 * @brief [PrefabOverridesViewModelTest] 목록 밖 자리를 되돌리면 false 와 오류 로그다. 결함이면 목록 밖을 읽고 "Reverted" 를 남긴다
 */
SW_TEST_CASE( PrefabOverridesViewModelTest, RevertOutOfRangeFailsWithAnError )
{
    SW_REQUIRE_NOT_NULL( sw::editor::EditorSubsystem::findEditorScope() ); // 모델은 메인 선택 · 작업 공간을 읽는다
    SW_EXPECT_LOG( "PrefabTool.RevertIndexOutOfRange" );
    sw::editor::PrefabOverridesViewModel model;
    SW_EXPECT_FALSE( model.revertOverride( model.getOverrides().size() ) );
}

SW_TEST_FILE_END()

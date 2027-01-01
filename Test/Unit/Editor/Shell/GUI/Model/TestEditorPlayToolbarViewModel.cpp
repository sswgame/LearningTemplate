// EditorPlayToolbarViewModelTest — Step N 칸의 프레임 수는 1 과 세션 상한 사이로 자르고, 재생 명령은 세션 상태에 따라 켜진다(nogpu).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Commands/EditorCommandIDs.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Shell/GUI/Model/EditorPlayToolbarViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"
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

/** @brief [EditorPlayToolbarViewModelTest] 멈춰 있을 때 켜진 재생 명령은 시작 · 시뮬레이트 · 한 프레임이고, 일시 정지 · 정지는 꺼진다. 다섯 모두 Play 메뉴에 있다 */
SW_TEST_CASE( EditorPlayToolbarViewModelTest, PlayCommandsFollowTheStoppedSession )
{
    SubsystemCollection           scope;
    EditorNetPlaySessionSubsystem netSession;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &netSession ) );
    const ScopedEditorScope scopedEditor( scope );
    SW_REQUIRE_TRUE( EditorPlaySessionSubsystem::getLiveState().isStopped() );
    SW_EXPECT_FALSE( EditorPlayToolbarViewModel::usesNetPlay() );
    EditorCommandSubsystem registry;
    EditorCommandSubsystem::appendRegistrations( registry );
    const auto expectCommand = [&registry]( const utf8* pID, bool bEnabled )
    {
        const EditorCommandDesc* const pDesc = registry.find( pID );
        SW_EXPECT_TRUE_MSG( pDesc != nullptr, pID );
        if ( pDesc == nullptr )
            return;
        SW_EXPECT_TRUE_MSG( pDesc->_menu == EditorMenuType::Play, pID );
        SW_EXPECT_TRUE_MSG( EditorCommandSubsystem::isEnabled( *pDesc, EditorCommandTarget::none() ) == bEnabled, pID );
    };
    expectCommand( EditorCommandIDs::kPlayStart, true );
    expectCommand( EditorCommandIDs::kPlaySimulate, true );
    expectCommand( EditorCommandIDs::kPlayStep, true );
    expectCommand( EditorCommandIDs::kPlayPause, false );
    expectCommand( EditorCommandIDs::kPlayStop, false );

    // Net Mode 를 고르면 시작 명령은 켜진 채 멀티 프로세스 재생으로 간다(단추와 단축키가 같은 길이다).
    netSession.getPlayParams()._mode = EditorNetMode::ListenHost;
    SW_EXPECT_TRUE( EditorPlayToolbarViewModel::usesNetPlay() );
    expectCommand( EditorCommandIDs::kPlayStart, true );
    expectCommand( EditorCommandIDs::kPlayStop, false );
}

SW_TEST_FILE_END()

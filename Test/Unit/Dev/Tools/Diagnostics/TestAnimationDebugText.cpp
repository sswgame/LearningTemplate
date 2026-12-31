// AnimationDebugText — 애니메이션 진단 층의 클립 목록 · 섞임 진행 글(감시 값 `Animation.DebugState` 와 되감기 창이 같은 꼴을 쓴다).
#include "pch.h"

#include "Dev/Tools/Diagnostics/AnimationDebugText.h"

#include "Engine/Animation/Scene/AnimationDebugState.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAnimationDebugText )

using namespace sw;

/** @brief [AnimationDebugTextTest] 클립 글은 몫을 퍼센트로 잇고, 섞임 글은 섞여 들어오는 상태가 있을 때만 나온다 */
SW_TEST_CASE( AnimationDebugTextTest, LayerTextsShowClipsAndTransition )
{
    AnimationDebugLayer layer{};
    layer.addClip( hashed_string( "Walk" ), 0.65f );
    layer.addClip( hashed_string( "Run" ), 0.35f );
    SW_EXPECT_TRUE( AnimationDebugText::makeClipText( layer ) == "Walk 65% + Run 35%" );
    SW_EXPECT_TRUE( AnimationDebugText::makeTransitionText( layer ).empty() );

    layer._from          = hashed_string( "Walk" );
    layer._to            = hashed_string( "Run" );
    layer._blendAlpha    = 0.35f;
    layer._fadeRemaining = 0.13f;
    SW_EXPECT_TRUE( AnimationDebugText::makeTransitionText( layer ) == "Walk -> Run 35% (0.13 s)" );
}

SW_TEST_FILE_END()

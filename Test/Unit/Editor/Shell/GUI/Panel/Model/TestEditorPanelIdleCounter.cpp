// EditorPanelIdleCounterTest · EditorRefreshBudgetTest — 조용한 프레임이 앱 루프의 유휴 판정보다 하나 더 이어진 뒤에만 지난 그림을 허락하고, 한 번 예산은 창마다 한 번이며 결정적 실행은 미루지 않는다. nogpu.
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Time/IClock.h"

#include "Editor/Base/EditorRefreshBudget.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelIdleCounter.h"

#include "Engine/Platform/Window/FramePacer.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"

SW_TEST_FILE_BEGIN( TestEditorPanelIdleCounter )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct EditorPanelIdleCounterTestInternal
    {
        /** @brief 같은 상태를 알려 조용해질 때까지의 프레임 수입니다. 상한 안에 조용해지지 않으면 상한이다. */
        static uint32 countFramesUntilQuiet( EditorPanelIdleCounter& idleCounter, const EditorPanelIdleCounter::Inputs& inputs )
        {
            constexpr uint32 kMaxFrameCount = 64;
            for ( uint32 frame = 1; frame < kMaxFrameCount; ++frame )
            {
                idleCounter.beginFrame( inputs );
                if ( idleCounter.canKeepContent() )
                    return frame;
            }
            return kMaxFrameCount;
        }
    };
} // namespace

/** @brief [EditorPanelIdleCounterTest] 입력 · 포커스 창 · 글꼴 텍스처가 바뀐 프레임은 그 자리에서 다시 그리고, 앱 루프가 잠들 수 있는 프레임까지 모두 새로 그린 뒤에야 지난 그림을 낸다 */
SW_TEST_CASE( EditorPanelIdleCounterTest, AnyChangeRestartsTheQuietCount )
{
    using Internal                              = EditorPanelIdleCounterTestInternal;
    constexpr uint32               kQuietFrames = FramePacer::kEditorIdleStabilityFrames + 1;
    EditorPanelIdleCounter         idleCounter;
    EditorPanelIdleCounter::Inputs inputs{};
    SW_EXPECT_FALSE( idleCounter.canKeepContent() );
    SW_EXPECT_EQUAL( kQuietFrames, Internal::countFramesUntilQuiet( idleCounter, inputs ) );

    inputs._bInteracting = true;
    idleCounter.beginFrame( inputs );
    SW_EXPECT_FALSE( idleCounter.canKeepContent() );
    inputs._bInteracting = false;
    SW_EXPECT_EQUAL( kQuietFrames, Internal::countFramesUntilQuiet( idleCounter, inputs ) );

    inputs._focusedWindowID = 7;
    idleCounter.beginFrame( inputs );
    SW_EXPECT_FALSE( idleCounter.canKeepContent() );
    SW_EXPECT_EQUAL( kQuietFrames, Internal::countFramesUntilQuiet( idleCounter, inputs ) );

    inputs._fontTextureID = 2;
    idleCounter.beginFrame( inputs );
    SW_EXPECT_FALSE( idleCounter.canKeepContent() );
}

/** @brief [EditorRefreshBudgetTest] 한 번 예산은 창마다 한 번 돌고, 결정적 실행과 예산 0 은 매 프레임이다 */
SW_TEST_CASE( EditorRefreshBudgetTest, RefillOnceRunsOncePerWindow )
{
    GlobalVariableManager&    variables = editor::EditorSubsystem::getSubsystem<GlobalVariableManager>();
    GlobalVariableInfo* const pWindow   = variables.findVariable( "gv_editorRefreshWindowMilliseconds" );
    GlobalVariableInfo* const pBudget   = variables.findVariable( "gv_editorRefreshBudgetMicroseconds" );
    SW_REQUIRE_NOT_NULL( pWindow );
    SW_REQUIRE_NOT_NULL( pBudget );
    const test::ScopedGlobalVariableValue window{ *pWindow, "100" };
    const test::ScopedGlobalVariableValue budget{ *pBudget, "1000" };
    SW_REQUIRE_TRUE( window.isApplied() );
    SW_REQUIRE_TRUE( budget.isApplied() );

    ManualClock         clock{ MonotonicMilliseconds{ 0 } };
    EditorRefreshBudget refresh{ clock };
    {
        const test::ScopedDeterministicRunPolicy wallClock{ false };
        FrameTimeBudget&                         first = refresh.refillOnce();
        SW_EXPECT_FALSE( first.isExhausted() );
        first.start();
        first.stop(); // 예산 1000 us 보다 훨씬 짧아도 이번 창의 몫은 끝났다
        SW_EXPECT_TRUE( refresh.refillOnce().isExhausted() );
        clock.advance( Duration::fromMilliseconds( 100 ) );
        SW_EXPECT_FALSE( refresh.refillOnce().isExhausted() );
        refresh.getBudget().start();
        refresh.getBudget().stop();
        SW_EXPECT_TRUE( refresh.refillOnce().isExhausted() );

        const test::ScopedGlobalVariableValue noBudget{ *pBudget, "0" };
        SW_REQUIRE_TRUE( noBudget.isApplied() );
        SW_EXPECT_FALSE( refresh.refillOnce().isExhausted() );
    }
    const test::ScopedDeterministicRunPolicy deterministic{ true };
    SW_EXPECT_TRUE( refresh.refillOnce().isUnlimited() );
}

SW_TEST_FILE_END()

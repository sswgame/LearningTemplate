// AutomationStepTimelineTest — 실행기가 그리지 않는 프레임에 거는 배속(`planGameSteps` · `recordGameStep`)과 진행 구간의 그리는 프레임 수: 진행 구간은 뒤 단계의 프레임을 넘지 않고, 조건 대기는 1 배속과 같은 걸음에서 끝난다(nogpu).
#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationRunner.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationStepTimeline )

using namespace sw;

namespace
{
    /** @brief 조건 대기 하나가 끝난 자리입니다. */
    struct HeldWaitResult
    {
        uint32 _stepCount{ 0 };      ///< 대기가 붙잡은 뒤 돈 게임 걸음 수
        uint32 _heldFrameCount{ 0 }; ///< 끝날 때의 붙잡은 프레임 수(로그 · 실패 줄에 적히는 값)
        bool   _bReleased{ false };  ///< 조건이 서서 놓였다(false 면 시한)
    };

    /**
     * @brief 붙잡은 `WaitUntil` 을 @p timeScale 배속으로 끝까지 돌립니다. 조건은 붙잡은 뒤 @p readyAfterStepCount 걸음째에 선다.
     * @details 프레임 끝의 규칙은 `AutomationRunner::waitUntilReady` 와 같다 — 조건이 섰거나 시한이면 끝, 아니면 한 프레임 더 붙잡는다. 배속 1 이면 걸음 처리기가 불리지 않아 1 배속 실행 그대로다.
     */
    HeldWaitResult runHeldWait( uint32 timeScale, uint32 readyAfterStepCount, uint32 timeoutFrames )
    {
        constexpr uint32       kMaxHostFrameCount = 100000;
        AutomationStepTimeline run;
        run._holdFrameCount        = 1; // 대기의 제 프레임이 끝나며 붙잡았다
        run._bSimulationOnlyWait   = SW_TRUE;
        run._heldStepTimeoutFrames = timeoutFrames;
        HeldWaitResult result{};
        for ( uint32 hostFrame = 0; hostFrame < kMaxHostFrameCount; ++hostFrame )
        {
            const uint32 plannedStepCount = run.planGameSteps( timeScale );
            bool         bFrameEnded      = false;
            for ( uint32 step = 1; step < plannedStepCount && bFrameEnded == false; ++step )
            {
                ++result._stepCount;
                bFrameEnded = run.recordGameStep( result._stepCount >= readyAfterStepCount ) == GameStepFlow::EndFrame;
            }
            if ( bFrameEnded == false )
                ++result._stepCount; // 마지막 걸음은 프레임 끝이 센다
            const bool bReady = result._stepCount >= readyAfterStepCount;
            if ( bReady || run._holdFrameCount >= timeoutFrames )
            {
                result._heldFrameCount = run._holdFrameCount;
                result._bReleased      = bReady;
                return result;
            }
            ++run._holdFrameCount;
        }
        return result;
    }
} // namespace

/**
 * @brief [AutomationStepTimelineTest] 배속은 걸음마다 셀 시한이 있는 대기에만 걸린다 — 보통 프레임 · 시한을 걸지 않은 대기(그린 프레임을 세는 값 · 벽시계 시한) · 그려 보는 프레임은 한 걸음이다
 * @details 변이: 붙잡은 대기면 모두 걸면 렌더 정착 대기가 게임을 앞서 돌리고, 벽시계 시한의 대기는 걸음 처리기가 프레임 시한 없이 첫 걸음에서 끊는다.
 */
SW_TEST_CASE( AutomationStepTimelineTest, StepsArePackedOnlyIntoWaitsWithAStepLimit )
{
    constexpr uint32       kTimeScale = 8;
    AutomationStepTimeline run;
    SW_EXPECT_EQUAL( 1u, run.planGameSteps( kTimeScale ) ); // 보통 프레임
    run._holdFrameCount = 3;                                // 그리며 기다리는 대기
    SW_EXPECT_EQUAL( 1u, run.planGameSteps( kTimeScale ) );
    run._bSimulationOnlyWait = SW_TRUE; // 그리지 않지만 벽시계 시한이라 걸음마다 판정할 시한이 없다
    SW_EXPECT_EQUAL( 1u, run.planGameSteps( kTimeScale ) );
    run._heldStepTimeoutFrames = 600u;
    SW_EXPECT_EQUAL( kTimeScale, run.planGameSteps( kTimeScale ) );
    SW_EXPECT_EQUAL( 1u, run.planGameSteps( 1 ) ); // 배속을 끈 실행(`-gv_scenarioTimeScale=1`)
    run.startDrawnProbe( "0", 600 );               // 시한에 닿아 한 프레임을 그려 본다
    SW_EXPECT_EQUAL( 1u, run.planGameSteps( kTimeScale ) );
    run._heldStepTimeoutFrames = 600u; // 그리며 기다리는 게임 시계 값(`AutomationWatchTrait::GameClock`)도 시한이 있으면 묶는다
    SW_EXPECT_EQUAL( kTimeScale, run.planGameSteps( kTimeScale ) );
    run.clearHeldStepState(); // 놓이거나 포기한 대기의 시한은 남지 않는다
    SW_EXPECT_FALSE( run._heldStepTimeoutFrames.has_value() );
}

/**
 * @brief [AutomationStepTimelineTest] 배속으로 흘린 진행 구간은 1 배속과 같은 시나리오 프레임에서 끝나고, 계획보다 많은 걸음이 와도 구간의 마지막 프레임을 넘지 않는다
 * @details 변이: 구간보다 많이 걸면 뒤 단계(판정 · 사진)가 제 프레임보다 늦은 게임 상태를 본다.
 */
SW_TEST_CASE( AutomationStepTimelineTest, PackedAdvanceSpanEndsOnTheSameFrame )
{
    constexpr uint32 kFirstFrame     = 10;
    constexpr uint32 kArrTimeScale[] = { 1, 2, 3, 8, 16 };
    constexpr uint32 kArrSpanFrame[] = { 1, 2, 5, 8, 9, 33 };
    for ( const uint32 timeScale : kArrTimeScale )
    {
        for ( const uint32 spanFrames : kArrSpanFrame )
        {
            AutomationStepTimeline run;
            run._frameIndex          = kFirstFrame;
            run._packedAdvanceFrames = spanFrames;
            uint32 hostFrameCount    = 0;
            uint32 plannedStepCount  = 1; // 구간의 첫 프레임은 그 프레임의 `onFrameBegin` 이 구간을 열어 계획이 없다
            while ( run._packedAdvanceFrames > 0 )
            {
                for ( uint32 step = 1; step < plannedStepCount; ++step )
                {
                    SW_EXPECT_TRUE( run.recordGameStep( false ) == GameStepFlow::Continue ); // 계획은 구간을 넘지 않아 걸음 처리기가 끊을 일이 없다
                }
                ++run._frameIndex; // 마지막 걸음은 프레임 끝이 센다(`AutomationRunner::onFrameEnd`)
                --run._packedAdvanceFrames;
                ++hostFrameCount;
                plannedStepCount = run.planGameSteps( timeScale );
            }
            SW_EXPECT_EQUAL( kFirstFrame + spanFrames, run._frameIndex );
            SW_EXPECT_EQUAL( 1u, plannedStepCount ); // 구간 밖(그리는 끝 프레임 · 다음 단계)에는 걸지 않는다
            SW_EXPECT_EQUAL( spanFrames - hostFrameCount, run._packedStepCount );
            if ( timeScale > 1 && spanFrames > 2 )
                SW_EXPECT_TRUE( hostFrameCount < spanFrames );
        }
    }

    AutomationStepTimeline overrun;
    overrun._packedAdvanceFrames = 2;
    SW_EXPECT_TRUE( overrun.recordGameStep( false ) == GameStepFlow::Continue );
    SW_EXPECT_TRUE( overrun.recordGameStep( false ) == GameStepFlow::EndFrame ); // 구간의 마지막 프레임이다 — 세지 않고 닫는다
    SW_EXPECT_EQUAL( 1u, overrun._frameIndex );
    SW_EXPECT_EQUAL( 1u, overrun._packedAdvanceFrames );

    // 걸음이 로딩 화면을 열었으면 남은 걸음은 게임이 흐르지 않는다 — 세지 않고 닫는다.
    AutomationStepTimeline loading;
    loading._packedAdvanceFrames = 8;
    SW_EXPECT_TRUE( loading.recordGameStep( true ) == GameStepFlow::EndFrame );
    SW_EXPECT_EQUAL( 0u, loading._frameIndex );
    SW_EXPECT_EQUAL( 8u, loading._packedAdvanceFrames );
}

/**
 * @brief [AutomationStepTimelineTest] 모두 그리는 진행은 재지 않는 부하 실행에서만 그리는 호스트 프레임이 상한까지로 줄고, 재는 실행은 모든 프레임을 그린다. 시나리오 프레임 수는 같다
 * @details 변이: 재는 실행에도 구간을 열면 측정 창의 프레임 수가 준다. 그리는 수를 세지 않으면 재지 않는 실행이 모두 그리거나 하나도 그리지 않는다.
 */
SW_TEST_CASE( AutomationStepTimelineTest, OnlyUnmeasuredLoadCapsDrawnFramesOfRenderedSpan )
{
    constexpr uint32 kDrawnFrameLimit = 16;
    constexpr uint32 kArrTimeScale[]  = { 1, 8 };
    constexpr uint32 kArrSpanFrame[]  = { 1, 15, 16, 17, 30, 120, 960 };
    for ( const bool bLoadMeasured : { false, true } )
    {
        for ( const uint32 timeScale : kArrTimeScale )
        {
            for ( const uint32 spanFrames : kArrSpanFrame )
            {
                AutomationStepTimeline run;
                run.openRenderedAdvanceSpan( spanFrames, bLoadMeasured, kDrawnFrameLimit );
                uint32 hostFrameCount   = 0;
                uint32 drawnFrameCount  = 0;
                uint32 plannedStepCount = 1;
                while ( run._frameIndex < spanFrames )
                {
                    if ( run.takeSkippedAdvanceFrame() == false )
                        ++drawnFrameCount;
                    for ( uint32 step = 1; step < plannedStepCount; ++step )
                    {
                        SW_EXPECT_TRUE( run.recordGameStep( false ) == GameStepFlow::Continue );
                    }
                    ++run._frameIndex;
                    if ( run._packedAdvanceFrames > 0 )
                        --run._packedAdvanceFrames;
                    ++hostFrameCount;
                    plannedStepCount = run.planGameSteps( timeScale );
                }
                // 재지 않는 실행은 첫 호스트 프레임이 한 걸음, 뒤는 배속만큼이다. 재는 실행은 구간을 열지 않아 프레임마다 한 걸음이다.
                const uint32 expectedHostFrames  = bLoadMeasured ? spanFrames : 1 + ( spanFrames - 1 + timeScale - 1 ) / timeScale;
                const uint32 expectedDrawnFrames = bLoadMeasured || expectedHostFrames < kDrawnFrameLimit ? expectedHostFrames : kDrawnFrameLimit;
                SW_EXPECT_EQUAL( spanFrames, run._frameIndex );
                SW_EXPECT_EQUAL( expectedHostFrames, hostFrameCount );
                SW_EXPECT_EQUAL( expectedDrawnFrames, drawnFrameCount );
                SW_EXPECT_FALSE( run.takeSkippedAdvanceFrame() ); // 구간 뒤의 프레임은 그린다
            }
        }
    }

    // 상한을 다 쓰지 않은 구간 뒤의 그리지 않는 구간은 첫 프레임부터 그리지 않는다.
    AutomationStepTimeline next;
    next.openRenderedAdvanceSpan( 1, false, kDrawnFrameLimit );
    SW_EXPECT_FALSE( next.takeSkippedAdvanceFrame() );
    next.openSkippedAdvanceSpan( 2 );
    SW_EXPECT_TRUE( next.takeSkippedAdvanceFrame() );
}

/**
 * @brief [AutomationStepTimelineTest] 배속으로 기다린 조건 대기는 1 배속과 같은 걸음에서, 같은 붙잡은 프레임 수로 놓이거나 시한에 닿는다
 * @details 변이: 조건이 선 걸음을 세거나(붙잡은 프레임 수가 하나 많다) 프레임을 닫지 않으면(걸음이 배율만큼 더 돈다) 뒤 단계가 1 배속과 다른 게임 상태를 본다.
 */
SW_TEST_CASE( AutomationStepTimelineTest, PackedWaitEndsOnTheSameStepAsOneTimeSpeed )
{
    constexpr uint32 kArrTimeScale[]    = { 2, 3, 8, 16 };
    constexpr uint32 kArrReadyAfter[]   = { 1, 2, 7, 8, 9, 16, 17, 100 };
    constexpr uint32 kArrTimeoutFrame[] = { 1, 3, 8, 50, 1000 };
    for ( const uint32 timeoutFrames : kArrTimeoutFrame )
    {
        for ( const uint32 readyAfter : kArrReadyAfter )
        {
            const HeldWaitResult plain = runHeldWait( 1, readyAfter, timeoutFrames );
            for ( const uint32 timeScale : kArrTimeScale )
            {
                const HeldWaitResult packed = runHeldWait( timeScale, readyAfter, timeoutFrames );
                SW_EXPECT_EQUAL( plain._stepCount, packed._stepCount );
                SW_EXPECT_EQUAL( plain._heldFrameCount, packed._heldFrameCount );
                SW_EXPECT_TRUE( plain._bReleased == packed._bReleased );
            }
        }
    }
    // 1 배속의 값 자체: 조건이 다섯째 걸음에 서면 다섯 걸음 뒤 붙잡은 5 프레임으로 놓이고, 시한 3 이면 세 걸음 뒤 시한이다.
    const HeldWaitResult released = runHeldWait( 8, 5, 600 );
    SW_EXPECT_TRUE( released._bReleased );
    SW_EXPECT_EQUAL( 5u, released._stepCount );
    SW_EXPECT_EQUAL( 5u, released._heldFrameCount );
    const HeldWaitResult timedOut = runHeldWait( 8, 100, 3 );
    SW_EXPECT_FALSE( timedOut._bReleased );
    SW_EXPECT_EQUAL( 3u, timedOut._stepCount );
    SW_EXPECT_EQUAL( 3u, timedOut._heldFrameCount );
}

SW_TEST_FILE_END()

// FrameTimeBudgetTest · FrameCountLimitTest · WindowedTimeBudgetTest · DeterministicRunPolicyTest — 프레임 시간 예산은 쓴 구간만 세고, 시간 예산과 개수 상한은 결정적 실행이면 스스로 무제한이 되며,
// 창 예산은 창마다 첫 일을 늘 하고, 걸린 일의 기다림과 프레임 시간 방식도 같은 정책을 따른다. nogpu.
#include "pch.h"

#include "Core/Time/IClock.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"

SW_TEST_FILE_BEGIN( TestFrameTimeBudget )

using namespace sw;

SW_TEST_CASE( FrameTimeBudgetTest, ZeroAndDefaultAreUnlimited )
{
    FrameTimeBudget unset;
    unset.start();
    unset.stop();
    SW_EXPECT_TRUE( unset.isUnlimited() );
    SW_EXPECT_FALSE( unset.isExhausted() );

    FrameTimeBudget zero = FrameTimeBudget::fromMicroseconds( 0 );
    zero.start();
    zero.stop();
    SW_EXPECT_TRUE( zero.isUnlimited() );
    SW_EXPECT_FALSE( zero.isExhausted() );
}

SW_TEST_CASE( FrameTimeBudgetTest, CountsOnlySpentSpans )
{
    FrameTimeBudget budget = FrameTimeBudget::fromDuration( Duration::fromNanoseconds( 1 ) );
    SW_EXPECT_FALSE( budget.isUnlimited() );
    SW_EXPECT_FALSE( budget.isExhausted() ); // 아직 쓴 구간이 없다
    budget.start();
    budget.stop(); // 시계 해상도보다 짧아도 1 ns 로 센다
    SW_EXPECT_TRUE( budget.isExhausted() );
}

SW_TEST_CASE( FrameTimeBudgetTest, SpentTimeFollowsTheGivenClock )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    ManualClock                              clock{ MonotonicMilliseconds{ 0 } };
    FrameTimeBudget                          budget = FrameTimeBudget::fromMicroseconds( 5000, clock );
    budget.start();
    clock.advance( Duration::fromMilliseconds( 4 ) );
    SW_EXPECT_FALSE( budget.isExhausted() );
    clock.advance( Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( budget.isExhausted() );
}

SW_TEST_CASE( FrameTimeBudgetTest, DeterministicRunIsUnlimited )
{
    const test::ScopedDeterministicRunPolicy deterministic{ true };
    FrameTimeBudget                          budget = FrameTimeBudget::fromDuration( Duration::fromNanoseconds( 1 ) );
    budget.start();
    budget.stop();
    SW_EXPECT_TRUE( budget.isUnlimited() );
    SW_EXPECT_FALSE( budget.isExhausted() );
}

SW_TEST_CASE( FrameCountLimitTest, KeepsCountAndDeterministicRunIsUnlimited )
{
    SW_EXPECT_TRUE( FrameCountLimit{}.isUnlimited() );
    SW_EXPECT_EQUAL( FrameCountLimit::fromCount( 0 ).getMaxCount(), 0u ); // 0 은 이번 프레임에 새로 하지 않는다
    SW_EXPECT_EQUAL( FrameCountLimit::fromCount( 4 ).getMaxCount(), 4u );

    const test::ScopedDeterministicRunPolicy deterministic{ true };
    const FrameCountLimit                    limit = FrameCountLimit::fromCount( 4 );
    SW_EXPECT_TRUE( limit.isUnlimited() );
    SW_EXPECT_EQUAL( limit.getMaxCount(), UINT32_MAX );
}

SW_TEST_CASE( WindowedTimeBudgetTest, FirstJobOfEachWindowRunsAndTheRestWaitsForTheNextWindow )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    ManualClock                              clock{ MonotonicMilliseconds{ 0 } };
    WindowedTimeBudget                       windowed{ clock };
    const Duration                           window = Duration::fromMilliseconds( 100 );
    const Duration                           budget = Duration::fromNanoseconds( 1 );

    SW_EXPECT_TRUE( windowed.getBudget().isUnlimited() ); // 채우기 전
    FrameTimeBudget& first = windowed.refill( window, budget );
    SW_EXPECT_FALSE( first.isExhausted() ); // 창의 첫 일은 늘 한다
    first.start();
    first.stop();
    SW_EXPECT_TRUE( windowed.refill( window, budget ).isExhausted() ); // 같은 창 — 다시 차지 않는다

    clock.advance( Duration::fromMilliseconds( 99 ) );
    SW_EXPECT_TRUE( windowed.refill( window, budget ).isExhausted() );
    clock.advance( Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_FALSE( windowed.refill( window, budget ).isExhausted() ); // 창이 지나 다시 찼다
}

SW_TEST_CASE( WindowedTimeBudgetTest, DeterministicRunNeverWaitsEvenInsideASpentWindow )
{
    ManualClock        clock{ MonotonicMilliseconds{ 0 } };
    WindowedTimeBudget windowed{ clock };
    const Duration     window = Duration::fromMilliseconds( 100 );
    const Duration     budget = Duration::fromNanoseconds( 1 );
    {
        const test::ScopedDeterministicRunPolicy wallClock{ false };
        FrameTimeBudget&                         spent = windowed.refill( window, budget );
        spent.start();
        spent.stop();
        SW_EXPECT_TRUE( windowed.refill( window, budget ).isExhausted() );
    }
    // 창은 그대로인데 정책이 켜졌다 — 앞 창의 찬 예산이 남아 일을 미루면 시나리오 단언이 벽시계에 달린다
    const test::ScopedDeterministicRunPolicy deterministic{ true };
    FrameTimeBudget&                         unlimited = windowed.refill( window, budget );
    SW_EXPECT_TRUE( unlimited.isUnlimited() );
    unlimited.start();
    unlimited.stop();
    SW_EXPECT_FALSE( windowed.refill( window, budget ).isExhausted() );
}

SW_TEST_CASE( DeterministicRunPolicyTest, FinishAssetJobsFollowsPolicyAndDefaultDoesNotWait )
{
    SW_EXPECT_FALSE( DeterministicRunPolicy{}.shouldFinishAssetJobsEachFrame() );
    DeterministicRunPolicy policy;
    SW_EXPECT_FALSE( policy.shouldFinishAssetJobsEachFrame() );
    policy.setFinishAssetJobsEachFrame( true );
    SW_EXPECT_TRUE( policy.shouldFinishAssetJobsEachFrame() );

    const test::ScopedDeterministicRunPolicy deterministic{ true };
    SW_EXPECT_TRUE( DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() );
}

SW_TEST_CASE( DeterministicRunPolicyTest, FrameTimeFollowsPolicyAndDefaultIsWallClock )
{
    SW_EXPECT_TRUE( DeterministicRunPolicy{}.getFixedFrameDelta() == Duration::zero() );
    DeterministicRunPolicy policy;
    policy.setFixedFrameDelta( Duration::fromSeconds( -1 ) ); // 0 이하는 벽시계
    SW_EXPECT_TRUE( policy.getFixedFrameDelta() == Duration::zero() );
    policy.setFixedFrameDelta( Duration::fromMilliseconds( 500 ) );
    SW_EXPECT_TRUE( policy.getFixedFrameDelta() == Duration::fromMilliseconds( 500 ) );

    SW_EXPECT_FALSE( DeterministicRunPolicy{}.shouldSkipLoadingScreenMinimum() );
    SW_EXPECT_FALSE( policy.shouldSkipLoadingScreenMinimum() );
    policy.setSkipLoadingScreenMinimum( true );
    SW_EXPECT_TRUE( policy.shouldSkipLoadingScreenMinimum() );
}

SW_TEST_FILE_END()

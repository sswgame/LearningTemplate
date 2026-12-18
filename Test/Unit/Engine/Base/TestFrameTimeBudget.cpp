// FrameTimeBudgetTest · FrameCountLimitTest · DeterministicRunPolicyTest — 프레임 시간 예산은 쓴 구간만 세고, 시간 예산과 개수 상한은 결정적 실행이면 스스로 무제한이 되며, 걸린 일의 기다림과 프레임 시간 방식도 같은 정책을 따른다. nogpu.
#include "pch.h"

#include "Engine/Base/DeterministicRunSubsystem.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/FrameTimeBudget.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFrameTimeBudget )

using namespace sw;

namespace
{
    /** @brief 범위 동안 결정적 실행 정책의 "에셋 일을 프레임마다 끝낸다" 를 켭니다. */
    class ScopedDeterministicRun
    {
    public:
        ScopedDeterministicRun()
            : _previous{ engine::getSubsystem<DeterministicRunSubsystem>().getPolicy() }
        {
            DeterministicRunPolicy policy = _previous;
            policy.setFinishAssetJobsEachFrame( true );
            engine::getSubsystem<DeterministicRunSubsystem>().setPolicy( policy );
        }
        ~ScopedDeterministicRun() { engine::getSubsystem<DeterministicRunSubsystem>().setPolicy( _previous ); }
        ScopedDeterministicRun( const ScopedDeterministicRun& )            = delete;
        ScopedDeterministicRun& operator=( const ScopedDeterministicRun& ) = delete;

    private:
        DeterministicRunPolicy _previous;
    };
} // namespace

SW_TEST_CASE( FrameTimeBudgetTest, ZeroAndDefaultAreUnlimited )
{
    FrameTimeBudget unset;
    unset.start();
    unset.stop();
    SW_EXPECT_TRUE( unset.isUnlimited() );
    SW_EXPECT_FALSE( unset.isExhausted() );

    FrameTimeBudget zero = FrameTimeBudget::fromDuration( Duration::fromMicroseconds( 0 ) );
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

SW_TEST_CASE( FrameTimeBudgetTest, DeterministicRunIsUnlimited )
{
    const ScopedDeterministicRun deterministic;
    FrameTimeBudget              budget = FrameTimeBudget::fromDuration( Duration::fromNanoseconds( 1 ) );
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

    const ScopedDeterministicRun deterministic;
    const FrameCountLimit        limit = FrameCountLimit::fromCount( 4 );
    SW_EXPECT_TRUE( limit.isUnlimited() );
    SW_EXPECT_EQUAL( limit.getMaxCount(), UINT32_MAX );
}

SW_TEST_CASE( DeterministicRunPolicyTest, FinishAssetJobsFollowsPolicyAndDefaultDoesNotWait )
{
    SW_EXPECT_FALSE( DeterministicRunPolicy{}.shouldFinishAssetJobsEachFrame() );
    DeterministicRunPolicy policy;
    SW_EXPECT_FALSE( policy.shouldFinishAssetJobsEachFrame() );
    policy.setFinishAssetJobsEachFrame( true );
    SW_EXPECT_TRUE( policy.shouldFinishAssetJobsEachFrame() );

    const ScopedDeterministicRun deterministic;
    SW_EXPECT_TRUE( engine::getRunPolicy().shouldFinishAssetJobsEachFrame() );
}

SW_TEST_CASE( DeterministicRunPolicyTest, FrameTimeFollowsPolicyAndDefaultIsWallClock )
{
    SW_EXPECT_TRUE( DeterministicRunPolicy{}.getFixedFrameDelta() == Duration::zero() );
    SW_EXPECT_EQUAL( DeterministicRunPolicy{}.getRealTimeFrameRate(), 0 );
    DeterministicRunPolicy policy;
    const uint64           defaultHash = policy.makeHash();
    policy.setFixedFrameDelta( Duration::fromSeconds( -1 ) ); // 0 이하는 벽시계
    SW_EXPECT_TRUE( policy.getFixedFrameDelta() == Duration::zero() );
    SW_EXPECT_EQUAL( policy.makeHash(), defaultHash );
    policy.setFixedFrameDelta( Duration::fromMilliseconds( 500 ) );
    policy.setRealTimeFrameRate( 30 );
    SW_EXPECT_TRUE( policy.getFixedFrameDelta() == Duration::fromMilliseconds( 500 ) );
    SW_EXPECT_EQUAL( policy.getRealTimeFrameRate(), 30 );
    SW_EXPECT_TRUE( policy.makeHash() != defaultHash );

    SW_EXPECT_FALSE( DeterministicRunPolicy{}.shouldSkipLoadingScreenMinimum() );
    SW_EXPECT_FALSE( policy.shouldSkipLoadingScreenMinimum() );
    policy.setSkipLoadingScreenMinimum( true );
    SW_EXPECT_TRUE( policy.shouldSkipLoadingScreenMinimum() );
}

SW_TEST_FILE_END()

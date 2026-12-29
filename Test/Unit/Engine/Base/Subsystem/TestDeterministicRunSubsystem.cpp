// DeterministicRunSubsystemTest — 고정 프레임 시간으로 돌면 엔진 시계가 프레임 수 × 고정 시간으로만 나아간다. nogpu.
#include "pch.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"

SW_TEST_FILE_BEGIN( TestDeterministicRunSubsystem )

using namespace sw;

/** @brief 풀어 주기를 손으로 정하고 받은 보고를 적는 장벽입니다. */
class ManualFrameBarrier final : public IFrameBarrier
{
public:
    Duration _lastReport{};
    int32    _reportCount{ 0 };
    bool     _bRelease{ false };

    void reportFrame( Duration elapsed ) override
    {
        _lastReport = elapsed;
        ++_reportCount;
    }
    bool tryWaitForRelease( Duration /*maxWait*/ ) override { return _bRelease; }
};

SW_TEST_CASE( DeterministicRunSubsystemTest, FixedFrameDeltaAdvancesClockByFrames )
{
    DeterministicRunSubsystem deterministicRun;
    DeterministicRunPolicy    policy       = deterministicRun.getPolicy();
    const IClock* const       pSystemClock = &deterministicRun.getClock(); // 시계를 빌려주지 않은 정책의 운영 시계
    policy.setFixedFrameDelta( Duration::fromSeconds( 1.0 / 60.0 ) );
    deterministicRun.setPolicy( policy );

    SW_EXPECT_TRUE( deterministicRun.advanceFrameClock() );
    const MonotonicNanoseconds start = deterministicRun.getClock().now();
    SW_EXPECT_TRUE( &deterministicRun.getClock() != pSystemClock );

    constexpr int64 kFrameCount = 120;
    for ( int64 frame = 0; frame < kFrameCount; ++frame )
    {
        SW_EXPECT_TRUE( deterministicRun.advanceFrameClock() );
    }
    const int64 frameNanoseconds = policy.getFixedFrameDelta().toNanoseconds();
    SW_EXPECT_EQUAL( kFrameCount * frameNanoseconds, ( deterministicRun.getClock().now() - start ).toNanoseconds() );

    // 고정 시간을 끄면 운영 시계로 돌아간다
    policy = deterministicRun.getPolicy();
    policy.setFixedFrameDelta( Duration::zero() );
    deterministicRun.setPolicy( policy );
    SW_EXPECT_TRUE( deterministicRun.advanceFrameClock() );
    SW_EXPECT_TRUE( &deterministicRun.getClock() == pSystemClock );
}

SW_TEST_CASE( DeterministicRunSubsystemTest, TestClockIsKept )
{
    DeterministicRunSubsystem deterministicRun;
    ManualClock               testClock{ MonotonicMilliseconds{ 5 } };
    DeterministicRunPolicy    policy = deterministicRun.getPolicy();
    policy.setFixedFrameDelta( Duration::fromMilliseconds( 250 ) );
    policy.setClock( testClock );
    deterministicRun.setPolicy( policy );

    SW_EXPECT_TRUE( deterministicRun.advanceFrameClock() );
    SW_EXPECT_TRUE( &deterministicRun.getClock() == &testClock );
    SW_EXPECT_EQUAL( int64( 5 ), deterministicRun.getClock().nowMilliseconds().count() );
}

// 장벽이 있으면 로드 도착도 프레임에 묶인다. 벽시계로 도착하면 전속 실행에서 레벨이 서기 전에 시뮬레이션 시간이 다 지난다.
SW_TEST_CASE( DeterministicRunSubsystemTest, FrameBarrierBindsLoadsToFrames )
{
    ManualFrameBarrier     barrier;
    DeterministicRunPolicy policy;
    SW_EXPECT_FALSE( policy.shouldFinishAssetJobsEachFrame() );
    SW_EXPECT_FALSE( policy.shouldWaitForAnimationClips() );
    policy.setFrameBarrier( &barrier );
    SW_EXPECT_TRUE( policy.shouldFinishAssetJobsEachFrame() );
    SW_EXPECT_TRUE( policy.shouldWaitForAnimationClips() );
    policy.setFrameBarrier( nullptr );
    SW_EXPECT_FALSE( policy.shouldFinishAssetJobsEachFrame() );
}

// 장벽이 풀기 전에는 시계가 서고 보고는 한 번이다. 첫 보고는 참가(0)이고 다음 보고가 앞 프레임의 길이다.
SW_TEST_CASE( DeterministicRunSubsystemTest, FrameBarrierHoldsTheClockUntilReleased )
{
    ManualFrameBarrier        barrier;
    DeterministicRunSubsystem deterministicRun;
    DeterministicRunPolicy    policy = deterministicRun.getPolicy();
    policy.setFrameBarrier( &barrier );
    deterministicRun.setPolicy( policy );
    const Duration step = deterministicRun.getPolicy().getFixedFrameDelta(); // 적지 않아도 벽시계가 아니다
    SW_EXPECT_TRUE( step > Duration::zero() );

    SW_EXPECT_FALSE( deterministicRun.advanceFrameClock() );
    SW_EXPECT_FALSE( deterministicRun.advanceFrameClock() );
    SW_EXPECT_EQUAL( 1, barrier._reportCount );
    SW_EXPECT_TRUE( barrier._lastReport == Duration::zero() );

    barrier._bRelease = true;
    SW_EXPECT_TRUE( deterministicRun.advanceFrameClock() );
    const MonotonicNanoseconds first = deterministicRun.getClock().now();
    SW_EXPECT_TRUE( deterministicRun.advanceFrameClock() );
    SW_EXPECT_EQUAL( 2, barrier._reportCount );
    SW_EXPECT_TRUE( barrier._lastReport == step );
    SW_EXPECT_TRUE( deterministicRun.getClock().now() - first == step );
}

// 만료 · 기한이 읽는 유닉스 시각도 프레임 수로 흐른다. 벽시계로 흐르면 배속 실행에서 프레임은 앞서 가는데 서버의 만료만 실제 속도로 끝난다.
SW_TEST_CASE( DeterministicRunSubsystemTest, UnixTimeFollowsTheFixedStepClock )
{
    constexpr UnixMilliseconds kStart{ 1'700'000'000'000 };
    DeterministicRunSubsystem  deterministicRun;
    DeterministicRunPolicy     policy = deterministicRun.getPolicy();
    policy.setFixedFrameDelta( Duration::fromMilliseconds( 250 ) );
    deterministicRun.setPolicy( policy );
    deterministicRun.startFixedStepClock( kStart );
    SW_EXPECT_TRUE( deterministicRun.getPolicy().nowUnixMilliseconds() == kStart );

    for ( int32 frame = 0; frame < 240; ++frame )
    {
        SW_EXPECT_TRUE( deterministicRun.advanceFrameClock() );
    }
    SW_EXPECT_TRUE( deterministicRun.getPolicy().nowUnixMilliseconds() == kStart + Duration::fromSeconds( 60 ) );

    // 빌려준 시계는 유닉스 시각을 모른다 — 고정 걸음의 시각이 남으면 멈춘 시각을 돌려준다
    ManualClock testClock{ MonotonicMilliseconds{ 5 } };
    policy = deterministicRun.getPolicy();
    policy.setClock( testClock );
    SW_EXPECT_TRUE( policy.nowUnixMilliseconds() > kStart + Duration::fromSeconds( 60 ) );

    // 고정 시간을 끄면 벽시계로 돌아간다
    policy = deterministicRun.getPolicy();
    policy.setFixedFrameDelta( Duration::zero() );
    deterministicRun.setPolicy( policy );
    SW_EXPECT_TRUE( deterministicRun.advanceFrameClock() );
    SW_EXPECT_TRUE( deterministicRun.getPolicy().nowUnixMilliseconds() > kStart + Duration::fromSeconds( 60 ) );
}

// 오래 빌린 시계는 정책이 시계를 바꾼 뒤에도 지금 시계를 읽는다 — 온라인 서버는 첫 프레임 앞에 시계를 빌린다.
SW_TEST_CASE( DeterministicRunSubsystemTest, RunClockFollowsThePolicyClock )
{
    test::ScopedDeterministicRunPolicy policyGuard;
    const IClock&                      runClock = DeterministicRunUtil::getRunClock();
    ManualClock                        testClock{ MonotonicMilliseconds{ 5 } };
    DeterministicRunPolicy             policy = engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>().getPolicy();
    policy.setClock( testClock );
    engine::EngineScopeUtil::getSubsystem<DeterministicRunSubsystem>().setPolicy( policy );
    SW_EXPECT_EQUAL( int64( 5 ), runClock.nowMilliseconds().count() );
    testClock.advance( Duration::fromMilliseconds( 3 ) );
    SW_EXPECT_EQUAL( int64( 8 ), runClock.nowMilliseconds().count() );
}

SW_TEST_FILE_END()

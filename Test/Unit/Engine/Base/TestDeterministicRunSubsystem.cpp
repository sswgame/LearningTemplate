// DeterministicRunSubsystemTest — 고정 프레임 시간으로 돌면 엔진 시계가 프레임 수 × 고정 시간으로만 나아간다. nogpu.
#include "pch.h"

#include "Engine/Base/DeterministicRunSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDeterministicRunSubsystem )

using namespace sw;

SW_TEST_CASE( DeterministicRunSubsystemTest, FixedFrameDeltaAdvancesClockByFrames )
{
    DeterministicRunSubsystem deterministicRun;
    DeterministicRunPolicy    policy = deterministicRun.getPolicy();
    policy.setFixedFrameDelta( Duration::fromSeconds( 1.0 / 60.0 ) );
    deterministicRun.setPolicy( policy );

    deterministicRun.advanceFrameClock();
    const MonotonicNanoseconds start = deterministicRun.getClock().now();
    SW_EXPECT_TRUE( &deterministicRun.getClock() != &SystemMonotonicClock::get() );

    constexpr int64 kFrameCount = 120;
    for ( int64 frame = 0; frame < kFrameCount; ++frame )
    {
        deterministicRun.advanceFrameClock();
    }
    const int64 frameNanoseconds = FrameTimeMode::fromPolicy( policy ).getFixedFrameDelta().toNanoseconds();
    SW_EXPECT_EQUAL( kFrameCount * frameNanoseconds, ( deterministicRun.getClock().now() - start ).toNanoseconds() );

    // 고정 시간을 끄면 운영 시계로 돌아간다
    policy = deterministicRun.getPolicy();
    policy.setFixedFrameDelta( Duration::zero() );
    deterministicRun.setPolicy( policy );
    deterministicRun.advanceFrameClock();
    SW_EXPECT_TRUE( &deterministicRun.getClock() == &SystemMonotonicClock::get() );
}

SW_TEST_CASE( DeterministicRunSubsystemTest, TestClockIsKept )
{
    DeterministicRunSubsystem deterministicRun;
    ManualClock               testClock{ MonotonicMilliseconds{ 5 } };
    DeterministicRunPolicy    policy = deterministicRun.getPolicy();
    policy.setFixedFrameDelta( Duration::fromMilliseconds( 250 ) );
    policy.setClock( testClock );
    deterministicRun.setPolicy( policy );

    deterministicRun.advanceFrameClock();
    SW_EXPECT_TRUE( &deterministicRun.getClock() == &testClock );
    SW_EXPECT_EQUAL( int64( 5 ), deterministicRun.getClock().nowMilliseconds().count() );
}

SW_TEST_FILE_END()

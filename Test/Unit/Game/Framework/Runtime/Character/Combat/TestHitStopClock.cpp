/**
 * @file TestHitStopClock.cpp
 * @brief 히트스톱 시계(`HitStopClock`): 겹치면 긴 쪽, 걸음 소비, 길이 → 걸음 수.
 */
#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/HitStopClock.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHitStopClock )

using namespace sw;

/** @brief [HitStopClockTest] 겹친 멈춤은 긴 쪽이 남고, 남은 걸음만큼만 멈춥니다. */
SW_TEST_CASE( HitStopClockTest, LongerRequestWinsAndFramesRunOut )
{
    HitStopClock clock;
    SW_EXPECT_TRUE( clock.request( 3 ) );
    SW_EXPECT_FALSE( clock.request( 2 ) );
    SW_EXPECT_EQUAL( 3, clock.getRemaining() );
    for ( int32 frame = 0; frame < 3; ++frame )
    {
        SW_EXPECT_TRUE( clock.consumeFrame() );
    }
    SW_EXPECT_FALSE( clock.consumeFrame() );
    SW_EXPECT_FALSE( clock.isActive() );
}

/** @brief [HitStopClockTest] 걸음에 딱 맞는 길이는 반올림 오차로 한 걸음 늘지 않고, 모자란 걸음은 올립니다. */
SW_TEST_CASE( HitStopClockTest, ComputeFramesRoundsPartialStepsUp )
{
    SW_EXPECT_EQUAL( 6, HitStopClock::computeFrames( Duration::fromMilliseconds( 100 ), 1.0f / 60.0f ) );
    SW_EXPECT_EQUAL( 7, HitStopClock::computeFrames( Duration::fromMilliseconds( 110 ), 1.0f / 60.0f ) );
}

SW_TEST_FILE_END()

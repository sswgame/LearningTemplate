// GPU 대기 공통 루프(`RHIFenceWait::run`)의 시한 판정 — 조각 결과를 그대로 넘기는지, 시한을 넘기면 TimedOut 으로 멈추는지. 시계는 `ManualClock` 이라 실제로 기다리지 않는다.
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIFenceWait.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRHIFenceWait )

using namespace sw;

/**
 * @brief [RHIFenceWaitTest] 첫 조각에서 지점을 지나면 Completed 이고 조각은 한 번만 부른다
 */
SW_TEST_CASE( RHIFenceWaitTest, ReachedStopsAtFirstSlice )
{
    const ManualClock   clock{ MonotonicMilliseconds{ 1000 } };
    uint32              sliceCount = 0;
    const RHIWaitResult result     = RHIFenceWait::run( clock, Duration::fromSeconds( 20 ), [&sliceCount]( Duration slice )
    {
        ++sliceCount;
        SW_EXPECT_TRUE( slice == RHIFenceWait::kSlice );
        return RHIFenceWaitStep::Reached;
    } );
    SW_EXPECT_TRUE( result == RHIWaitResult::Completed );
    SW_EXPECT_EQUAL( 1u, sliceCount );
}

/**
 * @brief [RHIFenceWaitTest] 장치 소실 조각은 시한 전이라도 바로 Failed 로 끝난다
 */
SW_TEST_CASE( RHIFenceWaitTest, DeviceLostPassesThrough )
{
    const ManualClock   clock{ MonotonicMilliseconds{ 1000 } };
    uint32              sliceCount = 0;
    const RHIWaitResult result     = RHIFenceWait::run( clock, Duration::fromSeconds( 20 ), [&sliceCount]( Duration slice )
    {
        (void)slice;
        return ++sliceCount < 3 ? RHIFenceWaitStep::Pending : RHIFenceWaitStep::DeviceLost;
    } );
    SW_EXPECT_TRUE( result == RHIWaitResult::Failed );
    SW_EXPECT_EQUAL( 3u, sliceCount );
}

/**
 * @brief [RHIFenceWaitTest] 조각마다 시계가 조각만큼 가면 시한(1.7 초)에서 TimedOut — 조각은 남은 시간을 넘지 않고, 시한 뒤에는 더 부르지 않는다
 */
SW_TEST_CASE( RHIFenceWaitTest, PendingTimesOutAtDeadline )
{
    ManualClock         clock{ MonotonicMilliseconds{ 1000 } };
    const Duration      timeout    = Duration::fromMilliseconds( 1700 );
    uint32              sliceCount = 0;
    Duration            lastSlice{};
    const RHIWaitResult result = RHIFenceWait::run( clock, timeout, [&]( Duration slice )
    {
        ++sliceCount;
        lastSlice = slice;
        clock.advance( slice );
        return RHIFenceWaitStep::Pending;
    } );
    SW_EXPECT_TRUE( result == RHIWaitResult::TimedOut );
    SW_EXPECT_EQUAL( 4u, sliceCount ); // 500 + 500 + 500 + 200 ms
    SW_EXPECT_TRUE( lastSlice == Duration::fromMilliseconds( 200 ) );
}

/**
 * @brief [RHIFenceWaitTest] 시한이 이미 지났어도 한 번은 묻는다 — 끝난 펜스를 시한 초과로 보지 않는다
 */
SW_TEST_CASE( RHIFenceWaitTest, ExpiredDeadlineStillAsksOnce )
{
    const ManualClock   clock{ MonotonicMilliseconds{ 1000 } };
    uint32              sliceCount = 0;
    const RHIWaitResult result     = RHIFenceWait::run( clock, Duration::zero(), [&sliceCount]( Duration slice )
    {
        ++sliceCount;
        return slice == Duration::zero() ? RHIFenceWaitStep::Reached : RHIFenceWaitStep::Pending;
    } );
    SW_EXPECT_TRUE( result == RHIWaitResult::Completed );
    SW_EXPECT_EQUAL( 1u, sliceCount );
}

SW_TEST_FILE_END()

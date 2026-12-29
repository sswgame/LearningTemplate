// BusyTimeAccumulator — 겹친 일의 구간을 한 번만 세는지(합집합), 진행 중인 구간을 지금까지 세는지.
#include "pch.h"

#include "Core/Diagnostics/BusyTimeAccumulator.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBusyTimeAccumulator )

using namespace sw;

/** @brief [BusyTimeAccumulatorTest] 겹친 두 일(0~10, 5~20)과 떨어진 일(30~35)은 20 + 5 를 센다 — 일의 합(30)이 아니다. */
SW_TEST_CASE( BusyTimeAccumulatorTest, OverlappingJobsCountOnce )
{
    BusyTimeAccumulator clock;
    clock.begin( MonotonicNanoseconds{ 0 } );
    clock.begin( MonotonicNanoseconds{ 5 } );
    clock.end( MonotonicNanoseconds{ 10 } );
    SW_EXPECT_EQUAL( int64{ 15 }, clock.getBusy( MonotonicNanoseconds{ 15 } ).toNanoseconds() ); // 아직 하나가 진행 중 — 지금까지 센다
    clock.end( MonotonicNanoseconds{ 20 } );
    SW_EXPECT_EQUAL( int64{ 20 }, clock.getBusy( MonotonicNanoseconds{ 25 } ).toNanoseconds() ); // 쉬는 동안은 늘지 않는다
    clock.begin( MonotonicNanoseconds{ 30 } );
    clock.end( MonotonicNanoseconds{ 35 } );
    SW_EXPECT_EQUAL( int64{ 25 }, clock.getBusy( MonotonicNanoseconds{ 100 } ).toNanoseconds() );
}

SW_TEST_FILE_END()

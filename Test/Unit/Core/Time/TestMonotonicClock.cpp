#include "pch.h"

#include "Core/Concurrency/thread.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/Clock.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/Stopwatch.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"
#endif

namespace sw
{
    /** @struct MonotonicClockTestAccess @brief `MonotonicClock` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MonotonicClockTestAccess
    {
        static constexpr int64 countsToNanoseconds( int64 counts, int64 countsPerSecond ) { return MonotonicClock::countsToNanoseconds( counts, countsPerSecond ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestMonotonicClock )

/**
 * @brief [MonotonicClockTest] 지금 시각은 줄지 않고, 스톱워치 · 기한이 실제로 흐른 시간을 본다
 * @details 엔진의 모든 시간 측정(프로파일러 · 태스크 대기 · 로거 기한)이 이 시계 하나를 쓴다. 카운터 → 나노초 변환이 넘치면
 *          (counter * 1e9 를 그대로 곱하면 며칠 만에 int64 를 넘는다) 시각이 거꾸로 가거나 음수가 된다.
 */
SW_TEST_CASE( MonotonicClockTest, ClockStopwatchAndDeadlineFollowRealTime )
{
    const sw::MonotonicNanoseconds first  = sw::MonotonicClock::now();
    const sw::MonotonicNanoseconds second = sw::MonotonicClock::now();
    SW_EXPECT_TRUE( first.count() > 0 );
    SW_EXPECT_TRUE( second >= first );
    SW_EXPECT_TRUE( sw::MonotonicClock::getCountsPerSecond() > 0 );

    // 아직 지나지 않은 기한은 부하로 선점돼도 지나지 않을 만큼 먼 것으로 본다 — 20 ms 기한을 곧바로 "아직" 이라 단언하면 그 사이 선점이 20 ms 를 넘을 때 진다.
    const sw::Deadline farDeadline = sw::Deadline::after( sw::ClockReference::realTime(), sw::Duration::fromMilliseconds( 600'000 ) );
    SW_EXPECT_FALSE( farDeadline.isExpired() );
    SW_EXPECT_TRUE( farDeadline.getRemaining().toMilliseconds() > 0 && farDeadline.getRemaining().toMilliseconds() <= 600'000 );

    // 지난 쪽은 하한만 본다 — 잠은 적어도 30 ms 이고, 부하는 경과를 늘리기만 한다.
    const sw::Stopwatch stopwatch;
    const sw::Deadline  deadline = sw::Deadline::after( sw::ClockReference::realTime(), sw::Duration::fromMilliseconds( 20 ) );
    sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 30 ) );
    const int64 elapsedMilli = stopwatch.getElapsed().toMilliseconds(); // 밀리초를 먼저 읽는다 — 뒤에 읽은 마이크로초는 그보다 작을 수 없다
    const int64 elapsedMicro = stopwatch.getElapsed().toMicroseconds();
    SW_EXPECT_TRUE( elapsedMilli >= 25 );
    SW_EXPECT_TRUE( elapsedMicro >= elapsedMilli * 1000 );
    SW_EXPECT_TRUE( deadline.isExpired() );
    SW_EXPECT_EQUAL( int64( 0 ), deadline.getRemaining().toMilliseconds() );
}

/**
 * @brief [MonotonicClockTest] 기한은 만들 때 받은 시계로 잰다 — 손으로 미는 시계를 주면 잠들지 않고 지난다
 * @details 게임 시한(엔진 시계 `DeterministicRunSubsystem::getClock`)을 테스트 · 결정적 실행이 고정하는 길이다. 실제 시계를 읽으면 경과가 실행 속도에 달린다.
 */
SW_TEST_CASE( MonotonicClockTest, DeadlineReadsTheClockItWasGiven )
{
    sw::ManualClock    clock{ sw::MonotonicMilliseconds{ 1000 } };
    const sw::Deadline deadline = sw::Deadline::after( clock, sw::Duration::fromMilliseconds( 50 ) );
    SW_EXPECT_FALSE( deadline.isExpired() );
    SW_EXPECT_EQUAL( int64( 50 ), deadline.getRemaining().toMilliseconds() );
    clock.advance( sw::Duration::fromMilliseconds( 49 ) );
    SW_EXPECT_FALSE( deadline.isExpired() );
    SW_EXPECT_EQUAL( int64( 1 ), deadline.getRemaining().toMilliseconds() );
    clock.advance( sw::Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_TRUE( deadline.isExpired() );
    SW_EXPECT_EQUAL( int64( 0 ), deadline.getRemaining().toMilliseconds() );
    SW_EXPECT_EQUAL( int64( 1'500'000'000 ), sw::Duration::fromSeconds( 1.5 ).toNanoseconds() );
}

/**
 * @brief [MonotonicClockTest] 카운터 → 나노초 변환이 오래 가동한 카운터 값에서도 넘치지 않는다
 * @details Windows QPC 는 10 MHz 라 30 일 가동이면 카운터가 2.6e13 이고, 여기에 1e9 를 그대로 곱하면 int64 를 넘는다.
 */
SW_TEST_CASE( MonotonicClockTest, CountConversionDoesNotOverflowAfterLongUptime )
{
    constexpr int64 kQpcFrequency = 10'000'000;
    constexpr int64 kThirtyDays   = 30LL * 24 * 60 * 60;
    SW_EXPECT_EQUAL( kThirtyDays * 1'000'000'000LL, sw::MonotonicClockTestAccess::countsToNanoseconds( kThirtyDays * kQpcFrequency, kQpcFrequency ) );
    SW_EXPECT_EQUAL( kThirtyDays * 1'000'000'000LL + 300, sw::MonotonicClockTestAccess::countsToNanoseconds( kThirtyDays * kQpcFrequency + 3, kQpcFrequency ) );
    // 비정수 비율(예: 3 MHz)도 나머지를 버리지 않는다.
    SW_EXPECT_EQUAL( 1'000'000'333LL, sw::MonotonicClockTestAccess::countsToNanoseconds( 3'000'001, 3'000'000 ) );
    // 이미 나노초인 카운터(Linux)는 그대로다.
    SW_EXPECT_EQUAL( 123LL, sw::MonotonicClockTestAccess::countsToNanoseconds( 123, 1'000'000'000LL ) );
}

/**
 * @brief [MonotonicClockTest] 마감까지 잠자기는 마감 전에 돌아오지 않고, 지난 마감은 바로 돌아온다
 */
SW_TEST_CASE( MonotonicClockTest, SleepUntilDoesNotWakeBeforeTheDeadline )
{
    const sw::MonotonicNanoseconds deadline = sw::MonotonicClock::now() + sw::Duration::fromMilliseconds( 20 );
    sw::MonotonicClock::sleepUntil( deadline );
    SW_EXPECT_TRUE( sw::MonotonicClock::now() >= deadline );
    const sw::MonotonicNanoseconds pastStart = sw::MonotonicClock::now();
    sw::MonotonicClock::sleepUntil( pastStart - sw::Duration::fromMilliseconds( 1 ) );
    // 지난 마감에 잠들지 않았다 — 상한은 멈춤(음수 길이를 큰 수로 읽어 영영 잔다)을 가르는 그물이라 부하의 선점(수십 ms)보다 넉넉히 둔다.
    SW_EXPECT_TRUE( sw::MonotonicClock::now() - pastStart < sw::Duration::fromSeconds( 5 ) );
}

#if defined( SW_PLATFORM_WINDOWS )
/**
 * @brief [MonotonicClockTest] 잠자기에 쓴 스레드별 대기 타이머는 스레드가 끝나면 닫힌다
 * @details 스레드마다 핸들 하나가 남으면 작업 풀 · 일회성 스레드를 띄울수록 프로세스 핸들 수가 는다. 다른 스레드(로거)의 핸들 흔들림을 넘도록 스레드 수를 여유보다 크게 잡는다.
 */
SW_TEST_CASE( MonotonicClockTest, SleepTimerIsClosedWhenTheThreadEnds )
{
    constexpr uint32 kThreadCount = 64;
    constexpr DWORD  kSlack       = 16;
    DWORD            before       = 0;
    SW_REQUIRE_TRUE( GetProcessHandleCount( GetCurrentProcess(), &before ) != FALSE );
    for ( uint32 index = 0; index < kThreadCount; ++index )
    {
        sw::thread sleeper( sw::ThreadTestAccess::getKey(), "TestWorker", []
        {
            sw::MonotonicClock::sleepUntil( sw::MonotonicClock::now() + sw::Duration::fromMicroseconds( 100 ) );
        } );
        sleeper.join();
    }
    DWORD after = 0;
    SW_REQUIRE_TRUE( GetProcessHandleCount( GetCurrentProcess(), &after ) != FALSE );
    SW_EXPECT_TRUE( after < before + kSlack );
}

#endif
SW_TEST_FILE_END()

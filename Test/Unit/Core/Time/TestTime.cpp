#include "pch.h"

#include "Core/Concurrency/thread.h"
#include "Core/Diagnostics/ScopedTimer.h"
#include "Core/Time/CalendarDate.h"
#include "Core/Time/ExponentialBackoff.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/TimePoint.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Diagnostics/ScopedTimerTestAccess.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestTime )

// ------------------------------------------------------------------------------
// 1) Core_Time — 스코프 타이머 · 스톱워치
//    스코프 타이머 · 스톱워치는 측정 도구라 실제 단조 시계로 잰다(경과가 음수가 아니고 읽기가 기준을 옮기지 않는지만 본다).
// ------------------------------------------------------------------------------
/**
 * @brief [TimeTest] 셰이더로 보내는 시간은 주기로 접혀 열 시간 뒤에도 1 ms 차이가 float32 에 남는다(감사 C-12 — 접지 않으면 한 눈금이 3.9 ms)
 * @details 접힌 값은 [0, 주기) 이고 주기를 넘으면 0 부터 다시 센다(Godot `time_rollover_secs` 와 같다). 음수 시간도 같은 범위로 접는다.
 */
SW_TEST_CASE( TimeTest, ShaderTimeFoldKeepsMillisecondsAfterTenHours )
{
    constexpr sw::Duration kRollover = sw::Duration::fromSeconds( 3600 );
    constexpr float64      kTenHours = 10.0 * 3600.0 + 12.25;
    const float32          before    = sw::Duration::fromSeconds( kTenHours ).wrap( kRollover ).toSecondsFloat32();
    const float32          after     = sw::Duration::fromSeconds( kTenHours + 0.001 ).wrap( kRollover ).toSecondsFloat32();
    const float32          unfoldedA = static_cast<float32>( kTenHours );
    const float32          unfoldedB = static_cast<float32>( kTenHours + 0.001 );
    SW_EXPECT_NEAR( 12.25f, before, 1e-3f );
    SW_EXPECT_NEAR( 0.001f, after - before, 3e-4f );
    SW_EXPECT_TRUE_MSG( unfoldedB - unfoldedA == 0.0f || unfoldedB - unfoldedA > 0.002f, "the unfolded float32 must lose the millisecond (the defect this fold removes)" );
    SW_EXPECT_TRUE( ( kRollover + sw::Duration::fromMilliseconds( 500 ) ).wrap( kRollover ) == sw::Duration::fromMilliseconds( 500 ) );
    SW_EXPECT_TRUE( sw::Duration::fromSeconds( -1 ).wrap( kRollover ) == sw::Duration::fromSeconds( 3599 ) );}

// 결함(ScopedTimer): 경과를 읽을 때마다 프레임 타이머의 기준을 옮겨 두 번째 읽기가 0 이었다. 읽기는 const 라 기준을 옮기는 꼴이 컴파일되지 않는다.
static_assert( std::is_invocable_v<decltype( &sw::ScopedTimerTestAccess::getElapsed ), const sw::ScopedTimer&>, "reading a scoped timer must not move its start" );

/**
 * @brief [TimeTest] ScopedTimer — 두 번 읽어도 둘째가 첫째보다 작지 않다(스코프 시작부터의 시간)
 */
SW_TEST_CASE( TimeTest, ScopedTimerReadTwiceKeepsTheStart )
{
    sw::ScopedTimer timer( "TestScopedTimer" );
    sw::ThreadUtil::sleep( sw::Duration::fromMilliseconds( 2 ) );
    const float64 first  = sw::ScopedTimerTestAccess::getElapsed( timer ).toSeconds();
    const float64 second = sw::ScopedTimerTestAccess::getElapsed( timer ).toSeconds();
    SW_EXPECT_TRUE( first > 0.0 );
    SW_EXPECT_TRUE( second >= first );
}

/**
 * @brief [TimeTest] Stopwatch 랩 — 랩은 직전 랩부터의 길이이고 기준을 옮긴다. 경과 읽기는 옮기지 않는다
 */
SW_TEST_CASE( TimeTest, StopwatchLapMovesTheStartAndElapsedDoesNot )
{
    sw::Stopwatch stopwatch;
    sw::ThreadUtil::sleep( sw::Duration::fromMilliseconds( 2 ) );
    const float64 elapsed = stopwatch.getElapsed().toSeconds();
    SW_EXPECT_TRUE( stopwatch.getElapsed().toSeconds() >= elapsed );
    const float64 lap = stopwatch.lap().toSeconds();
    SW_EXPECT_TRUE( lap >= elapsed );
    SW_EXPECT_TRUE( stopwatch.getElapsed().toSeconds() < lap + 1.0 );
}

// ------------------------------------------------------------------------------
// 2) Core_Time — 시각(TimePoint) 산술의 넘침
//    틱 덧셈 · 뺄셈 · 나노초 바꿈은 int64 끝에서 멈춘다. 영구 기한처럼 최댓값을 표지로 쓰는 시각이 길이 비교를 지나치지 않게 한다.
// ------------------------------------------------------------------------------
/**
 * @brief [TimePointTest] 최댓값 기한(영구 정지)에서 지금을 뺀 길이는 가장 긴 길이다. "기한 − 지금 <= 상한" 검사가 영구 기한을 상한 안으로 읽지 않는다
 * @details 음성 대조: 포화 없이 밀리초 차를 나노초로 곱하면 음수로 감긴다(이 형식이 막는 결함). 보통 시각의 차는 그대로다.
 */
SW_TEST_CASE( TimePointTest, FarDeadlineMinusNowSaturatesInsteadOfWrapping )
{
    constexpr int64                kMax = std::numeric_limits<int64>::max();
    constexpr sw::UnixMilliseconds kNow{ 1700000000000 };
    constexpr sw::UnixMilliseconds kFar{ kMax };
    const sw::Duration             maxLength = sw::Duration::fromSeconds( 86400 );

    const uint64 wrapped = static_cast<uint64>( kFar.count() - kNow.count() ) * static_cast<uint64>( sw::constant::time::kNanosecondsPerMillisecond );
    SW_EXPECT_TRUE_MSG( static_cast<int64>( wrapped ) < 0, "the unsaturated product wraps to a negative length (the defect)" );

    SW_EXPECT_EQUAL( kMax, ( kFar - kNow ).toNanoseconds() );
    SW_EXPECT_FALSE( ( kFar - kNow ) <= maxLength );
    SW_EXPECT_EQUAL( std::numeric_limits<int64>::min(), ( kNow - kFar ).toNanoseconds() );
    SW_EXPECT_TRUE( ( kNow + maxLength ) - kNow == maxLength );
    SW_EXPECT_TRUE( kNow - ( kNow + maxLength ) == -maxLength );
}

/**
 * @brief [TimePointTest] 유닉스 시각의 초는 내림이다 - 1970 앞의 음수 밀리초도 아래 초로 간다(0 쪽으로 자르면 -1 ms 가 0 초가 된다)
 */
SW_TEST_CASE( TimePointTest, ToSecondsRoundsDown )
{
    SW_EXPECT_EQUAL( int64{ 1 }, sw::UnixMilliseconds{ 1999 }.toSeconds() );
    SW_EXPECT_EQUAL( int64{ 0 }, sw::UnixMilliseconds{ 0 }.toSeconds() );
    SW_EXPECT_EQUAL( int64{ -1 }, sw::UnixMilliseconds{ -1 }.toSeconds() );
    SW_EXPECT_EQUAL( int64{ -1 }, sw::UnixMilliseconds{ -1000 }.toSeconds() );
    SW_EXPECT_EQUAL( int64{ -2 }, sw::UnixMilliseconds{ -1001 }.toSeconds() );
}

/**
 * @brief [TimePointTest] 시각에 길이를 더하고 빼도 int64 틱 끝을 넘지 않는다. 끝 안의 덧셈은 그대로다
 */
SW_TEST_CASE( TimePointTest, AddingADurationSaturatesAtTheTickLimits )
{
    constexpr int64                kMax = std::numeric_limits<int64>::max();
    constexpr int64                kMin = std::numeric_limits<int64>::min();
    constexpr sw::UnixMilliseconds kFar{ kMax };
    const sw::Duration             second = sw::Duration::fromSeconds( 1 );

    SW_EXPECT_TRUE( kFar + second == kFar );
    SW_EXPECT_TRUE( sw::UnixMilliseconds{ kMin } - second == sw::UnixMilliseconds{ kMin } );
    sw::UnixMilliseconds moved{ kMax - 10 };
    moved += second;
    SW_EXPECT_TRUE( moved == kFar );
    SW_EXPECT_TRUE( sw::UnixMilliseconds{ kMax - 1000 } + second == kFar ); // 끝에 꼭 닿는 덧셈은 포화가 아니라 정확한 값이다
    SW_EXPECT_TRUE( sw::UnixMilliseconds{ 5000 } - second == sw::UnixMilliseconds{ 4000 } );
}

/**
 * @brief [TimePointTest] 나노초 틱 시각은 곱셈이 없어도 틱끼리의 뺄셈이 넘칠 수 있다. 그때도 끝 길이다
 */
SW_TEST_CASE( TimePointTest, NanosecondTickDifferenceSaturates )
{
    constexpr int64 kMax = std::numeric_limits<int64>::max();
    constexpr int64 kMin = std::numeric_limits<int64>::min();
    SW_EXPECT_EQUAL( kMax, ( sw::MonotonicNanoseconds{ kMax } - sw::MonotonicNanoseconds{ -1 } ).toNanoseconds() );
    SW_EXPECT_EQUAL( kMin, ( sw::MonotonicNanoseconds{ kMin } - sw::MonotonicNanoseconds{ 1 } ).toNanoseconds() );
    SW_EXPECT_EQUAL( kMax - 5, ( sw::MonotonicNanoseconds{ kMax } - sw::MonotonicNanoseconds{ 5 } ).toNanoseconds() );
}

/**
 * @brief [TimePointTest] 기간 판정은 시작 틱을 포함하고 끝 틱을 뺀다. 끝이 기준점(0)이면 끝이 열려 있다
 */
SW_TEST_CASE( TimePointTest, PeriodIncludesItsStartAndExcludesItsEnd )
{
    constexpr sw::UnixMilliseconds kStart{ 1000 };
    constexpr sw::UnixMilliseconds kEnd{ 2000 };
    SW_EXPECT_FALSE( sw::UnixMilliseconds{ 999 }.isWithinPeriod( kStart, kEnd ) );
    SW_EXPECT_TRUE( kStart.isWithinPeriod( kStart, kEnd ) );
    SW_EXPECT_TRUE( sw::UnixMilliseconds{ 1999 }.isWithinPeriod( kStart, kEnd ) );
    SW_EXPECT_FALSE( kEnd.isWithinPeriod( kStart, kEnd ) );

    constexpr sw::UnixMilliseconds kOpenEnd{};
    SW_EXPECT_TRUE( sw::UnixMilliseconds{ std::numeric_limits<int64>::max() }.isWithinPeriod( kStart, kOpenEnd ) );
    SW_EXPECT_FALSE( sw::UnixMilliseconds{ 999 }.isWithinPeriod( kStart, kOpenEnd ) );
}

SW_TEST_CASE( ExponentialBackoffTest, FirstRetryIsImmediateThenDoublesUpToTheCap )
{
    sw::ExponentialBackoff backoff( sw::Duration::fromMilliseconds( 100 ), 7u );
    const auto             expectWithin = [&backoff]( int64 lowMs, int64 highMs )
    {
        const sw::Duration delay = backoff.takeDelay( sw::Duration::fromMilliseconds( 350 ) );
        SW_EXPECT_TRUE( sw::Duration::fromMilliseconds( lowMs ) <= delay && delay <= sw::Duration::fromMilliseconds( highMs ) );
    };
    expectWithin( 0, 100 ); // 첫 실패는 [0, 첫 지연]
    SW_EXPECT_EQUAL( int64( 100 ), backoff.getNextDelay().toMilliseconds() );
    expectWithin( 50, 100 ); // 그다음은 [지연/2, 지연]
    expectWithin( 100, 200 );
    expectWithin( 175, 350 ); // 상한
    expectWithin( 175, 350 );
    backoff.reset();
    expectWithin( 0, 100 ); // 성공 뒤에는 처음부터
}

/**
 * @brief [ExponentialBackoffTest] 씨앗이 다른 두 클라이언트는 같은 실패 순서에서 다른 시각에 다시 시도한다(감사 C-11 — 한꺼번에 몰리지 않는다)
 */
SW_TEST_CASE( ExponentialBackoffTest, DifferentSeedsSpreadTheRetries )
{
    sw::ExponentialBackoff first( sw::Duration::fromSeconds( 1 ), 1u );
    sw::ExponentialBackoff second( sw::Duration::fromSeconds( 1 ), 2u );
    constexpr sw::Duration kMaxDelay      = sw::Duration::fromSeconds( 30 );
    int32                  differentCount = 0;
    for ( int32 failure = 0; failure < 6; ++failure )
    {
        differentCount += first.takeDelay( kMaxDelay ) != second.takeDelay( kMaxDelay ) ? 1 : 0;
    }
    SW_EXPECT_TRUE( differentCount >= 5 );
}

/**
 * @brief [ExponentialBackoffTest] 씨앗을 운영체제 난수로 정한 두 백오프도 지터 수열이 다르다(프로세스마다 다른 위상으로 다시 시도한다)
 */
SW_TEST_CASE( ExponentialBackoffTest, RandomSeedsSpreadTheRetries )
{
    sw::ExponentialBackoff first          = sw::ExponentialBackoff::createWithRandomSeed( sw::Duration::fromSeconds( 1 ) );
    sw::ExponentialBackoff second         = sw::ExponentialBackoff::createWithRandomSeed( sw::Duration::fromSeconds( 1 ) );
    constexpr sw::Duration kMaxDelay      = sw::Duration::fromSeconds( 30 );
    int32                  differentCount = 0;
    for ( int32 failure = 0; failure < 6; ++failure )
    {
        differentCount += first.takeDelay( kMaxDelay ) != second.takeDelay( kMaxDelay ) ? 1 : 0;
    }
    SW_EXPECT_TRUE( differentCount >= 5 );
}

/**
 * @brief [ExponentialBackoffTest] 첫 지연이 상한보다 커도 돌려주는 대기와 다음 대기가 상한을 넘지 않는다(감사 V — 둘째 실패가 [첫 지연 / 2, 첫 지연] 을 냈다)
 * @details 상한이 호출 사이에 줄어도 지난번에 늘린 값을 이번 상한으로 자른다.
 */
SW_TEST_CASE( ExponentialBackoffTest, FirstDelayAboveTheCapIsCut )
{
    constexpr sw::Duration kMaxDelay = sw::Duration::fromMilliseconds( 100 );
    sw::ExponentialBackoff backoff( sw::Duration::fromSeconds( 5 ), 7u );
    for ( int32 failure = 0; failure < 6; ++failure )
    {
        const sw::Duration delay = backoff.takeDelay( kMaxDelay );
        SW_EXPECT_TRUE( sw::Duration::zero() <= delay && delay <= kMaxDelay );
        SW_EXPECT_TRUE( backoff.getNextDelay() == kMaxDelay );
    }

    constexpr sw::Duration kSmallerDelay = sw::Duration::fromMilliseconds( 10 );
    const sw::Duration     delay         = backoff.takeDelay( kSmallerDelay );
    SW_EXPECT_TRUE( kSmallerDelay / 2 <= delay && delay <= kSmallerDelay );
    SW_EXPECT_TRUE( backoff.getNextDelay() == kSmallerDelay );
}

/** @brief [CalendarDateTest] 유닉스 일 수와 날짜가 서로 되돌아온다(윤년 · 1970 앞 · 400 년 주기 경계) — 그 달에 없는 날은 isValid 가 거른다 */
SW_TEST_CASE( CalendarDateTest, UnixDaysRoundTrip )
{
    SW_EXPECT_EQUAL( int64( 0 ), ( sw::CalendarDate{ 1970, 1, 1 }.toUnixDays() ) );
    SW_EXPECT_EQUAL( int64( -1 ), ( sw::CalendarDate{ 1969, 12, 31 }.toUnixDays() ) );
    SW_EXPECT_EQUAL( int64( 11016 ), ( sw::CalendarDate{ 2000, 2, 29 }.toUnixDays() ) );
    for ( int64 days = -719468 - 400; days < int64{ 146097 } * 2; days += 37 )
    {
        const sw::CalendarDate date = sw::CalendarDate::fromUnixDays( days );
        SW_REQUIRE_EQUAL( days, date.toUnixDays() );
        SW_REQUIRE_TRUE( date.isValid() );
    }
    SW_EXPECT_TRUE( ( sw::CalendarDate{ 2024, 2, 29 }.isValid() ) );
    SW_EXPECT_FALSE( ( sw::CalendarDate{ 2023, 2, 29 }.isValid() ) );
    SW_EXPECT_FALSE( ( sw::CalendarDate{ 1900, 2, 29 }.isValid() ) );
    SW_EXPECT_FALSE( ( sw::CalendarDate{ 2024, 13, 1 }.isValid() ) );
    SW_EXPECT_FALSE( ( sw::CalendarDate{ 2024, 4, 31 }.isValid() ) );
}

SW_TEST_FILE_END()

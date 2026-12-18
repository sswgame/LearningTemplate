#include "pch.h"

#include "Core/Base/Duration.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestDuration )

// 단위 생성 · 변환은 컴파일 때 맞는지 본다(정수 하나라 실행 비용이 없어야 한다).
static_assert( sw::Duration::fromMilliseconds( 3 ).toNanoseconds() == 3'000'000, "milliseconds" );
static_assert( sw::Duration::fromMicroseconds( 7 ).toNanoseconds() == 7'000, "microseconds" );
static_assert( sw::Duration::fromSeconds( 2 ) == sw::Duration::fromMilliseconds( 2000 ), "integer seconds are exact" );
static_assert( sw::Duration::fromSeconds( 0.3 ).toNanoseconds() == 300'000'000, "fractional seconds round to the nearest nanosecond" );
static_assert( sw::Duration::fromMilliseconds( 0.5 ).toNanoseconds() == 500'000, "a fractional millisecond is not truncated to zero" );
static_assert( sw::Duration::fromMilliseconds( 1999 ).toMilliseconds() == 1999 && sw::Duration::fromMilliseconds( 1999 ).toSeconds() == 1.999, "conversions" );
static_assert( sw::Duration::fromMilliseconds( 1500 ).toSecondsFloat32() == 1.5f, "float32 seconds" );
static_assert( sw::Duration::fromMilliseconds( 5 ) - sw::Duration::fromMilliseconds( 7 ) < sw::Duration::zero(), "a duration is signed" );
// 콘솔 변수처럼 범위를 보지 않은 실수도 미정의 변환 없이 끝값으로 묶인다(1e30 초는 int64 나노초를 넘는다).
static_assert( sw::Duration::fromSeconds( int64( 9'000'000'000 ) ) < sw::Duration::fromSeconds( 1.0e30f ), "a huge positive float saturates" );
static_assert( sw::Duration::fromSeconds( -1.0e30 ) < sw::Duration::fromSeconds( int64( -9'000'000'000 ) ), "a huge negative float saturates" );
// OS 대기 밀리초: 1 ms 아래는 올림, 0 이하는 0, int32 위는 int32 최대(그냥 바꾸면 2^31 ms 위가 음수 — poll 의 "시한 없음").
static_assert( sw::Duration::fromMilliseconds( -5 ).toWaitMilliseconds() == 0 && sw::Duration::zero().toWaitMilliseconds() == 0, "non-positive waits are zero" );
static_assert( sw::Duration::fromNanoseconds( 1 ).toWaitMilliseconds() == 1, "a sub-millisecond wait rounds up" );
static_assert( sw::Duration::fromMilliseconds( 1234 ).toWaitMilliseconds() == 1234, "whole milliseconds stay" );
static_assert( sw::Duration::fromNanoseconds( 1'234'000'001 ).toWaitMilliseconds() == 1235, "a remainder rounds up" );
static_assert( sw::Duration::fromMilliseconds( int64{ 1 } << 31 ).toWaitMilliseconds() == std::numeric_limits<int32>::max(), "clamped to int32" );
static_assert( sw::Duration::fromNanoseconds( std::numeric_limits<int64>::max() ).toWaitMilliseconds() == std::numeric_limits<int32>::max(), "the longest duration is clamped" );

/**
 * @brief [DurationTest] NaN 실수로 만든 길이는 0 이다(상수식은 NaN 연산을 컴파일러마다 다르게 받아 실행 때 본다)
 */
SW_TEST_CASE( DurationTest, NaNSecondsMakeZero )
{
    SW_EXPECT_TRUE( sw::Duration::fromSeconds( std::numeric_limits<float64>::quiet_NaN() ) == sw::Duration::zero() );
    SW_EXPECT_TRUE( sw::Duration::fromMilliseconds( std::numeric_limits<float32>::quiet_NaN() ) == sw::Duration::zero() );
}
/**
 * @brief [DurationTest] 칸 단위로 쓴 수를 다시 읽으면 같은 길이다(Config 를 저장하고 다시 읽는 왕복)
 */
SW_TEST_CASE( DurationTest, KeyUnitWriteReadsBackTheSameDuration )
{
    const sw::Duration written = sw::Duration::fromMilliseconds( 1500 );
    SW_EXPECT_EQUAL( 1500.0, written.toKeyUnit( sw::constant::time::kNanosecondsPerMillisecond ) );
    const float64 number = written.toKeyUnit( sw::constant::time::kNanosecondsPerSecond );
    SW_EXPECT_EQUAL( 1.5, number );
    sw::Duration read;
    SW_REQUIRE_TRUE( sw::Duration::fromKeyUnit( number, sw::constant::time::kNanosecondsPerSecond, read ) );
    SW_EXPECT_TRUE( read == written );
}
/**
 * @brief [DurationTest] 바깥 글의 숫자는 부르는 쪽이 준 단위로 읽고, 단위가 없거나(0) 값이 범위 밖이면 거절한다(단위를 짐작하지 않는다)
 */
SW_TEST_CASE( DurationTest, FromKeyUnitReadsTheGivenUnitAndRejectsTheRest )
{
    sw::Duration duration;
    SW_REQUIRE_TRUE( sw::Duration::fromKeyUnit( 16.7, sw::constant::time::kNanosecondsPerMillisecond, duration ) );
    SW_EXPECT_EQUAL( int64( 16'700'000 ), duration.toNanoseconds() );
    SW_REQUIRE_TRUE( sw::Duration::fromKeyUnit( 2000.0, sw::constant::time::kNanosecondsPerMicrosecond, duration ) );
    SW_EXPECT_EQUAL( int64( 2 ), duration.toMilliseconds() );
    SW_REQUIRE_TRUE( sw::Duration::fromKeyUnit( 0.1, sw::constant::time::kNanosecondsPerSecond, duration ) );
    SW_EXPECT_EQUAL( int64( 100'000'000 ), duration.toNanoseconds() );
    SW_REQUIRE_TRUE( sw::Duration::fromKeyUnit( 5.0, 1, duration ) );
    SW_EXPECT_EQUAL( int64( 5 ), duration.toNanoseconds() );

    const sw::Duration before = duration;
    SW_EXPECT_FALSE( sw::Duration::fromKeyUnit( 5.0, 0, duration ) );
    SW_EXPECT_FALSE( sw::Duration::fromKeyUnit( 1.0e12, sw::constant::time::kNanosecondsPerSecond, duration ) );
    SW_EXPECT_FALSE( sw::Duration::fromKeyUnit( std::numeric_limits<float64>::quiet_NaN(), sw::constant::time::kNanosecondsPerSecond, duration ) );
    SW_EXPECT_TRUE( duration == before );
}
/**
 * @brief [DurationTest] 바깥 정수는 int64 나노초에 담기는 끝까지만 받는다. 넘치는 초 · 밀리초와 그 음수는 값이 감기지 않고 거절된다
 */
SW_TEST_CASE( DurationTest, KeyUnitIntegerRejectsNanosecondOverflow )
{
    constexpr int64 kMaxNanoseconds  = std::numeric_limits<int64>::max();
    constexpr int64 kSecond          = sw::constant::time::kNanosecondsPerSecond;
    constexpr int64 kMillisecond     = sw::constant::time::kNanosecondsPerMillisecond;
    constexpr int64 kMaxSeconds      = kMaxNanoseconds / kSecond;
    constexpr int64 kMaxMilliseconds = kMaxNanoseconds / kMillisecond;
    sw::Duration    duration;
    SW_REQUIRE_TRUE( sw::Duration::fromKeyUnit( kMaxSeconds, kSecond, duration ) );
    SW_EXPECT_TRUE( duration == sw::Duration::fromSeconds( kMaxSeconds ) );
    SW_REQUIRE_TRUE( sw::Duration::fromKeyUnit( -kMaxSeconds, kSecond, duration ) );
    SW_EXPECT_TRUE( duration == sw::Duration::fromSeconds( -kMaxSeconds ) );
    SW_REQUIRE_TRUE( sw::Duration::fromKeyUnit( kMaxMilliseconds, kMillisecond, duration ) );
    SW_REQUIRE_TRUE( sw::Duration::fromKeyUnit( kMaxNanoseconds, 1, duration ) );
    SW_EXPECT_EQUAL( kMaxNanoseconds, duration.toNanoseconds() );

    const sw::Duration before = duration;
    SW_EXPECT_FALSE( sw::Duration::fromKeyUnit( kMaxSeconds + 1, kSecond, duration ) );
    SW_EXPECT_FALSE( sw::Duration::fromKeyUnit( -kMaxSeconds - 1, kSecond, duration ) );
    SW_EXPECT_FALSE( sw::Duration::fromKeyUnit( kMaxMilliseconds + 1, kMillisecond, duration ) );
    SW_EXPECT_FALSE( sw::Duration::fromKeyUnit( std::numeric_limits<uint64>::max(), kSecond, duration ) );
    SW_EXPECT_FALSE( sw::Duration::fromKeyUnit( int64( 1 ), 0, duration ) );
    SW_EXPECT_TRUE( duration == before );
}

SW_TEST_FILE_END()

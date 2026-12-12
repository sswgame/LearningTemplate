#include "pch.h"

#include "Core/Base/Duration.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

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

/**
 * @brief [DurationTest] NaN 실수로 만든 길이는 0 이다(상수식은 NaN 연산을 컴파일러마다 다르게 받아 실행 때 본다)
 */
SW_TEST_CASE( DurationTest, NaNSecondsMakeZero )
{
    SW_EXPECT_TRUE( sw::Duration::fromSeconds( std::numeric_limits<float64>::quiet_NaN() ) == sw::Duration::zero() );
    SW_EXPECT_TRUE( sw::Duration::fromMilliseconds( std::numeric_limits<float32>::quiet_NaN() ) == sw::Duration::zero() );
}
/**
 * @brief [DurationTest] 키 단위로 쓴 수를 다시 읽으면 같은 길이다(Config 를 저장하고 다시 읽는 왕복)
 */
SW_TEST_CASE( DurationTest, KeyUnitWriteReadsBackTheSameDuration )
{
    const sw::Duration written = sw::Duration::fromMilliseconds( 1500 );
    SW_EXPECT_EQUAL( 1500.0, written.toKeyUnit( sw::Duration::findKeyUnitNanoseconds( "_requestTimeoutMs" ) ) );
    const float64 number = written.toKeyUnit( sw::Duration::findKeyUnitNanoseconds( "_fixedFrameDeltaSeconds" ) );
    SW_EXPECT_EQUAL( 1.5, number );
    sw::Duration read;
    SW_REQUIRE_TRUE( sw::Duration::parseKeyUnit( "_fixedFrameDeltaSeconds", number, read ) );
    SW_EXPECT_TRUE( read == written );
    SW_EXPECT_EQUAL( int64( 0 ), sw::Duration::findKeyUnitNanoseconds( "_timeout" ) );
}
/**
 * @brief [DurationTest] 바깥 글의 숫자는 키 이름의 단위 접미로 읽고, 접미가 없거나 값이 범위 밖이면 거절한다(단위를 짐작하지 않는다)
 */
SW_TEST_CASE( DurationTest, ParseUnitSuffixedReadsTheKeyUnitAndRejectsTheRest )
{
    sw::Duration duration;
    SW_REQUIRE_TRUE( sw::Duration::parseKeyUnit( "_reopenFirstDelayMs", 1000.0, duration ) );
    SW_EXPECT_TRUE( duration == sw::Duration::fromSeconds( 1 ) );
    SW_REQUIRE_TRUE( sw::Duration::parseKeyUnit( "_budgetMs", 16.7, duration ) );
    SW_EXPECT_EQUAL( int64( 16'700'000 ), duration.toNanoseconds() );
    SW_REQUIRE_TRUE( sw::Duration::parseKeyUnit( "_quietMilliseconds", 200.0, duration ) );
    SW_EXPECT_EQUAL( int64( 200 ), duration.toMilliseconds() );
    SW_REQUIRE_TRUE( sw::Duration::parseKeyUnit( "_psoBuildBudgetMicroseconds", 2000.0, duration ) );
    SW_EXPECT_EQUAL( int64( 2 ), duration.toMilliseconds() );
    SW_REQUIRE_TRUE( sw::Duration::parseKeyUnit( "_maxQueueDelaySeconds", 0.1, duration ) );
    SW_EXPECT_EQUAL( int64( 100'000'000 ), duration.toNanoseconds() );
    SW_REQUIRE_TRUE( sw::Duration::parseKeyUnit( "_frameNs", 5.0, duration ) );
    SW_EXPECT_EQUAL( int64( 5 ), duration.toNanoseconds() );

    const sw::Duration before = duration;
    SW_EXPECT_FALSE( sw::Duration::parseKeyUnit( "_timeout", 5.0, duration ) );
    SW_EXPECT_FALSE( sw::Duration::parseKeyUnit( "Seconds", 5.0, duration ) ); // 접미뿐인 키는 이름이 없다
    SW_EXPECT_FALSE( sw::Duration::parseKeyUnit( "_waitSeconds", 1.0e12, duration ) );
    SW_EXPECT_FALSE( sw::Duration::parseKeyUnit( "_waitSeconds", std::numeric_limits<float64>::quiet_NaN(), duration ) );
    SW_EXPECT_TRUE( duration == before );
}
/**
 * @brief [DurationTest] 바깥 정수는 int64 나노초에 담기는 끝까지만 받는다. 넘치는 초 · 밀리초와 그 음수는 값이 감기지 않고 거절된다
 */
SW_TEST_CASE( DurationTest, KeyUnitIntegerRejectsNanosecondOverflow )
{
    constexpr int64 kMaxNanoseconds  = std::numeric_limits<int64>::max();
    constexpr int64 kMaxSeconds      = kMaxNanoseconds / sw::constant::time::kNanosecondsPerSecond;
    constexpr int64 kMaxMilliseconds = kMaxNanoseconds / sw::constant::time::kNanosecondsPerMillisecond;
    sw::Duration    duration;
    SW_REQUIRE_TRUE( sw::Duration::parseKeyUnit( "_waitSeconds", kMaxSeconds, duration ) );
    SW_EXPECT_TRUE( duration == sw::Duration::fromSeconds( kMaxSeconds ) );
    SW_REQUIRE_TRUE( sw::Duration::parseKeyUnit( "_waitSeconds", -kMaxSeconds, duration ) );
    SW_EXPECT_TRUE( duration == sw::Duration::fromSeconds( -kMaxSeconds ) );
    SW_REQUIRE_TRUE( sw::Duration::parseKeyUnit( "timeoutMs", kMaxMilliseconds, duration ) );
    SW_REQUIRE_TRUE( sw::Duration::parseKeyUnit( "_frameNs", kMaxNanoseconds, duration ) );
    SW_EXPECT_EQUAL( kMaxNanoseconds, duration.toNanoseconds() );

    const sw::Duration before = duration;
    SW_EXPECT_FALSE( sw::Duration::parseKeyUnit( "_waitSeconds", kMaxSeconds + 1, duration ) );
    SW_EXPECT_FALSE( sw::Duration::parseKeyUnit( "_waitSeconds", -kMaxSeconds - 1, duration ) );
    SW_EXPECT_FALSE( sw::Duration::parseKeyUnit( "timeoutMs", kMaxMilliseconds + 1, duration ) );
    SW_EXPECT_FALSE( sw::Duration::parseKeyUnit( "_waitSeconds", std::numeric_limits<uint64>::max(), duration ) );
    SW_EXPECT_FALSE( sw::Duration::fromKeyUnit( int64( 1 ), 0, duration ) );
    SW_EXPECT_TRUE( duration == before );
}

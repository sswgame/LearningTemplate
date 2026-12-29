#include "pch.h"

#include "Core/Algorithm/ExponentialBackoff.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestExponentialBackoff )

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

SW_TEST_FILE_END()

// TokenBucket — 처음에는 가득 차 있고 간격마다 하나씩 용량까지만 찬다. 기준보다 앞선 시각은 채우지 않고, 기다릴 길이만큼 지나면 바로 쓸 수 있고,
// 용량보다 큰 요청은 받지 못한다. 시각은 손으로 넣는다(시계를 읽지 않는다). nogpu.
#include "pch.h"

#include "Foundation/Network/TokenBucket.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct TokenBucketTestAccess @brief `TokenBucket` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TokenBucketTestAccess
    {
        static int32 getCapacity( const TokenBucket& self ) { return self._capacity; }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestTokenBucket )

using namespace sw;

namespace
{
    constexpr MonotonicNanoseconds kStart{ 5000000000 };
    constexpr Duration             kInterval = Duration::fromMilliseconds( 100 );
} // namespace

/**
 * @brief [TokenBucketTest] 처음에는 가득 차 있고, 비운 뒤에는 간격마다 하나씩 용량까지만 찬다
 */
SW_TEST_CASE( TokenBucketTest, StartsFullAndRefillsOnePerIntervalUpToCapacity )
{
    TokenBucket bucket;
    bucket.initialize( 3, kInterval, kStart );
    SW_EXPECT_TRUE( bucket.isFull( kStart ) );
    SW_EXPECT_TRUE( bucket.tryConsume( kStart, 3 ) );
    SW_EXPECT_FALSE( bucket.tryConsume( kStart ) );
    SW_EXPECT_FALSE( bucket.isFull( kStart ) );

    SW_EXPECT_EQUAL( 0, bucket.computeTokenCount( kStart + kInterval - Duration::fromNanoseconds( 1 ) ) );
    SW_EXPECT_EQUAL( 1, bucket.computeTokenCount( kStart + kInterval ) );
    SW_EXPECT_EQUAL( 3, bucket.computeTokenCount( kStart + kInterval * 50 ) ); // 오래 지나도 용량까지만
    SW_EXPECT_TRUE( bucket.tryConsume( kStart + kInterval * 50, 3 ) );
    SW_EXPECT_FALSE( bucket.tryConsume( kStart + kInterval * 50 ) );

    TokenBucket clamped; // 0 이하 용량 · 간격은 1 개 · 1 ns 로 올린다
    clamped.initialize( 0, Duration::zero(), kStart );
    SW_EXPECT_EQUAL( 1, TokenBucketTestAccess::getCapacity( clamped ) );
    SW_EXPECT_TRUE( clamped.tryConsume( kStart ) );
    SW_EXPECT_FALSE( clamped.tryConsume( kStart ) );
    SW_EXPECT_TRUE( clamped.tryConsume( kStart + Duration::fromNanoseconds( 1 ) ) );
}

/**
 * @brief [TokenBucketTest] 간격에 못 미친 조각 시간은 버리지 않고 다음 채우기로 넘긴다
 */
SW_TEST_CASE( TokenBucketTest, LeftoverFractionCarriesToTheNextRefill )
{
    TokenBucket bucket;
    bucket.initialize( 2, kInterval, kStart );
    SW_EXPECT_TRUE( bucket.tryConsume( kStart, 2 ) );
    SW_EXPECT_TRUE( bucket.tryConsume( kStart + Duration::fromMilliseconds( 150 ) ) ); // 하나 찼고 50 ms 가 남았다
    SW_EXPECT_FALSE( bucket.tryConsume( kStart + Duration::fromMilliseconds( 199 ) ) );
    SW_EXPECT_TRUE( bucket.tryConsume( kStart + Duration::fromMilliseconds( 200 ) ) );
}

/**
 * @brief [TokenBucketTest] 기준보다 앞선 시각을 줘도 더 차지 않는다(감사 U — 기준을 따라 내려 같은 구간을 다음 호출이 한 번 더 채웠다)
 */
SW_TEST_CASE( TokenBucketTest, EarlierTimestampDoesNotRefillTheSameSpanTwice )
{
    TokenBucket bucket;
    bucket.initialize( 10, kInterval, kStart );
    const MonotonicNanoseconds later = kStart + kInterval * 5;
    SW_EXPECT_TRUE( bucket.tryConsume( later, 10 ) );

    SW_EXPECT_FALSE( bucket.tryConsume( kStart ) );          // 먼저 잰 시각이 늦게 왔다
    SW_EXPECT_EQUAL( 0, bucket.computeTokenCount( later ) ); // 기준이 내려갔다면 여기서 5 개가 다시 찬다
    SW_EXPECT_FALSE( bucket.tryConsume( later ) );
    SW_EXPECT_TRUE( bucket.tryConsume( later + kInterval ) ); // 기준에서 한 간격 뒤에 하나
    SW_EXPECT_FALSE( bucket.tryConsume( later + kInterval ) );
}

/**
 * @brief [TokenBucketTest] 기다릴 길이는 요청이 들어맞는 첫 시각까지다 — 1 ns 전에는 모자라고 그 시각에는 바로 꺼낸다
 */
SW_TEST_CASE( TokenBucketTest, WaitEndsExactlyWhenTheRequestFits )
{
    TokenBucket bucket;
    bucket.initialize( 4, kInterval, kStart );
    SW_EXPECT_TRUE( bucket.computeWait( kStart, 4 ) == Duration::zero() );
    SW_EXPECT_TRUE( bucket.tryConsume( kStart, 4 ) );

    const MonotonicNanoseconds now  = kStart + Duration::fromMilliseconds( 130 ); // 하나 찼고 30 ms 가 지났다
    const optional<Duration>   wait = bucket.computeWait( now, 3 );
    SW_REQUIRE_TRUE( wait.has_value() );
    SW_EXPECT_TRUE( *wait == Duration::fromMilliseconds( 170 ) );
    SW_EXPECT_EQUAL( 2, bucket.computeTokenCount( now + *wait - Duration::fromNanoseconds( 1 ) ) );
    SW_EXPECT_TRUE( bucket.tryConsume( now + *wait, 3 ) );

    // 기준(+300 ms)보다 앞선 시각에서 물으면 기준까지의 길이도 기다린다: 다음 토큰은 +400 ms 에 찬다
    const optional<Duration> early = bucket.computeWait( kStart + Duration::fromMilliseconds( 250 ) );
    SW_REQUIRE_TRUE( early.has_value() );
    SW_EXPECT_TRUE( *early == Duration::fromMilliseconds( 150 ) );
}

/**
 * @brief [TokenBucketTest] 용량보다 큰 요청은 아무리 기다려도 들어맞지 않는다 — 꺼내기는 늘 거절이고 기다릴 길이는 비어 있다(감사 U — 유한한 길이를 답했다)
 */
SW_TEST_CASE( TokenBucketTest, RequestAboveCapacityCanNeverBeServed )
{
    TokenBucket bucket;
    bucket.initialize( 2, kInterval, kStart );
    SW_EXPECT_FALSE( bucket.tryConsume( kStart, 3 ) );
    SW_EXPECT_FALSE( bucket.computeWait( kStart, 3 ).has_value() );
    SW_EXPECT_FALSE( bucket.tryConsume( kStart + kInterval * 1000, 3 ) );
    SW_EXPECT_TRUE( bucket.computeWait( kStart, 2 ) == Duration::zero() );
    SW_EXPECT_TRUE( bucket.tryConsume( kStart, 2 ) ); // 거절한 요청은 토큰을 꺼내지 않았다
}

SW_TEST_FILE_END()

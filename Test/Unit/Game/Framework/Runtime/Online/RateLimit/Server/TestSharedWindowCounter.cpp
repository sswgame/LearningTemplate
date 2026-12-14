#include "pch.h"

#include "Core/Time/IClock.h"

#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/CacheStoreTestAccess.h"

SW_TEST_FILE_BEGIN( TestSharedWindowCounter )

// SharedWindowCounterTest — 서버 사이 고정 창 카운터(메모리 캐시): 상한까지 받고 넘으면 OverLimit, 창은 첫 셈에서 열려 TTL 뒤 1 부터 다시 세고,
// 캐시 데이터를 나눈 두 서버가 한 셈을 쓰며, 저장소가 세지 못하면 Unavailable(거절), 내린 뒤에는 완료를 부르지 않는다. 버킷 값의 창 변환은
// 어느 구간에서도 버킷보다 많이 받지 않는다. 시계는 손으로 민다(nogpu).

namespace
{
    constexpr sw::Duration          kWindow = sw::Duration::fromSeconds( 60 );
    constexpr sw::SharedWindowLimit kLimit  = sw::SharedWindowLimit::fromWindow( 3, kWindow );
    constexpr sw::Duration          kTick   = sw::Duration::fromMilliseconds( 1 );

    /** @brief 서버들이 나누는 캐시 데이터입니다. 시각은 1000 ms 에서 시작합니다. */
    struct WindowCache
    {
        sw::ManualClock         _clock;
        sw::MemoryCacheDatabase _database;

        WindowCache()
            : _clock{ sw::MonotonicMilliseconds{ 1000 } }
            , _database{ _clock }
        {
        }
    };

    /** @brief 서버 하나의 몫(캐시 앞 · 라우터 · 카운터)입니다. 데이터는 빌려 쓴다. */
    struct WindowServer
    {
        sw::MemoryCacheStore    _store;
        sw::CacheStoreRouter    _router;
        sw::SharedWindowCounter _counter;

        explicit WindowServer( WindowCache& cache )
            : _store{ &cache._database }
            , _router{}
            , _counter{}
        {
            _router.initialize( _store );
            _counter.initialize( _router );
        }

        ~WindowServer()
        {
            _counter.shutdown();
            _router.shutdown();
        }

        /** @brief @p key 를 하나 세고 판정을 돌려줍니다. 메모리 앞은 맡길 때 실행하므로 poll 한 번이면 답이 온다. */
        sw::SharedWindowReply record( sw::string_view key, const sw::SharedWindowLimit& limit = kLimit )
        {
            sw::SharedWindowReply result;
            int32                   completionCount = 0;
            _counter.record( key, limit, [&result, &completionCount]( const sw::SharedWindowReply& windowReply )
            {
                result = windowReply;
                ++completionCount;
            } );
            (void)_router.poll();
            SW_EXPECT_EQUAL( 1, completionCount );
            return result;
        }

        sw::SharedWindowResult count( sw::string_view key ) { return record( key )._result; }
    };
} // namespace

/** @brief [SharedWindowCounterTest] 한도 도달: 상한까지는 Allowed, 그 뒤는 창 안에서 계속 OverLimit(kRateLimited, 기다릴 시간은 창 길이)이다. 키가 다르면 셈도 따로다 */
SW_TEST_CASE( SharedWindowCounterTest, CountsUpToLimitThenOverLimit )
{
    WindowCache  cache;
    WindowServer server{ cache };
    for ( int32 attempt = 0; attempt < kLimit._limit; ++attempt )
    {
        SW_EXPECT_TRUE( server.count( "rate/a" ) == sw::SharedWindowResult::Allowed );
    }
    const sw::SharedWindowReply over = server.record( "rate/a" );
    SW_EXPECT_TRUE( over._result == sw::SharedWindowResult::OverLimit );
    SW_EXPECT_FALSE( over.isAllowed() );
    SW_EXPECT_EQUAL( sw::OnlineError::kRateLimited, over.getError() );
    SW_EXPECT_TRUE( over._retryAfter == kWindow );
    SW_EXPECT_TRUE( server.count( "rate/a" ) == sw::SharedWindowResult::OverLimit );
    SW_EXPECT_TRUE( server.count( "rate/b" ) == sw::SharedWindowResult::Allowed );
}

/** @brief [SharedWindowCounterTest] 창 경계 · TTL 뒤 초기화: 창은 첫 셈에서 열리고 넘은 요청이 늘리지 못한다. 창 길이가 지나면 1 부터 다시 세고, 새 창도 제 첫 셈에서 열린다 */
SW_TEST_CASE( SharedWindowCounterTest, WindowOpensAtFirstCountAndResetsAfterTTL )
{
    WindowCache  cache;
    WindowServer server{ cache };
    for ( int32 attempt = 0; attempt < kLimit._limit; ++attempt )
    {
        SW_EXPECT_TRUE( server.count( "rate/a" ) == sw::SharedWindowResult::Allowed );
    }
    cache._clock.advance( kWindow - kTick );
    SW_EXPECT_TRUE( server.count( "rate/a" ) == sw::SharedWindowResult::OverLimit ); // 창 끝 1 ms 전. 이 셈이 창을 다시 열지 않는다
    cache._clock.advance( kTick );
    SW_EXPECT_TRUE( server.count( "rate/a" ) == sw::SharedWindowResult::Allowed ); // 창이 닫혀 1 부터 다시 센다
    for ( int32 attempt = 1; attempt < kLimit._limit; ++attempt )
    {
        SW_EXPECT_TRUE( server.count( "rate/a" ) == sw::SharedWindowResult::Allowed );
    }
    SW_EXPECT_TRUE( server.count( "rate/a" ) == sw::SharedWindowResult::OverLimit );

    cache._clock.advance( kWindow - kTick );
    SW_EXPECT_TRUE( server.count( "rate/a" ) == sw::SharedWindowResult::OverLimit ); // 둘째 창은 그 창의 첫 셈부터 잰다
    cache._clock.advance( kTick );
    SW_EXPECT_TRUE( server.count( "rate/a" ) == sw::SharedWindowResult::Allowed );
}

/** @brief [SharedWindowCounterTest] 캐시 데이터를 나눈 두 서버는 한 셈을 쓴다 — 서버마다 상한을 따로 받지 못한다 */
SW_TEST_CASE( SharedWindowCounterTest, ServersShareOneCount )
{
    WindowCache  cache;
    WindowServer first{ cache };
    WindowServer second{ cache };
    SW_EXPECT_TRUE( first.count( "rate/a" ) == sw::SharedWindowResult::Allowed );
    SW_EXPECT_TRUE( first.count( "rate/a" ) == sw::SharedWindowResult::Allowed );
    SW_EXPECT_TRUE( second.count( "rate/a" ) == sw::SharedWindowResult::Allowed ); // 셋째 — 둘째 서버의 첫 요청이다
    SW_EXPECT_TRUE( second.count( "rate/a" ) == sw::SharedWindowResult::OverLimit );
    SW_EXPECT_TRUE( first.count( "rate/a" ) == sw::SharedWindowResult::OverLimit );
}

/** @brief [SharedWindowCounterTest] 저장소 오류: 라우터를 받지 않은 카운터, 정수가 아닌 값이 든 키(Invalid), 내려간 캐시(Unavailable)는 거절(Unavailable, kUnavailable)이다 — 허용으로 답하지 않는다 */
SW_TEST_CASE( SharedWindowCounterTest, StoreFailureIsRejected )
{
    sw::SharedWindowCounter loose;
    sw::SharedWindowReply looseResult;
    looseResult._result = sw::SharedWindowResult::Allowed;
    int32 looseCount    = 0;
    loose.record( "rate/a", kLimit, [&looseResult, &looseCount]( const sw::SharedWindowReply& windowReply )
    {
        looseResult = windowReply;
        ++looseCount;
    } );
    SW_EXPECT_EQUAL( 1, looseCount ); // 맡기지 못하면 그 자리에서 끝낸다
    SW_EXPECT_TRUE( looseResult._result == sw::SharedWindowResult::Unavailable );
    SW_EXPECT_FALSE( looseResult.isAllowed() );
    SW_EXPECT_EQUAL( sw::OnlineError::kUnavailable, looseResult.getError() );

    WindowCache  cache;
    WindowServer server{ cache };
    server._router.submit( sw::CacheRequest::makeSet( "rate/text", sw::CacheStoreTestAccess::makeTextValue( "12a" ), sw::Duration::zero() ) );
    SW_EXPECT_TRUE( server.count( "rate/text" ) == sw::SharedWindowResult::Unavailable );

    SW_EXPECT_TRUE( server.count( "rate/a" ) == sw::SharedWindowResult::Allowed );
    server._store.shutdown();
    const sw::SharedWindowReply down = server.record( "rate/a" );
    SW_EXPECT_TRUE( down._result == sw::SharedWindowResult::Unavailable );
    SW_EXPECT_FALSE( down.isAllowed() );
}

/** @brief [SharedWindowCounterTest] 내린 카운터는 기다리던 완료를 부르지 않고, 그 뒤의 요청은 Unavailable 로 바로 끝낸다 */
SW_TEST_CASE( SharedWindowCounterTest, ShutdownDropsWaitingCompletion )
{
    WindowCache  cache;
    WindowServer server{ cache };
    int32        completionCount = 0;
    server._counter.record( "rate/a", kLimit, [&completionCount]( const sw::SharedWindowReply& /*windowReply*/ )
    { ++completionCount; } );
    SW_EXPECT_EQUAL( 1, server._counter.getPendingCount() );
    server._counter.shutdown();
    SW_EXPECT_EQUAL( 0, server._counter.getPendingCount() );
    (void)server._router.poll();
    SW_EXPECT_EQUAL( 0, completionCount );

    sw::SharedWindowResult result = sw::SharedWindowResult::Allowed;
    server._counter.record( "rate/a", kLimit, [&result, &completionCount]( const sw::SharedWindowReply& windowReply )
    {
        result = windowReply._result;
        ++completionCount;
    } );
    SW_EXPECT_EQUAL( 1, completionCount );
    SW_EXPECT_TRUE( result == sw::SharedWindowResult::Unavailable );
}

/**
 * @brief [SharedWindowCounterTest] 버킷 변환: (C, R) 은 상한 ⌊C/2⌋ · 창 ⌊C/2⌋·R 이다. 창 경계에 몰아 보내도(창 끝 1 ms 전 + 다음 창 처음) 지나가는 수가
 *        버킷의 버스트 C 를 넘지 않는다. C 가 2 보다 작으면 쓸 수 없는 한도다
 */
SW_TEST_CASE( SharedWindowCounterTest, BucketLimitIsNotLooserThanBucket )
{
    constexpr int32                 kBurst  = 5;
    constexpr sw::Duration          kRefill = sw::Duration::fromSeconds( 12 );
    constexpr sw::SharedWindowLimit limit   = sw::SharedWindowLimit::fromBucket( kBurst, kRefill );
    static_assert( limit._limit == 2, "⌊5/2⌋" );
    static_assert( limit._window == kRefill * 2, "창은 상한만큼의 보충 시간이다" );
    static_assert( sw::SharedWindowLimit::fromBucket( 1, kRefill ).isValid() == false, "버스트 1 은 고정 창으로 옮기면 상한이 0 이다" );
    static_assert( sw::SharedWindowLimit::fromBucket( 2, kRefill ).isValid(), "버스트 2 는 상한 1 이다" );

    WindowCache  cache;
    WindowServer server{ cache };
    int32        passedCount = 0;
    passedCount += server.record( "rate/burst", limit ).isAllowed() ? 1 : 0; // 창을 연다
    cache._clock.advance( limit._window - kTick );
    for ( int32 attempt = 0; attempt < kBurst; ++attempt )
    {
        passedCount += server.record( "rate/burst", limit ).isAllowed() ? 1 : 0;
    }
    cache._clock.advance( kTick );
    for ( int32 attempt = 0; attempt < kBurst; ++attempt )
    {
        passedCount += server.record( "rate/burst", limit ).isAllowed() ? 1 : 0;
    }
    // 창 길이 + 1 ms 구간이다. 버킷은 C + ⌊T/R⌋ = 5 + 2 까지 받는다
    SW_EXPECT_TRUE( passedCount <= kBurst + 2 );
    SW_EXPECT_EQUAL( 2 * limit._limit, passedCount );
}

SW_TEST_FILE_END()

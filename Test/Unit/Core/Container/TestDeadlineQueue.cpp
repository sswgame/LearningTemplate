// DeadlineQueue — 기한이 된 열쇠만 이른 차례로 나오는지, 다시 적기 · 지우기가 옛 기한을 남기지 않는지, 묶음 상한, 벽시계가 되돌아간 호출.
#include "pch.h"

#include "Core/Container/DeadlineQueue.h"
#include "Core/Container/vector.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDeadlineQueue )

using namespace sw;

namespace
{
    constexpr UnixMilliseconds kStart{ 1'700'000'000'000 };
    constexpr Duration         kWait = Duration::fromSeconds( 30 );

    vector<uint64> takeDueKeys( DeadlineQueue<uint64>& queue, UnixMilliseconds now, size_t maxCount = DeadlineQueue<uint64>::kNoLimit )
    {
        vector<uint64> dueList;
        queue.takeDue( now, dueList, maxCount );
        return dueList;
    }
} // namespace

/**
 * @brief [DeadlineQueueTest] 기한 전에는 아무것도 나오지 않고, 기한이 된 열쇠만 이른 차례로 한 번 나온다. 기한이 같으면 먼저 적은 열쇠가 먼저다
 * @details 변이: 힙 비교를 뒤집으면 차례가 바뀌고, `<=` 를 `<` 로 바꾸면 기한과 같은 시각에 나오지 않아 진다.
 */
SW_TEST_CASE( DeadlineQueueTest, DueKeysComeOutEarliestFirst )
{
    DeadlineQueue<uint64> queue;
    queue.set( 1, kStart, Duration::fromSeconds( 30 ) );
    queue.set( 2, kStart, Duration::fromSeconds( 10 ) );
    queue.set( 3, kStart, Duration::fromSeconds( 20 ) );
    queue.set( 4, kStart, Duration::fromSeconds( 20 ) );
    SW_EXPECT_EQUAL( size_t( 4 ), queue.size() );
    SW_EXPECT_TRUE( takeDueKeys( queue, kStart + Duration::fromSeconds( 10 ) - Duration::fromMilliseconds( 1 ) ).empty() );

    const vector<uint64> dueList = takeDueKeys( queue, kStart + Duration::fromSeconds( 20 ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), dueList.size() );
    SW_EXPECT_EQUAL( uint64( 2 ), dueList[0] );
    SW_EXPECT_EQUAL( uint64( 3 ), dueList[1] );
    SW_EXPECT_EQUAL( uint64( 4 ), dueList[2] );
    SW_EXPECT_FALSE( queue.contains( 2 ) );
    SW_EXPECT_TRUE( queue.contains( 1 ) );

    SW_EXPECT_TRUE( takeDueKeys( queue, kStart + Duration::fromSeconds( 29 ) ).empty() ); // 꺼낸 열쇠는 다시 나오지 않는다
    SW_EXPECT_EQUAL( size_t( 1 ), takeDueKeys( queue, kStart + Duration::fromSeconds( 30 ) ).size() );
    SW_EXPECT_TRUE( queue.empty() );
}

/**
 * @brief [DeadlineQueueTest] 다시 적은 열쇠는 새 기한에만 나오고(늦추든 당기든), 지운 열쇠는 나오지 않는다. 같은 열쇠를 여러 번 고쳐 적어도 한 번만 나온다
 * @details 변이: 꺼낼 때 순번을 견주지 않으면 옛 기한에 나오고, 옛 줄을 걷어 낸 뒤 힙을 다시 짓지 않으면 차례가 틀린다.
 */
SW_TEST_CASE( DeadlineQueueTest, ResetAndEraseLeaveNoOldDeadline )
{
    DeadlineQueue<uint64> queue;
    queue.set( 1, kStart, Duration::fromSeconds( 10 ) );
    queue.set( 1, kStart, Duration::fromSeconds( 25 ) ); // 늦췄다
    queue.set( 2, kStart, Duration::fromSeconds( 25 ) );
    queue.set( 2, kStart, Duration::fromSeconds( 5 ) ); // 당겼다
    queue.set( 3, kStart, Duration::fromSeconds( 1 ) );
    queue.erase( 3 );
    queue.erase( 9 ); // 없는 열쇠
    SW_EXPECT_EQUAL( size_t( 2 ), queue.size() );

    vector<uint64> dueList = takeDueKeys( queue, kStart + Duration::fromSeconds( 10 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), dueList.size() );
    SW_EXPECT_EQUAL( uint64( 2 ), dueList[0] );

    for ( int32 round = 0; round < 200; ++round ) // 옛 줄이 산 줄의 두 배를 넘겨 걷어 내기가 돈다
    {
        queue.set( 4, kStart, Duration::fromSeconds( 100 + round ) );
        queue.set( 5, kStart, Duration::fromSeconds( 500 - round ) );
    }
    queue.set( 4, kStart, Duration::fromSeconds( 20 ) );
    dueList = takeDueKeys( queue, kStart + Duration::fromSeconds( 400 ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), dueList.size() );
    SW_EXPECT_EQUAL( uint64( 4 ), dueList[0] );
    SW_EXPECT_EQUAL( uint64( 1 ), dueList[1] );
    SW_EXPECT_EQUAL( uint64( 5 ), dueList[2] ); // 마지막에 적은 기한은 301 초다
    SW_EXPECT_TRUE( queue.empty() );
}

/** @brief [DeadlineQueueTest] 묶음 상한까지만 꺼내고 남은 것은 다음 호출에 이른 차례로 이어 나온다 */
SW_TEST_CASE( DeadlineQueueTest, TakeStopsAtTheBatchLimit )
{
    DeadlineQueue<uint64> queue;
    for ( int32 key = 1; key <= 5; ++key )
    {
        queue.set( static_cast<uint64>( key ), kStart, Duration::fromSeconds( 10 - key ) ); // 열쇠 5 가 가장 이르다
    }
    const UnixMilliseconds now       = kStart + Duration::fromSeconds( 60 );
    const vector<uint64>   firstList = takeDueKeys( queue, now, 2 );
    SW_REQUIRE_EQUAL( size_t( 2 ), firstList.size() );
    SW_EXPECT_EQUAL( uint64( 5 ), firstList[0] );
    SW_EXPECT_EQUAL( uint64( 4 ), firstList[1] );
    SW_EXPECT_EQUAL( size_t( 3 ), queue.size() );
    SW_EXPECT_TRUE( takeDueKeys( queue, now, 0 ).empty() );
    const vector<uint64> rests = takeDueKeys( queue, now );
    SW_REQUIRE_EQUAL( size_t( 3 ), rests.size() );
    SW_EXPECT_EQUAL( uint64( 3 ), rests[0] );
    SW_EXPECT_EQUAL( uint64( 1 ), rests[2] );
}

/**
 * @brief [DeadlineQueueTest] 벽시계가 되돌아가면 자기 대기보다 멀리 남은 기한은 그 대기만큼만 더 기다리고, 대기 안에 있는 기한은 그대로다
 * @details 변이: 되돌아간 호출에서 기한을 당기지 않으면 열쇠 1 이 되돌린 60 초만큼 더 서서 마지막 단언이 진다.
 */
SW_TEST_CASE( DeadlineQueueTest, ClockSteppingBackDoesNotStallDeadlines )
{
    DeadlineQueue<uint64> queue;
    queue.set( 1, kStart, kWait );
    SW_EXPECT_TRUE( takeDueKeys( queue, kStart + Duration::fromSeconds( 1 ) ).empty() );

    const UnixMilliseconds stepped = kStart - Duration::fromSeconds( 60 );
    queue.set( 2, stepped, Duration::fromSeconds( 10 ) ); // 되돌아간 시계로 적었다
    SW_EXPECT_TRUE( takeDueKeys( queue, stepped ).empty() ); // 일찍 끝내지는 않는다
    const vector<uint64> nearList = takeDueKeys( queue, stepped + Duration::fromSeconds( 10 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), nearList.size() );
    SW_EXPECT_EQUAL( uint64( 2 ), nearList[0] );
    SW_EXPECT_TRUE( takeDueKeys( queue, stepped + kWait - Duration::fromMilliseconds( 1 ) ).empty() );
    const vector<uint64> lastList = takeDueKeys( queue, stepped + kWait );
    SW_REQUIRE_EQUAL( size_t( 1 ), lastList.size() );
    SW_EXPECT_EQUAL( uint64( 1 ), lastList[0] );
}

/**
 * @brief [DeadlineQueueTest] 되돌아간 시계는 줄마다 적은 대기로 당긴다 — 대기가 긴 줄을 짧은 줄의 대기로 자르지 않고, 다른 쪽이 정한 기한(`setDeadline`)은 그대로 둔다
 * @details 변이: 모든 줄을 한 길이로 당기면(옛 `maxWait`) 열쇠 2 가 30 초에 나오고, `setDeadline` 줄도 당기면 열쇠 3 이 일찍 나와 진다.
 */
SW_TEST_CASE( DeadlineQueueTest, ClockStepBackKeepsEachLinesOwnWait )
{
    DeadlineQueue<uint64> queue;
    queue.set( 1, kStart, kWait );
    queue.set( 2, kStart, Duration::fromSeconds( 300 ) );
    queue.setDeadline( 3, kStart + Duration::fromSeconds( 5 ) );
    SW_EXPECT_TRUE( takeDueKeys( queue, kStart + Duration::fromSeconds( 1 ) ).empty() );

    const UnixMilliseconds stepped = kStart - Duration::fromSeconds( 1000 );
    SW_EXPECT_TRUE( takeDueKeys( queue, stepped ).empty() );
    const vector<uint64> shortList = takeDueKeys( queue, stepped + kWait );
    SW_REQUIRE_EQUAL( size_t( 1 ), shortList.size() );
    SW_EXPECT_EQUAL( uint64( 1 ), shortList[0] );
    SW_EXPECT_TRUE( takeDueKeys( queue, stepped + Duration::fromSeconds( 299 ) ).empty() );
    const vector<uint64> longList = takeDueKeys( queue, stepped + Duration::fromSeconds( 300 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), longList.size() );
    SW_EXPECT_EQUAL( uint64( 2 ), longList[0] );

    queue.set( 4, kStart, kWait ); // 되돌아가기 전에 맡긴 일의 늦은 답이 옛 시각으로 적었다
    SW_EXPECT_TRUE( takeDueKeys( queue, stepped + Duration::fromSeconds( 301 ) ).empty() );
    SW_EXPECT_EQUAL( size_t( 1 ), takeDueKeys( queue, stepped + Duration::fromSeconds( 301 ) + kWait ).size() );

    SW_EXPECT_TRUE( takeDueKeys( queue, kStart + Duration::fromSeconds( 4 ) ).empty() );
    SW_EXPECT_EQUAL( size_t( 1 ), takeDueKeys( queue, kStart + Duration::fromSeconds( 5 ) ).size() );
}

/** @brief [DeadlineQueueTest] 내려가는 주인은 기한 전의 열쇠도 모두 꺼내 비운다 */
SW_TEST_CASE( DeadlineQueueTest, TakeAllEmptiesTheQueue )
{
    DeadlineQueue<uint64> queue;
    queue.set( 1, kStart, Duration::fromSeconds( 10 ) );
    queue.set( 2, kStart, Duration::fromSeconds( 20 ) );
    queue.set( 2, kStart, Duration::fromSeconds( 30 ) );
    vector<uint64> keys;
    queue.takeAll( keys );
    SW_EXPECT_EQUAL( size_t( 2 ), keys.size() );
    SW_EXPECT_TRUE( queue.empty() );
    SW_EXPECT_TRUE( takeDueKeys( queue, kStart + Duration::fromSeconds( 60 ) ).empty() );
}

SW_TEST_FILE_END()

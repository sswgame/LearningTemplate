#include "pch.h"

#include "Core/Concurrency/Queue/LockedSwapQueue.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLockedSwapQueue )

using namespace sw;

/**
 * @brief [LockedSwapQueueTest] 같은 대상의 갱신은 처음 자리에서 마지막 값으로 바뀌고, 가져가면 큐가 빈다
 */
SW_TEST_CASE( LockedSwapQueueTest, PushOrAssignKeepsTheLastValuePerKey )
{
    LockedSwapQueue<pair<uint32, uint32>> queue;
    const auto pushOrAssign = [&queue]( uint32 key, uint32 value )
    { queue.pushOrAssign( { key, value }, [key]( const pair<uint32, uint32>& pending ) { return pending.first == key; } ); };
    pushOrAssign( 1u, 10u );
    pushOrAssign( 2u, 20u );
    pushOrAssign( 1u, 11u );

    vector<pair<uint32, uint32>> takenList;
    SW_EXPECT_TRUE( queue.takeAll( takenList ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, takenList.size() );
    SW_EXPECT_EQUAL( 1u, takenList[0].first );
    SW_EXPECT_EQUAL( 11u, takenList[0].second );
    SW_EXPECT_EQUAL( 20u, takenList[1].second );
    SW_EXPECT_TRUE( queue.isEmpty() );
}

/**
 * @brief [LockedSwapQueueTest] 지난 묶음을 비우지 않은 목록으로 다시 가져가도 지난 항목이 큐로 들어가 다음에 또 나오지 않는다
 */
SW_TEST_CASE( LockedSwapQueueTest, TakeAllDropsThePreviousBatchInsteadOfRequeueingIt )
{
    LockedSwapQueue<uint32> queue;
    vector<uint32>          takenList;
    queue.push( 1u );
    SW_REQUIRE_TRUE( queue.takeAll( takenList ) );

    queue.push( 2u );
    SW_REQUIRE_TRUE( queue.takeAll( takenList ) ); // 1 이 남은 채 가져간다
    SW_REQUIRE_EQUAL( size_t{ 1 }, takenList.size() );
    SW_EXPECT_EQUAL( 2u, takenList[0] );

    SW_EXPECT_FALSE( queue.takeAll( takenList ) ); // 1 · 2 어느 것도 다시 나오지 않는다
    SW_EXPECT_TRUE( takenList.empty() );
}

SW_TEST_CASE( LockedSwapQueueTest, TakeAllReturnsInOrderAndEmptiesTheQueue )
{
    LockedSwapQueue<int32> queue;
    vector<int32>          takenList;
    SW_EXPECT_TRUE( queue.isEmpty() );
    SW_EXPECT_FALSE( queue.takeAll( takenList ) );

    queue.push( 1 );
    const int32 two = 2;
    queue.push( two );
    queue.pushRange( { 3, 4 } );
    SW_EXPECT_FALSE( queue.isEmpty() );
    SW_REQUIRE_TRUE( queue.takeAll( takenList ) );
    SW_REQUIRE_EQUAL( size_t{ 4 }, takenList.size() );
    SW_EXPECT_EQUAL( 1, takenList[0] );
    SW_EXPECT_EQUAL( 4, takenList[3] );
    SW_EXPECT_TRUE( queue.isEmpty() );
}

// 가져간 저장소를 비워 다시 넘기면 번갈아 돌아 다시 할당하지 않는다.
SW_TEST_CASE( LockedSwapQueueTest, DrainedStorageIsReused )
{
    LockedSwapQueue<int32> queue;
    queue.reserve( 16 );
    vector<int32> takenList;
    queue.push( 1 );
    SW_REQUIRE_TRUE( queue.takeAll( takenList ) );
    const size_t capacity = takenList.capacity();
    SW_EXPECT_TRUE( capacity >= 16u );
    takenList.clear();
    queue.push( 2 );
    SW_REQUIRE_TRUE( queue.takeAll( takenList ) );
    takenList.clear();
    queue.push( 3 );
    SW_REQUIRE_TRUE( queue.takeAll( takenList ) );
    SW_EXPECT_EQUAL( capacity, takenList.capacity() );
}

SW_TEST_CASE( LockedSwapQueueTest, ClearDropsWhatIsPending )
{
    LockedSwapQueue<int32> queue;
    queue.push( 1 );
    queue.clear();
    SW_EXPECT_TRUE( queue.isEmpty() );
}

// 믿을 수 없는 쪽(네트워크)이 쌓는 큐는 용량에서 멈추고, 가져간 뒤에는 다시 받는다. 쌓인 대상의 갱신은 용량을 쓰지 않는다.
SW_TEST_CASE( BoundedLockedSwapQueueTest, PushStopsAtTheCapacity )
{
    BoundedLockedSwapQueue<int32> queue{ 2 };
    SW_EXPECT_EQUAL( size_t{ 2 }, queue.getCapacity() );
    SW_EXPECT_TRUE( queue.push( 1 ) );
    const int32 two = 2;
    SW_EXPECT_TRUE( queue.push( two ) );
    SW_EXPECT_FALSE( queue.push( 3 ) );
    SW_EXPECT_TRUE( queue.pushOrAssign( 20, []( int32 pending )
    { return pending == 2; } ) );
    SW_EXPECT_FALSE( queue.pushOrAssign( 5, []( int32 pending )
    { return pending == 5; } ) );
    vector<int32> takenList;
    SW_REQUIRE_TRUE( queue.takeAll( takenList ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, takenList.size() );
    SW_EXPECT_EQUAL( 20, takenList[1] );
    SW_EXPECT_TRUE( queue.push( 4 ) );
}

SW_TEST_FILE_END()

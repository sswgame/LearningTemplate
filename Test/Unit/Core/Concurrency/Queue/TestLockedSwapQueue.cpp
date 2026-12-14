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

    vector<pair<uint32, uint32>> listTaken;
    SW_EXPECT_TRUE( queue.takeAll( listTaken ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, listTaken.size() );
    SW_EXPECT_EQUAL( 1u, listTaken[0].first );
    SW_EXPECT_EQUAL( 11u, listTaken[0].second );
    SW_EXPECT_EQUAL( 20u, listTaken[1].second );
    SW_EXPECT_TRUE( queue.isEmpty() );
}

/**
 * @brief [LockedSwapQueueTest] 지난 묶음을 비우지 않은 목록으로 다시 가져가도 지난 항목이 큐로 들어가 다음에 또 나오지 않는다
 */
SW_TEST_CASE( LockedSwapQueueTest, TakeAllDropsThePreviousBatchInsteadOfRequeueingIt )
{
    LockedSwapQueue<uint32> queue;
    vector<uint32>          listTaken;
    queue.push( 1u );
    SW_REQUIRE_TRUE( queue.takeAll( listTaken ) );

    queue.push( 2u );
    SW_REQUIRE_TRUE( queue.takeAll( listTaken ) ); // 1 이 남은 채 가져간다
    SW_REQUIRE_EQUAL( size_t{ 1 }, listTaken.size() );
    SW_EXPECT_EQUAL( 2u, listTaken[0] );

    SW_EXPECT_FALSE( queue.takeAll( listTaken ) ); // 1 · 2 어느 것도 다시 나오지 않는다
    SW_EXPECT_TRUE( listTaken.empty() );
}

SW_TEST_FILE_END()

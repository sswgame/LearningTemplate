#include "pch.h"

#include "Core/Concurrency/Queue/LockedSwapQueue.h"

#include "Framework/TestCaseRegistration.h"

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

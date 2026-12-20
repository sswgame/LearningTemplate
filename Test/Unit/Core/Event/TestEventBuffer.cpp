#include "pch.h"

#include "Core/Event/EventBuffer.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEventBuffer )

using namespace sw;

/**
 * @brief [EventBufferTest] 알림 버퍼는 빈 목록에 저장소를 맞바꿔 넘기고(복사 없음 — 두 버퍼가 번갈아 돈다), 찬 목록에는 뒤에 붙인다
 */
SW_TEST_CASE( EventBufferTest, SwapsIntoAnEmptyListAndAppendsToAFullOne )
{
    EventBuffer<int32> buffer;
    vector<int32>      listEvent;
    listEvent.reserve( 8 );
    const int32* pReceiving = listEvent.data();
    buffer.push( 1 );
    buffer.push( 2 );
    buffer.getLast() = 3; // 쌓은 뒤 칸을 고친다
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), buffer.getCount() );
    const int32* pPending = buffer.getPending().data();

    // 빈 목록 — 맞바꾼다. 받는 쪽은 쌓던 저장소를, 쌓는 쪽은 받는 쪽이 쓰던(비운) 저장소를 갖는다.
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), buffer.moveAllTo( listEvent ) ); // 넘긴 개수를 돌려준다(받는 목록 크기가 아니다)
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listEvent.size() );
    SW_EXPECT_EQUAL( 1, listEvent[0] );
    SW_EXPECT_EQUAL( 3, listEvent[1] );
    SW_EXPECT_TRUE( listEvent.data() == pPending );
    SW_EXPECT_TRUE( buffer.isEmpty() );
    buffer.push( 4 );
    SW_EXPECT_TRUE( buffer.getPending().data() == pReceiving );

    // 찬 목록 — 뒤에 붙이고 비운다(여러 곳의 알림을 한 목록에 모으는 쪽).
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), buffer.moveAllTo( listEvent ) ); // 붙인 것만 센다(받는 목록에 있던 둘은 빼고)
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listEvent.size() );
    SW_EXPECT_EQUAL( 4, listEvent[2] );
    SW_EXPECT_TRUE( buffer.isEmpty() );

    buffer.push( 5 );
    buffer.clear();
    vector<int32> listOther;
    SW_EXPECT_EQUAL( static_cast<size_t>( 0 ), buffer.moveAllTo( listOther ) );
    SW_EXPECT_TRUE( listOther.empty() );
}

/**
 * @brief [EventBufferTest] 찬 목록에 붙일 때 알림을 복사하지 않고 옮긴다(이동만 되는 알림도 넘어간다)
 */
SW_TEST_CASE( EventBufferTest, AppendsToAFullListByMoving )
{
    EventBuffer<unique_ptr<int32>> buffer;
    vector<unique_ptr<int32>>      listEvent;
    listEvent.push_back( make_unique<int32>( 1 ) );
    buffer.push( make_unique<int32>( 2 ) );
    buffer.moveAllTo( listEvent );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listEvent.size() );
    SW_EXPECT_EQUAL( 2, *listEvent[1] );
    SW_EXPECT_TRUE( buffer.isEmpty() );
}

/**
 * @brief [EventBufferTest] 꺼내기 표를 쥔 쪽만 꺼내고, 복사본은 표 없는 새 큐이며, 표를 놓으면 다음 표가 받는다
 */
SW_TEST_CASE( EventBufferTest, LeaseHolderDrainsAndCopiesCarryNoLease )
{
    EventBuffer<int32> buffer;
    ConsumerLease      first;
    ConsumerLease      second;
    SW_REQUIRE_TRUE( buffer.claim( first ) );
    SW_EXPECT_TRUE( buffer.claim( first ) ); // 이미 쥔 표는 다시 받아도 true

    buffer.push( 1 );
    buffer.push( 2 );
    vector<int32> listEvent;
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), buffer.moveAllTo( first, listEvent ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listEvent.size() );
    SW_EXPECT_TRUE( buffer.isEmpty() );

    // 복사본은 쌓인 알림만 물려받고 표는 아무도 안 쥔다.
    buffer.push( 3 );
    EventBuffer<int32> copy = buffer;
    ConsumerLease      copyLease;
    SW_REQUIRE_TRUE( copy.claim( copyLease ) );
    listEvent.clear();
    copy.moveAllTo( copyLease, listEvent );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), listEvent.size() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), buffer.getCount() ); // 원본은 그대로

    first.release();
    SW_REQUIRE_TRUE( buffer.claim( second ) );
    listEvent.clear();
    buffer.moveAllTo( second, listEvent );
    SW_EXPECT_EQUAL( 3, listEvent[0] );
}

/** @brief [EventBufferTest] 꺼내기 창구는 표를 받은 쪽만 버퍼를 비우고, 다른 표는 거절한다. */
SW_TEST_CASE( EventBufferTest, PollerGatesTheBufferByLease )
{
    NotificationBuffer<int32> buffer;
    NotificationPoller<int32>  poller{ buffer };
    ConsumerLease             first;
    ConsumerLease             second;
    SW_REQUIRE_TRUE( poller.claim( first ) );
    buffer.push( 7 );
    vector<int32> listEvent;
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), poller.moveAllTo( first, listEvent ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listEvent.size() );
    SW_EXPECT_EQUAL( 7, listEvent[0] );
    first.release();
    SW_EXPECT_TRUE( poller.claim( second ) );
}

/** @brief [EventBufferTest] takeAll 은 쌓인 것만 돌려주고, 순회 중에 쌓은 알림은 다음 번에 나온다. */
SW_TEST_CASE( EventBufferTest, TakeAllReturnsPendingAndKeepsLaterPushes )
{
    EventBuffer<int32> buffer;
    buffer.push( 1 );
    const vector<int32>& listFirst = buffer.takeAll();
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listFirst.size() );
    SW_EXPECT_TRUE( buffer.isEmpty() );

    buffer.push( 2 ); // 순회 중에 쌓는 자리다
    SW_EXPECT_EQUAL( 1, listFirst[0] );

    const vector<int32>& listSecond = buffer.takeAll();
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listSecond.size() );
    SW_EXPECT_EQUAL( 2, listSecond[0] );
    SW_EXPECT_TRUE( buffer.takeAll().empty() );
}

/**
 * @brief [EventBufferTest] 상한이 있는 버퍼는 아무도 꺼내지 않으면 오래된 알림부터 버리고 최근 것을 순서대로 남긴다 — 끝없이 쌓이지 않는다
 */
SW_TEST_CASE( EventBufferTest, BoundedBufferKeepsTheLatestWhenNobodyDrains )
{
    EventBuffer<int32, 8> buffer;
    for ( int32 value = 0; value < 100; ++value )
    {
        buffer.push( value );
        SW_REQUIRE_TRUE( buffer.getCount() <= 8u );
    }
    const vector<int32>& listPending = buffer.getPending();
    SW_REQUIRE_FALSE( listPending.empty() );
    SW_EXPECT_EQUAL( 99, listPending.back() );
    SW_EXPECT_EQUAL( 99 - static_cast<int32>( listPending.size() ) + 1, listPending.front() );
}

SW_TEST_FILE_END()

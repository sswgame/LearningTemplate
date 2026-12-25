// NearestTracker — 가장 가까운 후보 하나만 쥐고, 같은 키의 승자와 한계를 형식이 정한다. NearestList — 가까운 몇 개를 순서대로 쥔다.
#include "pch.h"

#include "Core/Algorithm/NearestTracker.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestNearestTracker )

using namespace sw;

/** @brief [NearestTrackerTest] 같은 키면 First 는 먼저 받은 쪽, Last 는 나중에 받은 쪽이 이긴다 */
SW_TEST_CASE( NearestTrackerTest, TieDecidesWinner )
{
    NearestTracker<int32, NearestTie::First> first;
    NearestTracker<int32, NearestTie::Last>  last;
    for ( int32 id = 0; id < 3; ++id )
    {
        first.offer( 2.0f, id );
        last.offer( 2.0f, id );
    }
    SW_EXPECT_EQUAL( 0, *first.getBest() );
    SW_EXPECT_EQUAL( 2, *last.getBest() );
}

/** @brief [NearestTrackerTest] 더 작은 키가 이기고, 받은 것이 없으면 빈 값이다 */
SW_TEST_CASE( NearestTrackerTest, SmallerKeyWinsAndEmptyIsEmpty )
{
    NearestTracker<int32, NearestTie::First> tracker;
    SW_EXPECT_FALSE( tracker.getBest().has_value() );
    tracker.offer( 5.0f, 1 );
    tracker.offer( 3.0f, 2 );
    tracker.offer( 4.0f, 3 );
    SW_EXPECT_EQUAL( 2, *tracker.getBest() );
}

/** @brief [NearestTrackerTest] 한계는 포함이고 그 밖의 후보만 있으면 빈 값이다 */
SW_TEST_CASE( NearestTrackerTest, LimitIsInclusive )
{
    NearestTracker<int32, NearestTie::First> tracker( 4.0f );
    tracker.offer( 4.5f, 1 );
    SW_EXPECT_FALSE( tracker.getBest().has_value() );
    tracker.offer( 4.0f, 2 );
    SW_EXPECT_EQUAL( 2, *tracker.getBest() );
}

/** @brief [NearestListTest] 받은 차례와 무관하게 가까운 순서로 쥐고, 상한을 넘으면 가장 먼 것이 빠진다 */
SW_TEST_CASE( NearestListTest, KeepsTheNearestInOrder )
{
    NearestList<int32, 3> nearest;
    SW_EXPECT_EQUAL( 0u, nearest.size() );
    // 먼 것부터 넣는다. 키 5 .. 1.
    for ( int32 id = 5; id > 0; --id )
    {
        nearest.offer( static_cast<float32>( id ), id );
    }
    SW_REQUIRE_EQUAL( 3u, nearest.size() );
    SW_EXPECT_EQUAL( 1, nearest[0] );
    SW_EXPECT_EQUAL( 2, nearest[1] );
    SW_EXPECT_EQUAL( 3, nearest[2] );
    // 가득 찬 뒤 가운데에 드는 후보는 끼우고 가장 먼 것을 민다. 가장 먼 것보다 멀면 받지 않는다.
    nearest.offer( 1.5f, 10 );
    nearest.offer( 9.0f, 11 );
    SW_EXPECT_EQUAL( 1, nearest[0] );
    SW_EXPECT_EQUAL( 10, nearest[1] );
    SW_EXPECT_EQUAL( 2, nearest[2] );
}

/**
 * @brief [NearestListTest] 키가 같으면 먼저 받은 쪽이 앞이고, 가득 찼을 때 가장 먼 것과 같은 키는 받지 않는다 — 안정 정렬한 앞머리와 같은 차례다
 */
SW_TEST_CASE( NearestListTest, EqualKeysKeepArrivalOrder )
{
    NearestList<int32, 2> nearest;
    nearest.offer( 2.0f, 1 );
    nearest.offer( 1.0f, 2 );
    nearest.offer( 2.0f, 3 ); // 가득 찼고 가장 먼 것(키 2, 값 1)과 같다
    nearest.offer( 1.0f, 4 ); // 키 1 의 둘째 — 값 2 뒤, 값 1 을 민다
    SW_REQUIRE_EQUAL( 2u, nearest.size() );
    SW_EXPECT_EQUAL( 2, nearest[0] );
    SW_EXPECT_EQUAL( 4, nearest[1] );
}

/** @brief [NearestListTest] 쥔 수를 넘는 번호는 상한 안이어도 단언한다 — 빈 칸의 기본값을 후보로 읽지 않는다 */
SW_TEST_CASE( NearestListTest, IndexPastTheCountAsserts )
{
    NearestList<int32, 3> nearest;
    nearest.offer( 1.0f, 7 );
    const test::ScopedAssertCapture capture;
    SW_EXPECT_EQUAL( 7, nearest[0] );
    SW_EXPECT_EQUAL( 0u, capture.getCount() );
    (void)nearest[1];
    SW_EXPECT_EQUAL( test::ScopedAssertCapture::kAssertsAreActive ? 1u : 0u, capture.getCount() );
}

SW_TEST_FILE_END()

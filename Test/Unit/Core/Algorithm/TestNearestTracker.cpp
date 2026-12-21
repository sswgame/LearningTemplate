// NearestTracker — 가장 가까운 후보 하나만 쥐고, 같은 키의 승자와 한계를 형식이 정한다.
#include "pch.h"

#include "Core/Algorithm/NearestTracker.h"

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

SW_TEST_FILE_END()

#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectionCodex.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCollectionCodex )

using namespace sw;

/** @brief [AdventureTomeTest] 처음 주운 것만 세고, 마지막 것을 주우면 지역 수가 전체에 닿는다 */
SW_TEST_CASE( AdventureTomeTest, RecordsOnceAndCompletesTheRegionOnTheLastOne )
{
    StatCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<StatCatalog><Stat id="seed_a" kind="Counter" max="1"/><Stat id="seed_b" kind="Counter" max="1"/><Stat id="village" kind="Max"/></StatCatalog>)", "stats" ) );
    PlayerStats         stats{ catalog };
    CollectionCodex       tome;
    const hashed_string seedA( "seed_a" );
    const hashed_string seedB( "seed_b" );
    const hashed_string region( "village" );
    tome._entryList.push_back( CodexEntry{ seedA, "우물" } );
    tome._entryList.push_back( CodexEntry{ seedB, "언덕" } );

    SW_EXPECT_TRUE( tome.record( stats, seedA, region ) );
    SW_EXPECT_FALSE( tome.record( stats, seedA, region ) ); // 같은 것은 다시 세지 않는다
    SW_EXPECT_EQUAL( int64( 1 ), stats.getCount( region ) );
    SW_EXPECT_TRUE( tome.composePage( stats, "마을" ) == "마을 1/2  우물  ???" );

    SW_EXPECT_TRUE( tome.record( stats, seedB, region ) );
    SW_EXPECT_EQUAL( int64( 2 ), stats.getCount( region ) );
    SW_EXPECT_EQUAL( uint32{ 2 }, tome.countFound( stats ) );
}

SW_TEST_FILE_END()

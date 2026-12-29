#include "pch.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectionCodex.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCollectionCodex )

using namespace sw;

/** @brief [AdventureTomeTest] 처음 주운 것만 세고, 마지막 것을 주우면 지역 수가 전체에 닿는다 */
SW_TEST_CASE( AdventureTomeTest, RecordsOnceAndCompletesTheRegionOnTheLastOne )
{
    StatCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<StatCatalog><Stat id="seed_a" type="Counter" max="1"/><Stat id="seed_b" type="Counter" max="1"/><Stat id="village" type="Max"/></StatCatalog>)", "stats" ) );
    PlayerStats         stats{ catalog };
    CollectionCodex       tome;
    const hashed_string seedA( "seed_a" );
    const hashed_string seedB( "seed_b" );
    const hashed_string region( "village" );
    tome._listEntry.push_back( CollectionCodex::Entry{ seedA, "우물" } );
    tome._listEntry.push_back( CollectionCodex::Entry{ seedB, "언덕" } );

    SW_EXPECT_TRUE( tome.record( stats, seedA, region ) );
    SW_EXPECT_FALSE( tome.record( stats, seedA, region ) ); // 같은 것은 다시 세지 않는다
    SW_EXPECT_EQUAL( int64( 1 ), stats.getCount( region ) );
    // 쪽 글은 풀지 않은 현지화 메시지다: 지역 줄(이름은 키) + 찾은 이름(키) + 가린 칸(풀지 않는 글). 이어 붙인 한 글이면 언어를 바꿔도 원문 그대로다.
    const string regionLine = SW_LOCALIZED_MESSAGE( "CollectionCodex", "RegionCount" ).addKey( "region", "마을" ).addInteger( "found", 1 ).addInteger( "total", 2 ).str();
    SW_EXPECT_TRUE( tome.composePage( stats, "마을" ) == LocalizedMessage::join( "  ", { regionLine, string( "우물" ), LocalizedMessage::literal( CollectionCodex::kHiddenName ) } ) );

    SW_EXPECT_TRUE( tome.record( stats, seedB, region ) );
    SW_EXPECT_EQUAL( int64( 2 ), stats.getCount( region ) );
    SW_EXPECT_EQUAL( uint32{ 2 }, tome.countFound( stats ) );
}

SW_TEST_FILE_END()

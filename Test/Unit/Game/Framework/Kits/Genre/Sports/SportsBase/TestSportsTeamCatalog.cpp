// 스포츠 팀 표 — 선수 수와 종목이 요구하는 능력치를 경기 전에 거른다
#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSportsTeamCatalog )

using namespace sw;

namespace
{
    constexpr const utf8* kArrTestStat[] = { "speed", "power" };

    constexpr const utf8* kTestTeamXML = R"(<SportsTeamCatalog>
        <Team id="good" name="Good" color="1,0,0,1"><Player name="A"><Stats speed="0.5" power="1"/></Player><Player name="B"><Stats speed="0" power="0.2"/></Player></Team>
        <Team id="missing" name="Missing" color="0,1,0,1"><Player name="C"><Stats speed="0.5"/></Player></Team>
        <Team id="outside" name="Outside" color="0,0,1,1"><Player name="D"><Stats speed="0.5" power="1.5"/></Player></Team>
    </SportsTeamCatalog>)";

    /** @brief 팀 @p pTeamID 가 @p playerCount 명으로 나설 수 있는지입니다. */
    bool canPlay( const SportsTeamCatalog& catalog, const utf8* pTeamID, int32 playerCount )
    {
        const SportsTeamDef* const pTeam = catalog.find( hashed_string( pTeamID ) );
        SW_EXPECT_TRUE( pTeam != nullptr );
        if ( pTeam == nullptr )
            return false;
        ValidationContext context{ "SportsTeamCatalogTest" };
        const bool        bValid = SportsTeamCatalog::validateTeam( *pTeam, playerCount, kArrTestStat, context );
        SW_EXPECT_EQUAL( bValid, context.report() );
        return bValid;
    }
} // namespace

/** @brief [SportsTeamCatalogTest] 능력치를 0 .. 1 로 모두 적은 팀만 나서고, 모자란 선수 · 빠진 능력치 · 벗어난 값은 까닭을 남기고 거절한다 */
SW_TEST_CASE( SportsTeamCatalogTest, UnusableTeamsAreRefusedBeforeTheMatch )
{
    SportsTeamCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kTestTeamXML, "SportsTeamCatalogTest" ) );
    SW_EXPECT_TRUE( canPlay( catalog, "good", 2 ) );
    SW_EXPECT_LOG( "SportsTeamCatalog.TooFewPlayers" );
    SW_EXPECT_FALSE( canPlay( catalog, "good", 3 ) );
    SW_EXPECT_LOG( "SportsTeamCatalog.StatUnusable" );
    SW_EXPECT_FALSE( canPlay( catalog, "missing", 1 ) );
    SW_EXPECT_FALSE( canPlay( catalog, "outside", 1 ) );
}

SW_TEST_FILE_END()

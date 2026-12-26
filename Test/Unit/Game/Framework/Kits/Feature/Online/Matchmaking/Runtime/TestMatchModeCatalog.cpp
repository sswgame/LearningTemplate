// MatchModeCatalogTest — 매칭 모드 정의 읽기: 적지 않은 칸은 기본값이고, 규칙(id 형식 · 빠진 경기 시한 · 정원을 넘는 시작 인원 · 겹친 id)을 어기면 파일째 받지 않는다.
// 실력 창은 온전한 초마다 넓어지고 상한에서 멈춘다. 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchModeCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMatchModeCatalog )

using namespace sw;

/** @brief [MatchModeCatalogTest] 적은 칸은 그 값으로, 적지 않은 칸은 기본값으로 읽는다 */
SW_TEST_CASE( MatchModeCatalogTest, ReadsModesWithDefaults )
{
    MatchModeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<MatchModeCatalog><Mode id="duo" teamCount="2" teamSize="2" matchTimeLimit="1800000"/></MatchModeCatalog>)", "test" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), catalog.getModes().size() );
    const MatchModeDef& mode = catalog.getModes()[0];
    SW_EXPECT_EQUAL( 4, mode.computeMatchCapacity() );
    SW_EXPECT_EQUAL( MatchModeDef{}._baseRatingWindow, mode._baseRatingWindow );
}

/** @brief [MatchModeCatalogTest] 규칙을 어긴 모드가 하나라도 있으면 파일째 거절한다(카탈로그는 전부 아니면 없음) */
SW_TEST_CASE( MatchModeCatalogTest, RejectsBrokenRulesAndRepeatedIDs )
{
    const auto isRefused = []( const utf8* pBody )
    {
        MatchModeCatalog catalog;
        string           text( "<MatchModeCatalog>" );
        text += pBody;
        text += "</MatchModeCatalog>";
        return catalog.loadFromDetachedText( text, "test" ) == false && catalog.getModes().empty();
    };
    SW_EXPECT_LOG( "MatchModeCatalog.ModeBreaksRule" );
    SW_EXPECT_TRUE( isRefused( R"(<Mode id="good" matchTimeLimit="1000"/><Mode id="Bad Mode" matchTimeLimit="1000"/>)" ) );
    SW_EXPECT_TRUE( isRefused( R"(<Mode id="endless"/>)" ) );                                                                          // 경기 시한은 기본값이 없다
    SW_EXPECT_TRUE( isRefused( R"(<Mode id="oversized" teamCount="2" teamSize="1" minStartMemberCount="3" matchTimeLimit="1000"/>)" ) ); // 정원 2 를 넘는 시작 인원
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SW_EXPECT_TRUE( isRefused( R"(<Mode id="duo" matchTimeLimit="1000"/><Mode id="duo" matchTimeLimit="1000"/>)" ) );
}

/** @brief [MatchModeCatalogTest] 실력 창은 기본값에 온전한 초 × 초당 넓힘을 더하고 상한을 넘지 않는다 */
SW_TEST_CASE( MatchModeCatalogTest, RatingWindowWidensPerWholeSecond )
{
    MatchModeDef mode;
    mode._baseRatingWindow      = 100;
    mode._ratingWindowPerSecond = 25;
    mode._maxRatingWindow       = 300;
    SW_EXPECT_EQUAL( 100, mode.computeRatingWindow( Duration::fromMilliseconds( 999 ) ) );
    SW_EXPECT_EQUAL( 200, mode.computeRatingWindow( Duration::fromMilliseconds( 4000 ) ) );
    SW_EXPECT_EQUAL( 300, mode.computeRatingWindow( Duration::fromMilliseconds( 1000000 ) ) );
}

SW_TEST_FILE_END()

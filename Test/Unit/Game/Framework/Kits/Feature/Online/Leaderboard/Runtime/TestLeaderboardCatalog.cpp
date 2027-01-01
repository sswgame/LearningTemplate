// LeaderboardCatalogTest — 순위 보드 정의 읽기: 보드 · 시즌 · 보상 구간을 스키마로 읽고, 틀린 보드(구간 끝이 시작보다 앞 · 빠진 필수 칸)는 넣지 않는다.
// 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLeaderboardCatalog )

using namespace sw;

/** @brief [LeaderboardCatalogTest] 시즌 보드의 시즌 · 보상 구간과 순서 · 갱신 · 초기화 규칙을 그대로 읽는다 */
SW_TEST_CASE( LeaderboardCatalogTest, ReadsSeasonBoardWithRewardTiers )
{
    LeaderboardCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<LeaderboardCatalog>
  <Board id="arena_kills" order="Descending" update="Best" reset="Season" clientSubmit="false">
    <Season id="1" startMs="1000" endMs="2000">
      <Reward asset="cur.gem" mailTitle="lb.reward.top" amount="100" from="1" to="1"/>
      <Reward asset="cur.gem" mailTitle="lb.reward.top10" amount="20" from="2" to="10"/>
    </Season>
  </Board>
  <Board id="daily_score" order="Ascending" update="Latest" reset="Daily" resetMinute="90"/>
</LeaderboardCatalog>)",
                                                   "test" ) );
    const vector<LeaderboardDef>& listBoard = catalog.getBoards();
    SW_REQUIRE_EQUAL( size_t( 2 ), listBoard.size() );
    const LeaderboardDef& arena = listBoard[0];
    SW_EXPECT_EQUAL( string( "arena_kills" ), arena._boardID );
    SW_EXPECT_TRUE( arena._reset == LeaderboardResetPeriod::Season );
    SW_REQUIRE_EQUAL( size_t( 1 ), arena._listSeason.size() );
    SW_EXPECT_EQUAL( 1u, arena._listSeason[0]._seasonID );
    SW_REQUIRE_EQUAL( size_t( 2 ), arena._listSeason[0]._listRewardTier.size() );
    SW_EXPECT_EQUAL( 10, arena._listSeason[0]._listRewardTier[1]._rankTo );
    SW_EXPECT_EQUAL( string( "cur.gem" ), arena._listSeason[0]._listRewardTier[1]._assetID.getText() );
    const LeaderboardDef& daily = listBoard[1];
    SW_EXPECT_TRUE( daily._order == LeaderboardSortOrder::Ascending );
    SW_EXPECT_TRUE( daily._reset == LeaderboardResetPeriod::Daily );
    SW_EXPECT_EQUAL( 90, daily._resetMinuteOfDay );
}

/** @brief [LeaderboardCatalogTest] 보상 구간의 끝이 시작보다 앞이거나 필수 칸(asset)이 빠진 보드가 하나라도 있으면 파일째 거절한다(카탈로그는 전부 아니면 없음) */
SW_TEST_CASE( LeaderboardCatalogTest, RejectsBoardsWithBadRewardTiers )
{
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" ); // 빈 asset
    SW_EXPECT_LOG( "XMLFields.ReadCheckFailed" ); // 원장 글자 규칙 밖(대문자)
    LeaderboardCatalog catalog;
    const bool bLoaded = catalog.loadFromDetachedText( R"(<LeaderboardCatalog>
  <Board id="reversed" reset="Season">
    <Season id="1"><Reward asset="cur.gem" mailTitle="t" amount="1" from="5" to="2"/></Season>
  </Board>
  <Board id="no_asset" reset="Season">
    <Season id="1"><Reward mailTitle="t" amount="1" from="1" to="1"/></Season>
  </Board>
  <Board id="empty_asset" reset="Season">
    <Season id="1"><Reward asset="" mailTitle="t" amount="1" from="1" to="1"/></Season>
  </Board>
  <Achievement id="upper_case" stat="kills" rewardAsset="Cur.Gold" rewardAmount="1"/>
  <Board id="good"/>
</LeaderboardCatalog>)",
                                                       "test" );
    SW_EXPECT_FALSE( bLoaded );
    SW_EXPECT_TRUE( catalog.getBoards().empty() );
}

/** @brief [LeaderboardCatalogTest] 칸 범위로 못 적는 규칙(클라이언트 제출 보드의 시즌 보상 · Season 이 아닌 보드의 시즌 · 통계에 연결된 Sum · 수량 없는 업적 보상 · 겹친 id)도 읽을 때 거절한다 */
SW_TEST_CASE( LeaderboardCatalogTest, RejectsBrokenRulesAndRepeatedIDs )
{
    const auto isRefused = []( const utf8* pBody )
    {
        LeaderboardCatalog catalog;
        string             text( "<LeaderboardCatalog>" );
        text += pBody;
        text += "</LeaderboardCatalog>";
        return catalog.loadFromDetachedText( text, "test" ) == false;
    };
    {
        SW_EXPECT_LOG( "LeaderboardCatalog.BoardBreaksRule" );
        SW_EXPECT_TRUE( isRefused( R"(<Board id="casual" reset="Season" clientSubmit="true"><Season id="1" startMs="1" endMs="2"><Reward asset="cur.gem" mailTitle="t" amount="1" from="1" to="1"/></Season></Board>)" ) );
        SW_EXPECT_TRUE( isRefused( R"(<Board id="daily" reset="Daily"><Season id="1" startMs="1" endMs="2"/></Board>)" ) );
        SW_EXPECT_TRUE( isRefused( R"(<Board id="season" reset="Season"><Season id="1" startMs="2" endMs="2"/></Board>)" ) );
        SW_EXPECT_TRUE( isRefused( R"(<Board id="linked" sourceStat="kills" update="Sum"/>)" ) );
        SW_EXPECT_TRUE( isRefused( R"(<Board id="Bad Id"/>)" ) );
    }
    {
        SW_EXPECT_LOG( "LeaderboardCatalog.AchievementBreaksRule" );
        SW_EXPECT_TRUE( isRefused( R"(<Achievement id="first" stat="kills" rewardAsset="cur.gem"/>)" ) );
    }
    {
        SW_EXPECT_LOG( "XMLFields.RepeatedKey" );
        SW_EXPECT_TRUE( isRefused( R"(<Board id="season" reset="Season"><Season id="1" startMs="1" endMs="2"/><Season id="1" startMs="3" endMs="4"/></Board>)" ) );
    }
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SW_EXPECT_TRUE( isRefused( R"(<Board id="kills"/><Board id="kills"/>)" ) );
}

SW_TEST_FILE_END()

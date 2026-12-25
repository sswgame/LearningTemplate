#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Editor/Model/LeaderboardEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLeaderboardEditModel )

// LeaderboardEditModelTest — 순위표 편집 모델: 시즌 잇기 · 보상 구간 잇기, 겹치지 않는 새 id, 반사 칸 읽기 · 적기, 초기화를 바꿀 때 시즌까지 한 단계로 빼기, 서버 규칙이 거절하는 편집.
// 명령마다 실행 → 되돌리기 한 단계를 보고, 고친 원문을 서버가 읽는 카탈로그(`LeaderboardCatalog`)로 다시 읽어 같은 값인지 본다. 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 누적 보드와 시즌 보드 사이에 업적이 섞여 있어 원소 번호와 보드 번호가 다르다. */
    constexpr const utf8* kBoardXML = "<LeaderboardCatalog>\n"
                                      "  <!-- 누적 -->\n"
                                      "  <Board id=\"board\" reset=\"None\" clientSubmit=\"true\"/>\n"
                                      "  <Achievement id=\"first_kill\" stat=\"kills\" threshold=\"1\"/>\n"
                                      "  <Board id=\"season\" reset=\"Season\" sourceStat=\"kills\">\n"
                                      "    <Season id=\"3\" startMs=\"1000\" endMs=\"5000\">\n"
                                      "      <Reward from=\"1\" to=\"3\" asset=\"cur.gem\" amount=\"50\" mailTitle=\"mail.top\"/>\n"
                                      "    </Season>\n"
                                      "  </Board>\n"
                                      "</LeaderboardCatalog>\n";

    constexpr uint32 kPlainBoard  = 0;
    constexpr uint32 kSeasonBoard = 1;

    /** @brief 이름이 @p name 인 칸입니다. 없으면 빈 줄이다(이름이 비어 있어 뒤의 검사가 진다). */
    CatalogFieldRow findField( const vector<CatalogFieldRow>& listRow, string_view name )
    {
        for ( const CatalogFieldRow& row : listRow )
        {
            if ( row._name == name )
                return row;
        }
        return CatalogFieldRow{};
    }
} // namespace

// 새 시즌은 앞 시즌이 끝나는 시각에 같은 길이로 잇고 번호는 다음이다. 새 보상 구간은 다음 순위 하나이고 자산 · 수량을 잇는다. 되돌리기 두 단계로 원문이 그대로 돌아온다.
SW_TEST_CASE( LeaderboardEditModelTest, AddedSeasonAndRewardContinueTheLastOne )
{
    CommandStack         modelStack{ kTestLimit };
    LeaderboardEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kBoardXML ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getBoardRows().size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getAchievementElements().size() );

    SW_REQUIRE_TRUE( model.addReward( kSeasonBoard, 0 ) );
    SW_REQUIRE_TRUE( model.addSeason( kSeasonBoard, UnixMilliseconds{} ) );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 누적 -->" ) != string::npos );

    LeaderboardCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "LeaderboardEditModelTest" ) );
    const LeaderboardDef& board = reloaded.getBoards()[kSeasonBoard];
    SW_REQUIRE_EQUAL( size_t( 2 ), board._listSeason.size() );
    SW_EXPECT_EQUAL( 4u, board._listSeason[1]._seasonID );
    SW_EXPECT_EQUAL( int64( 5000 ), static_cast<int64>( board._listSeason[1]._start.count() ) );
    SW_EXPECT_EQUAL( int64( 9000 ), static_cast<int64>( board._listSeason[1]._end.count() ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), board._listSeason[0]._listRewardTier.size() );
    SW_EXPECT_EQUAL( 4, board._listSeason[0]._listRewardTier[1]._rankFrom );
    SW_EXPECT_EQUAL( 4, board._listSeason[0]._listRewardTier[1]._rankTo );
    SW_EXPECT_EQUAL( int64( 50 ), board._listSeason[0]._listRewardTier[1]._amount );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kBoardXML ), model.getDocument().getText() );
    SW_EXPECT_EQUAL( size_t( 1 ), model.getBoardRows()[kSeasonBoard]._listSeason.size() );
}

// 새 보드 · 업적의 id 는 있는 것과 겹치지 않고, 빼면 그 항목만 사라진다. 없는 번호는 아무 일도 하지 않는다.
SW_TEST_CASE( LeaderboardEditModelTest, AddedItemsGetUnusedIDs )
{
    CommandStack         modelStack{ kTestLimit };
    LeaderboardEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kBoardXML ) );

    SW_REQUIRE_TRUE( model.addBoard() );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getCatalog().getBoards().size() );
    SW_EXPECT_EQUAL( string( "board_2" ), model.getCatalog().getBoards()[2]._boardID );
    SW_REQUIRE_TRUE( model.addAchievement() );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getCatalog().getAchievements().size() );
    SW_EXPECT_EQUAL( string( "kills" ), model.getCatalog().getAchievements()[1]._statName );

    SW_REQUIRE_TRUE( model.removeBoard( kPlainBoard ) );
    SW_EXPECT_EQUAL( string( "season" ), model.getCatalog().getBoards()[0]._boardID );
    SW_REQUIRE_TRUE( model.removeAchievement( 0 ) );
    SW_EXPECT_EQUAL( size_t( 1 ), model.getAchievementElements().size() );
    SW_EXPECT_FALSE( model.removeBoard( 9 ) );
    SW_EXPECT_FALSE( model.removeSeason( 0, 9 ) );
    SW_EXPECT_FALSE( model.removeReward( 0, 0, 9 ) );
}

// 반사 칸은 정의의 속성 이름 · 적힌 글 · 종류를 보이고, 친 글은 그 속성으로 적힌다. 빈 글은 속성을 뺀다. 같은 글은 단계를 남기지 않는다.
SW_TEST_CASE( LeaderboardEditModelTest, FieldRowsShowTheDefinitionAndWriteItsAttributes )
{
    CommandStack         modelStack{ kTestLimit };
    LeaderboardEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kBoardXML ) );

    vector<CatalogFieldRow> listRow;
    const int32             element = model.getBoardRows()[kPlainBoard]._element;
    model.collectFieldRows( element, *LeaderboardDef::StaticType(), &model.getCatalog().getBoards()[kPlainBoard], listRow );
    SW_EXPECT_EQUAL( string( "board" ), findField( listRow, "id" )._text );
    SW_EXPECT_TRUE( findField( listRow, "clientSubmit" )._kind == CatalogFieldKind::Flag );
    SW_EXPECT_EQUAL( int64( 1 ), findField( listRow, "clientSubmit" )._value );
    SW_EXPECT_TRUE( findField( listRow, "reset" )._kind == CatalogFieldKind::Enum );
    SW_EXPECT_EQUAL( string( "0" ), findField( listRow, "resetMinute" )._text ); // 적지 않은 칸은 기본값이다

    const CatalogFieldRow minute = findField( listRow, "resetMinute" );
    SW_REQUIRE_TRUE( model.commitField( element, minute, "90" ) );
    SW_EXPECT_EQUAL( 90, model.getCatalog().getBoards()[kPlainBoard]._resetMinuteOfDay );
    SW_EXPECT_FALSE( model.commitField( element, minute, "90" ) );
    SW_REQUIRE_TRUE( model.commitField( element, minute, "" ) );
    SW_EXPECT_EQUAL( string( kBoardXML ), model.getDocument().getText() );
}

// 초기화를 Season 이 아닌 값으로 바꾸면 시즌도 함께 빠지고 되돌리기 한 단계로 모두 돌아온다.
SW_TEST_CASE( LeaderboardEditModelTest, LeavingSeasonResetTakesTheSeasonsInOneStep )
{
    CommandStack         modelStack{ kTestLimit };
    LeaderboardEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kBoardXML ) );

    vector<CatalogFieldRow> listRow;
    const int32             element = model.getBoardRows()[kSeasonBoard]._element;
    model.collectFieldRows( element, *LeaderboardDef::StaticType(), &model.getCatalog().getBoards()[kSeasonBoard], listRow );
    SW_REQUIRE_TRUE( model.commitField( element, findField( listRow, "reset" ), "Weekly" ) );
    SW_EXPECT_TRUE( model.getBoardRows()[kSeasonBoard]._listSeason.empty() );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<Season" ) == string::npos );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kBoardXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( modelStack.undo() );
}

// 서버가 등록하지 않을 값(클라이언트 제출 보드의 보상, Season 이 아닌 보드의 시즌)은 문서에 들어가지 않고 까닭이 남는다.
SW_TEST_CASE( LeaderboardEditModelTest, ServerRulesRefuseTheEdit )
{
    CommandStack         modelStack{ kTestLimit };
    LeaderboardEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kBoardXML ) );

    SW_EXPECT_LOG( "LeaderboardCatalog.BoardBreaksRule" ); // 틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    vector<CatalogFieldRow> listRow;
    const int32             element = model.getBoardRows()[kSeasonBoard]._element;
    model.collectFieldRows( element, *LeaderboardDef::StaticType(), &model.getCatalog().getBoards()[kSeasonBoard], listRow );
    SW_EXPECT_FALSE( model.commitField( element, findField( listRow, "clientSubmit" ), "true" ) );
    SW_EXPECT_FALSE( model.getDocument().getError().empty() );
    SW_EXPECT_FALSE( model.addSeason( kPlainBoard, UnixMilliseconds{} ) );
    SW_EXPECT_EQUAL( string( kBoardXML ), model.getDocument().getText() );
    SW_EXPECT_EQUAL( size_t( 2 ), model.getCatalog().getBoards().size() );
}

// 조건(`_when`)이 원소를 뺀 문서는 원문의 원소 수와 런타임 값의 수가 달라 번호로 짝지을 수 없다. 행을 모두 비우고 편집을 거절하며 까닭을 남긴다.
// 보드 · 시즌 · 보상 · 업적의 어느 층에서 빠져도 같다.
SW_TEST_CASE( LeaderboardEditModelTest, ConditionRemovedEntryEmptiesTheRows )
{
    constexpr string_view kArrElement[] = { "<Board id=\"season\"", "<Season ", "<Reward ", "<Achievement " };
    constexpr string_view kCondition    = "<_when _if=\"!platform.android\" _op=\"Remove\"/>";
    constexpr string_view kFullXML      = "<LeaderboardCatalog>"
                                          "<Board id=\"season\" reset=\"Season\"><Season id=\"3\" startMs=\"1000\" endMs=\"5000\">"
                                          "<Reward from=\"1\" to=\"3\" asset=\"cur.gem\" amount=\"50\" mailTitle=\"mail.top\"></Reward>"
                                          "</Season></Board>"
                                          "<Board id=\"kept\"></Board>"
                                          "<Achievement id=\"first_kill\" stat=\"kills\"></Achievement>"
                                          "</LeaderboardCatalog>";
    for ( const string_view element : kArrElement )
    {
        string text( kFullXML );
        text.insert( text.find( '>', text.find( element ) ) + 1, kCondition );
        CommandStack         modelStack{ kTestLimit };
        LeaderboardEditModel model{ modelStack };
        SW_REQUIRE_TRUE( model.load( text ) );
        SW_EXPECT_TRUE( model.hasRowMismatch() );
        SW_EXPECT_TRUE( model.getBoardRows().empty() );
        SW_EXPECT_TRUE( model.getAchievementElements().empty() );
        SW_EXPECT_FALSE( model.addAchievement() );
        SW_EXPECT_EQUAL( text, model.getDocument().getText() );
    }
}

// 마지막 구간이 나머지 전부(int32 최댓값)면 다음 순위가 없다. 넘친 음수를 적지 않고 로더의 범위 검사가 거절한다.
SW_TEST_CASE( LeaderboardEditModelTest, RewardAfterTheLastRankIsRefused )
{
    constexpr const utf8* kOpenEndXML = "<LeaderboardCatalog><Board id=\"season\" reset=\"Season\"><Season id=\"3\" startMs=\"1000\" endMs=\"5000\">"
                                        "<Reward from=\"1\" to=\"2147483647\" asset=\"cur.gem\" amount=\"50\" mailTitle=\"mail.top\"/>"
                                        "</Season></Board></LeaderboardCatalog>";
    CommandStack         modelStack{ kTestLimit };
    LeaderboardEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kOpenEndXML ) );
    SW_EXPECT_LOG( "Serialization.IntegerOutOfRange" ); // 틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_FALSE( model.addReward( 0, 0 ) );
    SW_EXPECT_EQUAL( string( kOpenEndXML ), model.getDocument().getText() );
}

SW_TEST_FILE_END()

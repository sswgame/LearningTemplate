#include "pch.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/BarkState.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestBarkState )

using namespace sw;

namespace
{
    BarkLineDef makeLine( const utf8* pEvent, const utf8* pLineID, int32 priority )
    {
        BarkLineDef line{};
        line._event    = hashed_string( pEvent );
        line._lineID   = hashed_string( pLineID );
        line._priority = priority;
        return line;
    }
} // namespace

SW_TEST_CASE( BarkBoardTest, HigherPriorityInterruptsAndLinesRotate )
{
    const vector<BarkLineDef> listLine{ makeLine( "hit", "ouch_a", 0 ), makeLine( "hit", "ouch_b", 0 ), makeLine( "down", "help", 5 ) };
    const GameplayContext     context{};
    BarkState                 board;
    const BarkLineDef*        pFirst = board.request( listLine, hashed_string( "hit" ), context );
    SW_EXPECT_TRUE( pFirst != nullptr && pFirst->_lineID == hashed_string( "ouch_a" ) );
    SW_EXPECT_TRUE( board.request( listLine, hashed_string( "hit" ), context ) == nullptr ); // 말하는 중
    SW_EXPECT_TRUE( board.request( listLine, hashed_string( "down" ), context ) != nullptr ); // 높은 우선순위는 끊는다
    SW_EXPECT_EQUAL( hashed_string( "help" ), board.getSpeakingLineID() );
    board.advance( GameSeconds{ 2.5f } );
    const BarkLineDef* pNext = board.request( listLine, hashed_string( "hit" ), context );
    SW_EXPECT_TRUE( pNext != nullptr && pNext->_lineID == hashed_string( "ouch_b" ) ); // 쉰 줄
    board.advance( GameSeconds{ 2.5f } );
    SW_EXPECT_TRUE( board.request( listLine, hashed_string( "hit" ), context ) == nullptr ); // 둘 다 재사용 대기
}

/** @brief [BarkBoardTest] 조건이 거짓이면 일반 줄, 참이면 조건 줄이 일반 줄을 이긴다. `then` 이 세운 플래그가 다음 고름을 바꾼다 */
SW_TEST_CASE( BarkBoardTest, ConditionLineBeatsGenericAndThenWritesTheFlag )
{
    test::TestRunner::declareTestFlags( { "barkTestMet" } );
    BarkCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"xml(<BarkCatalog>
  <Line event="hit" lineID="generic" cooldown="0" length="0" then="flag.set(barkTestMet)"/>
  <Line event="hit" lineID="again" when="flag(barkTestMet)" cooldown="0" length="0"/>
</BarkCatalog>)xml",
                                                   "BarkStateTest" ) );
    GameFlags       flags;
    GameplayContext context;
    context.set<GameFlagsContextKey>( &flags );
    context.set<GameFlagsWriteContextKey>( &flags );
    BarkState board;

    const BarkLineDef* pFirst = board.request( catalog.getLines(), hashed_string( "hit" ), context );
    SW_EXPECT_TRUE( pFirst != nullptr && pFirst->_lineID == hashed_string( "generic" ) ); // 조건이 거짓
    for ( int32 count = 0; count < 2; ++count )
    {
        // `then` 이 플래그를 세운 뒤에는 조건 줄이 더 자주 말했어도 일반 줄을 이긴다
        const BarkLineDef* pNext = board.request( catalog.getLines(), hashed_string( "hit" ), context );
        SW_EXPECT_TRUE( pNext != nullptr && pNext->_lineID == hashed_string( "again" ) );
    }
}

/** @brief [BarkBoardTest] 틀린 조건식과 모르는 동작은 읽기 오류이고 대사 표를 파일째 거절한다 */
SW_TEST_CASE( BarkBoardTest, BrokenWhenOrThenFailsToLoad )
{
    SW_EXPECT_LOG( "ConditionExpr.Invalid" );
    SW_EXPECT_LOG( "Bark.LineInvalid" );
    BarkCatalog brokenWhen;
    SW_EXPECT_FALSE( brokenWhen.loadFromDetachedText( R"(<BarkCatalog><Line event="hit" lineID="a" when="1 &amp;&amp;"/></BarkCatalog>)", "BarkStateTest" ) );

    SW_EXPECT_LOG( "GameAction.Invalid" );
    SW_EXPECT_LOG( "Bark.LineInvalid" );
    BarkCatalog brokenThen;
    SW_EXPECT_FALSE( brokenThen.loadFromDetachedText( R"xml(<BarkCatalog><Line event="hit" lineID="a" then="flag.sett(x)"/></BarkCatalog>)xml", "BarkStateTest" ) );
}

/** @brief [BarkBoardTest] 줄이 없는 사건과 아무도 내지 않는 사건의 줄은 시작할 때 오류다 */
SW_TEST_CASE( BarkBoardTest, LinesAndEventsMustMatch )
{
    static constexpr const utf8* kArrEvent[] = { BarkState::kAssistEvent, BarkState::kFinisherEvent };
    vector<BarkLineDef>          listLine{ makeLine( BarkState::kAssistEvent, "hold", 0 ), makeLine( BarkState::kFinisherEvent, "brutal", 0 ) };
    SW_EXPECT_TRUE( BarkState::validateEvents( listLine, kArrEvent, "Test" ) );
    listLine[1]._event = hashed_string( "finisherr" );
    SW_EXPECT_LOG( "Bark.LineMissing" );
    SW_EXPECT_LOG( "Bark.EventUnknown" );
    SW_EXPECT_FALSE( BarkState::validateEvents( listLine, kArrEvent, "Test" ) );
}

SW_TEST_FILE_END()

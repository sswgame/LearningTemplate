#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/BarkBoard.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBarkBoard )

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
    BarkBoard                 board;
    const BarkLineDef*        pFirst = board.request( listLine, hashed_string( "hit" ) );
    SW_EXPECT_TRUE( pFirst != nullptr && pFirst->_lineID == hashed_string( "ouch_a" ) );
    SW_EXPECT_TRUE( board.request( listLine, hashed_string( "hit" ) ) == nullptr ); // 말하는 중
    SW_EXPECT_TRUE( board.request( listLine, hashed_string( "down" ) ) != nullptr ); // 높은 우선순위는 끊는다
    SW_EXPECT_EQUAL( hashed_string( "help" ), board.getSpeakingLineID() );
    board.advance( GameSeconds{ 2.5f } );
    const BarkLineDef* pNext = board.request( listLine, hashed_string( "hit" ) );
    SW_EXPECT_TRUE( pNext != nullptr && pNext->_lineID == hashed_string( "ouch_b" ) ); // 쉰 줄
    board.advance( GameSeconds{ 2.5f } );
    SW_EXPECT_TRUE( board.request( listLine, hashed_string( "hit" ) ) == nullptr ); // 둘 다 재사용 대기
}

SW_TEST_FILE_END()

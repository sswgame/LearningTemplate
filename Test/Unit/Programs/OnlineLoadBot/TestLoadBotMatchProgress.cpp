// LoadBotMatchProgressTest — 부하 봇의 매칭 대기가 지금 선 줄의 결과만 받는다: 시한 뒤에 온 지난 줄의 결과는 버린다(nogpu).
#include "pch.h"

#include "Programs/OnlineLoadBot/LoadBot.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLoadBotMatchProgress )

using namespace sw;

namespace
{
    MatchAssignment makeAssignment( uint64 ticketID, uint64 matchID, MatchQueueResult result = MatchQueueResult::Found )
    {
        MatchAssignment assignment;
        assignment._ticketID = ticketID;
        assignment._matchID  = matchID;
        assignment._result   = result;
        return assignment;
    }
} // namespace

/**
 * @brief [LoadBotMatchProgressTest] 시한으로 끝난 줄의 배정이 다음 줄을 선 뒤에 와도 새 줄의 결과가 되지 않는다. 함께 와 있어도 제 것을 고른다
 * @details 결함: 티켓을 보지 않고 버퍼의 첫 배정을 받아, 지난 줄의 경기로 `wait_match` 를 성공시켰다.
 */
SW_TEST_CASE( LoadBotMatchProgressTest, LateResultOfThePreviousTicketIsIgnored )
{
    LoadBotMatchProgress progress;
    progress.start( 11 );
    SW_EXPECT_TRUE( progress.takeResult( {} ) == nullptr );
    progress.clear(); // 시한이 지났다
    progress.start( 12 );

    vector<MatchAssignment> listAssignment{ makeAssignment( 11, 100 ), makeAssignment( 11, 0, MatchQueueResult::Cancelled ) };
    SW_EXPECT_TRUE( progress.takeResult( listAssignment ) == nullptr );
    SW_EXPECT_TRUE( progress.hasTicket() ); // 제 결과를 계속 기다린다

    listAssignment.push_back( makeAssignment( 12, 200 ) );
    const MatchAssignment* const pResult = progress.takeResult( listAssignment );
    SW_REQUIRE_TRUE( pResult != nullptr );
    SW_EXPECT_EQUAL( uint64{ 200 }, pResult->_matchID );
    SW_EXPECT_FALSE( progress.hasTicket() );
}

/** @brief [LoadBotMatchProgressTest] 줄에 서지 않았으면 아무 결과도 받지 않는다 — 티켓이 0 인 로비 경기의 배정도 제 것이 아니다 */
SW_TEST_CASE( LoadBotMatchProgressTest, NothingMatchesWithoutATicket )
{
    LoadBotMatchProgress          progress;
    const vector<MatchAssignment> listAssignment{ makeAssignment( 0, 100 ), makeAssignment( 11, 101 ) };
    SW_EXPECT_TRUE( progress.takeResult( listAssignment ) == nullptr );
}

SW_TEST_FILE_END()

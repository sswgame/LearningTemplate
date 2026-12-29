#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/DraftState.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDraftState )

/** @brief [DraftStateTest] 차례가 아닌 팀과 금지 · 중복 선택은 거절하고, 끝난 뒤 자리를 바꾼다 */
SW_TEST_CASE( DraftStateTest, AlternatingBanPick )
{
    sw::DraftState::Rules rules;
    rules._seatsPerTeam = 2;
    SW_EXPECT_TRUE( rules.parseTurns( "b0 b1 p0 p1 p1 p0" ) );
    const sw::vector<sw::hashed_string> listPool{ "a", "b", "c", "d", "e", "f" };
    sw::DraftState                      draft;
    SW_EXPECT_TRUE( draft.start( rules, listPool, 1 ) );
    SW_EXPECT_TRUE( draft.submit( 1, "a" ) == sw::DraftResult::NotYourTurn );
    SW_EXPECT_TRUE( draft.submit( 0, "a" ) == sw::DraftResult::Ok );
    SW_EXPECT_TRUE( draft.submit( 1, "a" ) == sw::DraftResult::Taken );
    SW_EXPECT_TRUE( draft.submit( 1, "b" ) == sw::DraftResult::Ok );
    SW_EXPECT_TRUE( draft.submit( 0, "c" ) == sw::DraftResult::Ok );
    SW_EXPECT_TRUE( draft.submit( 1, "c" ) == sw::DraftResult::Taken );
    SW_EXPECT_TRUE( draft.submit( 1, "d" ) == sw::DraftResult::Ok );
    SW_EXPECT_TRUE( draft.submit( 1, "e" ) == sw::DraftResult::Ok );
    SW_EXPECT_TRUE( draft.submit( 0, "f" ) == sw::DraftResult::Ok );
    SW_EXPECT_TRUE( draft.isFinished() );
    SW_EXPECT_TRUE( draft.swapSeats( 0, 0, 1 ) );
    SW_EXPECT_TRUE( draft.findPick( 0, 0, 0 ) == sw::hashed_string( "f" ) );
}

/** @brief [DraftStateTest] 시간이 다 된 금지는 건너뛰고 고르기는 남은 것에서 정하며, 같은 씨앗은 같은 결과다 */
SW_TEST_CASE( DraftStateTest, TimeoutIsDeterministic )
{
    sw::DraftState::Rules rules;
    rules._turnDuration = sw::Duration::fromSeconds( 1 );
    SW_EXPECT_TRUE( rules.parseTurns( "b0 p0 p1" ) );
    const sw::vector<sw::hashed_string> listPool{ "a", "b", "c" };
    sw::DraftState                      first;
    sw::DraftState                      second;
    SW_EXPECT_TRUE( first.start( rules, listPool, 9 ) );
    SW_EXPECT_TRUE( second.start( rules, listPool, 9 ) );
    for ( int32 step = 0; step < 3; ++step )
    {
        first.update( 1.0f );
        second.update( 1.0f );
    }
    SW_EXPECT_TRUE( first.isFinished() );
    SW_EXPECT_TRUE( first.getBans().empty() );
    SW_EXPECT_TRUE( first.findPick( 0, 0, 0 ) == second.findPick( 0, 0, 0 ) );
    SW_EXPECT_FALSE( first.findPick( 0, 0, 0 ) == first.findPick( 1, 1, 0 ) );
}

/** @brief [DraftStateTest] 차례의 자리는 팀 안에서 돌아가고, 고르기 뒤 바꾸기 시간이 지나야 끝난다 */
SW_TEST_CASE( DraftStateTest, TurnSeatsAndSwapTime )
{
    sw::DraftState::Rules rules;
    rules._seatsPerTeam = 2;
    rules._swapDuration = sw::Duration::fromSeconds( 2 );
    SW_EXPECT_TRUE( rules.parseTurns( "b0 b1 p0 p1 p1 p0" ) );
    const sw::vector<sw::hashed_string> listPool{ "a", "b", "c", "d", "e", "f" };
    sw::DraftState                      draft;
    SW_EXPECT_TRUE( draft.start( rules, listPool, 1 ) );
    const int32 arrSeat[] = { 0, 0, 0, 0, 1, 1 };
    const int32 arrTeam[] = { 0, 1, 0, 1, 1, 0 };
    for ( int32 turn = 0; turn < 6; ++turn )
    {
        SW_EXPECT_EQUAL( arrSeat[turn], draft.findTurnSeat() );
        SW_EXPECT_TRUE( draft.submit( arrTeam[turn], listPool[static_cast<size_t>( turn )] ) == sw::DraftResult::Ok );
    }
    SW_EXPECT_EQUAL( sw::DraftState::kNoSeat, draft.findTurnSeat() );
    SW_EXPECT_TRUE( draft.isPicked() );
    SW_EXPECT_FALSE( draft.isFinished() );
    SW_EXPECT_TRUE( draft.swapSeats( 0, 0, 1 ) );
    draft.update( 1.0f );
    SW_EXPECT_FALSE( draft.isFinished() );
    draft.update( 1.0f );
    SW_EXPECT_TRUE( draft.isFinished() );
}

/** @brief [DraftStateTest] 블라인드는 상대의 선택을 끝날 때까지 숨기고 상대와 겹쳐도 된다 */
SW_TEST_CASE( DraftStateTest, BlindHidesOpponent )
{
    sw::DraftState::Rules rules;
    rules._bBlind = true;
    const sw::vector<sw::hashed_string> listPool{ "a" };
    sw::DraftState                      draft;
    SW_EXPECT_TRUE( draft.start( rules, listPool, 1 ) );
    SW_EXPECT_TRUE( draft.submit( 0, "a" ) == sw::DraftResult::Ok );
    SW_EXPECT_TRUE( draft.findPick( 1, 0, 0 ).empty() );
    SW_EXPECT_TRUE( draft.submit( 1, "a" ) == sw::DraftResult::Ok );
    SW_EXPECT_TRUE( draft.findPick( 1, 0, 0 ) == sw::hashed_string( "a" ) );
}

SW_TEST_FILE_END()

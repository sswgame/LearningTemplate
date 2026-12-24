#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/BombRoundState.h"
#include "Game/Framework/Runtime/Gameplay/Match/RoundSeries.h"

SW_TEST_FILE_BEGIN( TestBombRoundState )

namespace
{
    struct BombRoundTestUtil
    {
        static sw::BombRoundTimes makeTimes()
        {
            sw::BombRoundTimes times;
            times._round  = 10.0f;
            times._plant  = 2.0f;
            times._fuse   = 4.0f;
            times._defuse = 3.0f;
            return times;
        }

        static void run( sw::BombRoundState& state, int32 seconds, bool bAttacker, bool bDefender )
        {
            for ( int32 second = 0; second < seconds; ++second )
            {
                state.advance( makeTimes(), bAttacker, bDefender, sw::StepSeconds{ 1.0f } );
            }
        }
    };
} // namespace

/** @brief [BombRoundTest] 설치가 끊기면 처음부터이고, 설치한 뒤 해체하지 못하면 터져 공격 편이 이긴다 */
SW_TEST_CASE( BombRoundTest, PlantRestartsAndFuseExplodes )
{
    sw::BombRoundState state;
    BombRoundTestUtil::run( state, 1, true, false );
    BombRoundTestUtil::run( state, 1, false, false );
    BombRoundTestUtil::run( state, 1, true, false );
    SW_EXPECT_TRUE( state._phase == sw::BombRoundPhase::Waiting );
    BombRoundTestUtil::run( state, 1, true, false );
    SW_EXPECT_TRUE( state._phase == sw::BombRoundPhase::Planted );
    BombRoundTestUtil::run( state, 4, false, false );
    SW_EXPECT_TRUE( state._phase == sw::BombRoundPhase::Exploded );
    SW_EXPECT_EQUAL( 0, state.getWinner() );
}

/** @brief [BombRoundTest] 해체가 끊기면 처음부터이고, 도화선 안에 다 채우면 방어 편이 이긴다. 설치를 못 하면 시간 초과다 */
SW_TEST_CASE( BombRoundTest, DefuseAndTimeOut )
{
    sw::BombRoundState defused;
    BombRoundTestUtil::run( defused, 2, true, false );
    BombRoundTestUtil::run( defused, 1, false, false );
    BombRoundTestUtil::run( defused, 3, false, true );
    SW_EXPECT_TRUE( defused._phase == sw::BombRoundPhase::Defused );
    SW_EXPECT_EQUAL( 1, defused.getWinner() );

    sw::BombRoundState idle;
    BombRoundTestUtil::run( idle, 10, false, true );
    SW_EXPECT_TRUE( idle._phase == sw::BombRoundPhase::TimedOut );
    SW_EXPECT_EQUAL( 1, idle.getWinner() );
}

/** @brief [BombRoundTest] 정한 라운드 뒤에 공수가 바뀌고, 바뀐 라운드의 승자는 반대 팀이다 */
SW_TEST_CASE( BombRoundTest, SidesSwapAfterRounds )
{
    SW_EXPECT_FALSE( sw::BombSides::isSwapped( 0, 1 ) );
    SW_EXPECT_TRUE( sw::BombSides::isSwapped( 1, 1 ) );
    SW_EXPECT_FALSE( sw::BombSides::isSwapped( 5, 0 ) );
    SW_EXPECT_EQUAL( 0, sw::BombSides::toTeam( 1, true ) );
    SW_EXPECT_EQUAL( 1, sw::BombSides::toTeam( 1, false ) );
    SW_EXPECT_EQUAL( sw::kNoTeam, sw::BombSides::toTeam( sw::kNoTeam, true ) );
}

/** @brief [BombRoundTest] 설정만 다시 붙여도 쌓인 승수는 남고 새 목표로 끝난다 */
SW_TEST_CASE( BombRoundTest, SeriesSettingsReappliedWithoutReset )
{
    sw::RoundSeriesRules rules;
    rules._winScore = 2;
    sw::RoundSeries series;
    SW_EXPECT_TRUE( series.initialize( rules ) );
    SW_EXPECT_TRUE( series.start( 2 ) );
    SW_EXPECT_TRUE( series.reportRoundWinner( 0 ) == sw::RoundSeriesResult::NextRound );
    SW_EXPECT_TRUE( series.applySettings( rules ) );
    SW_EXPECT_EQUAL( 1, series.getTotal( 0 ) );
    SW_EXPECT_TRUE( series.reportRoundWinner( 0 ) == sw::RoundSeriesResult::Finished );
}

SW_TEST_FILE_END()

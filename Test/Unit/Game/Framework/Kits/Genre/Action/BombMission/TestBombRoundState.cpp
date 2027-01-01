#include "pch.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Kits/Genre/Action/BombMission/Component/BombMissionGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/BombMission/BombRoundState.h"
#include "Game/Framework/Runtime/Gameplay/Match/RoundSeries.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/FrameSystemUser.h"

SW_TEST_FILE_BEGIN( TestBombRoundState )
using namespace sw;

namespace
{
    /** @struct BombMissionGameModeComponentTestAccess @brief `BombMissionGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BombMissionGameModeComponentTestAccess
    {
        static constexpr const utf8* kToTeamResult = "toTeamResult";

        static MatchResult toTeamResult( int32 matchWinner, int32 playerTeam ) { return test::ReflectedMethod<MatchResult( int32, int32 )>::callStatic<BombMissionGameModeComponent>( kToTeamResult, matchWinner, playerTeam ); }
    };

    struct BombRoundTestUtil
    {
        static void run( sw::BombRoundState& state, int32 seconds )
        {
            sw::BombRoundState::Rules times;
            times._round = 10.0f;
            times._fuse  = 4.0f;
            for ( int32 second = 0; second < seconds; ++second )
            {
                state.advance( times, sw::StepSeconds{ 1.0f } );
            }
        }
    };
} // namespace

/** @brief [BombRoundTest] 설치한 뒤 해체하지 못하면 터져 공격 편이 이긴다. 설치 전에는 해체할 수 없다 */
SW_TEST_CASE( BombRoundTest, PlantThenFuseExplodes )
{
    sw::BombRoundState state;
    SW_EXPECT_FALSE( state.tryDefuse() );
    BombRoundTestUtil::run( state, 9 );
    SW_EXPECT_TRUE( state.tryPlant() );
    SW_EXPECT_FALSE( state.tryPlant() );
    BombRoundTestUtil::run( state, 3 );
    SW_EXPECT_TRUE( state._phase == sw::BombRoundPhase::Planted );
    BombRoundTestUtil::run( state, 1 );
    SW_EXPECT_TRUE( state._phase == sw::BombRoundPhase::Exploded );
    SW_EXPECT_EQUAL( 0, state.getWinner() );
    SW_EXPECT_FALSE( state.tryDefuse() );
}

/** @brief [BombRoundTest] 도화선 안에 해체하면 방어 편이 이긴다. 설치를 못 하면 시간 초과이고 그 뒤에는 설치할 수 없다 */
SW_TEST_CASE( BombRoundTest, DefuseAndTimeOut )
{
    sw::BombRoundState defused;
    SW_EXPECT_TRUE( defused.tryPlant() );
    BombRoundTestUtil::run( defused, 2 );
    SW_EXPECT_TRUE( defused.tryDefuse() );
    SW_EXPECT_EQUAL( 1, defused.getWinner() );

    sw::BombRoundState idle;
    BombRoundTestUtil::run( idle, 10 );
    SW_EXPECT_TRUE( idle._phase == sw::BombRoundPhase::TimedOut );
    SW_EXPECT_EQUAL( 1, idle.getWinner() );
    SW_EXPECT_FALSE( idle.tryPlant() );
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
    // 설치 전에는 공격 편, 설치 뒤에는 방어 편이 손댄다. 편이 바뀌면 반대 팀이다.
    SW_EXPECT_FALSE( sw::BombSides::isDefenderTeamActing( sw::BombRoundPhase::Waiting, false ) );
    SW_EXPECT_TRUE( sw::BombSides::isDefenderTeamActing( sw::BombRoundPhase::Planted, false ) );
    SW_EXPECT_TRUE( sw::BombSides::isDefenderTeamActing( sw::BombRoundPhase::Waiting, true ) );
    SW_EXPECT_FALSE( sw::BombSides::isDefenderTeamActing( sw::BombRoundPhase::Planted, true ) );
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

/** @brief [BombRoundTest] 시리즈의 점수표는 참가자 수를 막지 않는다 — 옛 상한 64 명을 넘는 판도 그대로 실린다 */
SW_TEST_CASE( BombRoundTest, SeriesPastTheOldParticipantCapRoundTrips )
{
    constexpr int32      kParticipantCount = 300;
    sw::RoundSeriesRules rules;
    rules._winScore = 2;
    sw::RoundSeries series;
    SW_REQUIRE_TRUE( series.initialize( rules ) );
    SW_REQUIRE_TRUE( series.start( kParticipantCount ) );
    SW_EXPECT_TRUE( series.reportRoundWinner( kParticipantCount - 1 ) == sw::RoundSeriesResult::NextRound );
    sw::test::NetBodyTestUtil::expectPayloadRoundTrips( series );
}

/** @brief [BombMissionTest] 지점의 매치 승자를플레이어 팀의 승패로 옮긴다 */
SW_TEST_CASE( BombMissionTest, TurnsTheMatchWinnerIntoThePlayerResult )
{
    using sw::BombMissionGameModeComponent;
    SW_EXPECT_TRUE( BombMissionGameModeComponentTestAccess::toTeamResult( sw::kNoTeam, 0 ) == sw::MatchResult::Ongoing );
    SW_EXPECT_TRUE( BombMissionGameModeComponentTestAccess::toTeamResult( 0, 0 ) == sw::MatchResult::Win );
    SW_EXPECT_TRUE( BombMissionGameModeComponentTestAccess::toTeamResult( 1, 0 ) == sw::MatchResult::Lose );
}

/** @brief [BombMissionTest] 지점의 프레임 시스템은 마지막 컴포넌트와 함께 떨어진다 */
SW_TEST_CASE( BombMissionTest, SystemDetachesWithItsLastComponent )
{
    FrameSystemUser{ "BombSiteComponent", "BombSiteSystem" }.expectDetachesWithLastComponent();
}

SW_TEST_FILE_END()

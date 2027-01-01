#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/HiddenRole/HiddenRoleRound.h"
#include "Game/Framework/Runtime/Base/Network/NetSelfPose.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"

// HiddenRoleRound — 희망 역할, 근접 음성(거리 · 벽 · 유령 · 감쇠), 처치(대기 · 보안관의 오사) · 목격 · 신고, 투표 집계, 임무 승리, 상태 왕복, 자리별로 가린 판, 접속한 사람의 자리.
SW_TEST_FILE_BEGIN( TestHiddenRoleRound )

using namespace sw;

namespace
{
    HiddenRoleRules makeRules()
    {
        HiddenRoleRules rules;
        rules._playerCount        = 4;
        rules._bSheriff           = false;
        rules._bVulture           = false;
        rules._taskPerPlayer      = 1;
        rules._killCooldown       = Duration::fromMilliseconds( 100 );
        rules._discussionTime     = Duration::fromMilliseconds( 100 );
        rules._taskTime           = Duration::fromMilliseconds( 100 );
        rules._buttonPosition     = float2{ 0.0f, 0.0f };
        rules._lightPanelPosition = float2{ 10.0f, 0.0f };
        rules._listTaskPosition   = { float2{ 8.0f, 8.0f } };
        rules._listWall           = { HiddenRoleWall{ float2{ 0.0f, 5.0f }, float2{ 3.0f, 0.5f } } };
        return rules;
    }

    constexpr GameSeconds kStep{ 0.2f };
} // namespace

SW_TEST_CASE( HiddenRoleTest, VoiceStopsAtRangeAndWallsAndGhostsAreUnheard )
{
    const HiddenRoleRules rules = makeRules();
    HiddenRoleRound       round;
    SW_REQUIRE_TRUE( round.start( rules, HiddenRoleRole::Crew, 3 ) );
    SW_EXPECT_TRUE( round.getPlayers()[0]._role == HiddenRoleRole::Crew );
    round.placePlayer( 0, float2{ 0.0f, 3.0f } );
    round.placePlayer( 1, float2{ 0.0f, 7.0f } ); // 벽 너머
    round.placePlayer( 2, float2{ 2.0f, 3.0f } );
    round.placePlayer( 3, float2{ -11.0f, -11.0f } ); // 범위 밖
    SW_EXPECT_FALSE( round.canHear( rules, 1, 0 ) );
    SW_EXPECT_TRUE( round.canHear( rules, 2, 0 ) );
    SW_EXPECT_FALSE( round.canHear( rules, 3, 0 ) );
    SW_EXPECT_EQUAL( 1, round.countListeners( rules, 0 ) );

    round.downPlayer( rules, 2 );
    SW_EXPECT_FALSE( round.canHear( rules, 0, 2 ) ); // 산 사람은 유령을 못 듣는다
    SW_EXPECT_TRUE( round.canHear( rules, 2, 0 ) );
}

SW_TEST_CASE( HiddenRoleTest, WitnessTellsOthersAndVoteEjectsTheImpostor )
{
    const HiddenRoleRules rules = makeRules();
    HiddenRoleRound       round;
    SW_REQUIRE_TRUE( round.start( rules, HiddenRoleRole::Impostor, 3 ) );
    round.setBotsFrozen( true );
    round.placePlayer( 0, float2{ 0.0f, -3.0f } );
    round.placePlayer( 1, float2{ 0.5f, -3.0f } );
    round.placePlayer( 2, float2{ 2.0f, -3.0f } );
    round.placePlayer( 3, float2{ 4.0f, -3.0f } );
    SW_EXPECT_FALSE( round.attack( rules, 0 ) ); // 시작은 대기 시간이 걸려 있다
    round.update( rules, kStep, false );
    SW_REQUIRE_TRUE( round.attack( rules, 0 ) );
    SW_EXPECT_EQUAL( 3, round.getAliveCount() );
    SW_EXPECT_EQUAL( 0, round.getPlayers()[2]._suspect );
    SW_EXPECT_EQUAL( 0, round.getPlayers()[3]._suspect );

    round.placePlayer( 2, float2{ 0.5f, -3.0f } );
    SW_REQUIRE_TRUE( round.interact( rules, 2 ) ); // 신고
    SW_EXPECT_TRUE( round.getPhase() == HiddenRolePhase::Meeting );
    SW_EXPECT_FALSE( round.vote( rules, 0, HiddenRolePlayer::kSkip ) ); // 토론 중
    round.update( rules, kStep, false );                                // 토론이 끝나 봇이 던진다
    SW_REQUIRE_TRUE( round.vote( rules, 0, HiddenRolePlayer::kSkip ) );
    SW_EXPECT_TRUE( round.getPhase() == HiddenRolePhase::Finished );
    SW_EXPECT_TRUE( round.getWinner() == HiddenRoleWinner::Crew );
    SW_EXPECT_FALSE( round.isWinner( HiddenRoleRound::kLocalPlayer ) );
}

SW_TEST_CASE( HiddenRoleTest, BotsLeavingSpawnDoNotCallAnEmergencyMeeting )
{
    const HiddenRoleRules rules = makeRules();
    HiddenRoleRound       round;
    SW_REQUIRE_TRUE( round.start( rules, HiddenRoleRole::Crew, 3 ) );
    round.update( rules, kStep, false ); // 봇은 버튼 곁의 시작 자리에서 임무로 걸어간다
    SW_EXPECT_TRUE( round.getPhase() == HiddenRolePhase::Playing );
}

SW_TEST_CASE( HiddenRoleTest, GhostsFinishTasksForTheCrew )
{
    const HiddenRoleRules rules = makeRules();
    HiddenRoleRound       round;
    SW_REQUIRE_TRUE( round.start( rules, HiddenRoleRole::Crew, 3 ) );
    round.setBotsFrozen( true );
    round.downPlayer( rules, 0 );
    SW_REQUIRE_TRUE( round.getPhase() == HiddenRolePhase::Playing );
    for ( int32 index = 0; index < 4; ++index )
    {
        round.placePlayer( index, float2{ 8.0f, 8.0f } );
        (void)round.interact( rules, index ); // 살인자는 임무가 없다
    }
    round.update( rules, kStep, false );
    SW_EXPECT_EQUAL( round.getTaskTotalCount(), round.getTaskDoneCount() );
    SW_EXPECT_TRUE( round.getWinner() == HiddenRoleWinner::Crew );
}

SW_TEST_CASE( HiddenRoleTest, StateRoundTrip )
{
    const HiddenRoleRules rules = makeRules();
    HiddenRoleRound       round;
    SW_REQUIRE_TRUE( round.start( rules, HiddenRoleRole::Crew, 3 ) );
    Archive written;
    round.writeState( written );
    HiddenRoleRound restored;
    Archive         reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.getPhase() == HiddenRolePhase::Playing );
    SW_EXPECT_EQUAL( 4, restored.getAliveCount() );
}

/** @brief [HiddenRoleTest] 벽 · 환풍구 수에는 상한이 없다 — 지도가 정한다 */
SW_TEST_CASE( HiddenRoleTest, MapListsPastTheOldCapRoundTrip )
{
    HiddenRoleRules rules = makeRules();
    rules._listVentPosition.assign( 300, float2{ 1.0f, 2.0f } );
    rules._listWall.assign( 300, HiddenRoleWall{ float2{ 0.0f, 5.0f }, float2{ 3.0f, 0.5f } } );
    test::NetBodyTestUtil::expectPayloadRoundTrips( rules );
}

SW_TEST_CASE( HiddenRoleTest, SeatViewHidesOthersAndStillLoads )
{
    const HiddenRoleRules rules = makeRules();
    HiddenRoleRound       round;
    SW_REQUIRE_TRUE( round.start( rules, HiddenRoleRole::Impostor, 3 ) );
    round.placePlayer( 1, float2{ 0.0f, -3.0f } );
    round.placePlayer( 0, float2{ -11.0f, -11.0f } ); // 시야 밖
    const HiddenRoleRound view = round.makeSeatView( rules, 1 );
    SW_EXPECT_TRUE( view.getPlayers()[0]._role == HiddenRoleRole::Crew ); // 살인자인 것이 새지 않는다
    SW_EXPECT_EQUAL( uint32{ 0 }, view.getPlayers()[0]._taskMask );
    SW_EXPECT_EQUAL( HiddenRoleRound::kUnseenCoordinate, view.getPlayers()[0]._position._x );
    SW_EXPECT_EQUAL( round.getTaskTotalCount(), view.getTaskTotalCount() );
    Archive written;
    view.writeState( written );
    Archive         reading( written.getData(), written.getSize() );
    HiddenRoleRound restored;
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( view.getTaskTotalCount(), restored.getTaskTotalCount() );
}

SW_TEST_CASE( HiddenRoleTest, HumanSeatsAreNotBotsAndVoiceFadesWithDistance )
{
    const HiddenRoleRules rules = makeRules();
    HiddenRoleRound       round;
    SW_REQUIRE_TRUE( round.start( rules, HiddenRoleRole::Crew, 3 ) );
    round.placePlayer( 0, float2{ 0.0f, -3.0f } );
    round.placePlayer( 1, float2{ 1.0f, -3.0f } );
    round.placePlayer( 2, float2{ 4.0f, -3.0f } );
    SW_EXPECT_TRUE( round.computeVoiceGain( rules, 1, 0 ) > round.computeVoiceGain( rules, 2, 0 ) );
    SW_EXPECT_TRUE( round.computeVoiceGain( rules, 2, 0 ) > 0.0f );
    round.setHumanMask( 0b1110 );
    const float2 before = round.getPlayers()[1]._position;
    round.update( rules, kStep, false );
    SW_EXPECT_TRUE( round.getPlayers()[1]._position == before );
}

/** @brief [HiddenRoleTest] 클라이언트의 자기 몸 예측은 입력한 걸음에 움직이고, 벽을 따라 미끄러지는 자리와 유령이 벽을 지나는 자리가 서버의 규칙과 같다 */
SW_TEST_CASE( HiddenRoleTest, SelfPredictionWalksLikeTheServer )
{
    constexpr GameSeconds kFrame{ NetClock::kTickStep };
    constexpr int32       kSeat = 1;
    const HiddenRoleRules rules = makeRules();
    const float2          direction{ 0.6f, 0.8f };
    for ( const bool bGhost : { false, true } )
    {
        HiddenRoleRound round;
        SW_REQUIRE_TRUE( round.start( rules, HiddenRoleRole::Impostor, 3 ) );
        round.setBotsFrozen( true );
        if ( bGhost )
            round.downPlayer( rules, kSeat );
        SW_REQUIRE_TRUE( round.getPhase() == HiddenRolePhase::Playing );
        const float2 start{ -2.0f, 4.0f }; // 벽(y 4.5 ~ 5.5, x -3 ~ 3) 앞이다
        round.placePlayer( kSeat, start );
        const auto walk = [&round, &rules]( const float2& position, const float2& move, float32 seconds )
        { return round.computeMove( rules, 1, position, move, seconds ); };
        NetSelfPose self;
        for ( int32 frame = 0; frame < 30; ++frame )
        {
            self.update( kFrame, true, start, start, direction, walk );
            round.move( rules, kSeat, direction, kFrame );
            const float2 served = round.getPlayers()[kSeat]._position;
            SW_EXPECT_TRUE( served._x > start._x );
            SW_REQUIRE_TRUE( float2::getDistance( served, self.computeShown( start ) ) < 1.0e-3f );
        }
        SW_EXPECT_TRUE( bGhost == ( self.computeShown( start )._y > 4.5f ) );
    }
}

/** @brief [HiddenRoleTest] 보안관은 처치 대기가 지나야 쏘고, 시민 편을 쏘면 함께 쓰러진다. 남은 시민이 줄어 임포스터가 나머지와 같아지면 시민 편인 보안관은 진다 */
SW_TEST_CASE( HiddenRoleTest, SheriffWhoShootsACrewmateFallsToo )
{
    HiddenRoleRules rules = makeRules();
    rules._playerCount    = 6;
    rules._bSheriff       = true;
    HiddenRoleRound round;
    SW_REQUIRE_TRUE( round.start( rules, HiddenRoleRole::Sheriff, 3 ) );
    round.setBotsFrozen( true );
    const auto downCrew = [&round, &rules]()
    {
        const optional<int32> crew = round.findLivingOther( HiddenRoleRole::Crew );
        if ( crew.has_value() )
            round.downPlayer( rules, *crew );
        return crew.has_value();
    };
    const optional<int32> target = round.findLivingOther( HiddenRoleRole::Crew );
    SW_REQUIRE_TRUE( target.has_value() );
    round.placePlayer( HiddenRoleRound::kLocalPlayer, float2{ 0.0f, -3.0f } ); // 나머지는 버튼 둘레라 처치 거리 밖이다
    round.placePlayer( *target, float2{ 0.5f, -3.0f } );
    SW_EXPECT_FALSE( round.attack( rules, HiddenRoleRound::kLocalPlayer ) ); // 시작은 대기 시간이 걸려 있다
    SW_EXPECT_EQUAL( 6, round.getAliveCount() );
    round.update( rules, kStep, false );
    SW_REQUIRE_TRUE( round.attack( rules, HiddenRoleRound::kLocalPlayer ) );
    SW_EXPECT_EQUAL( 4, round.getAliveCount() );
    SW_EXPECT_FALSE( round.getPlayers()[HiddenRoleRound::kLocalPlayer]._bAlive );
    SW_EXPECT_TRUE( round.getWinner() == HiddenRoleWinner::None );

    SW_REQUIRE_TRUE( downCrew() ); // 임포스터 1, 나머지 2
    SW_EXPECT_TRUE( round.getWinner() == HiddenRoleWinner::None );
    SW_REQUIRE_TRUE( downCrew() );
    SW_EXPECT_TRUE( round.getWinner() == HiddenRoleWinner::Impostor );
    SW_EXPECT_FALSE( round.isWinner( HiddenRoleRound::kLocalPlayer ) );
}

/** @brief [HiddenRoleTest] 임포스터는 처치할 때마다 대기가 다시 걸려 그 안에는 처치하지 못하고, 수가 나머지와 같아지면 이긴다 */
SW_TEST_CASE( HiddenRoleTest, ImpostorKillsAgainOnlyAfterTheCooldown )
{
    const HiddenRoleRules rules = makeRules();
    HiddenRoleRound       round;
    SW_REQUIRE_TRUE( round.start( rules, HiddenRoleRole::Impostor, 3 ) );
    round.setBotsFrozen( true );
    round.placePlayer( 0, float2{ 0.0f, -3.0f } );
    round.placePlayer( 1, float2{ 0.5f, -3.0f } );
    round.placePlayer( 2, float2{ 1.0f, -3.0f } );
    round.update( rules, kStep, false );
    SW_REQUIRE_TRUE( round.attack( rules, 0 ) );
    SW_EXPECT_EQUAL( 3, round.getAliveCount() );
    SW_EXPECT_TRUE( round.getPhase() == HiddenRolePhase::Playing );
    SW_EXPECT_FALSE( round.attack( rules, 0 ) ); // 둘째가 닿는 거리에 있어도 대기 안이다
    SW_EXPECT_EQUAL( 3, round.getAliveCount() );
    SW_EXPECT_TRUE( round.getWinner() == HiddenRoleWinner::None );

    round.update( rules, kStep, false );
    SW_REQUIRE_TRUE( round.attack( rules, 0 ) );
    SW_EXPECT_EQUAL( 2, round.getAliveCount() );
    SW_EXPECT_TRUE( round.getWinner() == HiddenRoleWinner::Impostor );
    SW_EXPECT_TRUE( round.isWinner( HiddenRoleRound::kLocalPlayer ) );
}

SW_TEST_FILE_END()

// 골프 스트로크 — 코스(높이 · 지면 · 벌타), 규칙(때 · 라이 · 벌타 · 차례 · 타수 상한 · 봇끼리의 한 판 · 결정성)과 디렉터(사람 입력 · 패 · 저장 왕복)
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/Component/GolfGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Sports/Golf/GolfCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/Golf/GolfCourse.h"
#include "Game/Framework/Kits/Genre/Sports/Golf/GolfMatch.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestGolfMatch )

using namespace sw;

namespace
{
    constexpr GameSeconds kMatchFrame{ constant::time::kDefaultFixedStepSeconds };
    constexpr int32       kStepsPerSecond = 60;
    constexpr int32       kFullHold       = 72;                    ///< 세기가 가득 차기까지(1.2 초) 누르는 걸음
    constexpr int32       kImpactStep     = 30;                    ///< 뗀 뒤 맞는 때(0.5 초)까지의 걸음
    constexpr int32       kMissedDelay    = 8;                     ///< 가장 넓은 창(0.12 초)을 벗어나는 걸음
    constexpr int32       kMaxTurnStep    = kStepsPerSecond * 60;  ///< 상대가 시간을 넘겨 포기하고도 남는 걸음
    constexpr int32       kMaxMatchStep   = kStepsPerSecond * 600; ///< 한 판이 끝나고도 남는 걸음
    constexpr int32       kStrokeLimit    = 8;
    constexpr uint32      kMatchSeed      = 7u;

    /** @brief 첫 홀의 구역만 갈아 끼우는 골프 규칙입니다. 수치는 배포 데이터와 같은 크기이고 첫 홀은 바람이 없다. */
    constexpr const utf8* kCatalogHead  = R"xml(<GolfCatalog>
        <Rules strokeLimit="8" boundsPenalty="1" shotTime="20" settleTime="1" ballTimeLimit="20" holeRadius="0.13" holeSpeed="1.8"/>
        <Ball radius="0.05" gravity="9.81" drag="0.004" spinLift="0.0003" spinDecay="0.15" bounceSpeed="0.8" restSpeed="0.08"/>
        <Swing chargeTime="1.2" impactTime="0.5" timingError="172" missPower="0.7" weakRatio="0.92" turnSpeed="30" spinSpeed="1.5" sideSpin="60">
            <Impact><Window grade="Perfect" early="0.04" late="0.04" score="100"/><Window grade="Good" early="0.12" late="0.12" score="50"/></Impact>
        </Swing>
        <Plan attemptCount="8" ballStepCount="60"/>
        <Club id="wood" name="Wood" speed="42" launchAngle="22" backSpin="60" range="125"/>
        <Club id="iron" name="Iron" speed="34" launchAngle="32" backSpin="110" range="92"/>
        <Club id="wedge" name="Wedge" speed="23.5" launchAngle="48" backSpin="120" range="52"/>
        <Club id="putter" name="Putter" speed="7" launchAngle="0" backSpin="0" range="20"/>
        <Ground id="fairway" power="1" penalty="0" green="false" color="0,1,0,1"><Surface restitution="0.35" friction="0.9" rollingDrag="5"/></Ground>
        <Ground id="bunker" power="0.65" penalty="0" green="false" color="1,1,0,1"><Surface restitution="0.05" friction="1" rollingDrag="14"/></Ground>
        <Ground id="green" power="1" penalty="0" green="true" color="0,1,0.5,1"><Surface restitution="0.25" friction="0.9" rollingDrag="1.2"/></Ground>
        <Ground id="water" power="1" penalty="1" green="false" color="0,0,1,1"><Surface restitution="0" friction="1" rollingDrag="9"/></Ground>
        <Bot id="normal" reactionTime="1" powerError="0.04" impactError="0.12"/>
        <Hole id="first" par="3" tee="0,0" pin="0,50" ground="fairway" windLimit="0">
            <Bounds min="-15,-10" max="15,80"/>
            <Zone ground="green" position="0,50" radius="10,10"/>
            <Hill position="25,20" radius="10" height="2"/>)xml";
    constexpr const utf8* kCatalogTail  = R"xml(
        </Hole>
        <Hole id="second" par="3" tee="0,0" pin="3,60" ground="fairway" windLimit="2">
            <Bounds min="-20,-10" max="20,85"/>
            <Zone ground="green" position="3,60" radius="10,9"/>
            <Hill position="12,40" radius="8" height="1"/>
        </Hole>
    </GolfCatalog>)xml";
    constexpr const utf8* kPlainHole  = "";
    constexpr const utf8* kBunkerAtTee  = R"xml(<Zone ground="bunker" position="0,0" radius="3,3"/>)xml";
    constexpr const utf8* kWaterInFront  = R"xml(<Zone ground="water" position="0,20" radius="25,12"/>)xml";
    constexpr const utf8* kWaterOverPin = R"xml(<Zone ground="water" position="0,50" radius="3,3"/>)xml";
    constexpr const utf8* kUnknownZone  = R"xml(<Zone ground="lava" position="0,20" radius="3,3"/>)xml";

    constexpr const utf8* kTeamXML = R"xml(<SportsTeamCatalog>
        <Team id="herons" name="Herons" color="0,0,1,1"><Player name="A"><Stats power="0.6" accuracy="0.6" putter="0.6"/></Player></Team>
        <Team id="larks" name="Larks" color="1,0,0,1"><Player name="B"><Stats power="0.7" accuracy="0.55" putter="0.55"/></Player></Team>
    </SportsTeamCatalog>)xml";

    /** @brief 규칙과 두 팀, 그 위의 판 하나입니다. */
    struct GolfMatchTest
    {
        GolfCatalog                                              _catalog{};
        SportsTeamCatalog                                        _teams{};
        GolfMatch                                                _match{};
        array<EnumArray<GolfEventType, int32>, SportsSide::kCount> _arrEventCount{}; ///< 쪽마다 센 사건
        vector<GolfEvent>                                        _listEvent{};

        /** @brief 첫 홀에 구역 @p pZone 을 더해 읽습니다. */
        [[nodiscard]] bool loadRules( const utf8* pZone )
        {
            string text = kCatalogHead;
            text += pZone;
            text += kCatalogTail;
            return _catalog.loadFromDetachedText( text, "GolfMatchTest" );
        }

        [[nodiscard]] bool load( const utf8* pZone ) { return loadRules( pZone ) && _teams.loadFromDetachedText( kTeamXML, "GolfMatchTest" ); }

        void open( GolfMatch& outMatch, uint32 seed ) const
        {
            outMatch.initialize( _catalog, *_catalog.getBots().find( hashed_string( "normal" ) ), *_teams.find( hashed_string( "herons" ) ), *_teams.find( hashed_string( "larks" ) ), seed );
            outMatch.start();
        }

        /** @brief 두 쪽을 모두 테스트가 치는 새 판을 `_match` 에 열고, 먼저 치는 쪽을 돌려줍니다. */
        int32 openHumanMatch()
        {
            _match = GolfMatch{};
            open( _match, kMatchSeed );
            _match.setHuman( SportsSide::kHome, true );
            _match.setHuman( SportsSide::kAway, true );
            _arrEventCount = {};
            return _match.getCurrentSide();
        }

        void advance( int32 stepCount )
        {
            for ( int32 step = 0; step < stepCount; ++step )
            {
                _match.update( kMatchFrame );
                _listEvent.clear();
                _match.pollEvents( _listEvent );
                for ( const GolfEvent& event : _listEvent )
                {
                    ++_arrEventCount[event._side][event._type];
                }
            }
        }

        /** @brief 쪽 @p side 가 겨누는 차례이고 추천 샷이 나올 때까지 갑니다. */
        [[nodiscard]] bool waitForSwing( int32 side )
        {
            const auto isReady = [&]
            { return _match.getCurrentSide() == side && _match.getPhase() == GolfPhase::Aiming && _match.getPlan()._bDone == SW_TRUE; };
            for ( int32 step = 0; step < kMaxTurnStep && isReady() == false; ++step )
            {
                advance( 1 );
            }
            return isReady();
        }

        /** @brief 날아가는 공이 서거나 들어가거나 벌타를 받을 때까지 갑니다. */
        [[nodiscard]] bool waitForBall()
        {
            for ( int32 step = 0; step < kMaxTurnStep && _match.getPhase() == GolfPhase::BallMoving; ++step )
            {
                advance( 1 );
            }
            return _match.getPhase() == GolfPhase::Settling;
        }

        /** @brief 쪽 @p side 가 @p holdStep 걸음 모았다 떼고, 맞는 때에서 @p delayStep 걸음 어긋나게 누릅니다. */
        void swing( int32 side, int32 holdStep, int32 delayStep )
        {
            GolfInput input;
            input._bSwingPressed = SW_TRUE;
            input._bSwingHeld    = SW_TRUE;
            _match.setInput( side, input );
            advance( 1 );
            input._bSwingPressed = SW_FALSE;
            _match.setInput( side, input );
            advance( holdStep - 1 );
            _match.setInput( side, GolfInput{} );
            advance( kImpactStep + delayStep );
            input._bSwingPressed = SW_TRUE;
            input._bSwingHeld    = SW_FALSE;
            _match.setInput( side, input );
            advance( 1 );
        }

        /** @brief 새 판의 첫 샷을 치고, 막 떠난 공의 속도를 돌려줍니다. */
        float3 strikeFirstShot( int32 holdStep, int32 delayStep )
        {
            const int32 side = openHumanMatch();
            SW_EXPECT_TRUE( waitForSwing( side ) );
            swing( side, holdStep, delayStep );
            SW_EXPECT_TRUE( _match.getPhase() == GolfPhase::BallMoving );
            return _match.getBall()._velocity;
        }

        int32 countEvents( GolfEventType type ) const { return _arrEventCount[SportsSide::kHome][type] + _arrEventCount[SportsSide::kAway][type]; }
    };
} // namespace

/** @brief [GolfMatchTest] 코스는 언덕의 높이와 기울기, 자리마다의 지면, 물과 경계 밖의 벌타를 답한다 */
SW_TEST_CASE_F( GolfMatchTest, CourseAnswersHeightGroundAndPenalty )
{
    SW_REQUIRE_TRUE( loadRules( kWaterInFront ) );
    GolfCourse course;
    course.initialize( _catalog, _catalog.getHoles().front(), float3{} );
    SW_EXPECT_NEAR( 2.0f, course.computeHeight( float3{ 25.0f, 0.0f, 20.0f } ), 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, course.computeHeight( float3{ 15.0f, 0.0f, 20.0f } ), 1.0e-4f );
    BallContact contact;
    SW_REQUIRE_TRUE( course.tryFindContact( float3{ 20.0f, 0.0f, 20.0f }, 0.05f, contact ) );
    SW_EXPECT_TRUE( contact._normal._x < 0.0f ); // 언덕 왼쪽 비탈은 왼쪽을 본다
    SW_EXPECT_FALSE( course.tryFindContact( float3{ 0.0f, 1.0f, 0.0f }, 0.05f, contact ) );

    SW_EXPECT_TRUE( course.getGround( course.getPin() )._bGreen );
    SW_EXPECT_EQUAL( 0, course.computePenalty( float3{ 0.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_EQUAL( 1, course.computePenalty( float3{ 0.0f, 0.0f, 20.0f } ) );
    SW_EXPECT_EQUAL( 1, course.computePenalty( float3{ 16.0f, 0.0f, 0.0f } ) );
}

/** @brief [GolfMatchTest] 핀이 물에 잠긴 홀과 없는 지면을 적은 홀은 읽지 않는다 */
SW_TEST_CASE_F( GolfMatchTest, CatalogRefusesUnplayableHoles )
{
    SW_EXPECT_LOG( "GolfCatalog.BadHolePlacement" );
    SW_EXPECT_FALSE( loadRules( kWaterOverPin ) );
    SW_EXPECT_LOG( "GolfCatalog.BadZone" );
    SW_EXPECT_LOG( "GolfCatalog.UnknownGround" );
    SW_EXPECT_FALSE( loadRules( kUnknownZone ) );
}

/** @brief [GolfMatchTest] 맞는 때에 누르면 겨눈 대로 가고, 이르면 왼쪽 · 늦으면 오른쪽으로 돌며, 창을 벗어나면 세기도 준다 */
SW_TEST_CASE_F( GolfMatchTest, ImpactTimingDecidesDirectionAndPower )
{
    constexpr int32 kHold = 48;
    SW_REQUIRE_TRUE( load( kPlainHole ) );
    const float3 perfect = strikeFirstShot( kHold, 0 );
    SW_EXPECT_NEAR( 0.0f, perfect._x, 1.0e-3f );
    SW_EXPECT_TRUE( perfect._y > 0.0f && perfect._z > 0.0f );

    const float3 good = strikeFirstShot( kHold, 5 );
    SW_EXPECT_TRUE( good._x > 0.0f );
    SW_EXPECT_NEAR( perfect.getLength(), good.getLength(), 1.0e-2f );
    SW_EXPECT_EQUAL( 0, countEvents( GolfEventType::ShotMissed ) );

    const float3 late = strikeFirstShot( kHold, kMissedDelay );
    SW_EXPECT_TRUE( late._x > good._x );
    SW_EXPECT_NEAR( perfect.getLength() * 0.7f, late.getLength(), 1.0e-2f );
    SW_EXPECT_EQUAL( 1, countEvents( GolfEventType::ShotMissed ) );
    SW_EXPECT_TRUE( strikeFirstShot( kHold, -kMissedDelay )._x < 0.0f );
}

/** @brief [GolfMatchTest] 벙커에 놓인 공은 같은 스윙에도 지면의 비율만큼 느리게 떠난다 */
SW_TEST_CASE_F( GolfMatchTest, LieTakesPowerAway )
{
    constexpr int32 kHold = 48;
    SW_REQUIRE_TRUE( load( kPlainHole ) );
    const float32 plainSpeed = strikeFirstShot( kHold, 0 ).getLength();
    SW_REQUIRE_TRUE( load( kBunkerAtTee ) );
    SW_EXPECT_NEAR( plainSpeed * 0.65f, strikeFirstShot( kHold, 0 ).getLength(), 1.0e-2f );
}

/** @brief [GolfMatchTest] 물과 경계 밖은 벌타를 더하고 공을 친 자리로 돌려놓는다 */
SW_TEST_CASE_F( GolfMatchTest, WaterAndOutOfBoundsCostAStroke )
{
    SW_REQUIRE_TRUE( load( kWaterInFront ) );
    const int32 waterSide = openHumanMatch();
    SW_REQUIRE_TRUE( waitForSwing( waterSide ) );
    const float3 tee = _match.getPlayers()[waterSide]._ball;
    swing( waterSide, kFullHold / 2, 0 );
    SW_REQUIRE_TRUE( waitForBall() );
    SW_EXPECT_EQUAL( 1, _arrEventCount[waterSide][GolfEventType::PenaltyTaken] );
    SW_EXPECT_EQUAL( 2, _match.getPlayers()[waterSide]._strokes );
    SW_EXPECT_TRUE( _match.getPlayers()[waterSide]._ball == tee );

    SW_REQUIRE_TRUE( load( kPlainHole ) );
    const int32 outSide = openHumanMatch();
    SW_REQUIRE_TRUE( waitForSwing( outSide ) );
    GolfInput turn;
    turn._turn = 1.0f;
    _match.setInput( outSide, turn );
    advance( kStepsPerSecond * 3 ); // 초마다 30 도라 옆을 본다
    swing( outSide, 60, 0 );
    SW_REQUIRE_TRUE( waitForBall() );
    SW_EXPECT_EQUAL( 1, _arrEventCount[outSide][GolfEventType::PenaltyTaken] );
    SW_EXPECT_EQUAL( 2, _match.getPlayers()[outSide]._strokes );
}

/** @brief [GolfMatchTest] 벌타를 포함한 타수가 상한에 닿으면 공을 집고 상한만 적는다 */
SW_TEST_CASE_F( GolfMatchTest, StrokeLimitEndsTheHole )
{
    SW_REQUIRE_TRUE( load( kWaterInFront ) );
    const int32 side = openHumanMatch();
    for ( int32 shot = 0; shot < kStrokeLimit / 2; ++shot )
    {
        SW_REQUIRE_TRUE( waitForSwing( side ) );
        swing( side, kFullHold / 2, 0 );
        SW_REQUIRE_TRUE( waitForBall() );
    }
    SW_EXPECT_EQUAL( kStrokeLimit / 2, _arrEventCount[side][GolfEventType::PenaltyTaken] );
    SW_EXPECT_EQUAL( 1, _arrEventCount[side][GolfEventType::HoleAbandoned] );
    SW_EXPECT_EQUAL( kStrokeLimit, _match.getPlayers()[side]._strokes );
}

/** @brief [GolfMatchTest] 구멍에서 먼 쪽이 먼저 친다 — 가까이 보낸 뒤에는 상대 차례이고, 거의 안 움직인 쪽은 이어서 친다 */
SW_TEST_CASE_F( GolfMatchTest, FartherBallPlaysFirst )
{
    SW_REQUIRE_TRUE( load( kPlainHole ) );
    const int32 first  = openHumanMatch();
    const int32 second = SportsSide::kCount - 1 - first;
    SW_REQUIRE_TRUE( waitForSwing( first ) );
    swing( first, 60, 0 );
    SW_REQUIRE_TRUE( waitForBall() );
    advance( kStepsPerSecond + 2 ); // 다음 차례까지 1 초다
    SW_EXPECT_TRUE( _match.getPhase() == GolfPhase::Aiming );
    SW_EXPECT_EQUAL( second, _match.getCurrentSide() );

    SW_REQUIRE_TRUE( waitForSwing( second ) );
    swing( second, 2, 0 );
    SW_REQUIRE_TRUE( waitForBall() );
    advance( kStepsPerSecond + 2 );
    SW_EXPECT_EQUAL( second, _match.getCurrentSide() );
}

/** @brief [GolfMatchTest] 추천 세기로 제때 치면 몇 타 안에 구멍에 들어간다 */
SW_TEST_CASE_F( GolfMatchTest, FollowingThePlanHolesOut )
{
    constexpr int32 kMaxShot = 4;
    SW_REQUIRE_TRUE( load( kPlainHole ) );
    const int32 side = openHumanMatch();
    for ( int32 shot = 0; shot < kMaxShot && _arrEventCount[side][GolfEventType::HoleCompleted] == 0; ++shot )
    {
        SW_REQUIRE_TRUE( waitForSwing( side ) );
        swing( side, static_cast<int32>( MathUtil::round( _match.getPlan()._best._power * static_cast<float32>( kFullHold ) ) ), 0 );
        SW_REQUIRE_TRUE( waitForBall() );
    }
    SW_EXPECT_EQUAL( 1, _arrEventCount[side][GolfEventType::HoleCompleted] );
    SW_EXPECT_EQUAL( 0, _arrEventCount[side][GolfEventType::PenaltyTaken] );
}

/** @brief [GolfMatchTest] 아무도 치지 않으면 두 쪽 모두 홀마다 시간을 넘겨 상한을 적고, 합이 같아 비긴다 */
SW_TEST_CASE_F( GolfMatchTest, IdlePlayersAbandonEveryHoleAndDraw )
{
    SW_REQUIRE_TRUE( load( kPlainHole ) );
    open( _match, kMatchSeed );
    _match.setBotsHeld( true );
    advance( kStepsPerSecond * 19 );
    SW_EXPECT_EQUAL( 0, countEvents( GolfEventType::HoleAbandoned ) );
    advance( kStepsPerSecond * 70 ); // 차례 넷이 21 초씩이다
    SW_EXPECT_TRUE( _match.isOver() );
    SW_EXPECT_FALSE( _match.getMatch().getWinningTeam().has_value() );
    SW_EXPECT_EQUAL( 0, countEvents( GolfEventType::ShotTaken ) );
    SW_EXPECT_EQUAL( 4, countEvents( GolfEventType::HoleAbandoned ) );
    SW_EXPECT_EQUAL( kStrokeLimit * 2, _match.computeTotalStrokes( SportsSide::kHome ) );
}

/** @brief [GolfMatchTest] 봇끼리의 판은 홀을 마치며 끝나고, 이긴 쪽은 마칠 수 있는 가장 적은 타수도 적다 — 뒤집을 수 없으면 진 쪽의 공이 남은 채 끝난다 */
SW_TEST_CASE_F( GolfMatchTest, BotsPlayAWholeMatch )
{
    SW_REQUIRE_TRUE( load( kPlainHole ) );
    open( _match, kMatchSeed );
    for ( int32 step = 0; step < kMaxMatchStep && _match.isOver() == false; ++step )
    {
        advance( 1 );
    }
    SW_REQUIRE_TRUE( _match.isOver() );
    SW_EXPECT_TRUE( countEvents( GolfEventType::HoleCompleted ) > 0 );
    // 홀을 마치지 못한 쪽은 적어도 한 타를 더 쳐야 한다
    const auto computeMinStrokes = [this]( int32 side )
    { return _match.computeTotalStrokes( side ) + ( _match.getPlayers()[side]._bDone == SW_TRUE ? 0 : 1 ); };
    const int32           home   = computeMinStrokes( SportsSide::kHome );
    const int32           away   = computeMinStrokes( SportsSide::kAway );
    const optional<int32> winner = _match.getMatch().getWinningTeam();
    SW_EXPECT_TRUE( ( home != away ) == winner.has_value() );
    if ( winner.has_value() )
        SW_EXPECT_EQUAL( home < away ? SportsSide::kHome : SportsSide::kAway, *winner );
}

/** @brief [GolfMatchTest] 같은 시드와 입력은 같은 상태이고, 도중에 저장해 이어도 같다 */
SW_TEST_CASE_F( GolfMatchTest, SameSeedAndInputGiveTheSameState )
{
    SW_REQUIRE_TRUE( load( kWaterInFront ) );
    const auto setup = [this]( GolfMatch& match ) -> bool
    {
        open( match, kMatchSeed );
        match.setHuman( SportsSide::kHome, true );
        return true;
    };
    const auto step = []( GolfMatch& match, int32 stepIndex )
    {
        const int32 beat = stepIndex % 200;
        GolfInput   input;
        input._turn          = beat < 20 ? 0.5f : 0.0f;
        input._curve         = beat < 60 ? 0.4f : -0.4f;
        input._lift          = beat < 90 ? 0.3f : -0.2f;
        input._bClubPressed  = stepIndex % 500 == 5 ? SW_TRUE : SW_FALSE;
        input._bSwingPressed = beat == 90 || beat == 170 ? SW_TRUE : SW_FALSE;
        input._bSwingHeld    = 90 <= beat && beat < 140 ? SW_TRUE : SW_FALSE;
        match.setInput( SportsSide::kHome, input );
        match.update( kMatchFrame );
    };
    SW_EXPECT_TRUE( StateBytesTestUtil::isDeterministic<GolfMatch>( setup, step, kStepsPerSecond * 40 ) );
}

namespace
{
    /** @brief 두 표를 건 게임 범위와 골프 디렉터 하나입니다. */
    struct GolfGameModeTest : GolfMatchTest
    {
        RecordingSoundPlayer              _soundPlayer{};
        SubsystemCollection               _scope{};
        unique_ptr<game::ScopedGameScope> _pScopeBinding{};
        GameObjectManager                 _manager{};
        GolfGameModeComponent*            _pGameMode{ nullptr };

        GolfGameModeTest()
        {
            SW_REQUIRE_TRUE( load( kPlainHole ) );
            const bool bRegistered = _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const GolfCatalog>( &_catalog );
            SW_REQUIRE_TRUE( bRegistered && _scope.registerBorrowed<const SportsTeamCatalog>( &_teams ) );
            _pScopeBinding = make_unique<game::ScopedGameScope>( _scope );
            _pGameMode     = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<GolfGameModeComponent>();
            SW_REQUIRE_NOT_NULL( _pGameMode );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_homeTeam", "herons" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_awayTeam", "larks" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_difficulty", "normal" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_resultHold", "0.5" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_seed", "7" ) );
        }

        void advanceFrames( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( kMatchFrame );
            }
        }
    };
} // namespace

/** @brief [GolfGameModeTest] 사람은 안방 팀만 치고, 판이 열리기 전의 입력은 거절한다 */
SW_TEST_CASE_F( GolfGameModeTest, OnlyTheHomeSideTakesPlayerInput )
{
    SW_EXPECT_FALSE( _pGameMode->submitPlayerInput( SportsSide::kHome, GolfInput{} ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advanceFrames( 1 );
    SW_EXPECT_TRUE( _pGameMode->submitPlayerInput( SportsSide::kHome, GolfInput{} ) );
    SW_EXPECT_FALSE( _pGameMode->submitPlayerInput( SportsSide::kAway, GolfInput{} ) );
    _manager.endPlay();
}

/** @brief [GolfGameModeTest] 난이도 이름이 표에 없으면 판을 열지 않는다 */
SW_TEST_CASE_F( GolfGameModeTest, UnknownDifficultyDoesNotOpenTheMatch )
{
    SW_EXPECT_LOG( "Golf.UnknownDifficulty" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_difficulty", "legend" ) );
    _manager.beginPlay();
    SW_EXPECT_FALSE( _pGameMode->isStarted() );
    _manager.endPlay();
}

/** @brief [GolfGameModeTest] 사람이 손을 놓고 있으면 타수가 많아 지고, 디렉터는 미니게임을 한 번 끝낸다(흐름이 없으면 오류) */
SW_TEST_CASE_F( GolfGameModeTest, IdlePlayerLoses )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    for ( int32 frame = 0; frame < kMaxMatchStep && _pGameMode->getMatch().isOver() == false; ++frame )
    {
        advanceFrames( 1 );
    }
    SW_REQUIRE_TRUE( _pGameMode->getMatch().isOver() );
    SW_EXPECT_TRUE( _pGameMode->getHomeScore() > _pGameMode->getAwayScore() );
    SW_EXPECT_TRUE( _pGameMode->getMatchResult() == MatchResult::Lose );
    SW_EXPECT_FALSE( _pGameMode->isAcceptingInput() );
    advanceFrames( kStepsPerSecond ); // 결과 0.5 초를 넘긴다
    _manager.endPlay();
}

/** @brief [GolfGameModeTest] 쓴 상태를 되살리면 타수 · 남은 시간 · 공이 그때로 돌아가고, 이어서 간다 */
SW_TEST_CASE_F( GolfGameModeTest, StateRoundTripsThroughTheDirector )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advanceFrames( kStepsPerSecond * 25 );
    const float3  ballPosition = _pGameMode->getMatch().getBall()._position;
    const float32 remaining    = _pGameMode->computeBoard()._remaining;
    const int32   homeScore    = _pGameMode->getHomeScore();
    const int32   awayScore    = _pGameMode->getAwayScore();
    vector<uint8> bytes        = StateBytesTestUtil::computeStateBytes( *_pGameMode );
    const vector<uint8> saved  = bytes;
    advanceFrames( kStepsPerSecond * 5 );
    sw::ComponentStateCodec::restoreComponent( *_pGameMode, std::move( bytes ) );
    SW_EXPECT_TRUE( _pGameMode->getMatch().getBall()._position == ballPosition );
    SW_EXPECT_NEAR( remaining, _pGameMode->computeBoard()._remaining, 1.0e-4f );
    SW_EXPECT_EQUAL( homeScore, _pGameMode->getHomeScore() );
    SW_EXPECT_EQUAL( awayScore, _pGameMode->getAwayScore() );
    SW_EXPECT_TRUE( StateBytesTestUtil::computeStateBytes( *_pGameMode ) == saved );
    _manager.endPlay();
}

SW_TEST_FILE_END()

// 축구 5대5 — 규칙(겨눈 슛 · 감아차기 · 골키퍼 · 패스 · 태클과 프리킥 · 골든골 · 비김 · 봇끼리의 한 판 · 결정성)과 디렉터(사람 입력 · 승 · 패 · 저장 왕복)
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Sports/Soccer/Component/SoccerGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Sports/Soccer/SoccerCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/Soccer/SoccerMatch.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestSoccerMatch )

using namespace sw;

namespace
{
    constexpr GameSeconds kMatchFrame{ constant::time::kDefaultFixedStepSeconds };
    constexpr int32       kStepsPerSecond = 60;
    constexpr int32       kHalfPowerHold  = 18;                    ///< 슛의 세기가 반(0.3 초)이 될 때까지 누르는 걸음
    constexpr int32       kMaxMatchStep   = kStepsPerSecond * 400; ///< 한 판이 끝나고도 남는 걸음
    constexpr uint32      kMatchSeed      = 7u;
    constexpr int32       kAwayKeeper     = SoccerMatch::kTeamSize;
    constexpr int32       kAwayKicker      = SoccerMatch::kTeamSize + 1; ///< 원정 팀의 킥오프를 받는 선수

    /** @brief `<Period>` 줄만 갈아 끼우는 축구 규칙입니다. 수치는 배포 데이터와 같은 크기다. */
    constexpr const utf8* kCatalogHead = R"(<SoccerCatalog>
        <Rules deadBallTime="1.5" freeKickGap="3"/>)";
    constexpr const utf8* kFullPeriod  = R"(<Period periodCount="2" periodLength="90" overtimeLength="60"/>)";
    constexpr const utf8* kShortPeriod = R"(<Period periodCount="2" periodLength="1" overtimeLength="60"/>)";
    constexpr const utf8* kCatalogTail = R"(
        <Field halfWidth="10" halfLength="16" roofHeight="6" goalHalfWidth="2" goalHeight="2" goalDepth="1.2">
            <FloorSurface restitution="0.6" friction="0.6" rollingDrag="1.3"/>
            <WallSurface restitution="0.65" friction="0.3" rollingDrag="1.3"/>
            <NetSurface restitution="0.1" friction="0.6" rollingDrag="3"/>
            <KickOff position="-2.5,-3.5"/><KickOff position="2.5,-3.5"/><KickOff position="-5,-9"/><KickOff position="5,-9"/>
            <Spot position="-3.5,8"/><Spot position="4,6"/><Spot position="-6,0"/><Spot position="3,-4"/>
        </Field>
        <Ball radius="0.105" gravity="9.81" drag="0.0116" spinLift="0.004" spinDecay="0.1" bounceSpeed="0.5" restSpeed="0.15"/>
        <Body acceleration="20" bodyRadius="0.35"/>
        <Shot chargeTime="0.6" maxHoldTime="1" minSpeed="12" maxSpeed="23" minHeight="0.25" maxHeight="1.5" postInset="0.3" distanceError="0.055" powerError="0.5" pressureError="0.5" pressureRadius="1.6" curlSpin="45"/>
        <Handling minSpeed="4" maxSpeed="6.4" carrySpeedRatio="0.8" carryOffset="0.45" controlRadius="0.8" interceptRadius="0.4" controlHeight="1" controlSpeed="14" bodyHeight="1.8" bodyRestitution="0.35" kickDelay="0.35"
                  passArriveSpeed="5" passError="0.16" tackleRadius="1.25" tackleChance="0.35" tackleCooldown="1.1" recoverTime="0.6" foulChance="0.4" behindDot="0.5" switchTime="0.25"/>
        <Keeper standDistance="1.1" minReach="0.7" maxReach="1.1" handHeight="2.3" minCatchSpeed="11" maxCatchSpeed="22" parrySpeedRatio="0.7" parryRise="0.3" parryForward="0.6" holdTime="1" claimRadius="4.5"/>
        <Bot id="normal" thinkInterval="0.2" reactionTime="0.2" shotRange="10.5" shotOpenness="1.3" closeRange="6" curlChance="0.3" passChance="0.3" tackleTryChance="0.3" dodgeRadius="2.2" markDistance="1.6" pressDistance="0.7" followRatio="0.6"
             driveDistance="4" dodgeOffset="3" passOpenness="0.5" forwardBonus="0.25" minShotPower="0.25" powerSpread="0.6" minAim="0.3" shotAngleSlope="1.6" shotAngleWidth="1"/>
    </SoccerCatalog>)";

    constexpr const utf8* kTeamXML = R"(<SportsTeamCatalog>
        <Team id="foxes" name="Foxes" color="0,0,1,1">
            <Player name="A"><Stats speed="0.5" shooting="0.3" passing="0.6" tackling="0.4" keeping="0.7"/></Player>
            <Player name="B"><Stats speed="0.7" shooting="0.72" passing="0.55" tackling="0.4" keeping="0.1"/></Player>
            <Player name="C"><Stats speed="0.6" shooting="0.62" passing="0.66" tackling="0.5" keeping="0.1"/></Player>
            <Player name="D"><Stats speed="0.55" shooting="0.45" passing="0.7" tackling="0.62" keeping="0.1"/></Player>
            <Player name="E"><Stats speed="0.5" shooting="0.4" passing="0.55" tackling="0.75" keeping="0.1"/></Player>
        </Team>
        <Team id="herons" name="Herons" color="1,0,0,1">
            <Player name="F"><Stats speed="0.5" shooting="0.3" passing="0.55" tackling="0.4" keeping="0.68"/></Player>
            <Player name="G"><Stats speed="0.66" shooting="0.7" passing="0.58" tackling="0.42" keeping="0.1"/></Player>
            <Player name="H"><Stats speed="0.64" shooting="0.6" passing="0.64" tackling="0.48" keeping="0.1"/></Player>
            <Player name="I"><Stats speed="0.52" shooting="0.48" passing="0.68" tackling="0.64" keeping="0.1"/></Player>
            <Player name="J"><Stats speed="0.52" shooting="0.38" passing="0.56" tackling="0.74" keeping="0.1"/></Player>
        </Team>
    </SportsTeamCatalog>)";

    /** @brief 규칙과 두 팀, 그 위의 판 하나입니다. */
    struct SoccerMatchTest
    {
        SoccerCatalog                     _catalog{};
        SportsTeamCatalog                 _teams{};
        SoccerMatch                       _match{};
        EnumArray<SoccerEventType, int32> _arrEventCount{}; ///< 두 팀의 사건을 함께 센 수
        vector<SoccerEvent>               _listEvent{};

        [[nodiscard]] bool load( const utf8* pPeriod )
        {
            string text = kCatalogHead;
            text += pPeriod;
            text += kCatalogTail;
            return _catalog.loadFromDetachedText( text, "SoccerMatchTest" ) && _teams.loadFromDetachedText( kTeamXML, "SoccerMatchTest" );
        }

        void open( SoccerMatch& outMatch, uint32 seed ) const
        {
            outMatch.initialize( _catalog, *_catalog.getBots().find( hashed_string( "normal" ) ), *_teams.find( hashed_string( "foxes" ) ), *_teams.find( hashed_string( "herons" ) ), seed );
            outMatch.start();
        }

        /** @brief 사람이 안방 팀을 몰고 봇은 모두 서 있는 새 판을 `_match` 에 엽니다. 센 사건도 비운다. */
        void openHeldMatch( uint32 seed )
        {
            _match         = SoccerMatch{};
            _arrEventCount = EnumArray<SoccerEventType, int32>{};
            open( _match, seed );
            _match.setHuman( SportsSide::kHome, true );
            _match.setBotsHeld( true );
        }

        void advance( int32 stepCount )
        {
            for ( int32 step = 0; step < stepCount; ++step )
            {
                _match.update( kMatchFrame );
                _listEvent.clear();
                _match.pollEvents( _listEvent );
                for ( const SoccerEvent& event : _listEvent )
                {
                    ++_arrEventCount[event._type];
                }
            }
        }

        const FieldPlayer& getActiveBody() const { return _match.getPlayers()[_match.getActivePlayer( SportsSide::kHome )]._body; }

        /** @brief 안방 팀의 조작 선수를 땅 자리 @p target 으로 몹니다. */
        void walkTo( const float3& target )
        {
            constexpr float32 kCloseEnough = 0.1f;
            constexpr float32 kSlowRadius  = 0.5f;
            for ( int32 step = 0; step < kStepsPerSecond * 10; ++step )
            {
                const float3 offset = ( target - getActiveBody()._position ).getHorizontal();
                if ( offset.getLength() <= kCloseEnough )
                    break;
                const float3 move = offset * ( 1.0f / MathUtil::max( offset.getLength(), kSlowRadius ) );
                SoccerInput  input;
                input._moveX = move._x;
                input._moveZ = move._z;
                _match.setInput( SportsSide::kHome, input );
                advance( 1 );
            }
            _match.setInput( SportsSide::kHome, SoccerInput{} );
        }

        /** @brief 안방 팀의 조작 선수가 @p aim 쪽을 겨누고 슛을 @p holdStep 걸음 눌렀다 뗍니다. */
        void shoot( int32 holdStep, float32 aim, bool bCurl )
        {
            SoccerInput input;
            input._moveX         = aim;
            input._bCurlHeld     = bCurl ? SW_TRUE : SW_FALSE;
            input._bShootPressed = SW_TRUE;
            input._bShootHeld    = SW_TRUE;
            _match.setInput( SportsSide::kHome, input );
            advance( 1 );
            input._bShootPressed = SW_FALSE;
            _match.setInput( SportsSide::kHome, input );
            advance( holdStep - 1 );
            input._bShootHeld = SW_FALSE;
            _match.setInput( SportsSide::kHome, input );
            advance( 1 );
            _match.setInput( SportsSide::kHome, SoccerInput{} );
        }

        /** @brief 골에서 8 m 앞으로 몰고 가 오른쪽 구석에 넣습니다. 상대가 서 있으면 늘 들어간다. */
        void scoreHomeGoal( bool bCurl )
        {
            walkTo( float3::UnitZ * 8.0f );
            shoot( kHalfPowerHold, 1.0f, bCurl );
        }

        int32 getScore( int32 side ) const { return _match.getMatch().findTeam( side )->_score; }
    };
} // namespace

/** @brief [SoccerMatchTest] 구석을 겨눈 슛은 서 있는 골키퍼가 닿지 못해 들어가고, 감아 찬 공은 옆으로 돌며, 넣은 뒤에는 상대가 킥오프한다 */
SW_TEST_CASE_F( SoccerMatchTest, CornerShotScores )
{
    SW_REQUIRE_TRUE( load( kFullPeriod ) );
    for ( uint32 seed = 1; seed <= 5; ++seed )
    {
        for ( const bool bCurl : { false, true } )
        {
            openHeldMatch( seed );
            scoreHomeGoal( bCurl );
            SW_EXPECT_EQUAL( bCurl, _match.getBall()._spin._y < 0.0f ); // 오른쪽 기둥 밖으로 돌았다 안으로 휜다
            advance( kStepsPerSecond * 4 );
            SW_EXPECT_EQUAL( 1, getScore( SportsSide::kHome ) );
            SW_EXPECT_EQUAL( 1, _arrEventCount[SoccerEventType::ShotTaken] );
            SW_EXPECT_EQUAL( kAwayKicker, _match.findCarrier().value_or( 0 ) );
        }
    }
}

/** @brief [SoccerMatchTest] 가운데로 찬 슛은 골키퍼가 잡고, 잠시 뒤 편에게 굴려 준다 */
SW_TEST_CASE_F( SoccerMatchTest, KeeperCatchesTheCentralShot )
{
    SW_REQUIRE_TRUE( load( kFullPeriod ) );
    openHeldMatch( kMatchSeed );
    walkTo( float3::UnitZ * 8.0f );
    shoot( kHalfPowerHold, 0.0f, false );
    advance( kStepsPerSecond * 3 / 4 );
    SW_EXPECT_EQUAL( 1, _arrEventCount[SoccerEventType::Saved] );
    SW_EXPECT_EQUAL( 0, getScore( SportsSide::kHome ) );
    SW_EXPECT_EQUAL( kAwayKeeper, _match.findCarrier().value_or( 0 ) );
    SW_EXPECT_FALSE( SoccerMatch::isKeeper( _match.getActivePlayer( SportsSide::kAway ) ) );
    advance( kStepsPerSecond );
    SW_EXPECT_EQUAL( 1, _arrEventCount[SoccerEventType::Passed] );
}

/** @brief [SoccerMatchTest] 패스는 미는 쪽의 편에게 굴러가고, 사람의 조작도 그 선수로 넘어간다 */
SW_TEST_CASE_F( SoccerMatchTest, PassMovesTheControlToTheReceiver )
{
    SW_REQUIRE_TRUE( load( kFullPeriod ) );
    openHeldMatch( kMatchSeed );
    SW_EXPECT_EQUAL( 1, _match.getActivePlayer( SportsSide::kHome ) );
    SoccerInput input;
    input._moveX        = 0.7f;
    input._moveZ        = -0.7f;
    input._bPassPressed = SW_TRUE;
    _match.setInput( SportsSide::kHome, input );
    advance( 1 );
    _match.setInput( SportsSide::kHome, SoccerInput{} );
    advance( kStepsPerSecond * 2 );
    SW_EXPECT_EQUAL( 1, _arrEventCount[SoccerEventType::Passed] );
    SW_EXPECT_EQUAL( 2, _match.findCarrier().value_or( 0 ) );
    SW_EXPECT_EQUAL( 2, _match.getActivePlayer( SportsSide::kHome ) );
}

/** @brief [SoccerMatchTest] 뒤에서 한 태클은 빼앗거나 헛치거나 반칙이고, 반칙이면 그 자리의 프리킥에서 상대가 물러난다 */
SW_TEST_CASE_F( SoccerMatchTest, TackleFromBehindRisksAFreeKick )
{
    SW_REQUIRE_TRUE( load( kFullPeriod ) );
    int32 stolenCount = 0;
    int32 foulCount   = 0;
    for ( uint32 seed = 1; seed <= 12; ++seed )
    {
        openHeldMatch( seed );
        scoreHomeGoal( false );
        for ( int32 step = 0; step < kStepsPerSecond * 10 && _match.findCarrier() != kAwayKicker; ++step )
        {
            advance( 1 );
        }
        // 공을 든 상대는 가운데에서 -Z 를 보고 서 있다. 옆으로 돌아 등 뒤에 선다.
        walkTo( float3{ 2.0f, 0.0f, 1.5f } );
        walkTo( float3{ 0.0f, 0.0f, 1.2f } );
        const float3 victim = _match.getPlayers()[kAwayKicker]._body._position;
        SoccerInput  input;
        input._bPassPressed = SW_TRUE;
        _match.setInput( SportsSide::kHome, input );
        advance( 1 );
        _match.setInput( SportsSide::kHome, SoccerInput{} );
        stolenCount += _arrEventCount[SoccerEventType::Stolen];
        if ( _arrEventCount[SoccerEventType::Foul] == 0 )
            continue;
        ++foulCount;
        SW_EXPECT_TRUE( _match.isDeadBall() );
        SW_EXPECT_FALSE( _match.getClock().isRunning() );
        advance( kStepsPerSecond * 3 / 2 + 1 );
        SW_EXPECT_EQUAL( kAwayKicker, _match.findCarrier().value_or( 0 ) );
        SW_EXPECT_TRUE( _match.getPlayers()[kAwayKicker]._body._position == victim );
        SW_EXPECT_TRUE( float3::getHorizontalDistance( getActiveBody()._position, victim ) > 2.9f );
    }
    SW_EXPECT_TRUE( stolenCount > 0 );
    SW_EXPECT_TRUE( foulCount > 0 );
}

/** @brief [SoccerMatchTest] 동점으로 끝나면 연장이고, 먼저 넣은 쪽이 그 자리에서 이긴다 */
SW_TEST_CASE_F( SoccerMatchTest, GoldenGoalWinsOvertime )
{
    SW_REQUIRE_TRUE( load( kShortPeriod ) );
    openHeldMatch( kMatchSeed );
    advance( kStepsPerSecond * 11 / 2 );
    SW_EXPECT_TRUE( _match.getClock().isOvertime() );
    SW_EXPECT_EQUAL( 2, _arrEventCount[SoccerEventType::PeriodEnded] );
    SW_EXPECT_FALSE( _match.isOver() );
    scoreHomeGoal( false );
    advance( kStepsPerSecond );
    SW_EXPECT_TRUE( _match.isOver() );
    SW_EXPECT_TRUE( _match.getMatch().getWinningTeam() == SportsSide::kHome );
}

/** @brief [SoccerMatchTest] 연장에서도 아무도 넣지 못하면 비긴다 */
SW_TEST_CASE_F( SoccerMatchTest, GoallessOvertimeIsADraw )
{
    SW_REQUIRE_TRUE( load( kShortPeriod ) );
    openHeldMatch( kMatchSeed );
    advance( kStepsPerSecond * 70 );
    SW_EXPECT_TRUE( _match.isOver() );
    SW_EXPECT_FALSE( _match.getMatch().getWinningTeam().has_value() );
    SW_EXPECT_EQUAL( 3, _arrEventCount[SoccerEventType::PeriodEnded] );
}

/** @brief [SoccerMatchTest] 봇끼리의 판은 슛 · 골 · 패스 · 빼앗기 · 선방이 모두 나오고, 공이 경기장을 벗어나지 않으며 끝난다 */
SW_TEST_CASE_F( SoccerMatchTest, BotsPlayAWholeMatch )
{
    constexpr float32 kTolerance = 0.05f;
    SW_REQUIRE_TRUE( load( kFullPeriod ) );
    open( _match, kMatchSeed );
    const SoccerFieldDef& field   = _catalog.getField();
    bool                  bInside = true;
    for ( int32 step = 0; step < kMaxMatchStep && _match.isOver() == false; ++step )
    {
        advance( 1 );
        const float3& ball = _match.getBall()._position;
        bInside            = bInside && MathUtil::abs( ball._x ) <= field._halfWidth + kTolerance && MathUtil::abs( ball._z ) <= field._halfLength + field._goalDepth + kTolerance;
        bInside            = bInside && 0.0f <= ball._y && ball._y <= field._roofHeight + kTolerance;
    }
    SW_REQUIRE_TRUE( _match.isOver() );
    SW_EXPECT_TRUE( bInside );
    SW_EXPECT_EQUAL( getScore( SportsSide::kHome ) + getScore( SportsSide::kAway ), _arrEventCount[SoccerEventType::Scored] );
    for ( const SoccerEventType type : { SoccerEventType::ShotTaken, SoccerEventType::Scored, SoccerEventType::Passed, SoccerEventType::Stolen, SoccerEventType::Saved } )
    {
        SW_EXPECT_TRUE( _arrEventCount[type] > 0 );
    }
}

/** @brief [SoccerMatchTest] 같은 시드와 입력은 같은 상태이고, 도중에 저장해 이어도 같다 */
SW_TEST_CASE_F( SoccerMatchTest, SameSeedAndInputGiveTheSameState )
{
    SW_REQUIRE_TRUE( load( kFullPeriod ) );
    const auto setup = [this]( SoccerMatch& match ) -> bool
    {
        open( match, kMatchSeed );
        match.setHuman( SportsSide::kHome, true );
        return true;
    };
    const auto step = []( SoccerMatch& match, int32 stepIndex )
    {
        SoccerInput input;
        input._moveX         = ( stepIndex / 40 ) % 2 == 0 ? 1.0f : -1.0f;
        input._moveZ         = ( stepIndex / 25 ) % 3 == 0 ? -0.5f : 1.0f;
        input._bShootPressed = stepIndex % 180 == 90 ? SW_TRUE : SW_FALSE;
        input._bShootHeld    = 90 <= stepIndex % 180 && stepIndex % 180 < 110 ? SW_TRUE : SW_FALSE;
        input._bCurlHeld     = stepIndex % 360 < 180 ? SW_TRUE : SW_FALSE;
        input._bPassPressed  = stepIndex % 70 == 35 ? SW_TRUE : SW_FALSE;
        match.setInput( SportsSide::kHome, input );
        match.update( kMatchFrame );
    };
    SW_EXPECT_TRUE( StateBytesTestUtil::isDeterministic<SoccerMatch>( setup, step, kStepsPerSecond * 20 ) );
}

namespace
{
    /** @brief 두 표를 건 게임 범위와 축구 디렉터 하나입니다. */
    struct SoccerGameModeTest : SoccerMatchTest
    {
        RecordingSoundPlayer              _soundPlayer{};
        SubsystemCollection               _scope{};
        unique_ptr<game::ScopedGameScope> _pScopeBinding{};
        GameObjectManager                 _manager{};
        SoccerGameModeComponent*          _pGameMode{ nullptr };

        SoccerGameModeTest()
        {
            SW_REQUIRE_TRUE( load( kFullPeriod ) );
            const bool bRegistered = _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const SoccerCatalog>( &_catalog );
            SW_REQUIRE_TRUE( bRegistered && _scope.registerBorrowed<const SportsTeamCatalog>( &_teams ) );
            _pScopeBinding = make_unique<game::ScopedGameScope>( _scope );
            _pGameMode     = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<SoccerGameModeComponent>();
            SW_REQUIRE_NOT_NULL( _pGameMode );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_homeTeam", "foxes" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_awayTeam", "herons" ) );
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

/** @brief [SoccerGameModeTest] 사람은 안방 팀만 몰고, 판이 열리기 전의 입력은 거절한다 */
SW_TEST_CASE_F( SoccerGameModeTest, OnlyTheHomeSideTakesPlayerInput )
{
    SW_EXPECT_FALSE( _pGameMode->submitPlayerInput( SportsSide::kHome, SoccerInput{} ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advanceFrames( 1 );
    SW_EXPECT_TRUE( _pGameMode->submitPlayerInput( SportsSide::kHome, SoccerInput{} ) );
    SW_EXPECT_FALSE( _pGameMode->submitPlayerInput( SportsSide::kAway, SoccerInput{} ) );
    _manager.endPlay();
}

/** @brief [SoccerGameModeTest] 난이도 이름이 표에 없으면 판을 열지 않는다 */
SW_TEST_CASE_F( SoccerGameModeTest, UnknownDifficultyDoesNotOpenTheMatch )
{
    SW_EXPECT_LOG( "Soccer.UnknownDifficulty" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_difficulty", "legend" ) );
    _manager.beginPlay();
    SW_EXPECT_FALSE( _pGameMode->isStarted() );
    _manager.endPlay();
}

/** @brief [SoccerGameModeTest] 사람이 손을 놓고 있으면 지고, 디렉터는 미니게임을 한 번 끝낸다(흐름이 없으면 오류) */
SW_TEST_CASE_F( SoccerGameModeTest, IdlePlayerLoses )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    for ( int32 frame = 0; frame < kMaxMatchStep && _pGameMode->getMatch().isOver() == false; ++frame )
    {
        advanceFrames( 1 );
    }
    SW_REQUIRE_TRUE( _pGameMode->getMatch().isOver() );
    SW_EXPECT_TRUE( _pGameMode->getAwayScore() > _pGameMode->getHomeScore() );
    SW_EXPECT_TRUE( _pGameMode->getMatchResult() == MatchResult::Lose );
    SW_EXPECT_FALSE( _pGameMode->isAcceptingInput() );
    advanceFrames( kStepsPerSecond ); // 결과 0.5 초를 넘긴다
    _manager.endPlay();
}

/** @brief [SoccerGameModeTest] 쓴 상태를 되살리면 점수 · 남은 시간 · 공이 그때로 돌아가고, 이어서 간다 */
SW_TEST_CASE_F( SoccerGameModeTest, StateRoundTripsThroughTheDirector )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advanceFrames( kStepsPerSecond * 20 );
    const float3        ballPosition = _pGameMode->getMatch().getBall()._position;
    const float32       remaining    = _pGameMode->computeBoard()._remaining;
    const int32         awayScore    = _pGameMode->getAwayScore();
    vector<uint8>       bytes        = StateBytesTestUtil::computeStateBytes( *_pGameMode );
    const vector<uint8> saved        = bytes;
    advanceFrames( kStepsPerSecond * 5 );
    sw::ComponentStateCodec::restoreComponent( *_pGameMode, std::move( bytes ) );
    SW_EXPECT_TRUE( _pGameMode->getMatch().getBall()._position == ballPosition );
    SW_EXPECT_NEAR( remaining, _pGameMode->computeBoard()._remaining, 1.0e-4f );
    SW_EXPECT_EQUAL( awayScore, _pGameMode->getAwayScore() );
    SW_EXPECT_TRUE( StateBytesTestUtil::computeStateBytes( *_pGameMode ) == saved );
    _manager.endPlay();
}

SW_TEST_FILE_END()

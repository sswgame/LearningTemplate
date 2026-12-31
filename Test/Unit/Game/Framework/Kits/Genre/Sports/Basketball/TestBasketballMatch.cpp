// 농구 3대3 — 규칙(제때 놓은 슛 · 공격 시간 · 버저비터 · 연장 · 봇끼리의 한 판 · 결정성)과 디렉터(사람 입력 · 승 · 패 · 저장 왕복)
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Sports/Basketball/BasketballCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/Basketball/BasketballMatch.h"
#include "Game/Framework/Kits/Genre/Sports/Basketball/Component/BasketballGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestBasketballMatch )

using namespace sw;

namespace
{
    constexpr GameSeconds kMatchFrame{ constant::time::kDefaultFixedStepSeconds };
    constexpr int32       kStepsPerSecond = 60;
    constexpr int32       kPerfectHold    = 36;                    ///< 가장 좋은 때(0.6 초)까지 누르는 걸음
    constexpr int32       kMaxMatchStep   = kStepsPerSecond * 400; ///< 한 판이 끝나고도 남는 걸음
    constexpr uint32      kMatchSeed      = 7u;

    /** @brief `<Period>` 줄만 갈아 끼우는 농구 규칙입니다. 수치는 배포 데이터와 같은 크기다. */
    constexpr const utf8* kCatalogHead = R"(<BasketballCatalog>
        <Rules scoreLimit="11" insideScore="2" outsideScore="3" arcRadius="6.75" shotClock="12" deadBallTime="1.5" restartGap="2.5"/>)";
    constexpr const utf8* kFullPeriod  = R"(<Period periodCount="1" periodLength="120" overtimeLength="0"/>)";
    constexpr const utf8* kShortPeriod = R"(<Period periodCount="1" periodLength="1" overtimeLength="0"/>)";
    constexpr const utf8* kCatalogTail = R"(
        <Field rimCenter="0,3.05,3.925" rimRadius="0.2375" rimHalfThickness="0.009" boardMin="-0.9,2.9,4.3" boardMax="0.9,3.95,4.35" polePosition="0,5.2" poleRadius="0.08">
            <Bounds min="-7.5,-5.5" max="7.5,5.5"/>
            <FloorSurface restitution="0.76" friction="0.6" rollingDrag="0.3"/>
            <BoardSurface restitution="0.6" friction="0.4" rollingDrag="0.3"/>
            <RimSurface restitution="0.45" friction="0.3" rollingDrag="0"/>
            <Spot position="0,-3.1"/><Spot position="-6.4,1"/><Spot position="5,1.6"/>
        </Field>
        <Ball radius="0.12" gravity="9.81" drag="0.0227" spinLift="0.0044" spinDecay="0.1" bounceSpeed="0.4" restSpeed="0.15"/>
        <Body acceleration="18" bodyRadius="0.35"/>
        <Shot chargeTime="0.6" maxHoldTime="1.1" timingError="1.6" distanceError="0.11" pressureError="0.4" pressureRadius="1.8" spin="12" apexClearance="0.6" apexPerDistance="0.12" minDistance="0.9">
            <Release><Window grade="Perfect" early="0.045" late="0.045" score="100"/><Window grade="Good" early="0.11" late="0.11" score="30"/></Release>
        </Shot>
        <Handling minSpeed="3.6" maxSpeed="5.8" carrySpeedRatio="0.82" handHeight="2.35" carryHeight="0.95" carryOffset="0.45" carryPeriod="0.7" catchRadius="0.8" interceptRadius="0.35" reboundReach="0.5"
                  throwDelay="0.35" passHeight="1.35" passApex="0.35" jumpHeight="0.75" jumpTime="0.75" defenseCooldown="1" stealRadius="1.1" stealChance="0.35" blockRadius="0.5" blockSpeed="4.5" switchGap="1"/>
        <Bot id="normal" thinkInterval="0.2" releaseError="0.3" shotRange="7.3" shotOpenness="1.6" closeRange="1.8" lateShotTime="2.5" passChance="0.35" stealTryChance="0.12" blockTryChance="0.35" markDistance="1.2"/>
    </BasketballCatalog>)";

    constexpr const utf8* kTeamXML = R"(<SportsTeamCatalog>
        <Team id="gulls" name="Gulls" color="0,0,1,1">
            <Player name="A"><Stats shooting="0.62" speed="0.6" handling="0.72" defense="0.55" rebound="0.4"/></Player>
            <Player name="B"><Stats shooting="0.7" speed="0.55" handling="0.55" defense="0.5" rebound="0.45"/></Player>
            <Player name="C"><Stats shooting="0.45" speed="0.5" handling="0.45" defense="0.65" rebound="0.8"/></Player>
        </Team>
        <Team id="owls" name="Owls" color="1,0,0,1">
            <Player name="D"><Stats shooting="0.6" speed="0.62" handling="0.7" defense="0.52" rebound="0.42"/></Player>
            <Player name="E"><Stats shooting="0.66" speed="0.58" handling="0.52" defense="0.55" rebound="0.4"/></Player>
            <Player name="F"><Stats shooting="0.48" speed="0.48" handling="0.42" defense="0.68" rebound="0.78"/></Player>
        </Team>
    </SportsTeamCatalog>)";

    /** @brief 규칙과 두 팀, 그 위의 판 하나입니다. */
    struct BasketballMatchTest
    {
        BasketballCatalog                       _catalog{};
        SportsTeamCatalog                       _teams{};
        BasketballMatch                         _match{};
        EnumArray<BasketballEventType, int32>   _arrEventCount{};
        vector<BasketballEvent>                 _listEvent{};

        [[nodiscard]] bool load( const utf8* pPeriod )
        {
            string text = kCatalogHead;
            text += pPeriod;
            text += kCatalogTail;
            return _catalog.loadFromDetachedText( text, "BasketballMatchTest" ) && _teams.loadFromDetachedText( kTeamXML, "BasketballMatchTest" );
        }

        void open( BasketballMatch& outMatch, uint32 seed ) const
        {
            outMatch.initialize( _catalog, *_catalog.getBots().find( hashed_string( "normal" ) ), *_teams.find( hashed_string( "gulls" ) ), *_teams.find( hashed_string( "owls" ) ), seed );
            outMatch.start();
        }

        /** @brief 사람이 안방 팀을 몰고 봇은 모두 서 있는 새 판을 `_match` 에 엽니다. */
        void openHeldMatch( uint32 seed )
        {
            _match = BasketballMatch{};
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
                for ( const BasketballEvent& event : _listEvent )
                {
                    ++_arrEventCount[event._type];
                }
            }
        }

        /** @brief 안방 팀의 조작 선수가 슛을 @p holdStep 걸음 눌렀다 뗍니다. */
        void shoot( int32 holdStep )
        {
            BasketballInput input;
            input._bShootPressed = SW_TRUE;
            input._bShootHeld    = SW_TRUE;
            _match.setInput( SportsSide::kHome, input );
            advance( 1 );
            input._bShootPressed = SW_FALSE;
            _match.setInput( SportsSide::kHome, input );
            advance( holdStep - 1 );
            _match.setInput( SportsSide::kHome, BasketballInput{} );
            advance( 1 );
        }

        int32 getScore( int32 side ) const { return _match.getMatch().findTeam( side )->_score; }
    };
} // namespace

/** @brief [BasketballMatchTest] 3 점 선 밖에서 제때 놓은 슛은 늘 들어가 3 점이고, 너무 이르게 놓은 슛은 빗나간다 */
SW_TEST_CASE_F( BasketballMatchTest, ReleaseTimingDecidesTheShot )
{
    constexpr int32 kMatchCount = 5;
    SW_REQUIRE_TRUE( load( kFullPeriod ) );
    int32 earlyScore = 0;
    for ( int32 index = 0; index < kMatchCount; ++index )
    {
        const uint32 seed = kMatchSeed + static_cast<uint32>( index );
        openHeldMatch( seed );
        shoot( kPerfectHold );
        advance( kStepsPerSecond * 4 );
        SW_EXPECT_EQUAL( 3, getScore( SportsSide::kHome ) );
        SW_EXPECT_EQUAL( SportsSide::kAway, BasketballMatch::getSide( _match.findCarrier().value_or( 0 ) ) ); // 넣은 뒤에는 상대의 공이다

        openHeldMatch( seed );
        shoot( 3 );
        advance( kStepsPerSecond * 4 );
        earlyScore += getScore( SportsSide::kHome );
    }
    SW_EXPECT_EQUAL( kMatchCount * 2, _arrEventCount[BasketballEventType::ShotTaken] );
    SW_EXPECT_TRUE( earlyScore < kMatchCount * 3 );
}

/** @brief [BasketballMatchTest] 공격 시간 안에 던지지 않으면 공이 상대에게 넘어간다 */
SW_TEST_CASE_F( BasketballMatchTest, ShotClockTurnsTheBallOver )
{
    SW_REQUIRE_TRUE( load( kFullPeriod ) );
    open( _match, kMatchSeed );
    _match.setBotsHeld( true );
    advance( kStepsPerSecond * 11 );
    SW_EXPECT_EQUAL( 0, _arrEventCount[BasketballEventType::ShotClockExpired] );
    advance( kStepsPerSecond * 3 );
    SW_EXPECT_EQUAL( 1, _arrEventCount[BasketballEventType::ShotClockExpired] );
    const optional<int32> carrier = _match.findCarrier();
    SW_REQUIRE_TRUE( carrier.has_value() );
    SW_EXPECT_EQUAL( SportsSide::kAway, BasketballMatch::getSide( *carrier ) );
}

/** @brief [BasketballMatchTest] 시간이 다 되기 전에 떠난 슛은 끝까지 보고 센다 */
SW_TEST_CASE_F( BasketballMatchTest, ShotInTheAirAtTheBuzzerCounts )
{
    SW_REQUIRE_TRUE( load( kShortPeriod ) );
    openHeldMatch( kMatchSeed );
    shoot( kPerfectHold );
    advance( kStepsPerSecond * 4 );
    SW_EXPECT_TRUE( _match.isOver() );
    SW_EXPECT_FALSE( _match.getClock().isOvertime() );
    SW_EXPECT_EQUAL( 3, getScore( SportsSide::kHome ) );
    SW_EXPECT_EQUAL( 1, _arrEventCount[BasketballEventType::PeriodEnded] );
}

/** @brief [BasketballMatchTest] 동점으로 끝나면 연장이고, 다음 득점이 판을 끝낸다 */
SW_TEST_CASE_F( BasketballMatchTest, NextBasketWinsOvertime )
{
    SW_REQUIRE_TRUE( load( kShortPeriod ) );
    openHeldMatch( kMatchSeed );
    advance( kStepsPerSecond * 2 );
    SW_EXPECT_TRUE( _match.getClock().isOvertime() );
    SW_EXPECT_FALSE( _match.isOver() );
    for ( int32 step = 0; step < kMaxMatchStep && _match.findCarrier() != _match.getActivePlayer( SportsSide::kHome ); ++step )
    {
        advance( 1 );
    }
    shoot( kPerfectHold );
    advance( kStepsPerSecond * 4 );
    SW_EXPECT_TRUE( _match.isOver() );
    SW_EXPECT_TRUE( _match.getMatch().getWinningTeam() == SportsSide::kHome );
    SW_EXPECT_EQUAL( 3, getScore( SportsSide::kHome ) );
}

/** @brief [BasketballMatchTest] 봇끼리의 판은 슛 · 패스 · 리바운드가 모두 나오고 이긴 쪽을 내며 끝난다 */
SW_TEST_CASE_F( BasketballMatchTest, BotsPlayAWholeMatch )
{
    SW_REQUIRE_TRUE( load( kFullPeriod ) );
    open( _match, kMatchSeed );
    for ( int32 step = 0; step < kMaxMatchStep && _match.isOver() == false; ++step )
    {
        advance( 1 );
    }
    SW_REQUIRE_TRUE( _match.isOver() );
    SW_EXPECT_TRUE( _match.getMatch().getWinningTeam().has_value() );
    SW_EXPECT_TRUE( _arrEventCount[BasketballEventType::ShotTaken] > 0 );
    SW_EXPECT_TRUE( _arrEventCount[BasketballEventType::Scored] > 0 );
    SW_EXPECT_TRUE( _arrEventCount[BasketballEventType::Passed] > 0 );
    SW_EXPECT_TRUE( _arrEventCount[BasketballEventType::Rebound] > 0 );
}

/** @brief [BasketballMatchTest] 같은 시드와 입력은 같은 상태이고, 도중에 저장해 이어도 같다 */
SW_TEST_CASE_F( BasketballMatchTest, SameSeedAndInputGiveTheSameState )
{
    SW_REQUIRE_TRUE( load( kFullPeriod ) );
    const auto setup = [this]( BasketballMatch& match ) -> bool
    {
        open( match, kMatchSeed );
        match.setHuman( SportsSide::kHome, true );
        return true;
    };
    const auto step = []( BasketballMatch& match, int32 stepIndex )
    {
        BasketballInput input;
        input._moveX         = ( stepIndex / 40 ) % 2 == 0 ? 1.0f : -1.0f;
        input._moveZ         = ( stepIndex / 25 ) % 2 == 0 ? 0.5f : -0.5f;
        input._bShootPressed = stepIndex % 180 == 90 ? SW_TRUE : SW_FALSE;
        input._bShootHeld    = 90 <= stepIndex % 180 && stepIndex % 180 < 126 ? SW_TRUE : SW_FALSE;
        input._bPassPressed  = stepIndex % 70 == 35 ? SW_TRUE : SW_FALSE;
        match.setInput( SportsSide::kHome, input );
        match.update( kMatchFrame );
    };
    SW_EXPECT_TRUE( StateBytesTestUtil::isDeterministic<BasketballMatch>( setup, step, kStepsPerSecond * 20 ) );
}

namespace
{
    /** @brief 두 표를 건 게임 범위와 농구 디렉터 하나입니다. */
    struct BasketballGameModeTest : BasketballMatchTest
    {
        RecordingSoundPlayer              _soundPlayer{};
        SubsystemCollection               _scope{};
        unique_ptr<game::ScopedGameScope> _pScopeBinding{};
        GameObjectManager                 _manager{};
        BasketballGameModeComponent*      _pGameMode{ nullptr };

        BasketballGameModeTest()
        {
            SW_REQUIRE_TRUE( load( kFullPeriod ) );
            const bool bRegistered = _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const BasketballCatalog>( &_catalog );
            SW_REQUIRE_TRUE( bRegistered && _scope.registerBorrowed<const SportsTeamCatalog>( &_teams ) );
            _pScopeBinding = make_unique<game::ScopedGameScope>( _scope );
            _pGameMode     = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<BasketballGameModeComponent>();
            SW_REQUIRE_NOT_NULL( _pGameMode );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_homeTeam", "gulls" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_awayTeam", "owls" ) );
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

/** @brief [BasketballGameModeTest] 사람은 안방 팀만 몰고, 판이 열리기 전의 입력은 거절한다 */
SW_TEST_CASE_F( BasketballGameModeTest, OnlyTheHomeSideTakesPlayerInput )
{
    SW_EXPECT_FALSE( _pGameMode->submitPlayerInput( SportsSide::kHome, BasketballInput{} ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advanceFrames( 1 );
    SW_EXPECT_TRUE( _pGameMode->submitPlayerInput( SportsSide::kHome, BasketballInput{} ) );
    SW_EXPECT_FALSE( _pGameMode->submitPlayerInput( SportsSide::kAway, BasketballInput{} ) );
    _manager.endPlay();
}

/** @brief [BasketballGameModeTest] 난이도 이름이 표에 없으면 판을 열지 않는다 */
SW_TEST_CASE_F( BasketballGameModeTest, UnknownDifficultyDoesNotOpenTheMatch )
{
    SW_EXPECT_LOG( "Basketball.UnknownDifficulty" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_difficulty", "legend" ) );
    _manager.beginPlay();
    SW_EXPECT_FALSE( _pGameMode->isStarted() );
    _manager.endPlay();
}

/** @brief [BasketballGameModeTest] 사람이 손을 놓고 있으면 지고, 디렉터는 미니게임을 한 번 끝낸다(흐름이 없으면 오류) */
SW_TEST_CASE_F( BasketballGameModeTest, IdlePlayerLoses )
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

/** @brief [BasketballGameModeTest] 쓴 상태를 되살리면 점수 · 남은 시간 · 공이 그때로 돌아가고, 이어서 간다 */
SW_TEST_CASE_F( BasketballGameModeTest, StateRoundTripsThroughTheDirector )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advanceFrames( kStepsPerSecond * 20 );
    const float3  ballPosition = _pGameMode->getMatch().getBall()._position;
    const float32 remaining    = _pGameMode->computeBoard()._remaining;
    const int32   awayScore    = _pGameMode->getAwayScore();
    vector<uint8> bytes        = StateBytesTestUtil::computeStateBytes( *_pGameMode );
    const vector<uint8> saved  = bytes;
    advanceFrames( kStepsPerSecond * 5 );
    sw::ComponentStateCodec::restoreComponent( *_pGameMode, std::move( bytes ) );
    SW_EXPECT_TRUE( _pGameMode->getMatch().getBall()._position == ballPosition );
    SW_EXPECT_NEAR( remaining, _pGameMode->computeBoard()._remaining, 1.0e-4f );
    SW_EXPECT_EQUAL( awayScore, _pGameMode->getAwayScore() );
    SW_EXPECT_TRUE( StateBytesTestUtil::computeStateBytes( *_pGameMode ) == saved );
    _manager.endPlay();
}

SW_TEST_FILE_END()

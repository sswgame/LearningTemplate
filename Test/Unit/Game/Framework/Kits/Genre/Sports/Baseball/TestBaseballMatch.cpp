// 야구 3이닝 — 규칙(볼카운트 · 타이밍과 방향 · 홈런 · 땅볼과 뜬공 · 도루 · 콜드 · 연장 · 봇끼리의 한 판 · 결정성)과 디렉터(사람 입력 · 패 · 저장 왕복)
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Sports/Baseball/BaseballCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/Baseball/BaseballMatch.h"
#include "Game/Framework/Kits/Genre/Sports/Baseball/Component/BaseballGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestBaseballMatch )

using namespace sw;

namespace
{
    constexpr GameSeconds kMatchFrame{ constant::time::kDefaultFixedStepSeconds };
    constexpr int32       kStepsPerSecond = 60;
    constexpr int32       kPerfectHold    = 30;                    ///< 투구를 놓기에 가장 좋은 때(0.5 초)까지의 걸음
    constexpr int32       kMaxMatchStep   = kStepsPerSecond * 900; ///< 한 판이 끝나고도 남는 걸음
    constexpr uint32      kMatchSeed      = 7u;
    constexpr float32     kBestCue        = 0.965f; ///< 휘두를 때의 신호. 한 걸음이 0.038 이고 누름은 다음 걸음에 반영된다
    constexpr float32     kEarlyCue       = 0.85f;  ///< 18 도쯤 왼쪽
    constexpr float32     kLateCue        = 1.04f;  ///< 19 도쯤 오른쪽
    constexpr float32     kFoulCue        = 0.7f;   ///< 너무 일러 파울선 밖으로 당겨진다(47 도)

    /** @brief 수치는 배포 데이터와 같은 크기다. */
    constexpr const utf8* kCatalogXML = R"(<BaseballCatalog>
        <Rules inningCount="3" overtimeInningCount="1" ballLimit="4" strikeLimit="3" outLimit="3" leadLimit="5" pitchClock="4" deadBallTime="0.6" sideChangeTime="1" quietTime="0.4"/>
        <Field baseDistance="18.3" fenceHeight="2.4" fenceThickness="0.3">
            <Bounds min="-44,-9" max="44,62"/>
            <GroundSurface restitution="0.45" friction="0.5" rollingDrag="2.2"/>
            <FenceSurface restitution="0.35" friction="0.4" rollingDrag="2.2"/>
            <Spot position="0,14"/><Spot position="0,-1.4"/><Spot position="13.5,17.5"/><Spot position="7,26"/><Spot position="-13.5,17.5"/>
            <Spot position="-7,26"/><Spot position="-25,42"/><Spot position="0,48"/><Spot position="25,42"/>
        </Field>
        <Zone halfWidth="0.25" minHeight="0.5" maxHeight="1.1"/>
        <Ball radius="0.05" gravity="9.81" drag="0.0075" spinLift="0.0015" spinDecay="0.1" bounceSpeed="0.6" restSpeed="0.2"/>
        <Body acceleration="18" bodyRadius="0.35"/>
        <Pitch id="fastball" name="Fastball" apexClearance="0.015" spin="40,0,0"/>
        <Pitch id="curveball" name="Curveball" apexClearance="0.7" spin="-120,40,0"/>
        <Delivery windupTime="0.5" maxHoldTime="1" releasePoint="0,1.8,12.6" aimReach="1.6" scatter="0.28" timingError="1.5" minHeight="0.15">
            <Release><Window grade="Perfect" early="0.045" late="0.045" score="100"/><Window grade="Good" early="0.11" late="0.11" score="40"/></Release>
        </Delivery>
        <Swing swingTime="0.12" contactEase="0.35" yawPerSecond="560" levelAngle="13" aimAngle="20" angleError="32" minSpeed="30" maxSpeed="40" edgeLoss="0.16" reachRatio="1.8" spin="56">
            <Contact><Window grade="Perfect" early="0.025" late="0.025" score="100"/><Window grade="Good" early="0.06" late="0.06" score="88"/><Window grade="Edge" early="0.1" late="0.1" score="62"/></Contact>
        </Swing>
        <Fielding catchRadius="0.75" reachHeight="2.5" throwHeight="1.5" reactionTime="0.5" throwDelay="0.7" releaseLock="0.4" minThrowSpeed="20" maxThrowSpeed="31" minThrowApex="0.05" baseRadius="0.7" tagRadius="0.7" carryRange="7" relayDistance="33"/>
        <Running minSpeed="5" maxSpeed="7" safeMargin="0.8" deadBallSpeed="16"/>
        <Bot id="normal" thinkInterval="0.2" pitchDelay="0.5" releaseError="0.2" zoneChance="0.62" swingError="0.15" swingChance="0.8" chaseChance="0.3" aimSpread="0.8" stealChance="0.05" runMargin="0.35"/>
    </BaseballCatalog>)";

    /** @brief 규칙과 두 팀, 그 위의 판 하나입니다. 선수의 능력치는 발만 빼고 모두 같다. */
    struct BaseballMatchTest
    {
        BaseballCatalog                     _catalog{};
        SportsTeamCatalog                   _teams{};
        BaseballMatch                       _match{};
        EnumArray<BaseballEventType, int32> _arrEventCount{};
        vector<BaseballEvent>               _listEvent{};

        /** @brief 원정 팀의 발(능력치 speed)을 @p pAwaySpeed 로 두고 규칙과 팀을 읽습니다. */
        [[nodiscard]] bool load( const utf8* pAwaySpeed )
        {
            string text = "<SportsTeamCatalog><Team id=\"herons\" name=\"Herons\" color=\"0,0,1,1\">";
            appendPlayers( text, "0.55" );
            text += "</Team><Team id=\"badgers\" name=\"Badgers\" color=\"1,0,0,1\">";
            appendPlayers( text, pAwaySpeed );
            text += "</Team></SportsTeamCatalog>";
            return _catalog.loadFromDetachedText( kCatalogXML, "BaseballMatchTest" ) && _teams.loadFromDetachedText( text, "BaseballMatchTest" );
        }

        static void appendPlayers( string& inoutText, const utf8* pSpeed )
        {
            for ( int32 player = 0; player < BaseballMatch::kTeamSize; ++player )
            {
                inoutText += "<Player name=\"P\"><Stats contact=\"0.6\" power=\"0.65\" arm=\"0.7\" control=\"0.7\" speed=\"";
                inoutText += pSpeed;
                inoutText += "\"/></Player>";
            }
        }

        void open( BaseballMatch& outMatch, uint32 seed ) const
        {
            outMatch.initialize( _catalog, *_catalog.getBots().find( hashed_string( "normal" ) ), *_teams.find( hashed_string( "herons" ) ), *_teams.find( hashed_string( "badgers" ) ), seed );
            outMatch.start();
        }

        /** @brief 봇은 모두 서 있고 두 팀을 입력으로 모는 새 판을 `_match` 에 엽니다. 1회초라 원정 팀이 친다. */
        void openHeldMatch()
        {
            _match         = BaseballMatch{};
            _arrEventCount = EnumArray<BaseballEventType, int32>{};
            open( _match, kMatchSeed );
            _match.setHuman( SportsSide::kHome, true );
            _match.setHuman( SportsSide::kAway, true );
            _match.setBotsHeld( true );
        }

        void advance( int32 stepCount )
        {
            for ( int32 step = 0; step < stepCount; ++step )
            {
                _match.update( kMatchFrame );
                _listEvent.clear();
                _match.pollEvents( _listEvent );
                for ( const BaseballEvent& event : _listEvent )
                {
                    ++_arrEventCount[event._type];
                }
            }
        }

        void advanceToPhase( BaseballPhase phase )
        {
            for ( int32 step = 0; step < kMaxMatchStep && _match.getPhase() != phase && _match.isOver() == false; ++step )
            {
                advance( 1 );
            }
        }

        /** @brief 수비 팀이 @p aimX · @p aimZ 를 겨눠 가장 좋은 때에 놓습니다. 공이 손을 떠난 걸음에서 돌아온다. */
        void throwPitch( float32 aimX, float32 aimZ )
        {
            advanceToPhase( BaseballPhase::PitchSelect );
            const int32   side = SportsSide::getOther( _match.getBattingSide() );
            BaseballInput input;
            input._moveX          = aimX;
            input._moveZ          = aimZ;
            input._bActionPressed = SW_TRUE;
            input._bActionHeld    = SW_TRUE;
            _match.setInput( side, input );
            advance( 1 );
            input._bActionPressed = SW_FALSE;
            _match.setInput( side, input );
            advance( kPerfectHold - 1 );
            input._bActionHeld = SW_FALSE;
            _match.setInput( side, input );
            advance( 1 );
            _match.setInput( side, BaseballInput{} );
        }

        /** @brief 가운데로 온 공을 신호가 @p cue 에 닿은 때 @p aim 높이로 휘두르고, 타구가 나갈 때까지 돌립니다. */
        void swing( float32 cue, float32 aim )
        {
            throwPitch( 0.0f, 0.0f );
            while ( _match.getPhase() == BaseballPhase::PitchFlight && _match.getSwingCue() < cue )
            {
                advance( 1 );
            }
            const int32   side = _match.getBattingSide();
            BaseballInput input;
            input._moveZ          = aim;
            input._bActionPressed = SW_TRUE;
            _match.setInput( side, input );
            advance( 1 );
            _match.setInput( side, BaseballInput{} );
            while ( _match.getPhase() == BaseballPhase::PitchFlight )
            {
                advance( 1 );
            }
        }

        int32 getScore( int32 side ) const { return _match.getMatch().findTeam( side )->_score; }
    };
} // namespace

/** @brief [BaseballMatchTest] 존 안은 스트라이크, 밖은 볼이고, 볼 넷이면 1루로 걸어 나가며 볼카운트가 비워진다 */
SW_TEST_CASE_F( BaseballMatchTest, FourBallsWalkTheBatter )
{
    SW_REQUIRE_TRUE( load( "0.5" ) );
    openHeldMatch();
    throwPitch( 0.0f, 0.0f );
    advanceToPhase( BaseballPhase::DeadBall );
    SW_EXPECT_EQUAL( 1, _match.getStrikeCount() );
    SW_EXPECT_EQUAL( 0, _match.getBallCount() );
    for ( int32 pitch = 0; pitch < 4; ++pitch )
    {
        throwPitch( 1.0f, 0.0f );
        advanceToPhase( BaseballPhase::DeadBall );
    }
    SW_EXPECT_EQUAL( 4, _arrEventCount[BaseballEventType::BallCalled] );
    SW_EXPECT_EQUAL( 1, _arrEventCount[BaseballEventType::BaseOnBalls] );
    advanceToPhase( BaseballPhase::PitchSelect );
    SW_REQUIRE_TRUE( _match.getRunners().size() == 1 );
    SW_EXPECT_EQUAL( BaseballMatch::kFirstBase, _match.getRunners()[0]._target );
    SW_EXPECT_EQUAL( 0, _match.getStrikeCount() );
    SW_EXPECT_EQUAL( 0, _match.getBallCount() );
    SW_EXPECT_EQUAL( 1, _match.getBatter() );
}

/** @brief [BaseballMatchTest] 스트라이크 셋이면 아웃이고, 아웃 셋이면 공수가 바뀐다 */
SW_TEST_CASE_F( BaseballMatchTest, ThreeStrikeoutsChangeSides )
{
    SW_REQUIRE_TRUE( load( "0.5" ) );
    openHeldMatch();
    SW_EXPECT_EQUAL( SportsSide::kAway, _match.getBattingSide() );
    for ( int32 pitch = 0; pitch < 9; ++pitch )
    {
        throwPitch( 0.0f, 0.0f );
        advanceToPhase( BaseballPhase::DeadBall );
    }
    SW_EXPECT_EQUAL( 3, _arrEventCount[BaseballEventType::StruckOut] );
    advanceToPhase( BaseballPhase::PitchSelect );
    SW_EXPECT_EQUAL( 1, _arrEventCount[BaseballEventType::SideChanged] );
    SW_EXPECT_EQUAL( SportsSide::kHome, _match.getBattingSide() );
    SW_EXPECT_EQUAL( 0, _match.getInning() );
    SW_EXPECT_EQUAL( 0, _match.getOutCount() );
}

/** @brief [BaseballMatchTest] 이른 스윙은 왼쪽, 늦은 스윙은 오른쪽으로 가고, 너무 이르면 파울이다 */
SW_TEST_CASE_F( BaseballMatchTest, SwingTimingDecidesTheDirection )
{
    SW_REQUIRE_TRUE( load( "0.5" ) );
    openHeldMatch();
    swing( kEarlyCue, 0.0f );
    SW_REQUIRE_TRUE( _match.getPhase() == BaseballPhase::Play );
    SW_EXPECT_TRUE( _match.getBall()._velocity._x < 0.0f );

    openHeldMatch();
    swing( kLateCue, 0.0f );
    SW_REQUIRE_TRUE( _match.getPhase() == BaseballPhase::Play );
    SW_EXPECT_TRUE( _match.getBall()._velocity._x > 0.0f );

    openHeldMatch();
    swing( kFoulCue, 0.0f );
    advanceToPhase( BaseballPhase::PitchSelect );
    SW_EXPECT_EQUAL( 1, _arrEventCount[BaseballEventType::BallHit] );
    SW_EXPECT_EQUAL( 1, _arrEventCount[BaseballEventType::FoulBall] );
    SW_EXPECT_EQUAL( 1, _match.getStrikeCount() );
    SW_EXPECT_TRUE( _match.getRunners().empty() );
    SW_EXPECT_EQUAL( 0, _match.getBatter() ); // 타석은 이어진다
}

/** @brief [BaseballMatchTest] 위를 겨눠 제때 치면 담장을 넘고, 말 공격이 다섯 점 앞서면 그 자리에서 끝난다 */
SW_TEST_CASE_F( BaseballMatchTest, HomeRunsInTheBottomEndTheMatchEarly )
{
    constexpr int32 kLeadLimit = 5;
    SW_REQUIRE_TRUE( load( "0.5" ) );
    openHeldMatch();
    for ( int32 pitch = 0; pitch < 9; ++pitch )
    {
        throwPitch( 0.0f, 0.0f );
        advanceToPhase( BaseballPhase::DeadBall );
    }
    for ( int32 hit = 0; hit < kLeadLimit; ++hit )
    {
        SW_EXPECT_FALSE( _match.isOver() );
        swing( kBestCue, 1.0f );
        advanceToPhase( BaseballPhase::DeadBall );
        SW_EXPECT_EQUAL( hit + 1, getScore( SportsSide::kHome ) );
    }
    advance( kStepsPerSecond * 10 );
    SW_EXPECT_EQUAL( kLeadLimit, _arrEventCount[BaseballEventType::HomeRun] );
    SW_EXPECT_TRUE( _match.isOver() );
    SW_EXPECT_TRUE( _match.getMatch().getWinningTeam() == SportsSide::kHome );
}

/** @brief [BaseballMatchTest] 아래로 친 땅볼은 1루에서 잡히고, 뜬 공은 그대로 잡힌다 */
SW_TEST_CASE_F( BaseballMatchTest, GroundersAreForcedAndFliesAreCaught )
{
    constexpr float32 kArrGroundCue[] = { 0.74f, kEarlyCue, 1.155f }; ///< 내야수 앞으로 가는 쪽들
    constexpr float32 kArrFlyCue[]      = { 0.775f, 0.815f, 1.08f };    ///< 외야수가 닿는 쪽들
    SW_REQUIRE_TRUE( load( "0" ) );
    int32 forcedCount = 0;
    int32 caughtCount = 0;
    for ( const float32 cue : kArrGroundCue )
    {
        openHeldMatch();
        swing( cue, -1.0f );
        advanceToPhase( BaseballPhase::PitchSelect );
        forcedCount += _arrEventCount[BaseballEventType::ForcedOut];
    }
    for ( const float32 cue : kArrFlyCue )
    {
        openHeldMatch();
        swing( cue, 0.2f );
        advanceToPhase( BaseballPhase::PitchSelect );
        caughtCount += _arrEventCount[BaseballEventType::CaughtOut];
    }
    SW_EXPECT_TRUE( forcedCount > 0 );
    SW_EXPECT_TRUE( caughtCount > 0 );
}

/** @brief [BaseballMatchTest] 도루는 느린 주자면 태그 아웃이고, 빠른 주자가 느린 공에 뛰면 산다 */
SW_TEST_CASE_F( BaseballMatchTest, StealingDependsOnTheRunnerAndThePitch )
{
    for ( const bool bFast : { false, true } )
    {
        SW_REQUIRE_TRUE( load( bFast ? "1" : "0" ) );
        openHeldMatch();
        for ( int32 pitch = 0; pitch < 4; ++pitch )
        {
            throwPitch( 1.0f, 0.0f );
            advanceToPhase( BaseballPhase::DeadBall );
        }
        advanceToPhase( BaseballPhase::PitchSelect );
        BaseballInput special;
        special._bSpecialPressed = SW_TRUE;
        _match.setInput( SportsSide::kAway, special );
        if ( bFast )
            _match.setInput( SportsSide::kHome, special ); // 커브로 바꾼다
        advance( 1 );
        SW_EXPECT_TRUE( _match.isStealing() );
        throwPitch( 0.0f, 0.0f );
        advanceToPhase( BaseballPhase::PitchSelect );
        SW_EXPECT_EQUAL( 1, _arrEventCount[BaseballEventType::BaseStolen] );
        SW_EXPECT_EQUAL( bFast ? 0 : 1, _arrEventCount[BaseballEventType::TaggedOut] );
        SW_EXPECT_EQUAL( bFast ? 0 : 1, _match.getOutCount() );
        SW_EXPECT_EQUAL( bFast ? 1 : 0, static_cast<int32>( _match.getRunners().size() ) );
    }
}

/** @brief [BaseballMatchTest] 세 이닝이 동점이면 한 이닝을 더 하고, 그래도 같으면 무승부다. 던지지 않아도 제한 시간에 공이 나간다 */
SW_TEST_CASE_F( BaseballMatchTest, TiedMatchPlaysOneExtraInning )
{
    SW_REQUIRE_TRUE( load( "0.5" ) );
    openHeldMatch();
    for ( int32 step = 0; step < kMaxMatchStep && _match.isOver() == false; ++step )
    {
        advance( 1 );
    }
    SW_REQUIRE_TRUE( _match.isOver() );
    SW_EXPECT_TRUE( _match.isOvertime() );
    SW_EXPECT_EQUAL( 3, _match.getInning() );
    SW_EXPECT_FALSE( _match.getMatch().getWinningTeam().has_value() );
    SW_EXPECT_EQUAL( 3 * 2 * 4, _arrEventCount[BaseballEventType::StruckOut] );
}

/** @brief [BaseballMatchTest] 봇끼리의 판은 안타 · 송구 · 득점이 모두 나오고 끝난다 */
SW_TEST_CASE_F( BaseballMatchTest, BotsPlayAWholeMatch )
{
    SW_REQUIRE_TRUE( load( "0.5" ) );
    open( _match, kMatchSeed );
    for ( int32 step = 0; step < kMaxMatchStep && _match.isOver() == false; ++step )
    {
        advance( 1 );
    }
    SW_REQUIRE_TRUE( _match.isOver() );
    SW_EXPECT_TRUE( _arrEventCount[BaseballEventType::BallHit] > 0 );
    SW_EXPECT_TRUE( _arrEventCount[BaseballEventType::StrikeCalled] > 0 );
    SW_EXPECT_TRUE( _arrEventCount[BaseballEventType::BallCalled] > 0 );
    SW_EXPECT_TRUE( _arrEventCount[BaseballEventType::Thrown] > 0 );
    SW_EXPECT_TRUE( _arrEventCount[BaseballEventType::RunScored] > 0 );
}

/** @brief [BaseballMatchTest] 같은 시드와 입력은 같은 상태이고, 도중에 저장해 이어도 같다 */
SW_TEST_CASE_F( BaseballMatchTest, SameSeedAndInputGiveTheSameState )
{
    SW_REQUIRE_TRUE( load( "0.5" ) );
    const auto setup = [this]( BaseballMatch& match ) -> bool
    {
        open( match, kMatchSeed );
        match.setHuman( SportsSide::kHome, true );
        return true;
    };
    const auto step = []( BaseballMatch& match, int32 stepIndex )
    {
        BaseballInput input;
        input._moveX           = ( stepIndex / 40 ) % 2 == 0 ? 0.6f : -0.6f;
        input._moveZ           = ( stepIndex / 25 ) % 2 == 0 ? 0.5f : -0.5f;
        input._bActionPressed  = stepIndex % 70 == 20 ? SW_TRUE : SW_FALSE;
        input._bActionHeld     = 20 <= stepIndex % 70 && stepIndex % 70 < 50 ? SW_TRUE : SW_FALSE;
        input._bSpecialPressed = stepIndex % 90 == 45 ? SW_TRUE : SW_FALSE;
        match.setInput( SportsSide::kHome, input );
        match.update( kMatchFrame );
    };
    SW_EXPECT_TRUE( StateBytesTestUtil::isDeterministic<BaseballMatch>( setup, step, kStepsPerSecond * 60 ) );
}

namespace
{
    /** @brief 두 표를 건 게임 범위와 야구 디렉터 하나입니다. */
    struct BaseballGameModeTest : BaseballMatchTest
    {
        RecordingSoundPlayer              _soundPlayer{};
        SubsystemCollection               _scope{};
        unique_ptr<game::ScopedGameScope> _pScopeBinding{};
        GameObjectManager                 _manager{};
        BaseballGameModeComponent*        _pGameMode{ nullptr };

        BaseballGameModeTest()
        {
            SW_REQUIRE_TRUE( load( "0.5" ) );
            const bool bRegistered = _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const BaseballCatalog>( &_catalog );
            SW_REQUIRE_TRUE( bRegistered && _scope.registerBorrowed<const SportsTeamCatalog>( &_teams ) );
            _pScopeBinding = make_unique<game::ScopedGameScope>( _scope );
            _pGameMode     = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<BaseballGameModeComponent>();
            SW_REQUIRE_NOT_NULL( _pGameMode );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_homeTeam", "herons" ) );
            SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_awayTeam", "badgers" ) );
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

/** @brief [BaseballGameModeTest] 사람은 안방 팀만 몰고, 판이 열리기 전의 입력은 거절한다 */
SW_TEST_CASE_F( BaseballGameModeTest, OnlyTheHomeSideTakesPlayerInput )
{
    SW_EXPECT_FALSE( _pGameMode->submitPlayerInput( SportsSide::kHome, BaseballInput{} ) );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advanceFrames( 1 );
    SW_EXPECT_TRUE( _pGameMode->submitPlayerInput( SportsSide::kHome, BaseballInput{} ) );
    SW_EXPECT_FALSE( _pGameMode->submitPlayerInput( SportsSide::kAway, BaseballInput{} ) );
    _manager.endPlay();
}

/** @brief [BaseballGameModeTest] 난이도 이름이 표에 없으면 판을 열지 않는다 */
SW_TEST_CASE_F( BaseballGameModeTest, UnknownDifficultyDoesNotOpenTheMatch )
{
    SW_EXPECT_LOG( "Baseball.UnknownDifficulty" );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *_pGameMode, "_difficulty", "legend" ) );
    _manager.beginPlay();
    SW_EXPECT_FALSE( _pGameMode->isStarted() );
    _manager.endPlay();
}

/** @brief [BaseballGameModeTest] 사람이 손을 놓고 있으면 지고, 디렉터는 미니게임을 한 번 끝낸다(흐름이 없으면 오류) */
SW_TEST_CASE_F( BaseballGameModeTest, IdlePlayerLoses )
{
    SW_EXPECT_LOG( "GameMode.FinishWithoutMinigame" );
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    for ( int32 frame = 0; frame < kMaxMatchStep && _pGameMode->getMatch().isOver() == false; ++frame )
    {
        advanceFrames( 1 );
    }
    SW_REQUIRE_TRUE( _pGameMode->getMatch().isOver() );
    SW_EXPECT_TRUE( _pGameMode->getAwayScore() > _pGameMode->getHomeScore() ); // 볼넷만으로도 점수가 날 수 있어 0 점인지는 보지 않는다
    SW_EXPECT_TRUE( _pGameMode->getMatchResult() == MatchResult::Lose );
    SW_EXPECT_FALSE( _pGameMode->isAcceptingInput() );
    advanceFrames( kStepsPerSecond ); // 결과 0.5 초를 넘긴다
    _manager.endPlay();
}

/** @brief [BaseballGameModeTest] 쓴 상태를 되살리면 볼카운트 · 주자 · 공이 그때로 돌아간다 */
SW_TEST_CASE_F( BaseballGameModeTest, StateRoundTripsThroughTheDirector )
{
    _manager.beginPlay();
    SW_REQUIRE_TRUE( _pGameMode->isStarted() );
    advanceFrames( kStepsPerSecond * 20 );
    const float3        ballPosition = _pGameMode->getMatch().getBall()._position;
    const BaseballPhase phase        = _pGameMode->getMatch().getPhase();
    const size_t        runnerCount  = _pGameMode->getMatch().getRunners().size();
    vector<uint8>       bytes        = StateBytesTestUtil::computeStateBytes( *_pGameMode );
    const vector<uint8> saved        = bytes;
    advanceFrames( kStepsPerSecond * 5 );
    sw::ComponentStateCodec::restoreComponent( *_pGameMode, std::move( bytes ) );
    SW_EXPECT_TRUE( _pGameMode->getMatch().getBall()._position == ballPosition );
    SW_EXPECT_TRUE( _pGameMode->getMatch().getPhase() == phase );
    SW_EXPECT_EQUAL( runnerCount, _pGameMode->getMatch().getRunners().size() );
    SW_EXPECT_TRUE( StateBytesTestUtil::computeStateBytes( *_pGameMode ) == saved );
    _manager.endPlay();
}

SW_TEST_FILE_END()

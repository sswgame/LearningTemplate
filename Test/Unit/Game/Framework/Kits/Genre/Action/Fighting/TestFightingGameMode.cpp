// FightingGameModeTest — 격투 디렉터: 명령은 대전이 열린 동안만 받고, 카탈로그가 없거나 모르는 캐릭터면 열지 않으며, 플레이어의 하단으로 이긴 대전은 기술 표의 소리와 결과 값을 내고 상태 바이트를 왕복한다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/Component/FightingGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameResultSource.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestFightingGameMode )

using namespace sw;

namespace
{
    /** @struct FightingGameModeComponentTestAccess @brief `FightingGameModeComponent` 의 비공개 값을 테스트에 엽니다. */
    struct FightingGameModeComponentTestAccess
    {
        static constexpr const utf8* kMatchField = "_match";

        static optional<float32> findDistance( const FightingGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<optional<FightingMatch>>( self, kMatchField ).transform( &FightingMatch::computeDistance ); }
        static optional<int32> findOpponentHealth( const FightingGameModeComponent& self )
        {
            return test::ReflectedFieldRead::readReference<optional<FightingMatch>>( self, kMatchField ).transform( []( const FightingMatch& match )
            { return match.getFighter( FightingGameModeComponent::kOpponent )._health; } );
        }
        static optional<int32> findRound( const FightingGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<optional<FightingMatch>>( self, kMatchField ).transform( &FightingMatch::getRound ); }
        static optional<float32> findStageHalfSize( const FightingGameModeComponent& self )
        {
            return test::ReflectedFieldRead::readReference<optional<FightingMatch>>( self, kMatchField ).transform( []( const FightingMatch& match )
            { return match.getSettings()._stageHalfSize; } );
        }
        static int32 getDraftBanCount( const FightingGameModeComponent& self ) { return self.getSetup().isActive() ? static_cast<int32>( self.getSetup().findDraft()->getBans().size() ) : 0; }
    };

    constexpr const utf8* kFightingDirectorCatalogXML = R"(<FighterCatalog buttons="1,2,3,4">
  <Fighter id="basic" name="Basic" health="10" sidestep="u" sidestepDown="d,n" jump="u/f"><Move id="low" command="3" startSound="LowStart" hitSound="LowHit" blockSound="LowBlocked" startup="3" active="2" recovery="6" damage="10" hitstun="12" blockstun="6" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move></Fighter>
  <Fighter id="other" name="Other" health="20" sidestep="u" sidestepDown="d,n" jump="u/f"><Move id="low" command="3" startSound="LowStart" hitSound="LowHit" blockSound="LowBlocked" startup="3" active="2" recovery="6" damage="10" hitstun="12" blockstun="6" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move></Fighter>
  <Stage id="small" name="Small" halfSize="3" startDistance="1.2"/>
  <Stage id="middle" name="Middle" halfSize="4" startDistance="1.2"/>
  <Stage id="wide" name="Wide" halfSize="6" startDistance="1.2"/>
  <Stage id="huge" name="Huge" halfSize="7" startDistance="1.2"/>
</FighterCatalog>)";

    // 상대는 닿는 거리가 짧아 걸어오기만 한다(가드하지 않는다) — 난수와 상관없이 하단 한 방에 진다.
    constexpr const utf8* kFightingDirectorXML = R"(<FightingGameModeComponent _playerFighter="basic" _opponentFighter="basic" _cpuThinkFrames="1" _cpuAttackRange="0.1" _winReward="30" _wonSound="FightingWon" _lostSound="FightingLost">
  <_arrEventSound>
    <entry key="MoveStarted"></entry>
    <entry key="Hit"></entry>
    <entry key="Blocked"></entry>
    <entry key="Screw">FightingLaunch</entry>
    <entry key="Bound">FightingLaunch</entry>
    <entry key="WallSplat">FightingWallSplat</entry>
    <entry key="ThrowGrab">FightingThrowGrab</entry>
    <entry key="ThrowBroken">FightingThrowBroken</entry>
    <entry key="ThrowLanded"></entry>
    <entry key="Sidestep">FightingSidestep</entry>
    <entry key="RageEntered">FightingSpecial</entry>
    <entry key="RageArt">FightingSpecial</entry>
    <entry key="HeatActivated">FightingSpecial</entry>
    <entry key="Knockout">FightingRoundEnd</entry>
    <entry key="TimeOut">FightingRoundEnd</entry>
    <entry key="RoundEnd"></entry>
    <entry key="MatchEnd"></entry>
    <entry key="WeaponSwitched"></entry>
  </_arrEventSound>
  <_rules _roundsToWin="1" _startDistance="1.2" />
</FightingGameModeComponent>)";

    constexpr uint8   kFightingGameModeNeutral    = 5;
    constexpr uint16  kFightingGameModeLowButton  = 1 << 2; ///< 버튼 "3"
    constexpr float32 kFightingGameModeFrame      = 1.0f / 60.0f;
    constexpr int32   kFightingGameModeFrameLimit = 30;

    /** @brief 카탈로그를 건 게임 범위와 디렉터 하나입니다. */
    struct FightingDirectorTest
    {
        FighterCatalog             _fighters{};
        RecordingSoundPlayer       _soundPlayer{};
        SubsystemCollection        _scope{};
        GameObjectManager          _manager{};
        FightingGameModeComponent* _pGameMode{ nullptr };

        [[nodiscard]] bool open( const utf8* pDirectorXML )
        {
            if ( _fighters.loadFromDetachedText( kFightingDirectorCatalogXML, "FightingGameModeTest" ) == false )
                return false;
            if ( _scope.registerBorrowed<const FighterCatalog>( &_fighters ) == false || _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) == false )
                return false;
            _pGameMode = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<FightingGameModeComponent>();
            return _pGameMode != nullptr && XMLSerializer::deserialize( _pGameMode, *FightingGameModeComponent::StaticType(), pDirectorXML ).isRead();
        }
    };
} // namespace

/** @brief [FightingGameModeTest] 대전이 열리기 전의 입력 명령은 거절한다 — 클라이언트가 먼저 돌아도 대전을 바꾸지 않는다 */
SW_TEST_CASE( FightingGameModeTest, InputBeforeTheMatchOpensIsRefused )
{
    GameObjectManager          manager;
    FightingGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<FightingGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->isAcceptingInput() );
    SW_EXPECT_FALSE( pGameMode->submitPlayerInput( kFightingGameModeNeutral, kFightingGameModeLowButton ) );
    SW_EXPECT_FALSE( FightingGameModeComponentTestAccess::findRound( *pGameMode ).has_value() );
}

/** @brief [FightingGameModeTest] 캐릭터 카탈로그가 범위에 없으면 오류를 남기고 대전을 열지 않는다 */
SW_TEST_CASE( FightingGameModeTest, MatchWithoutTheCatalogDoesNotOpen )
{
    SW_EXPECT_LOG( "GameMode.BoundCatalogMissing" );
    GameObjectManager          manager;
    FightingGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<FightingGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( pGameMode, *FightingGameModeComponent::StaticType(), kFightingDirectorXML ).isRead() ); // 카탈로그만 빠진 디렉터
    manager.beginPlay();
    SW_EXPECT_FALSE( pGameMode->isStarted() );
    manager.endPlay();
}

/** @brief [FightingGameModeTest] 카탈로그에 없는 캐릭터를 적은 씬은 대전을 열지 않는다 */
SW_TEST_CASE( FightingGameModeTest, UnknownFighterDoesNotOpen )
{
    SW_EXPECT_LOG( "Fighting.UnknownFighter" );
    FightingDirectorTest test;
    SW_REQUIRE_TRUE( test.open( R"(<FightingGameModeComponent _playerFighter="basic" _opponentFighter="ghost" _wonSound="FightingWon" _lostSound="FightingLost">
  <_arrEventSound>
    <entry key="MoveStarted"></entry>
    <entry key="Hit"></entry>
    <entry key="Blocked"></entry>
    <entry key="Screw">FightingLaunch</entry>
    <entry key="Bound">FightingLaunch</entry>
    <entry key="WallSplat">FightingWallSplat</entry>
    <entry key="ThrowGrab">FightingThrowGrab</entry>
    <entry key="ThrowBroken">FightingThrowBroken</entry>
    <entry key="ThrowLanded"></entry>
    <entry key="Sidestep">FightingSidestep</entry>
    <entry key="RageEntered">FightingSpecial</entry>
    <entry key="RageArt">FightingSpecial</entry>
    <entry key="HeatActivated">FightingSpecial</entry>
    <entry key="Knockout">FightingRoundEnd</entry>
    <entry key="TimeOut">FightingRoundEnd</entry>
    <entry key="RoundEnd"></entry>
    <entry key="MatchEnd"></entry>
    <entry key="WeaponSwitched"></entry>
  </_arrEventSound>
</FightingGameModeComponent>)" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_EXPECT_FALSE( test._pGameMode->isStarted() );
    test._manager.endPlay();
}

/** @brief [FightingGameModeTest] 플레이어의 하단 명령이 걸어오는 상대를 쓰러뜨리면 대전이 끝나고 상금이 결과 값이 되며, 그 판의 상태 바이트가 같은 판으로 되살아난다 */
SW_TEST_CASE( FightingGameModeTest, PlayerLowWinsTheMatchAndReportsTheMoney )
{
    FightingDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kFightingDirectorXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    SW_EXPECT_FALSE( test._pGameMode->submitPlayerInput( 0, kFightingGameModeLowButton ) ); // 넘패드에 없는 방향
    test._manager.update( GameSeconds{ kFightingGameModeFrame } );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( kFightingGameModeNeutral, kFightingGameModeLowButton ) );
    for ( int32 frame = 0; frame < kFightingGameModeFrameLimit && test._pGameMode->getMatchWinner() < 0; ++frame )
    {
        test._manager.update( GameSeconds{ kFightingGameModeFrame } );
    }
    SW_EXPECT_EQUAL( FightingGameModeComponent::kPlayer, test._pGameMode->getMatchWinner() );
    // 기술 표의 소리가 난다 — 낸 기술의 시작 하나, 맞음 하나.
    SW_EXPECT_EQUAL( 1, test._soundPlayer.countPosted( "LowStart" ) );
    SW_EXPECT_EQUAL( 1, test._soundPlayer.countPosted( "LowHit" ) );
    SW_EXPECT_EQUAL( 0, test._soundPlayer.countPosted( "LowBlocked" ) );
    SW_EXPECT_EQUAL( 0, FightingGameModeComponentTestAccess::findOpponentHealth( *test._pGameMode ).value() );
    SW_EXPECT_FALSE( test._pGameMode->isAcceptingInput() );

    vector<MinigameResultValue> listValue;
    test._pGameMode->getOwner().findInterface<IMinigameResultSource>()->collectMinigameResult( listValue ); // 판 결과는 디렉터의 포트를 거쳐 모은다
    SW_REQUIRE_EQUAL( size_t( 1 ), listValue.size() );
    SW_EXPECT_TRUE( listValue[0]._name == hashed_string( MinigameResultValue::kMoneyName ) );
    SW_EXPECT_EQUAL( int64{ 30 }, listValue[0]._amount );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( FightingGameModeComponent::kPlayer, test._pGameMode->getMatchWinner() );
    Archive rewritten;
    test._pGameMode->writeState( rewritten );
    SW_EXPECT_EQUAL( written.getSize(), rewritten.getSize() );
    test._manager.endPlay();
}

/** @brief [FightingGameModeTest] 밴픽 중에는 싸우는 입력을 받지 않고, 컴퓨터가 제 차례를 고른 뒤 고른 캐릭터로 대전을 연다 */
SW_TEST_CASE( FightingGameModeTest, DraftPicksTheFighters )
{
    FightingDirectorTest test;
    string               directorXML( kFightingDirectorXML );
    const string         kRoot( "<FightingGameModeComponent " );
    directorXML.insert( kRoot.size(), "_draftTurns=\"p0 p1\" " );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 1, ( test._pGameMode->getSetup().isActive() ? 1 : 0 ) );
    SW_EXPECT_FALSE( test._pGameMode->submitPlayerInput( kFightingGameModeNeutral, kFightingGameModeLowButton ) );
    SW_EXPECT_TRUE( test._pGameMode->submitPlayerDraft( "other" ) );
    SW_EXPECT_FALSE( test._pGameMode->submitPlayerDraft( "basic" ) ); // 컴퓨터 차례
    for ( int32 frame = 0; frame < kFightingGameModeFrameLimit * 4 && ( test._pGameMode->getSetup().isActive() ? 1 : 0 ) != 0; ++frame )
    {
        test._manager.update( GameSeconds{ kFightingGameModeFrame } );
    }
    SW_EXPECT_EQUAL( 0, ( test._pGameMode->getSetup().isActive() ? 1 : 0 ) );
    SW_EXPECT_EQUAL( 10, FightingGameModeComponentTestAccess::findOpponentHealth( *test._pGameMode ).value() );
    test._manager.endPlay();
}

/** @brief [FightingGameModeTest] 무대를 금지하고 투표하면 두 표 중 하나의 크기로 대전이 열린다 — 금지한 무대는 고르지 못한다 */
SW_TEST_CASE( FightingGameModeTest, StageVoteSizesTheArena )
{
    FightingDirectorTest test;
    string               directorXML( kFightingDirectorXML );
    const string         kRoot( "<FightingGameModeComponent " );
    directorXML.insert( kRoot.size(), "_stageTurns=\"b0 b1 p0 p1\" " );
    SW_REQUIRE_TRUE( test.open( directorXML.c_str() ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 1, ( test._pGameMode->getSetup().isStagePhase() ? 1 : 0 ) );
    SW_EXPECT_TRUE( test._pGameMode->submitPlayerDraft( "small" ) );
    for ( int32 frame = 0; frame < kFightingGameModeFrameLimit * 4 && FightingGameModeComponentTestAccess::getDraftBanCount( *test._pGameMode ) < 2; ++frame )
    {
        test._manager.update( GameSeconds{ kFightingGameModeFrame } );
    }
    SW_EXPECT_FALSE( test._pGameMode->submitPlayerDraft( "small" ) ); // 금지한 무대
    SW_EXPECT_TRUE( test._pGameMode->submitPlayerDraft( "huge" ) );
    for ( int32 frame = 0; frame < kFightingGameModeFrameLimit * 4 && ( test._pGameMode->getSetup().isActive() ? 1 : 0 ) != 0; ++frame )
    {
        test._manager.update( GameSeconds{ kFightingGameModeFrame } );
    }
    SW_EXPECT_EQUAL( 0, ( test._pGameMode->getSetup().isActive() ? 1 : 0 ) );
    const hashed_string picked = test._pGameMode->getSetup()._pickedStage;
    SW_EXPECT_TRUE( picked == hashed_string( "huge" ) || picked == hashed_string( "wide" ) || picked == hashed_string( "middle" ) );
    SW_EXPECT_FALSE( picked == hashed_string( "small" ) );
    SW_REQUIRE_TRUE( FightingGameModeComponentTestAccess::findStageHalfSize( *test._pGameMode ).has_value() );
    SW_EXPECT_EQUAL( test._fighters.findStage( picked )->_halfSize, FightingGameModeComponentTestAccess::findStageHalfSize( *test._pGameMode ).value() );
    test._manager.endPlay();
}

/** @brief [FightingGameModeTest] 준비 상태의 사본으로 되돌려 같은 입력을 다시 넣으면 같은 무대 · 캐릭터가 정해진다(롤백 대전의 되감기) */
SW_TEST_CASE( FightingGameModeTest, SetupRewindReproducesThePicks )
{
    FighterCatalog fighters;
    SW_REQUIRE_TRUE( fighters.loadFromDetachedText( kFightingDirectorCatalogXML, "FightingGameModeTest" ) );
    FightingMatchSetup setup;
    SW_REQUIRE_TRUE( setup.start( fighters, FightingRules{}, "basic", "basic", "b0 b1 p0 p1", "p0 p1", Duration::fromSeconds( 1 ), 7 ) );
    SW_EXPECT_TRUE( setup.submit( 0, "small" ) == DraftResult::Ok );
    SW_EXPECT_TRUE( setup.submit( 1, "middle" ) == DraftResult::Ok );
    const FightingMatchSetup saved   = setup;
    const auto               runRest = []( FightingMatchSetup& target )
    {
        (void)target.submit( 0, "wide" );
        (void)target.submit( 1, "huge" );
        (void)target.update( kFightingGameModeFrame ); // 무대 단계가 끝난다
        (void)target.submit( 0, "other" );
        (void)target.submit( 1, "basic" );
        return target.update( kFightingGameModeFrame );
    };
    SW_EXPECT_TRUE( runRest( setup ) );
    FightingMatchSetup rewound = saved;
    SW_EXPECT_TRUE( runRest( rewound ) );
    SW_EXPECT_TRUE( rewound._pickedStage == setup._pickedStage );
    SW_EXPECT_TRUE( rewound._arrPickedID[0] == setup._arrPickedID[0] );
    SW_EXPECT_TRUE( rewound._arrPickedID[1] == setup._arrPickedID[1] );
    FightingMatch match;
    SW_REQUIRE_TRUE( rewound.initializeMatch( match ) );
    SW_EXPECT_EQUAL( fighters.findStage( rewound._pickedStage )->_halfSize, match.getSettings()._stageHalfSize );
}

/** @brief [FightingGameModeTest] 스타일이 둘 이상인 캐릭터는 플레이어부터 한 차례씩 고르고, 시간이 다 되면 대신 정하며, 고른 스타일로 대전이 열린다 */
SW_TEST_CASE( FightingGameModeTest, StylePhaseAsksEachTeamInTurn )
{
    FighterCatalog fighters;
    SW_REQUIRE_TRUE( fighters.loadFromDetachedText( R"(<FighterCatalog buttons="1,2,3,4"><Fighter id="stylist" name="Stylist" sidestep="u" sidestepDown="d,n" jump="u/f">
  <Move id="low" command="3" startup="3" active="2" recovery="6"/><Weapon id="open"/><Weapon id="closed"/></Fighter></FighterCatalog>)",
                                                    "FightingGameModeTest" ) );
    FightingMatchSetup setup;
    SW_REQUIRE_TRUE( setup.start( fighters, FightingRules{}, "stylist", "stylist", "", "", Duration::fromSeconds( 1 ), 7 ) );
    SW_REQUIRE_TRUE( setup.isStylePhase() );
    SW_EXPECT_EQUAL( 0, setup.findTurnTeam().value() );
    const int32 firstTurn = setup.computeTurnKey();
    SW_EXPECT_TRUE( setup.submit( 1, "closed" ) == DraftResult::NotYourTurn );
    SW_EXPECT_TRUE( setup.submit( 0, "closed" ) == DraftResult::Ok );
    SW_EXPECT_TRUE( setup.update( kFightingGameModeFrame ) ); // 고른 것이 바뀌었다 — 상대 차례가 남았다
    SW_EXPECT_TRUE( setup.isActive() );
    SW_EXPECT_EQUAL( 1, setup.findTurnTeam().value() );
    SW_EXPECT_TRUE( setup.computeTurnKey() != firstTurn );
    SW_EXPECT_TRUE( setup.update( 2.0f ) ); // 제한 시간이 지났다
    SW_EXPECT_FALSE( setup.isActive() );
    SW_EXPECT_TRUE( setup._arrPickedStyle[0] == hashed_string( "closed" ) );
    SW_EXPECT_FALSE( setup._arrPickedStyle[1].empty() );
    FightingMatch match;
    SW_REQUIRE_TRUE( setup.initializeMatch( match ) );
    SW_EXPECT_EQUAL( 1, match.getFighter( 0 )._weaponIndex );
}

/** @brief [FightingGameModeTest] 훈련을 켜면 대전이 새로 열려 상대가 걸어오지 않고 가만히 서며, 훈련 깃발은 상태 바이트에 실린다. 대전이 열리기 전에는 받지 않는다 */
SW_TEST_CASE( FightingGameModeTest, TrainingReopensTheMatchWithAStandingOpponent )
{
    FightingDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kFightingDirectorXML ) );
    SW_EXPECT_FALSE( test._pGameMode->setTraining( true ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 0, test._pGameMode->getTraining() );
    SW_REQUIRE_TRUE( test._pGameMode->setTraining( true ) );
    SW_EXPECT_EQUAL( 1, test._pGameMode->getTraining() );
    SW_EXPECT_NEAR( 0.0f, test._pGameMode->computeSecondsRemaining(), 1.0e-4f ); // 훈련 대전은 라운드 시간이 없다
    const float32 distance = FightingGameModeComponentTestAccess::findDistance( *test._pGameMode ).value();
    for ( int32 frame = 0; frame < kFightingGameModeFrameLimit; ++frame )
    {
        test._manager.update( GameSeconds{ kFightingGameModeFrame } );
    }
    SW_EXPECT_NEAR( distance, FightingGameModeComponentTestAccess::findDistance( *test._pGameMode ).value(), 1.0e-4f ); // 컴퓨터 상대라면 닿는 거리까지 걸어온다
    SW_EXPECT_TRUE( test._pGameMode->isAcceptingInput() );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    SW_REQUIRE_TRUE( test._pGameMode->setTraining( false ) );
    SW_EXPECT_EQUAL( 0, test._pGameMode->getTraining() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_EQUAL( 1, test._pGameMode->getTraining() );
    SW_EXPECT_NEAR( 0.0f, test._pGameMode->computeSecondsRemaining(), 1.0e-4f ); // 되살린 대전도 훈련 규칙으로 열렸다
    test._manager.endPlay();
}

SW_TEST_FILE_END()

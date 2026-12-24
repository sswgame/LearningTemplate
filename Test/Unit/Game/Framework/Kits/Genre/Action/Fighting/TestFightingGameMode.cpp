// FightingGameModeTest — 격투 디렉터: 명령은 대전이 열린 동안만 받고, 카탈로그가 없거나 모르는 캐릭터면 열지 않으며, 플레이어의 하단으로 이긴 대전은 기술 표의 소리와 결과 값을 내고 상태 바이트를 왕복한다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/Component/FightingGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameResultSource.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"

SW_TEST_FILE_BEGIN( TestFightingGameMode )

using namespace sw;

namespace
{
    constexpr const utf8* kFightingDirectorMoveXML = R"(<MoveCatalog>
  <Move id="low" startSound="LowStart" hitSound="LowHit" blockSound="LowBlocked" startup="3" active="2" recovery="6" damage="10" hitstun="12" blockstun="6" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
</MoveCatalog>)";

    constexpr const utf8* kFightingDirectorCatalogXML = R"(<FighterCatalog buttons="1,2,3,4">
  <Fighter id="basic" name="Basic" health="10" sidestep="u" sidestepDown="d,n" jump="u/f"><Move id="low" command="3"/></Fighter>
  <Fighter id="other" name="Other" health="20" sidestep="u" sidestepDown="d,n" jump="u/f"><Move id="low" command="3"/></Fighter>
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
        MoveCatalog                _moves{};
        FighterCatalog             _fighters{};
        RecordingSoundPlayer       _soundPlayer{};
        SubsystemCollection        _scope{};
        GameObjectManager          _manager{};
        FightingGameModeComponent* _pGameMode{ nullptr };

        [[nodiscard]] bool open( const utf8* pDirectorXML )
        {
            if ( _moves.loadFromDetachedText( kFightingDirectorMoveXML, "FightingGameModeTest" ) == false || _fighters.loadFromDetachedText( kFightingDirectorCatalogXML, _moves, "FightingGameModeTest" ) == false )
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
    SW_EXPECT_FALSE( pGameMode->findRound().has_value() );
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
    SW_EXPECT_EQUAL( 0, test._pGameMode->findOpponentHealth().value() );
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
    SW_EXPECT_EQUAL( 1, test._pGameMode->getDrafting() );
    SW_EXPECT_FALSE( test._pGameMode->submitPlayerInput( kFightingGameModeNeutral, kFightingGameModeLowButton ) );
    SW_EXPECT_TRUE( test._pGameMode->submitPlayerDraft( "other" ) );
    SW_EXPECT_FALSE( test._pGameMode->submitPlayerDraft( "basic" ) ); // 컴퓨터 차례
    for ( int32 frame = 0; frame < kFightingGameModeFrameLimit * 4 && test._pGameMode->getDrafting() != 0; ++frame )
    {
        test._manager.update( GameSeconds{ kFightingGameModeFrame } );
    }
    SW_EXPECT_EQUAL( 0, test._pGameMode->getDrafting() );
    SW_EXPECT_EQUAL( 10, test._pGameMode->findOpponentHealth().value() );
    test._manager.endPlay();
}

SW_TEST_FILE_END()

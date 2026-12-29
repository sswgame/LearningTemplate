// MatchGoalGameModeTest — 씬 데이터의 승 · 패 조건으로 판을 끝내는 디렉터(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/MatchGoalGameModeComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/World/Environment/WorldClockTestAccess.h"

SW_TEST_FILE_BEGIN( TestMatchGoalGameMode )

using namespace sw;

namespace
{
    /** @brief 판 상태 · 지갑 · 목표 디렉터 하나씩입니다. 계절은 봄 · 여름이고 열흘씩이다. */
    struct GoalWorld
    {
        GameObjectManager           _manager;
        GameStateComponent*         _pGameState{ nullptr };
        WalletComponent*            _pWallet{ nullptr };
        MatchGoalGameModeComponent* _pGoal{ nullptr };

        GoalWorld( const utf8* pWinWhen, const utf8* pLoseWhen )
        {
            GameObject* const pPlayer = _manager.createGameObject( hashed_string( "Player" ) );
            _pWallet                  = pPlayer->addComponent<WalletComponent>();
            test::ReflectedFieldRead::write( *_pWallet, "_currency", hashed_string( "Gold" ) );
            GameObject* const pDirector = _manager.createGameObject( hashed_string( "Director" ) );
            _pGameState                 = pDirector->addComponent<GameStateComponent>();
            _pGoal                      = pDirector->addComponent<MatchGoalGameModeComponent>();
            test::ReflectedFieldRead::write( *_pGoal, "_playerState", pPlayer->getHandle() );
            test::ReflectedFieldRead::write( *_pGoal, "_winWhen", string( pWinWhen ) );
            test::ReflectedFieldRead::write( *_pGoal, "_loseWhen", string( pLoseWhen ) );
        }

        GameStateInitResult openGameState()
        {
            GameStateDesc settings;
            settings._clock._listSeason    = { hashed_string( "Spring" ), hashed_string( "Summer" ) };
            settings._clock._daysPerSeason = 10;
            return _pGameState->initialize( settings );
        }

        MatchResult step()
        {
            _manager.update( GameSeconds{ 1.0f / 60.0f } );
            return _pGoal->getMatchResult();
        }
    };
} // namespace

/** @brief [MatchGoalGameModeTest] 깃발이 모두 서고 달력 조건도 맞아야 이긴다. 기한 전에는 지지 않는다 */
SW_TEST_CASE( MatchGoalGameModeTest, WinsWhenEveryFlagIsSet )
{
    const FlagName bridge = test::TestRunner::declareTestFlag( "goalBridge" );
    const FlagName gate   = test::TestRunner::declareTestFlag( "goalGate" );
    GoalWorld      world( "goalBridge && goalGate && season(Spring)", "date(fromSeason=Summer, fromDay=1)" );
    SW_REQUIRE_TRUE( world.openGameState() == GameStateInitResult::Fresh );
    world._manager.beginPlay();
    SW_REQUIRE_TRUE( world._pGoal->isStarted() );
    SW_EXPECT_TRUE( world.step() == MatchResult::Ongoing );
    world._pGameState->getFlags().setFlag( bridge );
    SW_EXPECT_TRUE( world.step() == MatchResult::Ongoing );
    world._pGameState->getFlags().setFlag( gate );
    SW_EXPECT_TRUE( world.step() == MatchResult::Win );
    world._manager.endPlay();
}

/** @brief [MatchGoalGameModeTest] 기한 날이 되면 지고, 같은 걸음에 목표도 채웠으면 이긴다 */
SW_TEST_CASE( MatchGoalGameModeTest, DeadlineLosesUnlessTheGoalIsMet )
{
    for ( const bool bPaid : { false, true } )
    {
        GoalWorld world( "money >= 50", "date(fromSeason=Summer, fromDay=1)" );
        SW_REQUIRE_TRUE( world.openGameState() == GameStateInitResult::Fresh );
        world._manager.beginPlay();
        SW_REQUIRE_TRUE( WorldClockTestAccess::setTime( world._pGameState->getClock(), 9, 6.0f ) ); // 봄 마지막 날
        SW_EXPECT_TRUE( world.step() == MatchResult::Ongoing );
        SW_REQUIRE_TRUE( WorldClockTestAccess::setTime( world._pGameState->getClock(), 10, 6.0f ) );
        SW_EXPECT_TRUE( world._pWallet->getWallet().add( hashed_string( "Gold" ), bPaid ? 50 : 49 ) );
        SW_EXPECT_TRUE( world.step() == ( bPaid ? MatchResult::Win : MatchResult::Lose ) );
        world._manager.endPlay();
    }
}

/** @brief [MatchGoalGameModeTest] 새 판은 지난 판의 깃발 없이 열려 바로 이기지 않고, 이은 판은 저장한 깃발을 지킨다 */
SW_TEST_CASE( MatchGoalGameModeTest, OnlyARestoredGameKeepsItsFlags )
{
    const FlagName bridge = test::TestRunner::declareTestFlag( "goalBridge" );
    vector<uint8>  savedBytes;
    {
        GoalWorld first( "goalBridge", "" );
        SW_REQUIRE_TRUE( first.openGameState() == GameStateInitResult::Fresh );
        first._pGameState->getFlags().setFlag( bridge );
        Archive saved;
        first._pGameState->writeState( saved );
        saved.writeData( savedBytes );
    }

    GoalWorld fresh( "goalBridge", "" );
    SW_REQUIRE_TRUE( fresh.openGameState() == GameStateInitResult::Fresh );
    fresh._manager.beginPlay();
    SW_EXPECT_TRUE( fresh.step() == MatchResult::Ongoing );
    fresh._manager.endPlay();

    GoalWorld restored( "goalBridge", "" );
    ComponentStateCodec::restoreComponent( *restored._pGameState, std::move( savedBytes ) );
    SW_REQUIRE_TRUE( restored.openGameState() == GameStateInitResult::Restored );
    restored._manager.beginPlay();
    SW_EXPECT_TRUE( restored.step() == MatchResult::Win );
    restored._manager.endPlay();
}

/** @brief [MatchGoalGameModeTest] 열린 판 상태가 없거나, 이기는 조건이 비었거나, 조건 글이 틀리면 판을 열지 않는다 */
SW_TEST_CASE( MatchGoalGameModeTest, BrokenSetupDoesNotStart )
{
    SW_EXPECT_LOG( "MatchGoal.NeedsGameState" );
    GoalWorld closed( "money >= 1", "" );
    closed._manager.beginPlay();
    SW_EXPECT_FALSE( closed._pGoal->isStarted() );
    closed._manager.endPlay();

    SW_EXPECT_LOG( "MatchGoal.NoWinCondition" );
    GoalWorld noWin( "", "money >= 1" );
    SW_REQUIRE_TRUE( noWin.openGameState() == GameStateInitResult::Fresh );
    noWin._manager.beginPlay();
    SW_EXPECT_FALSE( noWin._pGoal->isStarted() );
    noWin._manager.endPlay();

    SW_EXPECT_LOG( "ConditionExpr.Invalid" );
    GoalWorld typo( "money >= 1", "goalUndeclaredFlag" );
    SW_REQUIRE_TRUE( typo.openGameState() == GameStateInitResult::Fresh );
    typo._manager.beginPlay();
    SW_EXPECT_FALSE( typo._pGoal->isStarted() );
    typo._manager.endPlay();
}

SW_TEST_FILE_END()

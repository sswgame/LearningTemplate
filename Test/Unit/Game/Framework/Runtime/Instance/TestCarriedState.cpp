// CarriedStateTest — 월드 이동이 데려가는 상태: 진행(판 · 파티) 플래그와 조종자의 지갑이 도착한 씬의 것이 되고 폰은 서 있던 자리에 남으며, 받을 곳이 없으면 오류다. 입구에는 이동한 사람만 선다(nogpu, 헤드리스).
#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"
#include "Game/Framework/Runtime/Instance/CarriedState.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestCarriedState )

using namespace sw;

namespace
{
    /** @brief 열린 판 상태 · 지갑과 플레이어 상태를 든 조종자 · 그가 쥔 폰이 있는 씬입니다. 폰은 @p pawnPosition 에 선다. */
    struct CarriedStateFixture
    {
        GameObjectManager   _manager;
        GameStateComponent* _pState{ nullptr };
        WalletComponent*    _pWallet{ nullptr };
        SceneComponent*     _pPawnRoot{ nullptr };
        GameObject*         _pController{ nullptr };

        explicit CarriedStateFixture( const float3& pawnPosition )
        {
            SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 기본 폰의 Look 축이 빈 입력 맵에 없다
            _pState = _manager.createGameObject( hashed_string( "State" ) )->addComponent<GameStateComponent>();
            SW_REQUIRE_NOT_NULL( _pState );
            SW_REQUIRE_TRUE( _pState->initialize( GameStateDesc{} ) == GameStateInitResult::Fresh );
            GameObject* const pPawnObject = _manager.createGameObject( hashed_string( "Pawn" ) );
            _pPawnRoot                    = pPawnObject->addComponent<SceneComponent>();
            SW_REQUIRE_NOT_NULL( _pPawnRoot );
            _pPawnRoot->setWorldPosition( pawnPosition );
            PawnComponent* const pPawn       = pPawnObject->addComponent<PawnComponent>();
            _pController                     = _manager.createGameObject( hashed_string( "Controller" ) );
            _pWallet                         = _pController->addComponent<WalletComponent>();
            SW_REQUIRE_NOT_NULL( _pWallet );
            test::ReflectedFieldRead::edit<hashed_string>( *_pWallet, "_currency" ) = hashed_string( "Gold" ); // 플레이를 시작하려면 채워야 하는 필수 칸이다
            SW_REQUIRE_NOT_NULL( _pController->addComponent<PlayerStateComponent>() );
            PlayerControllerComponent* const pPlayer = _pController->addComponent<PlayerControllerComponent>();
            SW_REQUIRE_NOT_NULL( pPlayer );
            _manager.beginPlay();
            pPlayer->possess( *pPawn );
        }

        [[nodiscard]] int64 getGold() const { return _pWallet->getWallet().getBalance( hashed_string( "Gold" ) ); }

        /** @brief 이 플레이어를 협동 파티에 앉힙니다 — 파티 플래그가 플레이어의 표가 아니라 파티의 표로 간다. */
        void joinParty()
        {
            CoopGroupComponent* const pGroup = _manager.createGameObject( hashed_string( "Group" ) )->addComponent<CoopGroupComponent>();
            SW_REQUIRE_NOT_NULL( pGroup );
            vector<CoopSeatDef> listSeat( 1 );
            listSeat[0]._player                                                          = _pController->getHandle();
            test::ReflectedFieldRead::edit<vector<CoopSeatDef>>( *pGroup, "_listSeatDef" ) = std::move( listSeat );
        }

        /** @brief 이 플레이어가 보는 파티 플래그 표입니다(파티의 것, 파티가 없으면 제 것). */
        [[nodiscard]] GameFlags* findPartyFlags() const { return _pState->findOpenFlags( FlagScope::Party, _pController ); }
    };

    /** @brief 둘째 로컬 플레이어를 더한 씬입니다. 둘째 폰은 @p position 에 선다. */
    struct SecondPlayer
    {
        SceneComponent* _pPawnRoot{ nullptr };
        GameObject*     _pController{ nullptr };

        SecondPlayer( GameObjectManager& manager, const float3& position )
        {
            SW_EXPECT_LOG( "Control.NoLocalUser" ); // 입력 사용자는 하나뿐이다 — 자리만 보므로 입력은 없어도 된다
            GameObject* const pPawnObject = manager.createGameObject( hashed_string( "SecondPawn" ) );
            _pPawnRoot                    = pPawnObject->addComponent<SceneComponent>();
            SW_REQUIRE_NOT_NULL( _pPawnRoot );
            _pPawnRoot->setWorldPosition( position );
            PawnComponent* const pPawn               = pPawnObject->addComponent<PawnComponent>();
            _pController                             = manager.createGameObject( hashed_string( "SecondController" ) );
            PlayerControllerComponent* const pPlayer = _pController->addComponent<PlayerControllerComponent>();
            SW_REQUIRE_NOT_NULL( pPlayer );
            pPlayer->setPlayerIndex( 1 );
            pPlayer->possess( *pPawn );
        }
    };
} // namespace

/** @brief [CarriedStateTest] 진행 플래그와 지갑은 도착한 씬의 것이 되고, 폰은 도착한 씬에서 서 있던 자리에 남는다 */
SW_TEST_CASE( CarriedStateTest, ProgressAndPlayerMoveToTheArrivedScene )
{
    const FlagName      met = test::TestRunner::declareTestFlag( "carriedTest.metElder" );
    const float3        spawn{ 7.0f, 0.0f, 2.0f };
    CarriedStateFixture left{ float3{ -30.0f, 0.0f, 0.0f } };
    CarriedStateFixture arrived{ spawn };
    left._pState->getFlags().setFlag( met, 2 );
    left._pWallet->getWallet().add( hashed_string( "Gold" ), 120 );

    CarriedState carried;
    SW_REQUIRE_TRUE( carried.capture( left._manager, true, true ) );
    SW_REQUIRE_TRUE( carried.apply( arrived._manager ) );
    SW_EXPECT_EQUAL( 2, arrived._pState->getFlags().getFlag( met ) );
    SW_EXPECT_EQUAL( int64{ 120 }, arrived.getGold() );
    SW_EXPECT_TRUE( arrived._pPawnRoot->getWorldPosition() == spawn );
}

/** @brief [CarriedStateTest] 고르지 않은 것은 도착한 씬의 것 그대로다 */
SW_TEST_CASE( CarriedStateTest, UnselectedPartsStay )
{
    const FlagName      met = test::TestRunner::declareTestFlag( "carriedTest.metElder" );
    CarriedStateFixture left{ float3{} };
    CarriedStateFixture arrived{ float3{} };
    left._pState->getFlags().setFlag( met, 2 );
    left._pWallet->getWallet().add( hashed_string( "Gold" ), 120 );

    CarriedState carried;
    SW_REQUIRE_TRUE( carried.capture( left._manager, true, false ) );
    SW_REQUIRE_TRUE( carried.apply( arrived._manager ) );
    SW_EXPECT_EQUAL( 2, arrived._pState->getFlags().getFlag( met ) );
    SW_EXPECT_EQUAL( int64{ 0 }, arrived.getGold() );
}

/** @brief [CarriedStateTest] 도착한 씬에 판 상태 · 플레이어가 없으면 잃은 것마다 오류다. 데려온 것이 없으면(떠난 씬에 없었다) 조용히 지난다 */
SW_TEST_CASE( CarriedStateTest, MissingReceiverIsAnError )
{
    const CarriedStateFixture left{ float3{} };
    GameObjectManager         empty;
    CarriedState              carried;
    SW_REQUIRE_TRUE( carried.capture( left._manager, true, true ) );
    SW_EXPECT_LOG( "CarriedState.NoGameState" );
    SW_EXPECT_LOG( "CarriedState.NoPlayer" );
    SW_EXPECT_FALSE( carried.apply( empty ) );

    SW_REQUIRE_TRUE( carried.capture( empty, true, true ) );
    SW_EXPECT_TRUE( carried.apply( empty ) );
}

/** @brief [CarriedStateTest] 입구에 서면 폰이 그 자리에 놓인다. 자리(씬 컴포넌트)가 없는 입구는 오류이고 폰은 제자리다 */
SW_TEST_CASE( CarriedStateTest, PlayersStandAtTheEntrance )
{
    const float3              start{ 3.0f, 0.0f, 0.0f };
    const float3              doorPosition{ 1.0f, 2.0f, 3.0f };
    CarriedStateFixture       scene{ start };
    GameObject* const         pNowhere = scene._manager.createGameObject( hashed_string( "Nowhere" ) );
    SW_REQUIRE_NOT_NULL( pNowhere );
    SW_EXPECT_LOG( "CarriedState.EntranceWithoutTransform" );
    SW_EXPECT_FALSE( CarriedState::placePlayersAt( scene._manager, *pNowhere, nullptr ) );
    SW_EXPECT_TRUE( scene._pPawnRoot->getWorldPosition() == start );

    GameObject* const     pDoor      = scene._manager.createGameObject( hashed_string( "Gate" ) );
    SceneComponent* const pDoorScene = pDoor->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pDoorScene );
    pDoorScene->setWorldPosition( doorPosition );
    SW_EXPECT_TRUE( CarriedState::placePlayersAt( scene._manager, *pDoor, nullptr ) );
    SW_EXPECT_TRUE( scene._pPawnRoot->getWorldPosition() == doorPosition );
}

/**
 * @brief [CarriedStateTest] 이동한 사람을 적으면 폰으로 적든 조종자로 적든 그 사람만 입구에 선다. 적지 않으면 모두이고, 플레이어가 아닌 오브젝트면 오류이고 아무도 움직이지 않는다
 * @details 결함: 같은 씬의 문을 한 사람이 밟으면 협동 중인 다른 플레이어까지 모두 끌려갔다.
 */
SW_TEST_CASE( CarriedStateTest, OnlyTheTravelerStandsAtTheEntrance )
{
    const float3          firstStart{ 3.0f, 0.0f, 0.0f };
    const float3          secondStart{ -8.0f, 0.0f, 0.0f };
    const float3          doorPosition{ 1.0f, 2.0f, 3.0f };
    CarriedStateFixture   scene{ firstStart };
    const SecondPlayer    second{ scene._manager, secondStart };
    GameObject* const     pDoor      = scene._manager.createGameObject( hashed_string( "Gate" ) );
    SceneComponent* const pDoorScene = pDoor->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pDoorScene );
    pDoorScene->setWorldPosition( doorPosition );

    for ( const GameObject* const pTraveler : { &second._pPawnRoot->getOwner(), second._pController } )
    {
        second._pPawnRoot->setWorldPosition( secondStart );
        SW_EXPECT_TRUE( CarriedState::placePlayersAt( scene._manager, *pDoor, pTraveler ) );
        SW_EXPECT_TRUE( second._pPawnRoot->getWorldPosition() == doorPosition );
        SW_EXPECT_TRUE( scene._pPawnRoot->getWorldPosition() == firstStart );
    }
    second._pPawnRoot->setWorldPosition( secondStart );
    SW_EXPECT_LOG( "CarriedState.TravelerNotPlayer" );
    SW_EXPECT_FALSE( CarriedState::placePlayersAt( scene._manager, *pDoor, pDoor ) );
    SW_EXPECT_TRUE( scene._pPawnRoot->getWorldPosition() == firstStart );
    SW_EXPECT_TRUE( second._pPawnRoot->getWorldPosition() == secondStart );

    SW_EXPECT_TRUE( CarriedState::placePlayersAt( scene._manager, *pDoor, nullptr ) );
    SW_EXPECT_TRUE( scene._pPawnRoot->getWorldPosition() == doorPosition );
    SW_EXPECT_TRUE( second._pPawnRoot->getWorldPosition() == doorPosition );
}

/**
 * @brief [CarriedStateTest] 파티 플래그도 진행이다 — 떠난 씬의 파티가 켠 것이 도착한 씬의 파티에서 켜지고, 도착한 씬에만 켜져 있던 것은 꺼진다. 파티가 없는 씬으로 가면 플레이어의 표가 받는다
 * @details 결함: 판의 표만 데려가 협동 중 얻은 파티 플래그가 월드를 옮기면 사라지거나 그곳을 떠날 때의 옛 값으로 돌아갔다.
 */
SW_TEST_CASE( CarriedStateTest, PartyFlagsMoveWithTheProgress )
{
    const FlagName      key   = test::TestRunner::declareTestFlag( "carriedTest.partyKey", FlagLifetime::Permanent, FlagScope::Party );
    const FlagName      stale = test::TestRunner::declareTestFlag( "carriedTest.partyStale", FlagLifetime::Permanent, FlagScope::Party );
    CarriedStateFixture left{ float3{} };
    CarriedStateFixture arrived{ float3{} };
    CarriedStateFixture alone{ float3{} };
    left.joinParty();
    arrived.joinParty();
    GameFlags* const pLeftFlags    = left.findPartyFlags();
    GameFlags* const pArrivedFlags = arrived.findPartyFlags();
    SW_REQUIRE_NOT_NULL( pLeftFlags );
    SW_REQUIRE_NOT_NULL( pArrivedFlags );
    pLeftFlags->setFlag( key, 3 );
    pArrivedFlags->setFlag( stale );

    CarriedState carried;
    SW_REQUIRE_TRUE( carried.capture( left._manager, true, true ) );
    SW_REQUIRE_TRUE( carried.apply( arrived._manager ) );
    SW_EXPECT_EQUAL( 3, pArrivedFlags->getFlag( key ) );
    SW_EXPECT_FALSE( pArrivedFlags->hasFlag( stale ) );
    SW_REQUIRE_TRUE( carried.apply( alone._manager ) );
    const GameFlags* const pAloneFlags = alone.findPartyFlags();
    SW_REQUIRE_NOT_NULL( pAloneFlags );
    SW_EXPECT_EQUAL( 3, pAloneFlags->getFlag( key ) );
}

SW_TEST_FILE_END()

// CarriedStateTest — 월드 이동이 데려가는 상태: 진행 플래그와 조종자의 지갑이 도착한 씬의 것이 되고 폰은 서 있던 자리에 남으며, 받을 곳이 없으면 오류다(nogpu, 헤드리스).
#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Instance/CarriedState.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestCarriedState )

using namespace sw;

namespace
{
    /** @brief 열린 판 상태 · 지갑을 든 조종자 · 그가 쥔 폰이 있는 씬입니다. 폰은 @p pawnPosition 에 선다. */
    struct CarriedStateFixture
    {
        GameObjectManager   _manager;
        GameStateComponent* _pState{ nullptr };
        WalletComponent*    _pWallet{ nullptr };
        SceneComponent*     _pPawnRoot{ nullptr };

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
            GameObject* const    pController = _manager.createGameObject( hashed_string( "Controller" ) );
            _pWallet                         = pController->addComponent<WalletComponent>();
            SW_REQUIRE_NOT_NULL( _pWallet );
            test::ReflectedFieldRead::edit<hashed_string>( *_pWallet, "_currency" ) = hashed_string( "Gold" ); // 플레이를 시작하려면 채워야 하는 필수 칸이다
            PlayerControllerComponent* const pPlayer                               = pController->addComponent<PlayerControllerComponent>();
            SW_REQUIRE_NOT_NULL( pPlayer );
            _manager.beginPlay();
            pPlayer->possess( *pPawn );
        }

        [[nodiscard]] int64 getGold() const { return _pWallet->getWallet().getBalance( hashed_string( "Gold" ) ); }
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
    SW_EXPECT_FALSE( CarriedState::placePlayersAt( scene._manager, *pNowhere ) );
    SW_EXPECT_TRUE( scene._pPawnRoot->getWorldPosition() == start );

    GameObject* const     pDoor      = scene._manager.createGameObject( hashed_string( "Gate" ) );
    SceneComponent* const pDoorScene = pDoor->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pDoorScene );
    pDoorScene->setWorldPosition( doorPosition );
    SW_EXPECT_TRUE( CarriedState::placePlayersAt( scene._manager, *pDoor ) );
    SW_EXPECT_TRUE( scene._pPawnRoot->getWorldPosition() == doorPosition );
}

SW_TEST_FILE_END()

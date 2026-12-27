#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/World/Parallel/Component/ParallelCausalityComponent.h"
#include "Game/Framework/Kits/Feature/World/Parallel/Component/ParallelShiftComponent.h"
#include "Game/Framework/Kits/Feature/World/Parallel/Component/ParallelSwitchComponent.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestParallelWorld )

SW_TEST_CASE( ParallelWorldTest, ShiftMovesToTheOtherWorldAndBack )
{
    sw::GameObjectManager manager;
    sw::GameObject* const     pPlayer = manager.createGameObject( sw::hashed_string( "Player" ) );
    sw::SceneComponent* const pRoot   = pPlayer->addComponent<sw::SceneComponent>();
    pRoot->setLocalPosition( sw::float3{ 2.0f, 1.0f, -3.0f } );
    sw::ParallelShiftComponent* const pShift = pPlayer->addComponent<sw::ParallelShiftComponent>();

    pShift->shift();
    SW_EXPECT_TRUE( pShift->isShifted() );
    SW_EXPECT_NEAR( 102.0f, pRoot->getWorldPosition()._x, 0.001f );
    SW_EXPECT_NEAR( -3.0f, pRoot->getWorldPosition()._z, 0.001f );
    pShift->shift();
    SW_EXPECT_FALSE( pShift->isShifted() );
    SW_EXPECT_NEAR( 2.0f, pRoot->getWorldPosition()._x, 0.001f );

    // 포털처럼 전환이 아닌 길로 건너간 뒤에도 돌아오는 쪽으로 옮긴다
    pRoot->setLocalPosition( sw::float3{ 101.0f, 1.0f, -3.0f } );
    SW_EXPECT_TRUE( pShift->isShifted() );
    pShift->shift();
    SW_EXPECT_NEAR( 1.0f, pRoot->getWorldPosition()._x, 0.001f );

    // 월드 원점이 옮겨져도 가운데(절대)를 기준으로 본다: 원점 (-80,0,0) 에서 씬 자리 x=82 는 절대 2 라 첫 세계다(씬 자리로 보면 둘째 세계 쪽이 가깝다)
    manager.setWorldOrigin( sw::double3{ -80.0, 0.0, 0.0 } );
    pRoot->setLocalPosition( sw::float3{ 82.0f, 1.0f, -3.0f } );
    SW_EXPECT_FALSE( pShift->isShifted() );
    pShift->shift();
    SW_EXPECT_TRUE( pShift->isShifted() );
    SW_EXPECT_NEAR( 182.0f, pRoot->getWorldPosition()._x, 0.001f );
}

SW_TEST_CASE( ParallelWorldTest, EchoFollowsTheSourceAndItsRemoval )
{
    sw::GameObjectManager manager;
    sw::GameObject* const     pSource     = manager.createGameObject( sw::hashed_string( "Source" ) );
    sw::GameObject* const     pEcho       = manager.createGameObject( sw::hashed_string( "Echo" ) );
    sw::GameObject* const     pRule       = manager.createGameObject( sw::hashed_string( "Rule" ) );
    sw::SceneComponent* const pSourceRoot = pSource->addComponent<sw::SceneComponent>();
    sw::SceneComponent* const pEchoRoot   = pEcho->addComponent<sw::SceneComponent>();
    pEchoRoot->setLocalPosition( sw::float3{ 100.0f, 0.0f, 0.0f } );
    sw::ParallelCausalityComponent* const pLink                                    = pRule->addComponent<sw::ParallelCausalityComponent>();
    sw::test::ReflectedFieldRead::edit<sw::GameObjectHandle>( *pLink, "_source" )       = pSource->getHandle();
    sw::test::ReflectedFieldRead::edit<sw::GameObjectHandle>( *pLink, "_echo" )         = pEcho->getHandle();
    sw::test::ReflectedFieldRead::edit<sw::ParallelActiveRule>( *pLink, "_activeRule" ) = sw::ParallelActiveRule::Same;
    sw::test::ReflectedFieldRead::write( *pLink, "_bMirrorPosition", true );

    pLink->synchronize( manager ); // 처음 간격(100)을 잡는다
    pSourceRoot->setLocalPosition( sw::float3{ 0.0f, 0.0f, 4.0f } );
    pLink->synchronize( manager );
    SW_EXPECT_NEAR( 100.0f, pEchoRoot->getWorldPosition()._x, 0.001f );
    SW_EXPECT_NEAR( 4.0f, pEchoRoot->getWorldPosition()._z, 0.001f );

    pSource->setActive( false );
    pLink->synchronize( manager );
    SW_EXPECT_FALSE( pEcho->isActiveInHierarchy() );
    pSource->setActive( true );
    pLink->synchronize( manager );
    SW_EXPECT_TRUE( pEcho->isActiveInHierarchy() );

    sw::test::ReflectedFieldRead::edit<sw::ParallelActiveRule>( *pLink, "_activeRule" ) = sw::ParallelActiveRule::Opposite;
    pLink->synchronize( manager );
    SW_EXPECT_FALSE( pEcho->isActiveInHierarchy() );
}

SW_TEST_CASE( ParallelWorldTest, SwitchTurnsItsTargetOffOnce )
{
    sw::GameObjectManager manager;
    sw::GameObject* const              pSwitchObject      = manager.createGameObject( sw::hashed_string( "Fuse" ) );
    sw::GameObject* const              pTarget            = manager.createGameObject( sw::hashed_string( "Dynamo" ) );
    sw::GameObject* const              pPlayer            = manager.createGameObject( sw::hashed_string( "Player" ) );
    sw::ParallelSwitchComponent* const pSwitch            = pSwitchObject->addComponent<sw::ParallelSwitchComponent>();
    sw::test::ReflectedFieldRead::edit<sw::GameObjectHandle>( *pSwitch, "_target" ) = pTarget->getHandle();

    SW_EXPECT_TRUE( pSwitch->activate( pPlayer ) );
    SW_EXPECT_FALSE( pTarget->isActiveInHierarchy() );
    SW_EXPECT_FALSE( pSwitch->activate( pPlayer ) );
}

SW_TEST_FILE_END()

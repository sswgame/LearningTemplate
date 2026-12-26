#include "pch.h"

#include "Framework/TestTags.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/CollapseComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

using namespace sw;

SW_TEST_FILE_BEGIN( CollapseTest )

SW_TEST_CASE( CollapseTest, FrontCatchesUpOnlyWithAFarRunner )
{
    SW_EXPECT_TRUE( CollapseComponent::computeFrontSpeed( 3.0f, nullopt, 6.0f, 2.0f ) == 3.0f );
    SW_EXPECT_TRUE( CollapseComponent::computeFrontSpeed( 3.0f, optional<float32>{ 5.0f }, 6.0f, 2.0f ) == 3.0f );
    SW_EXPECT_TRUE( CollapseComponent::computeFrontSpeed( 3.0f, optional<float32>{ 7.0f }, 6.0f, 2.0f ) == 6.0f );
    SW_EXPECT_TRUE( CollapseComponent::computeFrontSpeed( 3.0f, optional<float32>{ 100.0f }, 0.0f, 2.0f ) == 3.0f );
}

SW_TEST_CASE( CollapseTest, ChaseStartsWhenTheRunnerPassesTheStartDistance )
{
    GameObjectManager manager;
    GameObject* const pOwner = manager.createGameObject( hashed_string( "Chase" ) );
    (void)pOwner->addComponent<SceneComponent>();
    CollapseComponent* const pCollapse = pOwner->addComponent<CollapseComponent>();
    test::ReflectedFieldRead::edit<TagContainer>( *pCollapse, "_runnerTags" ).addTag( "Player"_tag );
    test::ReflectedFieldRead::write<float32>( *pCollapse, "_speed", 1.0f );
    test::ReflectedFieldRead::write<float32>( *pCollapse, "_startDistance", 5.0f );
    GameObject* const     pRunner = manager.createGameObject( hashed_string( "Runner" ) );
    SceneComponent* const pScene  = pRunner->addComponent<SceneComponent>();
    pScene->setLocalPosition( float3{ 0.0f, 0.0f, 3.0f } );
    pRunner->addTag( "Player"_tag );

    for ( int32 step = 0; step < 10; ++step )
    {
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_TRUE( test::ReflectedFieldRead::read<float32>( *pCollapse, "_front" ) == 0.0f );

    pScene->setLocalPosition( float3{ 0.0f, 0.0f, 6.0f } );
    for ( int32 step = 0; step < 10; ++step )
    {
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_TRUE( test::ReflectedFieldRead::read<float32>( *pCollapse, "_front" ) > 0.0f );
}

SW_TEST_FILE_END()

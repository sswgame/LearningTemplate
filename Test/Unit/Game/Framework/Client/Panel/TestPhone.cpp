#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Panel/PhoneComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPhone )

SW_TEST_CASE( Phone, UnknownContactIsNotCalled )
{
    sw::GameObjectManager manager;
    sw::PhoneComponent*   pPhone = manager.createGameObject( sw::hashed_string( "Player" ) )->addComponent<sw::PhoneComponent>();
    SW_EXPECT_FALSE( pPhone->callContact( 0 ) );
    SW_EXPECT_FALSE( pPhone->callContact( -1 ) );
    SW_EXPECT_EQUAL( pPhone->getCallCount(), 0 );
}

SW_TEST_FILE_END()

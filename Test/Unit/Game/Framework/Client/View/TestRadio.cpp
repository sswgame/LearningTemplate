#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/RadioComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRadio )

SW_TEST_CASE( Radio, DialWithoutStationsStaysOff )
{
    sw::GameObjectManager manager;
    sw::RadioComponent*   pRadio = manager.createGameObject( sw::hashed_string( "Player" ) )->addComponent<sw::RadioComponent>();
    pRadio->turnDial();
    SW_EXPECT_EQUAL( pRadio->getStation(), 0 );
}

SW_TEST_CASE( Radio, DialWrapsBackToOffAfterTheLastStation )
{
    SW_EXPECT_EQUAL( sw::RadioComponent::computeNextStation( 0, 4 ), 1 );
    SW_EXPECT_EQUAL( sw::RadioComponent::computeNextStation( 3, 4 ), 4 );
    SW_EXPECT_EQUAL( sw::RadioComponent::computeNextStation( 4, 4 ), 0 );
}

SW_TEST_FILE_END()

#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/PortalLauncherComponent.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestPortalFizzler )

SW_TEST_CASE( PortalFizzlerTest, CloseDeactivatesBothPortalsAndClearsPlacement )
{
    sw::GameObjectManager manager;
    sw::GameObject* const         pHolder = manager.createGameObject( sw::hashed_string( "Gun" ) );
    sw::GameObject* const         pFirst  = manager.createGameObject( sw::hashed_string( "PortalA" ) );
    sw::GameObject* const         pSecond = manager.createGameObject( sw::hashed_string( "PortalB" ) );
    sw::PortalLauncherComponent* const pGun    = pHolder->addComponent<sw::PortalLauncherComponent>();
    sw::test::ReflectedFieldRead::edit<sw::GameObjectHandle>( *pGun, "_portalA" )   = pFirst->getHandle();
    sw::test::ReflectedFieldRead::edit<sw::GameObjectHandle>( *pGun, "_portalB" )   = pSecond->getHandle();
    sw::test::ReflectedFieldRead::edit<uint8>( *pGun, "_placedMask" )               = sw::PortalLauncherComponent::kBothPlaced;

    pGun->close();
    SW_EXPECT_FALSE( pFirst->isActiveInHierarchy() );
    SW_EXPECT_FALSE( pSecond->isActiveInHierarchy() );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( pGun->getPlacedMask() ) );
}

SW_TEST_FILE_END()

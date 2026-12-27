#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/HandSlotComponent.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestHandSlot )

SW_TEST_CASE( HandSlotTest, OnlyOneOfFlashlightAndWeaponIsActive )
{
    sw::GameObjectManager manager;
    sw::GameObject* const pHands      = manager.createGameObject( sw::hashed_string( "Hands" ) );
    sw::GameObject* const pFlashlight = manager.createGameObject( sw::hashed_string( "Flashlight" ) );
    sw::GameObject* const pWeapon     = manager.createGameObject( sw::hashed_string( "Weapon" ) );
    sw::HandSlotComponent* const pSlot = pHands->addComponent<sw::HandSlotComponent>();
    sw::test::ReflectedFieldRead::edit<sw::GameObjectHandle>( *pSlot, "_flashlight" ) = pFlashlight->getHandle();
    sw::test::ReflectedFieldRead::edit<sw::GameObjectHandle>( *pSlot, "_weapon" )     = pWeapon->getHandle();

    pSlot->swap();
    SW_EXPECT_TRUE( pFlashlight->isActiveInHierarchy() );
    SW_EXPECT_FALSE( pWeapon->isActiveInHierarchy() );
    pSlot->swap();
    SW_EXPECT_FALSE( pFlashlight->isActiveInHierarchy() );
    SW_EXPECT_TRUE( pWeapon->isActiveInHierarchy() );
}

SW_TEST_FILE_END()

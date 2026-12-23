#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Stealth/Component/StealthDisguiseComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestStealthDisguise )

// StealthDisguiseTest — 변장이 통하는 팀과 거리.

using namespace sw;

SW_TEST_CASE( StealthDisguiseTest, FoolsOnlyItsTeamAtRange )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string{ "Impostor" } );
    SW_REQUIRE_TRUE( pObject != nullptr );
    StealthDisguiseComponent* pDisguise = pObject->addComponent<StealthDisguiseComponent>();
    SW_REQUIRE_TRUE( pDisguise != nullptr );
    SW_EXPECT_TRUE( pDisguise->isFooled( 1, 6.0f ) );
    SW_EXPECT_FALSE( pDisguise->isFooled( 1, 2.0f ) ); // 가까이에서는 들통난다
    SW_EXPECT_FALSE( pDisguise->isFooled( 2, 6.0f ) );
}

SW_TEST_FILE_END()

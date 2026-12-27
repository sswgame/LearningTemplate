#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/DamageMarkComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTrace )

// TraceTest — 흔적이 게임 시간만큼 남았다가 사라진다(nogpu).

SW_TEST_CASE( TraceTest, StaysForItsHoursThenGoes )
{
    sw::GameObjectManager manager;
    sw::DamageMarkComponent*   pTrace = manager.createGameObject( sw::hashed_string( "Window" ) )->addComponent<sw::DamageMarkComponent>();
    SW_EXPECT_FALSE( pTrace->isActive() );
    pTrace->leaveMark();
    pTrace->advanceHours( 11.0f );
    SW_EXPECT_TRUE( pTrace->isActive() );
    pTrace->advanceHours( 2.0f );
    SW_EXPECT_FALSE( pTrace->isActive() );
}

SW_TEST_FILE_END()

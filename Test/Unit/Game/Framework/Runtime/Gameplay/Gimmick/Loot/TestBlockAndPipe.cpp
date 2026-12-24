// BlockAndPipeTest — 블록은 아래에서 올라오며 부딪힌 것만 열고, 버튼 관은 걸어 들어온 것을 바로 옮기지 않는다(nogpu, 헤드리스).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Loot/ItemBoxComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/TeleportTriggerComponent.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBlockAndPipe )

using namespace sw;

/** @brief [BumpBlockTest] 올라가는 몸만 두들긴 것이다 */
SW_TEST_CASE( BumpBlockTest, OnlyRisingBodiesBump )
{
    SW_EXPECT_TRUE( ItemBoxComponent::isBumpFromBelow( float3{ 0.0f, 3.0f, 0.0f } ) );
    SW_EXPECT_FALSE( ItemBoxComponent::isBumpFromBelow( float3{ 2.0f, 0.0f, 0.0f } ) );
    SW_EXPECT_FALSE( ItemBoxComponent::isBumpFromBelow( float3{ 0.0f, -3.0f, 0.0f } ) );
    SW_EXPECT_FALSE( ItemBoxComponent::isBumpFromBelow( nullopt ) );
}

/** @brief [PipeTest] 버튼 관은 들어오기만 해서는 옮기지 않고, 발동하면 옮기며, 짝 관이 도착한 것을 막지 않아 곧바로 되돌아갈 수 있다 */
SW_TEST_CASE( PipeTest, ButtonPipeWaitsAndRoundTrips )
{
    GameObjectManager         manager;
    TeleportTriggerComponent* arrPipe[2]{};
    for ( int32 index = 0; index < 2; ++index )
    {
        GameObject* const     pObject = manager.createGameObject( hashed_string( index == 0 ? "PipeA" : "PipeB" ) );
        SceneComponent* const pScene  = pObject->addComponent<SceneComponent>();
        pScene->setLocalPosition( float3{ static_cast<float32>( index ) * 10.0f, 0.0f, 0.0f } );
        arrPipe[index]                    = pObject->addComponent<TeleportTriggerComponent>();
        const PropertyInfo* const pButton = TeleportTriggerComponent::StaticType()->findProperty( hashed_string( "_enterButton" ) );
        SW_REQUIRE_NOT_NULL( pButton );
        *static_cast<hashed_string*>( pButton->getRawPointer( static_cast<void*>( arrPipe[index] ) ) ) = hashed_string( "Duck" );
    }
    arrPipe[0]->setDestination( arrPipe[1]->getOwner().getHandle() );
    arrPipe[1]->setDestination( arrPipe[0]->getOwner().getHandle() );
    GameObject* const     pRider = manager.createGameObject( hashed_string( "Rider" ) );
    SceneComponent* const pRoot  = pRider->addComponent<SceneComponent>();
    manager.beginPlay();

    OverlapInfo entered;
    entered._pOther = pRider;
    GameObjectEvents::broadcastOverlap( arrPipe[0]->getOwner(), true, entered );
    SW_EXPECT_NEAR( 0.0f, pRoot->getWorldPosition()._x, 1.0e-4f );
    SW_EXPECT_TRUE( arrPipe[0]->activate( pRider ) );
    SW_EXPECT_NEAR( 10.0f, pRoot->getWorldPosition()._x, 1.0e-4f );
    SW_EXPECT_TRUE( arrPipe[1]->activate( pRider ) );
    SW_EXPECT_NEAR( 0.0f, pRoot->getWorldPosition()._x, 1.0e-4f );
}

SW_TEST_FILE_END()

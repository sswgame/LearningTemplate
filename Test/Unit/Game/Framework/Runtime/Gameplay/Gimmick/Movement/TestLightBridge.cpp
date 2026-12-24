#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/LightBridgeComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLightBridge )

SW_TEST_CASE( LightBridgeTest, SlabStartsAtTheEmitterAndReachesTheLength )
{
    sw::float3 halfExtents{};
    sw::float3 center{};
    sw::LightBridgeComponent::computeSlab( 8.0f, 2.0f, 0.1f, halfExtents, center );
    SW_EXPECT_EQUAL( 1.0f, halfExtents._x );
    SW_EXPECT_EQUAL( 4.0f, halfExtents._z );
    SW_EXPECT_EQUAL( 4.0f, center._z );
    SW_EXPECT_EQUAL( 0.0f, center._z - halfExtents._z );
}

SW_TEST_FILE_END()

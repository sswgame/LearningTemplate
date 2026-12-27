#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TelekinesisComponent.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

SW_TEST_FILE_BEGIN( ForcePowerTest )

SW_TEST_CASE( ForcePowerTest, PushVelocityOnlyInsideTheCone )
{
    const float3 origin{ 0.0f, 0.0f, 0.0f };
    const float3 forward{ 0.0f, 0.0f, 1.0f };

    const optional<float3> ahead = TelekinesisComponent::computePushVelocity( origin, forward, float3{ 0.0f, 0.0f, 3.0f }, 6.0f, 0.7f, 8.0f );
    SW_EXPECT_TRUE( ahead.has_value() );
    SW_EXPECT_TRUE( ahead.has_value() && ahead->_z > 7.9f );
    SW_EXPECT_FALSE( TelekinesisComponent::computePushVelocity( origin, forward, float3{ 0.0f, 0.0f, -3.0f }, 6.0f, 0.7f, 8.0f ).has_value() );
    SW_EXPECT_FALSE( TelekinesisComponent::computePushVelocity( origin, forward, float3{ 0.0f, 0.0f, 9.0f }, 6.0f, 0.7f, 8.0f ).has_value() );
}

SW_TEST_FILE_END()

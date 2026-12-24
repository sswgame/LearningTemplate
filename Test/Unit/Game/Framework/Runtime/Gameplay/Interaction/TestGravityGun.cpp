#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/GravityGunComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGravityGun )

SW_TEST_CASE( GravityGunTest, PullDoesNotOvershootTheGoal )
{
    const sw::float3 goal{ 0.0f, 0.0f, 0.0f };
    SW_EXPECT_NEAR( -10.0f, sw::GravityGunComponent::computePullVelocity( sw::float3{ 5.0f, 0.0f, 0.0f }, goal, 10.0f, 0.1f )._x, 1.0e-4f );
    SW_EXPECT_NEAR( -2.0f, sw::GravityGunComponent::computePullVelocity( sw::float3{ 0.2f, 0.0f, 0.0f }, goal, 10.0f, 0.1f )._x, 1.0e-4f );
    SW_EXPECT_EQUAL( 0.0f, sw::GravityGunComponent::computePullVelocity( goal, goal, 10.0f, 0.1f )._x );
}

SW_TEST_FILE_END()

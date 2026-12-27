#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/SurfaceModifierComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGelSurface )

SW_TEST_CASE( GelSurfaceTest, SpeedRaisesOnlyAlongTheSurface )
{
    const sw::float3 up{ 0.0f, 1.0f, 0.0f };
    const sw::float3 fast = sw::SurfaceModifierComponent::computeVelocity( sw::GelType::Speed, sw::float3{ 2.0f, -3.0f, 0.0f }, up, 10.0f );
    SW_EXPECT_EQUAL( 10.0f, fast._x );
    SW_EXPECT_EQUAL( -3.0f, fast._y );
    const sw::float3 still = sw::SurfaceModifierComponent::computeVelocity( sw::GelType::Speed, sw::float3{ 0.0f, -3.0f, 0.0f }, up, 10.0f );
    SW_EXPECT_EQUAL( 0.0f, still._x );
    SW_EXPECT_EQUAL( 12.0f, sw::SurfaceModifierComponent::computeVelocity( sw::GelType::Speed, sw::float3{ 12.0f, 0.0f, 0.0f }, up, 10.0f )._x );
}

SW_TEST_CASE( GelSurfaceTest, WalkingIntentIsBoostedToTheGelSpeed )
{
    const sw::float3 up{ 0.0f, 1.0f, 0.0f };
    const sw::float3 walking{ 0.0f, 0.0f, 4.0f };
    SW_EXPECT_EQUAL( 10.0f, sw::SurfaceModifierComponent::computeVelocity( sw::GelType::Speed, walking, up, 10.0f )._z );
    SW_EXPECT_EQUAL( 0.0f, sw::SurfaceModifierComponent::computeVelocity( sw::GelType::Speed, sw::float3{}, up, 10.0f )._z ); // 서 있으면 밀지 않는다
}

SW_TEST_CASE( GelSurfaceTest, RepulsionKeepsTheHigherFallSpeed )
{
    const sw::float3 up{ 0.0f, 1.0f, 0.0f };
    SW_EXPECT_EQUAL( 9.0f, sw::SurfaceModifierComponent::computeVelocity( sw::GelType::Repulsion, sw::float3{ 1.0f, -2.0f, 0.0f }, up, 9.0f )._y );
    const sw::float3 high = sw::SurfaceModifierComponent::computeVelocity( sw::GelType::Repulsion, sw::float3{ 1.0f, -20.0f, 0.0f }, up, 9.0f );
    SW_EXPECT_EQUAL( 20.0f, high._y );
    SW_EXPECT_EQUAL( 1.0f, high._x );
}

SW_TEST_FILE_END()

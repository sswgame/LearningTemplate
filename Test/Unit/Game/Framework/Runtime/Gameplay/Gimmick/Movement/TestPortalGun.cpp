#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/PortalLauncherComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPortalGun )

SW_TEST_CASE( PortalGunTest, PortalFacesOutOfTheHitSurface )
{
    sw::float3 position{};
    sw::float3 rotation{};
    sw::PortalLauncherComponent::computePlacement( sw::float3{ 8.0f, 2.0f, 0.0f }, sw::float3{ -1.0f, 0.0f, 0.0f }, 0.5f, sw::float3{ 1.0f, 0.0f, 0.0f }, position, rotation );
    SW_EXPECT_NEAR( 7.5f, position._x, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, rotation._x, 1.0e-4f );
    SW_EXPECT_NEAR( sw::OrientationUtil::computeYaw( sw::float3{ -1.0f, 0.0f, 0.0f } ), rotation._y, 1.0e-4f );
}

SW_TEST_CASE( PortalGunTest, FloorPortalPointsUp )
{
    sw::float3 position{};
    sw::float3 rotation{};
    sw::PortalLauncherComponent::computePlacement( sw::float3{}, sw::float3{ 0.0f, 1.0f, 0.0f }, 0.5f, sw::float3{ 0.0f, -1.0f, 0.0f }, position, rotation );
    SW_EXPECT_NEAR( 0.5f, position._y, 1.0e-4f );
    SW_EXPECT_NEAR( -sw::MathUtil::kPi * 0.5f, rotation._x, 1.0e-4f );
}

SW_TEST_FILE_END()

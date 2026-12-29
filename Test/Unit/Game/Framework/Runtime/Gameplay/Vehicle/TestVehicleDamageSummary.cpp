#include "pch.h"

#include "Engine/World/Physics/PhysicsBodyDesc.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleDamageSummary.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

SW_TEST_FILE_BEGIN( TestVehicleDamageSummary )

SW_TEST_CASE( VehiclePartTest, DamageThresholdsGiveStages )
{
    SW_EXPECT_TRUE( VehicleDamageSummary::computeVehiclePartStage( 0.0f, 30.0f, 80.0f ) == VehiclePartCondition::Intact );
    SW_EXPECT_TRUE( VehicleDamageSummary::computeVehiclePartStage( 30.0f, 30.0f, 80.0f ) == VehiclePartCondition::Dented );
    SW_EXPECT_TRUE( VehicleDamageSummary::computeVehiclePartStage( 80.0f, 30.0f, 80.0f ) == VehiclePartCondition::Broken );
}

SW_TEST_CASE( VehiclePartTest, DamageLowersDrivingButNotBraking )
{
    VehicleDamageSummary summary{};
    summary._engineStage       = VehiclePartCondition::Broken;
    summary._brokenRightWheels = 1;
    const VehicleDriveModifier modifier = summary.computeDriveModifier();

    float32 throttle = 1.0f;
    float32 steer    = 0.0f;
    modifier.apply( throttle, steer, 5.0f );
    SW_EXPECT_NEAR( throttle, 0.0f, 1.0e-5f );
    SW_EXPECT_TRUE( steer > 0.0f ); // 부서진 오른쪽 바퀴 쪽으로 쏠린다

    float32 brake = -1.0f;
    modifier.apply( brake, steer, 5.0f );
    SW_EXPECT_NEAR( brake, -1.0f, 1.0e-5f );
}

SW_TEST_FILE_END()

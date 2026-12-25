#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLamp.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

SW_TEST_FILE_BEGIN( TestVehicleLamp )

namespace
{
    constexpr uint32 kHeadAndTail = toVehicleLampFlag( VehicleLamp::Headlight ) | toVehicleLampFlag( VehicleLamp::Tail );
} // namespace

SW_TEST_CASE( VehicleLampTest, DarknessLightsHeadAndTail )
{
    VehicleLampInput input{};
    SW_EXPECT_EQUAL( VehicleLampInput::computeVehicleLampFlags( input ), 0u );
    input._bDark = true;
    SW_EXPECT_EQUAL( VehicleLampInput::computeVehicleLampFlags( input ), kHeadAndTail );
}

SW_TEST_CASE( VehicleLampTest, PullingBackBrakesWhileMovingAndReversesWhenStopped )
{
    VehicleLampInput input{};
    input._throttle     = -1.0f;
    input._forwardSpeed = 5.0f;
    SW_EXPECT_EQUAL( VehicleLampInput::computeVehicleLampFlags( input ), toVehicleLampFlag( VehicleLamp::Brake ) );
    input._forwardSpeed = 0.0f;
    SW_EXPECT_EQUAL( VehicleLampInput::computeVehicleLampFlags( input ), toVehicleLampFlag( VehicleLamp::Reverse ) );
    input._throttle = 0.0f;
    input._brake    = 1.0f;
    SW_EXPECT_EQUAL( VehicleLampInput::computeVehicleLampFlags( input ), toVehicleLampFlag( VehicleLamp::Brake ) );
}

SW_TEST_CASE( VehicleLampTest, TurnSignalsFollowSlowSharpSteeringIntentAndHazard )
{
    VehicleLampInput input{};
    input._steer        = 1.0f;
    input._forwardSpeed = 3.0f;
    SW_EXPECT_EQUAL( VehicleLampInput::computeVehicleLampFlags( input ), toVehicleLampFlag( VehicleLamp::TurnRight ) );
    input._forwardSpeed = 20.0f; // 빠른 코너링은 켜지 않는다
    SW_EXPECT_EQUAL( VehicleLampInput::computeVehicleLampFlags( input ), 0u );
    input._turnIntent = -1;
    SW_EXPECT_EQUAL( VehicleLampInput::computeVehicleLampFlags( input ), toVehicleLampFlag( VehicleLamp::TurnLeft ) );
    input._bHazard = true;
    SW_EXPECT_EQUAL( VehicleLampInput::computeVehicleLampFlags( input ), toVehicleLampFlag( VehicleLamp::TurnLeft ) | toVehicleLampFlag( VehicleLamp::TurnRight ) );
}

SW_TEST_FILE_END()

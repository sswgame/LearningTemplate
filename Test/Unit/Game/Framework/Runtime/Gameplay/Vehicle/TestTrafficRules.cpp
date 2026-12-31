#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneComponent.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

SW_TEST_FILE_BEGIN( TestTrafficRules )

SW_TEST_CASE( TrafficRulesTest, SignalCyclesWithOffsetAndStaysGreenWhenUnsignalled )
{
    TrafficSignalCycle signal{};
    SW_EXPECT_TRUE( signal.computeLight( 100.0f ) == TrafficLight::Green );
    signal._greenTime  = 4.0f;
    signal._yellowTime = 1.0f;
    signal._redTime    = 4.0f;
    signal._offset     = 5.0f;
    SW_EXPECT_TRUE( signal.computeLight( 0.0f ) == TrafficLight::Red );
    SW_EXPECT_TRUE( signal.computeLight( 4.5f ) == TrafficLight::Green );
    SW_EXPECT_TRUE( signal.computeLight( 8.5f ) == TrafficLight::Yellow );
}

SW_TEST_CASE( TrafficRulesTest, ApproachSlowsToAStopAndYellowOnlyStopsWhenItCan )
{
    SW_EXPECT_NEAR( 8.0f, TrafficRules::computeApproachSpeed( 8.0f, TrafficRules::kNoLimit ), 1.0e-3f );
    SW_EXPECT_NEAR( 4.0f, TrafficRules::computeApproachSpeed( 8.0f, 2.0f ), 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, TrafficRules::computeApproachSpeed( 8.0f, -1.0f ), 1.0e-3f );
    SW_EXPECT_TRUE( TrafficRules::shouldStop( TrafficLight::Red, 0.5f, 8.0f ) );
    SW_EXPECT_TRUE( TrafficRules::shouldStop( TrafficLight::Yellow, 20.0f, 8.0f ) );
    SW_EXPECT_FALSE( TrafficRules::shouldStop( TrafficLight::Yellow, 3.0f, 8.0f ) );
    // 노랑에 감속을 시작한 차(남은 3 m, 4.3 m/s)는 다음 프레임에도 계속 선다
    SW_EXPECT_TRUE( TrafficRules::shouldStop( TrafficLight::Yellow, 3.0f, 4.3f ) );
    SW_EXPECT_FALSE( TrafficRules::shouldStop( TrafficLight::Green, 20.0f, 8.0f ) );
}

SW_TEST_FILE_END()

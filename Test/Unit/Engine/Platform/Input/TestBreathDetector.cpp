#include "pch.h"

#include "Engine/Platform/Input/Devices/MicrophoneDevice.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBreathDetector )

SW_TEST_CASE( BreathDetectorTest, FiresOnceAfterHoldingAboveTheLevel )
{
    const BreathRules rules{};
    BreathDetector    detector;
    const GameSeconds step{ 0.1f };
    SW_EXPECT_FALSE( detector.update( rules, step, 0.5f ) );
    SW_EXPECT_TRUE( detector.update( rules, step, 0.5f ) );
    SW_EXPECT_FALSE( detector.update( rules, step, 0.5f ) );
    SW_EXPECT_FALSE( detector.update( rules, step, 0.0f ) );
    SW_EXPECT_FALSE( detector.update( rules, step, 0.5f ) );
    SW_EXPECT_TRUE( detector.update( rules, step, 0.5f ) );
}

SW_TEST_FILE_END()

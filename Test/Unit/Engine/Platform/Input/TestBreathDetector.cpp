#include "pch.h"

#include "Engine/Platform/Input/Devices/MicrophoneDevice.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBreathDetector )

using namespace sw;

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

/** @brief [MicrophoneDeviceTest] 동의하지 않은 실행(기본)에서는 녹음 장치가 있어도 열리지 않는다 */
SW_TEST_CASE( MicrophoneDeviceTest, StaysClosedWithoutConsent )
{
    MicrophoneDevice microphone;
    SW_EXPECT_FALSE( MicrophoneDevice::hasConsent() );
    SW_EXPECT_FALSE( microphone.open() );
    SW_EXPECT_FALSE( microphone.isOpen() );
    SW_EXPECT_NEAR( 0.0f, microphone.pollLevel(), 1e-6f );
}

SW_TEST_FILE_END()

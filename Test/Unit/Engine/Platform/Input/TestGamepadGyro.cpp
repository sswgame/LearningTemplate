// 패드 자이로 — 센서 부호 변환, DualSense 보고 해석, 입력 맵의 `<gyro>` 축(nogpu).
#include "pch.h"

#include "Engine/Platform/Input/Core/DualSenseCalibration.h"
#include "Engine/Platform/Input/Devices/GamepadDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

SW_TEST_FILE_BEGIN( TestGamepadGyro )

using namespace sw;

namespace
{
    struct TestGamepadGyroInternal
    {
        static void writeInt16( uint8* pData, int32 value )
        {
            pData[0] = static_cast<uint8>( value & 0xFF );
            pData[1] = static_cast<uint8>( ( value >> 8 ) & 0xFF );
        }

        /** @brief 바이어스 0, 축마다 ±1000, 속도 ±540 인 보정 보고입니다(한 눈금 = 0.54 도/초). */
        static void fillCalibration( uint8 ( &arrReport )[DualSenseCalibration::kReportSize] )
        {
            arrReport[0] = DualSenseCalibration::kReportID;
            for ( uint32 axisIndex = 0; axisIndex < 3; ++axisIndex )
            {
                writeInt16( arrReport + 7 + axisIndex * 4, 1000 );
                writeInt16( arrReport + 9 + axisIndex * 4, -1000 );
            }
            writeInt16( arrReport + 19, 540 );
            writeInt16( arrReport + 21, 540 );
        }
    };
} // namespace

/** @brief [GamepadGyroTest] 센서 좌표(SDL 규약)는 요만 뒤집혀 들어가고, 연결이 끊기면 값이 남지 않는다 */
SW_TEST_CASE( GamepadGyroTest, SensorRateFlipsYawAndClearsOnDisconnect )
{
    GamepadDevice pad;
    pad.setHardwareConnected( true );
    pad.setSensorGyro( float3{ 10.0f, 20.0f, 30.0f } );
    SW_EXPECT_NEAR( 10.0f, pad.getGyro()._x, 1e-6f );
    SW_EXPECT_NEAR( -20.0f, pad.getGyro()._y, 1e-6f );
    SW_EXPECT_NEAR( 30.0f, pad.getGyro()._z, 1e-6f );

    pad.setHardwareConnected( false );
    SW_EXPECT_NEAR( 0.0f, pad.getGyro()._x, 1e-6f );
    SW_EXPECT_NEAR( 0.0f, pad.getGyro()._y, 1e-6f );
}

/** @brief [GamepadGyroTest] DualSense 의 보정 보고가 눈금을 도/초로 바꾸고, 짧거나 범위가 0 인 보고는 거절한다 */
SW_TEST_CASE( GamepadGyroTest, DualSenseReportsParseWithCalibration )
{
    uint8 arrCalibration[DualSenseCalibration::kReportSize]{};
    TestGamepadGyroInternal::fillCalibration( arrCalibration );
    DualSenseCalibration calibration;
    SW_REQUIRE_TRUE( DualSenseCalibration::parse( span<const uint8>( arrCalibration, DualSenseCalibration::kReportSize ), calibration ) );
    DualSenseCalibration rejected;
    SW_EXPECT_FALSE( DualSenseCalibration::parse( span<const uint8>( arrCalibration, DualSenseCalibration::kReportSize - 1 ), rejected ) );
    const uint8 arrZero[DualSenseCalibration::kReportSize]{ DualSenseCalibration::kReportID };
    SW_EXPECT_FALSE( DualSenseCalibration::parse( span<const uint8>( arrZero, DualSenseCalibration::kReportSize ), rejected ) );

    uint8 arrInput[DualSenseCalibration::kUsbReportSize]{};
    arrInput[0] = DualSenseCalibration::kUsbReportID;
    arrInput[1] = 255;                                             // 왼 스틱 오른쪽 끝
    arrInput[2] = 0;                                               // 위 끝
    arrInput[8] = 0x28;                                            // 해트 놓음(8) + 가위표
    TestGamepadGyroInternal::writeInt16( arrInput + 16 + 2, 100 ); // 요

    DualSenseState state;
    SW_REQUIRE_TRUE( calibration.parseInput( span<const uint8>( arrInput, DualSenseCalibration::kUsbReportSize ), false, state ) );
    SW_EXPECT_NEAR( 54.0f, state._sensorGyro._y, 1e-3f );
    SW_EXPECT_NEAR( 0.0f, state._sensorGyro._x, 1e-6f );
    SW_EXPECT_NEAR( 1.0f, state._leftStick._x, 1e-3f );
    SW_EXPECT_NEAR( 1.0f, state._leftStick._y, 1e-3f );
    SW_EXPECT_EQUAL( 1u << static_cast<uint32>( GamepadButton::A ), state._buttonMask );
    // USB 보고를 블루투스로 읽으면 id · 길이가 달라 거절한다
    SW_EXPECT_FALSE( calibration.parseInput( span<const uint8>( arrInput, DualSenseCalibration::kUsbReportSize ), true, state ) );
}

/** @brief [GamepadGyroTest] `<gyro>` 축은 조준 버튼을 누른 동안 각속도 × 프레임 시간을 내고, 데드존과 설정(끔 · 늘)을 따른다 */
SW_TEST_CASE( GamepadGyroTest, ActionFollowsAimButtonAndSetting )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( input.initialize( sw::test::InputTestUtil::makeSettings() ) );
    GamepadDevice* pPad = input.getGamepad( 0 );
    if ( pPad == nullptr )
    {
        input.shutdown();
        return; // 이 플랫폼에는 게임패드 장치가 없다
    }
    pPad->setVirtualSession( true );
    pPad->setVirtualConnected( true );

    InputMap            map;
    const hashed_string look( "Look" );
    map.setInputManager( &input );
    map.bindGamepadGyro( look, 2.0f, 1.0f, GamepadButton::LeftShoulder, hashed_string( "Gameplay" ) );
    constexpr float32 kFrameSeconds = 1.0f / 60.0f;

    pPad->setSensorGyro( float3{ 0.0f, -90.0f, 0.0f } ); // 오른쪽으로 90 도/초
    map.update( kFrameSeconds );
    SW_EXPECT_NEAR( 0.0f, map.getVector2D( look )._x, 1e-6f );

    pPad->setButtonDown( GamepadButton::LeftShoulder, true );
    map.update( kFrameSeconds );
    SW_EXPECT_NEAR( 3.0f, map.getVector2D( look )._x, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, map.getVector2D( look )._y, 1e-4f );

    pPad->setSensorGyro( float3{ 0.0f, -0.5f, 0.0f } ); // 데드존 안
    map.update( kFrameSeconds );
    SW_EXPECT_NEAR( 0.0f, map.getVector2D( look )._x, 1e-6f );

    pPad->setSensorGyro( float3{ 0.0f, -90.0f, 0.0f } );
    pPad->setButtonDown( GamepadButton::LeftShoulder, false );
    map.getMutableAccessibilitySettings()._gyroMode = GyroAimMode::Always;
    map.update( kFrameSeconds );
    SW_EXPECT_NEAR( 3.0f, map.getVector2D( look )._x, 1e-4f );

    map.getMutableAccessibilitySettings()._gyroMode = GyroAimMode::Off;
    map.update( kFrameSeconds );
    SW_EXPECT_NEAR( 0.0f, map.getVector2D( look )._x, 1e-6f );

    pPad->setVirtualSession( false );
    input.shutdown();
}

SW_TEST_FILE_END()

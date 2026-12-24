// 패드 · 기기 자이로 — 센서 부호 변환, Sony · Switch 보고 해석, evdev 코드 표, 입력 맵의 `<gyro>` 축(nogpu).
#include "pch.h"

#include "Engine/Platform/Input/Devices/EvdevGamepadLayout.h"
#include "Engine/Platform/Input/Core/HidPadState.h"
#include "Engine/Platform/Input/Core/SonyPadProtocol.h"
#include "Engine/Platform/Input/Core/SwitchPadProtocol.h"
#include "Engine/Platform/Input/Devices/GamepadDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/RawInputEvent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

SW_TEST_FILE_BEGIN( TestGamepadGyro )

using namespace sw;

namespace
{
    struct TestGamepadGyroInternal
    {
        static constexpr uint32 kSwitchReportSize = 49;

        static void writeInt16( uint8* pData, int32 value )
        {
            pData[0] = static_cast<uint8>( value & 0xFF );
            pData[1] = static_cast<uint8>( ( value >> 8 ) & 0xFF );
        }

        /** @brief 바이어스 0, 축마다 ±1000, 속도 ±540 인 보정 보고입니다(한 눈금 = 0.54 도/초). @p bGrouped 면 + 셋 · - 셋 순서(DualShock 4 블루투스)입니다. */
        static void fillSonyCalibration( uint8* pReport, uint8 reportID, bool bGrouped )
        {
            pReport[0] = reportID;
            for ( uint32 axisIndex = 0; axisIndex < 3; ++axisIndex )
            {
                writeInt16( pReport + 7 + axisIndex * ( bGrouped ? 2 : 4 ), 1000 );
                writeInt16( pReport + ( bGrouped ? 13 : 9 ) + axisIndex * ( bGrouped ? 2 : 4 ), -1000 );
            }
            writeInt16( pReport + 19, 540 );
            writeInt16( pReport + 21, 540 );
        }

        /** @brief 패킹한 12 비트 두 값(Switch 스틱)을 씁니다. */
        static void writePair( uint8* pData, uint32 first, uint32 second )
        {
            pData[0] = static_cast<uint8>( first & 0xFF );
            pData[1] = static_cast<uint8>( ( ( first >> 8 ) & 0x0F ) | ( ( second & 0x0F ) << 4 ) );
            pData[2] = static_cast<uint8>( second >> 4 );
        }

        /** @brief 흉내 낸 Switch Pro 패드의 답입니다. 자이로는 바이어스 0 · 기본 감도, 스틱 보정은 지워진 플래시(기본값을 쓴다)입니다. @p bUsb 가 false 면 USB 명령에 답하지 않습니다. */
        static void replyToSwitch( SwitchPadProtocol& protocol, const uint8* pCommand, bool bUsb )
        {
            uint8       arrReply[kSwitchReportSize]{};
            HidPadState ignored;
            if ( pCommand[0] == 0x80 )
            {
                if ( bUsb == false )
                    return;
                arrReply[0] = 0x81;
                arrReply[1] = pCommand[1];
            }
            else
            {
                arrReply[0]  = 0x21;
                arrReply[13] = 0x80;         // ack
                arrReply[14] = pCommand[10]; // 부명령
                if ( pCommand[10] == 0x10 )
                {
                    for ( uint32 byteIndex = 0; byteIndex < 5; ++byteIndex )
                    {
                        arrReply[15 + byteIndex] = pCommand[11 + byteIndex]; // 주소 넷 · 길이
                    }
                    const bool bStick = pCommand[11] == 0x3D;
                    for ( uint32 byteIndex = 0; byteIndex < pCommand[15]; ++byteIndex )
                    {
                        arrReply[20 + byteIndex] = bStick ? 0xFF : 0x00;
                    }
                    if ( bStick == false )
                    {
                        for ( uint32 axisIndex = 0; axisIndex < 3; ++axisIndex )
                        {
                            writeInt16( arrReply + 20 + 18 + axisIndex * 2, 13371 );
                        }
                    }
                }
            }
            (void)protocol.parseInput( span<const uint8>( arrReply, kSwitchReportSize ), ignored );
        }

        /** @brief 초기화가 끝날(또는 실패할) 때까지 명령을 받아 답합니다. */
        static void runSwitchHandshake( SwitchPadProtocol& protocol, bool bUsb )
        {
            for ( uint32 frame = 0; frame < 64; ++frame )
            {
                const bool bDone = protocol.isReady() || protocol.hasFailed();
                if ( bDone )
                    break;
                uint8        arrCommand[SwitchPadProtocol::kMaxCommandSize]{};
                const uint32 size = protocol.takeCommand( SwitchPadProtocol::kReplyTimeout.toSecondsFloat32() * 2.0f, span<uint8>( arrCommand, SwitchPadProtocol::kMaxCommandSize ) );
                if ( size != 0 )
                    replyToSwitch( protocol, arrCommand, bUsb );
            }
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
    uint8 arrCalibration[SonyPadProtocol::kCalibrationSize]{};
    TestGamepadGyroInternal::fillSonyCalibration( arrCalibration, 0x05, false );
    SonyPadProtocol protocol;
    SW_REQUIRE_TRUE( protocol.parseCalibration( span<const uint8>( arrCalibration, SonyPadProtocol::kCalibrationSize ) ) );
    SonyPadProtocol rejected;
    SW_EXPECT_FALSE( rejected.parseCalibration( span<const uint8>( arrCalibration, SonyPadProtocol::kCalibrationSize - 1 ) ) );
    const uint8 arrZero[SonyPadProtocol::kCalibrationSize]{ 0x05 };
    SW_EXPECT_FALSE( rejected.parseCalibration( span<const uint8>( arrZero, SonyPadProtocol::kCalibrationSize ) ) );

    uint8 arrInput[SonyPadProtocol::kUsbReportSize]{};
    arrInput[0] = SonyPadProtocol::kUsbReportID;
    arrInput[1] = 255;                                             // 왼 스틱 오른쪽 끝
    arrInput[2] = 0;                                               // 위 끝
    arrInput[8] = 0x28;                                            // 해트 놓음(8) + 가위표
    TestGamepadGyroInternal::writeInt16( arrInput + 16 + 2, 100 ); // 요

    HidPadState state;
    SW_REQUIRE_TRUE( protocol.parseInput( span<const uint8>( arrInput, SonyPadProtocol::kUsbReportSize ), state ) );
    SW_EXPECT_NEAR( 54.0f, state._sensorGyro._y, 1e-3f );
    SW_EXPECT_NEAR( 0.0f, state._sensorGyro._x, 1e-6f );
    SW_EXPECT_NEAR( 1.0f, state._leftStick._x, 1e-3f );
    SW_EXPECT_NEAR( 1.0f, state._leftStick._y, 1e-3f );
    SW_EXPECT_EQUAL( 1u << static_cast<uint32>( GamepadButton::A ), state._buttonMask );
    // USB 보고를 블루투스로 읽으면 id · 길이가 달라 거절한다
    protocol._bBluetooth = true;
    SW_EXPECT_FALSE( protocol.parseInput( span<const uint8>( arrInput, SonyPadProtocol::kUsbReportSize ), state ) );
}

/** @brief [GamepadGyroTest] DualShock 4 는 USB · 블루투스의 보정 순서와 보고 배치가 다르고, 둘 다 같은 값을 낸다 */
SW_TEST_CASE( GamepadGyroTest, DualShock4ReportsParseOverUsbAndBluetooth )
{
    SW_EXPECT_TRUE( SonyPadProtocol::findModel( SonyPadProtocol::kDualShock4V2ProductID ) == SonyPadModel::DualShock4 );
    SW_EXPECT_FALSE( SonyPadProtocol::findModel( 0x1234 ).has_value() );

    for ( const bool bBluetooth : { false, true } )
    {
        SonyPadProtocol protocol;
        protocol._model      = SonyPadModel::DualShock4;
        protocol._bBluetooth = bBluetooth;

        uint8 arrCalibration[SonyPadProtocol::kCalibrationSize]{};
        TestGamepadGyroInternal::fillSonyCalibration( arrCalibration, protocol.getCalibrationReportID(), bBluetooth );
        SW_REQUIRE_TRUE( protocol.parseCalibration( span<const uint8>( arrCalibration, protocol.getCalibrationReportSize() ) ) );

        uint8        arrInput[SonyPadProtocol::kBluetoothReportSize]{};
        const uint32 size    = bBluetooth ? SonyPadProtocol::kBluetoothReportSize : SonyPadProtocol::kUsbReportSize;
        uint8* const pCommon = arrInput + ( bBluetooth ? 3 : 1 );
        arrInput[0]          = protocol.getInputReportID();
        pCommon[4]           = 0x28; // 해트 놓음 + 가위표
        pCommon[7]           = 255;  // 왼 트리거
        TestGamepadGyroInternal::writeInt16( pCommon + 12 + 2, 100 );

        HidPadState state;
        SW_REQUIRE_TRUE( protocol.parseInput( span<const uint8>( arrInput, size ), state ) );
        SW_EXPECT_NEAR( 54.0f, state._sensorGyro._y, 1e-3f );
        SW_EXPECT_NEAR( 1.0f, state._leftTrigger, 1e-6f );
        SW_EXPECT_EQUAL( 1u << static_cast<uint32>( GamepadButton::A ), state._buttonMask );
    }
}

/** @brief [GamepadGyroTest] Switch Pro 는 USB 핸드셰이크와 SPI 보정을 거친 뒤 보고를 해석하고, USB 답이 없으면 블루투스로 보고 같은 끝에 닿는다 */
SW_TEST_CASE( GamepadGyroTest, SwitchProInitializesAndParses )
{
    for ( const bool bUsb : { true, false } )
    {
        SwitchPadProtocol protocol;
        uint8             arrInput[TestGamepadGyroInternal::kSwitchReportSize]{};
        arrInput[0] = 0x30;
        arrInput[3] = 0x04; // 아래 얼굴 버튼(닌텐도 B) — 자리대로 A
        TestGamepadGyroInternal::writePair( arrInput + 6, 3500, 500 );
        for ( uint32 sampleIndex = 0; sampleIndex < 3; ++sampleIndex )
        {
            TestGamepadGyroInternal::writeInt16( arrInput + 13 + sampleIndex * 12 + 6 + 4, 14247 ); // 패드 Z 축 1000 도/초
        }

        HidPadState state;
        SW_EXPECT_FALSE( protocol.parseInput( span<const uint8>( arrInput, TestGamepadGyroInternal::kSwitchReportSize ), state ) ); // 준비 전

        TestGamepadGyroInternal::runSwitchHandshake( protocol, bUsb );
        SW_REQUIRE_TRUE( protocol.isReady() );
        SW_REQUIRE_TRUE( protocol.parseInput( span<const uint8>( arrInput, TestGamepadGyroInternal::kSwitchReportSize ), state ) );
        SW_EXPECT_EQUAL( 1u << static_cast<uint32>( GamepadButton::A ), state._buttonMask );
        SW_EXPECT_NEAR( 1.0f, state._leftStick._x, 1e-3f );
        SW_EXPECT_NEAR( -1.0f, state._leftStick._y, 1e-3f );
        SW_EXPECT_NEAR( 1000.0f, state._sensorGyro._y, 1e-2f ); // 패드 Z(위)는 센서 Y(요)
        SW_EXPECT_NEAR( 0.0f, state._sensorGyro._x, 1e-2f );
    }
}

/** @brief [GamepadGyroTest] evdev 버튼 · 축은 코드로 옮기고, Sony · 닌텐도는 위 · 왼 얼굴 버튼 코드가 xpad 와 반대다 */
SW_TEST_CASE( GamepadGyroTest, EvdevCodesMapByVendor )
{
    SW_EXPECT_TRUE( EvdevGamepadLayout::mapButton( 0x133, EvdevGamepadLayout::kSonyVendorID ) == GamepadButton::Y );
    SW_EXPECT_TRUE( EvdevGamepadLayout::mapButton( 0x133, 0x045E ) == GamepadButton::X );
    SW_EXPECT_TRUE( EvdevGamepadLayout::mapButton( 0x13B, EvdevGamepadLayout::kNintendoVendorID ) == GamepadButton::Start );
    SW_EXPECT_TRUE( EvdevGamepadLayout::mapTriggerButton( 0x138 ) == GamepadDevice::Axis::LeftTrigger );
    SW_EXPECT_TRUE( EvdevGamepadLayout::mapAxis( 3 ) == GamepadDevice::Axis::RightX );
}

/** @brief [GamepadGyroTest] 기기 센서 좌표는 화면 회전만큼 X · Y 가 돌고 Z 는 그대로다 */
SW_TEST_CASE( GamepadGyroTest, DeviceRateFollowsScreenRotation )
{
    const float3  deviceRate{ 1.0f, 2.0f, 3.0f };
    const float32 arrExpected[4][2]{
        {  1.0f,  2.0f },
        { -2.0f,  1.0f },
        { -1.0f, -2.0f },
        {  2.0f, -1.0f }
    };
    for ( uint32 quarterTurns = 0; quarterTurns < 4; ++quarterTurns )
    {
        const float3 rate = PlatformGamepadLayout::toScreenGyro( deviceRate, quarterTurns );
        SW_EXPECT_NEAR( arrExpected[quarterTurns][0], rate._x, 1e-6f );
        SW_EXPECT_NEAR( arrExpected[quarterTurns][1], rate._y, 1e-6f );
        SW_EXPECT_NEAR( 3.0f, rate._z, 1e-6f );
    }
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

/** @brief [GamepadGyroTest] 기기 본체의 자이로는 패드 없이도 "늘" 설정에서 축을 낸다. 조준 버튼 설정은 패드가 없으면 누를 수 없어 내지 않는다 */
SW_TEST_CASE( GamepadGyroTest, DeviceGyroDrivesActionWithoutPad )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( input.initialize( sw::test::InputTestUtil::makeSettings() ) );
    GamepadDevice* pSlot = input.getGamepad( 0 );
    if ( pSlot == nullptr )
    {
        input.shutdown();
        return;
    }
    pSlot->setVirtualSession( true ); // 실제 패드가 붙은 기계에서도 끊긴 칸으로 둔다

    InputMap            map;
    const hashed_string look( "Look" );
    map.setInputManager( &input );
    map.bindGamepadGyro( look, 2.0f, 1.0f, GamepadButton::LeftShoulder, hashed_string( "Gameplay" ) );
    constexpr float32 kFrameSeconds = 1.0f / 60.0f;

    // 폰이 넣는 길 그대로다 — 연결되지 않은 칸에 원시 축 이벤트를 넣고 입력 프레임이 적용한다
    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::DeviceGyroYaw ), 90.0f, 0 ) ) );
    input.beginFrame( RealSeconds{ kFrameSeconds } );
    SW_EXPECT_FALSE( pSlot->isConnected() );
    map.update( kFrameSeconds );
    SW_EXPECT_NEAR( 0.0f, map.getVector2D( look )._x, 1e-6f );

    map.getMutableAccessibilitySettings()._gyroMode = GyroAimMode::Always;
    map.update( kFrameSeconds );
    SW_EXPECT_NEAR( 3.0f, map.getVector2D( look )._x, 1e-4f );

    pSlot->setVirtualSession( false );
    input.shutdown();
}

SW_TEST_FILE_END()

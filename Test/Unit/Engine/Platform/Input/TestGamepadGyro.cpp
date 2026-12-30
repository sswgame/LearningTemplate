// 패드 · 기기 자이로 — 센서 부호 변환, Sony · Switch 보고 해석(CRC · 동글 · 사용자 보정 · Joy-Con · 충전 그립 · 진동),
// Sony 출력 보고(진동 · 적응형 방아쇠)의 바이트, evdev 코드 표, 입력 맵의 `<gyro>` 축(nogpu).
#include "pch.h"

#include "Engine/Platform/Input/Device/EvdevGamepadLayout.h"
#include "Engine/Platform/Input/Core/HidPadState.h"
#include "Engine/Platform/Input/Core/SonyPadProtocol.h"
#include "Engine/Platform/Input/Core/SwitchPadProtocol.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGamepadGyro )

using namespace sw;

namespace
{
    /** @struct SwitchPadProtocolTestAccess @brief `SwitchPadProtocol` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SwitchPadProtocolTestAccess
    {
        static constexpr const utf8* kEncodeVibration = "encodeVibration";

        static void encodeVibration( float32 low, float32 high, uint8* pOutFour ) { test::ReflectedMethod<void( float32, float32, uint8* )>::callStatic<SwitchPadProtocol>( kEncodeVibration, low, high, pOutFour ); }
    };

    /** @struct SonyPadProtocolTestAccess @brief `SonyPadProtocol` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SonyPadProtocolTestAccess
    {
        static constexpr const utf8* kGetInputReportID = "getInputReportID";
        static constexpr const utf8* kComputeInputChecksum = "computeInputChecksum";

        static uint8  getInputReportID( const SonyPadProtocol& self ) { return test::ReflectedMethod<uint8()>::call( self, kGetInputReportID ); }
        static uint32 computeInputChecksum( const uint8* pReport ) { return test::ReflectedMethod<uint32( const uint8* )>::callStatic<SonyPadProtocol>( kComputeInputChecksum, pReport ); }
    };

    struct GamepadGyroTestInternal
    {
        static constexpr uint32 kSwitchReportSize = 49;

        /** @brief 흉내 낸 패드의 사용자 보정 플래시입니다. */
        enum class UserFlash : uint8
        {
            Erased = 0, ///< 매직이 없다 — 공장 보정을 쓴다
            Written,    ///< Z 축 자이로 바이어스 247, 왼 스틱 중심 2000 · 폭 1000
            Silent,     ///< 읽기에 답하지 않는다
        };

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

        /**
         * @brief 흉내 낸 Switch 패드의 답입니다. 자이로는 바이어스 0 · 기본 감도, 스틱 보정은 지워진 플래시(기본값을 쓴다)입니다. @p bUsb 가 false 면 USB 명령에 답하지 않습니다.
         * @param deviceType 장치 정보(부명령 0x02)에 답하는 종류입니다(1 왼 Joy-Con · 2 오른 Joy-Con).
         */
        static void replyToSwitch( SwitchPadProtocol& protocol, const uint8* pCommand, bool bUsb, UserFlash userFlash, uint8 deviceType )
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
                if ( pCommand[10] == 0x02 )
                    arrReply[17] = deviceType;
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
                    const bool bUserRead = pCommand[12] == 0x80;
                    if ( bUserRead && userFlash == UserFlash::Silent )
                        return;
                    if ( bUserRead && userFlash == UserFlash::Written )
                    {
                        arrReply[20] = 0xB2;
                        arrReply[21] = 0xA1;
                        if ( pCommand[11] == 0x26 )
                        {
                            writeInt16( arrReply + 22 + 12 + 4, 247 );
                            writeInt16( arrReply + 22 + 18 + 4, 13371 + 247 );
                        }
                        else
                        {
                            writePair( arrReply + 22, 1000, 1000 );
                            writePair( arrReply + 25, 2000, 2000 );
                            writePair( arrReply + 28, 1000, 1000 );
                        }
                    }
                }
            }
            (void)protocol.parseInput( span<const uint8>( arrReply, kSwitchReportSize ), ignored ); // 명령 답에는 늘 false 다 — 초기화 상태만 나아간다
        }

        /** @brief 초기화가 끝날(또는 실패할) 때까지 명령을 받아 답합니다. */
        static void runSwitchHandshake( SwitchPadProtocol& protocol, bool bUsb, UserFlash userFlash = UserFlash::Erased, uint8 deviceType = 0 )
        {
            for ( uint32 frame = 0; frame < 64; ++frame )
            {
                const bool bDone = protocol.isReady() || protocol.hasFailed();
                if ( bDone )
                    break;
                uint8        arrCommand[SwitchPadProtocol::kMaxCommandSize]{};
                const uint32 size = protocol.takeCommand( SwitchPadProtocol::kReplyTimeout.toSecondsFloat32() * 2.0f, span<uint8>( arrCommand, SwitchPadProtocol::kMaxCommandSize ) );
                if ( size != 0 )
                    replyToSwitch( protocol, arrCommand, bUsb, userFlash, deviceType );
            }
        }
    };

    /** @brief 받은 진동 · 방아쇠 효과와 읽기 · 내보내기 횟수를 기록하는 패드 백엔드입니다. */
    class RecordingPadBackend final : public IGamepadBackend
    {
    public:
        GamepadTriggerEffect _lastEffect{};
        GamepadTrigger       _lastTrigger{ GamepadTrigger::Left };
        float32              _lowFrequency{ 0.0f };
        uint32               _effectCount{ 0 };
        uint32               _pollCount{ 0 };
        uint32               _flushCount{ 0 };
        bool                 _bSupported{ true };

    public:
        void poll( GamepadDevice&, float32 ) override { ++_pollCount; }
        bool setVibration( float32 lowFrequency, float32 ) override
        {
            _lowFrequency = lowFrequency;
            return true;
        }
        void stopVibration() override { _lowFrequency = 0.0f; }
        void flushOutput( float32 ) override { ++_flushCount; }
        bool setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect ) override
        {
            _lastTrigger = trigger;
            _lastEffect  = effect;
            ++_effectCount;
            return _bSupported;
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
    GamepadGyroTestInternal::fillSonyCalibration( arrCalibration, 0x05, false );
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
    GamepadGyroTestInternal::writeInt16( arrInput + 16 + 2, 100 ); // 요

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
        GamepadGyroTestInternal::fillSonyCalibration( arrCalibration, protocol.getCalibrationReportID(), bBluetooth );
        SW_REQUIRE_TRUE( protocol.parseCalibration( span<const uint8>( arrCalibration, protocol.getCalibrationReportSize() ) ) );

        uint8        arrInput[SonyPadProtocol::kBluetoothReportSize]{};
        const uint32 size    = bBluetooth ? SonyPadProtocol::kBluetoothReportSize : SonyPadProtocol::kUsbReportSize;
        uint8* const pCommon = arrInput + ( bBluetooth ? 3 : 1 );
        arrInput[0]          = SonyPadProtocolTestAccess::getInputReportID( protocol );
        pCommon[4]           = 0x28; // 해트 놓음 + 가위표
        pCommon[7]           = 255;  // 왼 트리거
        GamepadGyroTestInternal::writeInt16( pCommon + 12 + 2, 100 );

        HidPadState state;
        if ( bBluetooth )
        {
            arrInput[1]        = 0x80; // 상태가 든 보고
            const uint32 crc   = SonyPadProtocolTestAccess::computeInputChecksum( arrInput );
            uint8* const pTail = arrInput + SonyPadProtocol::kBluetoothReportSize - 4;
            for ( uint32 byteIndex = 0; byteIndex < 4; ++byteIndex )
            {
                pTail[byteIndex] = static_cast<uint8>( crc >> ( byteIndex * 8 ) );
            }
        }
        SW_REQUIRE_TRUE( protocol.parseInput( span<const uint8>( arrInput, size ), state ) );
        SW_EXPECT_NEAR( 54.0f, state._sensorGyro._y, 1e-3f );
        SW_EXPECT_NEAR( 1.0f, state._leftTrigger, 1e-6f );
        SW_EXPECT_EQUAL( 1u << static_cast<uint32>( GamepadButton::A ), state._buttonMask );

        if ( bBluetooth )
        {
            pCommon[7] = 254; // 한 바이트가 깨진 보고
            SW_EXPECT_FALSE( protocol.parseInput( span<const uint8>( arrInput, size ), state ) );
        }
    }
}

/** @brief [GamepadGyroTest] 블루투스 입력 보고의 CRC 는 HIDP 머리 0xA1 을 앞에 둔 앞 74 바이트의 IEEE CRC32 다 */
SW_TEST_CASE( GamepadGyroTest, SonyBluetoothChecksumMatchesReference )
{
    uint8 arrInput[SonyPadProtocol::kBluetoothReportSize]{};
    arrInput[0] = 0x11;
    SW_EXPECT_EQUAL( 0x990118ACu, SonyPadProtocolTestAccess::computeInputChecksum( arrInput ) ); // zlib.crc32(a1 11 00 x73)
}

/** @brief [GamepadGyroTest] DualShock 4 동글은 패드가 없으면 상태를 내지 않고, 보정은 블루투스와 같은 순서다 */
SW_TEST_CASE( GamepadGyroTest, DualShock4DongleReportsAbsentPad )
{
    SW_EXPECT_TRUE( SonyPadProtocol::findModel( SonyPadProtocol::kDualShock4DongleProductID ) == SonyPadModel::DualShock4 );

    SonyPadProtocol protocol;
    protocol._model   = SonyPadModel::DualShock4;
    protocol._bDongle = true;

    uint8 arrCalibration[SonyPadProtocol::kCalibrationSize]{};
    GamepadGyroTestInternal::fillSonyCalibration( arrCalibration, protocol.getCalibrationReportID(), true );
    SW_REQUIRE_TRUE( protocol.parseCalibration( span<const uint8>( arrCalibration, protocol.getCalibrationReportSize() ) ) );

    uint8 arrInput[SonyPadProtocol::kUsbReportSize]{};
    arrInput[0]  = SonyPadProtocol::kUsbReportID;
    arrInput[31] = 0x04;
    GamepadGyroTestInternal::writeInt16( arrInput + 1 + 12 + 2, 100 );
    const span<const uint8> report( arrInput, SonyPadProtocol::kUsbReportSize );

    HidPadState state;
    SW_EXPECT_TRUE( protocol.isPadAbsent( report ) );
    SW_EXPECT_FALSE( protocol.parseInput( report, state ) );
    arrInput[31] = 0;
    SW_EXPECT_FALSE( protocol.isPadAbsent( report ) );
    SW_REQUIRE_TRUE( protocol.parseInput( report, state ) );
    SW_EXPECT_NEAR( 54.0f, state._sensorGyro._y, 1e-3f );

    uint8 arrPairing[16]{ SonyPadProtocol::kPairingReportID };
    SW_EXPECT_FALSE( SonyPadProtocol::hasPairedSerial( span<const uint8>( arrPairing, 16 ) ) );
    arrPairing[6] = 0x11;
    SW_EXPECT_TRUE( SonyPadProtocol::hasPairedSerial( span<const uint8>( arrPairing, 16 ) ) );
    SW_EXPECT_FALSE( SonyPadProtocol::hasPairedSerial( span<const uint8>( arrPairing, 6 ) ) ); // 짧은 보고
}

/** @brief [GamepadGyroTest] Switch Pro 는 USB 핸드셰이크와 SPI 보정을 거친 뒤 보고를 해석하고, USB 답이 없으면 블루투스로 보고 같은 끝에 닿는다 */
SW_TEST_CASE( GamepadGyroTest, SwitchProInitializesAndParses )
{
    for ( const bool bUsb : { true, false } )
    {
        SwitchPadProtocol protocol;
        uint8             arrInput[GamepadGyroTestInternal::kSwitchReportSize]{};
        arrInput[0] = 0x30;
        arrInput[3] = 0x04; // 아래 얼굴 버튼(닌텐도 B) — 자리대로 A
        GamepadGyroTestInternal::writePair( arrInput + 6, 3500, 500 );
        for ( uint32 sampleIndex = 0; sampleIndex < 3; ++sampleIndex )
        {
            GamepadGyroTestInternal::writeInt16( arrInput + 13 + sampleIndex * 12 + 6 + 4, 14247 ); // 패드 Z 축 1000 도/초
        }

        HidPadState state;
        SW_EXPECT_FALSE( protocol.parseInput( span<const uint8>( arrInput, GamepadGyroTestInternal::kSwitchReportSize ), state ) ); // 준비 전

        GamepadGyroTestInternal::runSwitchHandshake( protocol, bUsb );
        SW_REQUIRE_TRUE( protocol.isReady() );
        SW_REQUIRE_TRUE( protocol.parseInput( span<const uint8>( arrInput, GamepadGyroTestInternal::kSwitchReportSize ), state ) );
        SW_EXPECT_EQUAL( 1u << static_cast<uint32>( GamepadButton::A ), state._buttonMask );
        SW_EXPECT_NEAR( 1.0f, state._leftStick._x, 1e-3f );
        SW_EXPECT_NEAR( -1.0f, state._leftStick._y, 1e-3f );
        SW_EXPECT_NEAR( 1000.0f, state._sensorGyro._y, 1e-2f ); // 패드 Z(위)는 센서 Y(요)
        SW_EXPECT_NEAR( 0.0f, state._sensorGyro._x, 1e-2f );
    }
}

/** @brief [GamepadGyroTest] Switch 사용자 보정은 매직이 있을 때 공장 보정을 덮고, 읽기에 답이 없어도 초기화가 끝난다 */
SW_TEST_CASE( GamepadGyroTest, SwitchUserCalibrationOverridesFactory )
{
    using UserFlash = GamepadGyroTestInternal::UserFlash;
    uint8 arrInput[GamepadGyroTestInternal::kSwitchReportSize]{};
    arrInput[0] = 0x30;
    GamepadGyroTestInternal::writePair( arrInput + 6, 2500, 1500 );
    for ( uint32 sampleIndex = 0; sampleIndex < 3; ++sampleIndex )
    {
        GamepadGyroTestInternal::writeInt16( arrInput + 13 + sampleIndex * 12 + 6 + 4, 14247 );
    }
    const span<const uint8> report( arrInput, GamepadGyroTestInternal::kSwitchReportSize );

    HidPadState       state;
    SwitchPadProtocol written;
    GamepadGyroTestInternal::runSwitchHandshake( written, true, UserFlash::Written );
    SW_REQUIRE_TRUE( written.parseInput( report, state ) );
    SW_EXPECT_NEAR( 0.5f, state._leftStick._x, 1e-3f );
    SW_EXPECT_NEAR( -0.5f, state._leftStick._y, 1e-3f );
    SW_EXPECT_NEAR( 14000.0f * ( 13618.0f / 13371.0f ) * ( 1000.0f / 14247.0f ), state._sensorGyro._y, 1e-2f );

    SwitchPadProtocol silent;
    GamepadGyroTestInternal::runSwitchHandshake( silent, true, UserFlash::Silent );
    SW_REQUIRE_TRUE( silent.parseInput( report, state ) );
    SW_EXPECT_NEAR( 1.0f / 3.0f, state._leftStick._x, 1e-3f ); // 기본 중심 2000 · 폭 1500
    SW_EXPECT_NEAR( 1000.0f, state._sensorGyro._y, 1e-2f );
}

/** @brief [GamepadGyroTest] Joy-Con 한 짝은 가로로 쥔 것으로 스틱 · 버튼 · 자이로를 돌려 읽고, 좌우는 패드 하나로 합친다 */
SW_TEST_CASE( GamepadGyroTest, JoyConReadsSidewaysAndMerges )
{
    SW_EXPECT_TRUE( SwitchPadProtocol::findType( SwitchPadProtocol::kJoyConLeftID ) == SwitchPadType::JoyConLeft );
    SW_EXPECT_FALSE( SwitchPadProtocol::findType( 0x1234 ).has_value() );

    HidPadState arrState[2]{};
    for ( uint32 side = 0; side < 2; ++side )
    {
        const bool        bLeft = side == 0;
        SwitchPadProtocol protocol;
        protocol.reset( bLeft ? SwitchPadType::JoyConLeft : SwitchPadType::JoyConRight );
        GamepadGyroTestInternal::runSwitchHandshake( protocol, false );
        SW_REQUIRE_TRUE( protocol.isReady() );

        uint8 arrInput[GamepadGyroTestInternal::kSwitchReportSize]{};
        arrInput[0] = 0x30;
        if ( bLeft )
            arrInput[5] = 0x11; // 아래 방향 · SR
        else
            arrInput[3] = 0x28; // A · SL
        GamepadGyroTestInternal::writePair( arrInput + ( bLeft ? 6 : 9 ), 2000, 3500 );
        for ( uint32 sampleIndex = 0; sampleIndex < 3; ++sampleIndex )
        {
            GamepadGyroTestInternal::writeInt16( arrInput + 13 + sampleIndex * 12 + 6, 14247 );
            GamepadGyroTestInternal::writeInt16( arrInput + 13 + sampleIndex * 12 + 6 + 4, 14247 );
        }
        const span<const uint8> report( arrInput, GamepadGyroTestInternal::kSwitchReportSize );

        HidPadState& state = arrState[side];
        SW_REQUIRE_TRUE( protocol.parseInput( report, state ) );
        const uint32 expected = bLeft ? ( 1u << static_cast<uint32>( GamepadButton::B ) ) | ( 1u << static_cast<uint32>( GamepadButton::RightShoulder ) )
                                      : ( 1u << static_cast<uint32>( GamepadButton::A ) ) | ( 1u << static_cast<uint32>( GamepadButton::LeftShoulder ) );
        SW_EXPECT_EQUAL( expected, state._buttonMask );
        SW_EXPECT_NEAR( bLeft ? -1.0f : 1.0f, state._leftStick._x, 1e-3f );
        SW_EXPECT_NEAR( 0.0f, state._leftStick._y, 1e-3f );
        SW_EXPECT_NEAR( bLeft ? -1000.0f : 1000.0f, state._sensorGyro._x, 1e-2f );
        SW_EXPECT_NEAR( bLeft ? 1000.0f : -1000.0f, state._sensorGyro._y, 1e-2f );
        SW_EXPECT_NEAR( 0.0f, state._sensorGyro._z, 1e-2f );

        // 한 쌍이면 세로로 쥔 자리다
        protocol.setSideways( false );
        SW_REQUIRE_TRUE( protocol.parseInput( report, state ) );
        SW_EXPECT_NEAR( 1.0f, bLeft ? state._leftStick._y : state._rightStick._y, 1e-3f );
    }

    const HidPadState merged = SwitchPadProtocol::mergeJoyConStates( arrState[0], arrState[1] );
    SW_EXPECT_EQUAL( arrState[0]._buttonMask | arrState[1]._buttonMask, merged._buttonMask );
    SW_EXPECT_NEAR( 1.0f, merged._leftStick._y, 1e-3f );
    SW_EXPECT_NEAR( 1.0f, merged._rightStick._y, 1e-3f );
    SW_EXPECT_NEAR( arrState[1]._sensorGyro._y, merged._sensorGyro._y, 1e-6f );
}

/** @brief [GamepadGyroTest] Switch 진동은 4 바이트 부호로 싣고, 켜진 동안만 다시 보내며 끌 때 쉬는 값을 한 번 보낸다 */
SW_TEST_CASE( GamepadGyroTest, SwitchVibrationEncodesAndRefreshes )
{
    uint8 arrMotor[4]{};
    SwitchPadProtocolTestAccess::encodeVibration( 0.0f, 0.0f, arrMotor );
    SW_EXPECT_EQUAL( 0x00, arrMotor[0] );
    SW_EXPECT_EQUAL( 0x01, arrMotor[1] );
    SW_EXPECT_EQUAL( 0x40, arrMotor[2] );
    SW_EXPECT_EQUAL( 0x40, arrMotor[3] );
    SwitchPadProtocolTestAccess::encodeVibration( 1.0f, 1.0f, arrMotor );
    SW_EXPECT_EQUAL( 0x74, arrMotor[0] );
    SW_EXPECT_EQUAL( 0xC8, arrMotor[1] );
    SW_EXPECT_EQUAL( 0x3D, arrMotor[2] );
    SW_EXPECT_EQUAL( 0x72, arrMotor[3] );

    SwitchPadProtocol protocol;
    GamepadGyroTestInternal::runSwitchHandshake( protocol, true );
    SW_REQUIRE_TRUE( protocol.isReady() );
    uint8               arrCommand[SwitchPadProtocol::kMaxCommandSize]{};
    const span<uint8>   command( arrCommand, SwitchPadProtocol::kMaxCommandSize );
    SW_EXPECT_EQUAL( 0u, protocol.takeCommand( 1.0f, command ) ); // 진동이 없으면 보낼 것도 없다

    protocol.setVibration( 1.0f, 1.0f );
    SW_EXPECT_EQUAL( 10u, protocol.takeCommand( 0.01f, command ) );
    SW_EXPECT_EQUAL( 0x10, arrCommand[0] );
    SW_EXPECT_EQUAL( 0xC8, arrCommand[3] );
    SW_EXPECT_EQUAL( 0xC8, arrCommand[7] );
    SW_EXPECT_EQUAL( 0u, protocol.takeCommand( 0.01f, command ) );
    SW_EXPECT_EQUAL( 10u, protocol.takeCommand( 0.06f, command ) );

    protocol.setVibration( 0.0f, 0.0f );
    SW_EXPECT_EQUAL( 10u, protocol.takeCommand( 0.04f, command ) );
    SW_EXPECT_EQUAL( 0x01, arrCommand[3] );
    SW_EXPECT_EQUAL( 0u, protocol.takeCommand( 1.0f, command ) );
}

/** @brief [GamepadGyroTest] 충전 그립의 칸은 USB 핸드셰이크 뒤 장치 정보로 좌우를 정하고 세로로 읽는다. 답 없는 칸(빠진 Joy-Con)은 실패다 */
SW_TEST_CASE( GamepadGyroTest, ChargingGripResolvesSideFromDeviceInfo )
{
    SW_EXPECT_TRUE( SwitchPadProtocol::findType( SwitchPadProtocol::kChargingGripID ) == SwitchPadType::ChargingGrip );
    SW_EXPECT_TRUE( SwitchPadProtocol::canPair( SwitchPadType::ChargingGrip, SwitchPadType::ChargingGrip ) );
    SW_EXPECT_TRUE( SwitchPadProtocol::canPair( SwitchPadType::JoyConLeft, SwitchPadType::JoyConRight ) );
    SW_EXPECT_FALSE( SwitchPadProtocol::canPair( SwitchPadType::JoyConLeft, SwitchPadType::JoyConLeft ) );
    SW_EXPECT_FALSE( SwitchPadProtocol::canPair( SwitchPadType::ChargingGrip, SwitchPadType::JoyConRight ) ); // 그립의 칸과 블루투스 한 짝은 섞지 않는다
    SW_EXPECT_FALSE( SwitchPadProtocol::canPair( SwitchPadType::Pro, SwitchPadType::JoyConRight ) );

    SwitchPadProtocol protocol;
    protocol.reset( SwitchPadType::ChargingGrip );
    GamepadGyroTestInternal::runSwitchHandshake( protocol, true, GamepadGyroTestInternal::UserFlash::Erased, 2 );
    SW_REQUIRE_TRUE( protocol.isReady() );
    SW_EXPECT_TRUE( protocol.getType() == SwitchPadType::JoyConRight );

    uint8 arrInput[GamepadGyroTestInternal::kSwitchReportSize]{};
    arrInput[0] = 0x30;
    GamepadGyroTestInternal::writePair( arrInput + 9, 2000, 3500 );
    HidPadState state;
    SW_REQUIRE_TRUE( protocol.parseInput( span<const uint8>( arrInput, GamepadGyroTestInternal::kSwitchReportSize ), state ) );
    SW_EXPECT_NEAR( 1.0f, state._rightStick._y, 1e-3f ); // 그립에 꽂힌 Joy-Con 은 가로로 돌려 읽지 않는다

    SwitchPadProtocol unknownDevice;
    unknownDevice.reset( SwitchPadType::ChargingGrip );
    GamepadGyroTestInternal::runSwitchHandshake( unknownDevice, true, GamepadGyroTestInternal::UserFlash::Erased, 3 ); // Pro 는 그립에 꽂히지 않는다
    SW_EXPECT_TRUE( unknownDevice.hasFailed() );

    SwitchPadProtocol emptySlot;
    emptySlot.reset( SwitchPadType::ChargingGrip );
    GamepadGyroTestInternal::runSwitchHandshake( emptySlot, false );
    SW_EXPECT_TRUE( emptySlot.hasFailed() );
}

/** @brief [GamepadGyroTest] 적응형 방아쇠 효과는 구역 비트와 구역마다 3 비트 세기로 쓰고, 세기 0 · 주파수 0 은 끄는 값이다 */
SW_TEST_CASE( GamepadGyroTest, TriggerEffectEncodesZonesAndStrength )
{
    uint8 arrBytes[SonyPadProtocol::kTriggerEffectSize]{};

    GamepadTriggerEffect feedback;
    feedback._mode     = GamepadTriggerEffectMode::Feedback;
    feedback._strength = 1.0f;
    SonyPadProtocol::encodeTriggerEffect( feedback, arrBytes );
    const uint8 arrFeedback[SonyPadProtocol::kTriggerEffectSize]{ 0x21, 0xFF, 0x03, 0xFF, 0xFF, 0xFF, 0x3F };
    for ( uint32 index = 0; index < SonyPadProtocol::kTriggerEffectSize; ++index )
    {
        SW_EXPECT_EQUAL( arrFeedback[index], arrBytes[index] );
    }

    GamepadTriggerEffect weapon;
    weapon._mode     = GamepadTriggerEffectMode::Weapon;
    weapon._start    = 0.0f; // 걸림은 구역 2 부터라 2 로 올린다
    weapon._end      = 0.0f; // 시작 다음 구역으로 올린다
    weapon._strength = 1.0f;
    SonyPadProtocol::encodeTriggerEffect( weapon, arrBytes );
    SW_EXPECT_EQUAL( 0x25, arrBytes[0] );
    SW_EXPECT_EQUAL( 0x0C, arrBytes[1] );
    SW_EXPECT_EQUAL( 0x00, arrBytes[2] );
    SW_EXPECT_EQUAL( 0x07, arrBytes[3] );

    GamepadTriggerEffect vibration;
    vibration._mode      = GamepadTriggerEffectMode::Vibration;
    vibration._start     = 1.0f;
    vibration._strength  = 0.25f;
    vibration._frequency = 40.0f;
    SonyPadProtocol::encodeTriggerEffect( vibration, arrBytes );
    const uint8 arrVibration[SonyPadProtocol::kTriggerEffectSize]{ 0x26, 0x00, 0x02, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x28, 0x00 };
    for ( uint32 index = 0; index < SonyPadProtocol::kTriggerEffectSize; ++index )
    {
        SW_EXPECT_EQUAL( arrVibration[index], arrBytes[index] );
    }

    vibration._frequency = 0.0f;
    SonyPadProtocol::encodeTriggerEffect( vibration, arrBytes );
    SW_EXPECT_EQUAL( 0x05, arrBytes[0] );
    SW_EXPECT_EQUAL( 0x00, arrBytes[2] );
    feedback._strength = 0.0f;
    SonyPadProtocol::encodeTriggerEffect( feedback, arrBytes );
    SW_EXPECT_EQUAL( 0x05, arrBytes[0] );
    SW_EXPECT_EQUAL( 0x00, arrBytes[1] );
}

/** @brief [GamepadGyroTest] DualSense 출력 보고는 바뀐 진동 · 방아쇠만 한 번 싣고, 블루투스는 순번 · 꼬리표 · CRC 를 붙인다 */
SW_TEST_CASE( GamepadGyroTest, DualSenseOutputReportCarriesVibrationAndTriggers )
{
    uint8             arrReport[SonyPadProtocol::kMaxOutputReportSize]{};
    const span<uint8> report( arrReport, SonyPadProtocol::kMaxOutputReportSize );

    SonyPadProtocol usb;
    SW_EXPECT_EQUAL( 0u, usb.takeOutputReport( report ) ); // 바뀐 것이 없다
    SW_EXPECT_EQUAL( 0u, usb.takeResetReport( report ) );  // 낸 적이 없으면 끌 것도 없다
    usb.setVibration( 1.0f, 0.2f );
    SW_REQUIRE_EQUAL( 48u, usb.takeOutputReport( report ) );
    SW_EXPECT_EQUAL( 0x02, arrReport[0] );
    SW_EXPECT_EQUAL( 0x0F, arrReport[1] ); // 옛 진동 · 모터 고르기 · 두 방아쇠
    SW_EXPECT_EQUAL( 51, arrReport[3] );   // 오른쪽(고주파) 모터
    SW_EXPECT_EQUAL( 255, arrReport[4] );  // 왼쪽(저주파) 모터
    SW_EXPECT_EQUAL( 0x05, arrReport[11] );
    SW_EXPECT_EQUAL( 0x05, arrReport[22] );
    SW_EXPECT_EQUAL( 0x00, arrReport[39] );
    usb.setVibration( 1.0f, 0.2f );
    SW_EXPECT_EQUAL( 0u, usb.takeOutputReport( report ) ); // 같은 값은 다시 보내지 않는다

    GamepadTriggerEffect weapon;
    weapon._mode     = GamepadTriggerEffectMode::Weapon;
    weapon._start    = 0.25f;
    weapon._end      = 0.9f;
    weapon._strength = 0.5f;
    SW_EXPECT_TRUE( usb.setTriggerEffect( GamepadTrigger::Right, weapon ) );
    usb._bVibrationV2 = true;
    SW_EXPECT_EQUAL( 0u, usb.takeOutputReport( span<uint8>( arrReport, 8 ) ) ); // 버퍼가 작으면 쓰지 않고 값을 쥐고 있는다
    SW_REQUIRE_EQUAL( 48u, usb.takeOutputReport( report ) );
    SW_EXPECT_EQUAL( 0x0E, arrReport[1] );
    SW_EXPECT_EQUAL( 0x04, arrReport[39] ); // 새 진동 방식
    SW_EXPECT_EQUAL( 0x25, arrReport[11] );
    SW_EXPECT_EQUAL( 0x04, arrReport[12] ); // 구역 2
    SW_EXPECT_EQUAL( 0x01, arrReport[13] ); // 구역 8
    SW_EXPECT_EQUAL( 0x03, arrReport[14] );
    SW_EXPECT_EQUAL( 0x05, arrReport[22] ); // 왼쪽은 그대로 꺼짐

    SW_REQUIRE_EQUAL( 48u, usb.takeResetReport( report ) );
    SW_EXPECT_EQUAL( 0, arrReport[3] );
    SW_EXPECT_EQUAL( 0, arrReport[4] );
    SW_EXPECT_EQUAL( 0x05, arrReport[11] );
    SW_EXPECT_EQUAL( 0u, usb.takeResetReport( report ) );

    SonyPadProtocol bluetooth;
    bluetooth._bBluetooth = true;
    bluetooth.setVibration( 1.0f, 0.2f );
    SW_REQUIRE_EQUAL( 78u, bluetooth.takeOutputReport( report ) );
    SW_EXPECT_EQUAL( 0x31, arrReport[0] );
    SW_EXPECT_EQUAL( 0x00, arrReport[1] );
    SW_EXPECT_EQUAL( 0x10, arrReport[2] );
    SW_EXPECT_EQUAL( 0x0F, arrReport[3] );
    SW_EXPECT_EQUAL( 51, arrReport[5] );
    SW_EXPECT_EQUAL( 255, arrReport[6] );
    SW_EXPECT_EQUAL( 0x05, arrReport[13] );
    SW_EXPECT_EQUAL( 0x05, arrReport[24] );
    // zlib.crc32(a2 31 00 10 0f 00 33 ff …) — 리틀 엔디언으로 끝 4 바이트
    SW_EXPECT_EQUAL( 0x6D, arrReport[74] );
    SW_EXPECT_EQUAL( 0x50, arrReport[75] );
    SW_EXPECT_EQUAL( 0x7C, arrReport[76] );
    SW_EXPECT_EQUAL( 0x8A, arrReport[77] );
    bluetooth.setVibration( 0.0f, 0.0f );
    SW_REQUIRE_EQUAL( 78u, bluetooth.takeOutputReport( report ) );
    SW_EXPECT_EQUAL( 0x10, arrReport[1] ); // 순번은 위 4 비트에서 는다

    // 진동 방식: Edge 는 늘 새 방식, DualSense 는 펌웨어 기능 판 2.21 부터
    uint8 arrVersion[SonyPadProtocol::kVersionReportSize]{ SonyPadProtocol::kVersionReportID };
    arrVersion[44] = 0x15;
    arrVersion[45] = 0x02;
    const span<const uint8> versionReport( arrVersion, SonyPadProtocol::kVersionReportSize );
    SW_EXPECT_TRUE( SonyPadProtocol::usesVibrationV2( SonyPadProtocol::kDualSenseProductID, versionReport ) );
    SW_EXPECT_TRUE( SonyPadProtocol::usesVibrationV2( SonyPadProtocol::kDualSenseEdgeProductID, span<const uint8>{} ) );
    SW_EXPECT_FALSE( SonyPadProtocol::usesVibrationV2( SonyPadProtocol::kDualSenseProductID, span<const uint8>{} ) );
    arrVersion[44] = 0x14;
    SW_EXPECT_FALSE( SonyPadProtocol::usesVibrationV2( SonyPadProtocol::kDualSenseProductID, versionReport ) );
}

/** @brief [GamepadGyroTest] DualShock 4 출력 보고는 모터만 싣고 적응형 방아쇠를 거절한다 */
SW_TEST_CASE( GamepadGyroTest, DualShock4OutputReportCarriesMotorsOnly )
{
    uint8             arrReport[SonyPadProtocol::kMaxOutputReportSize]{};
    const span<uint8> report( arrReport, SonyPadProtocol::kMaxOutputReportSize );

    SonyPadProtocol usb;
    usb._model = SonyPadModel::DualShock4;
    GamepadTriggerEffect feedback;
    feedback._mode     = GamepadTriggerEffectMode::Feedback;
    feedback._strength = 1.0f;
    SW_EXPECT_FALSE( usb.setTriggerEffect( GamepadTrigger::Left, feedback ) );
    SW_EXPECT_EQUAL( 0u, usb.takeOutputReport( report ) );
    usb.setVibration( 1.0f, 0.2f );
    SW_REQUIRE_EQUAL( 32u, usb.takeOutputReport( report ) );
    SW_EXPECT_EQUAL( 0x05, arrReport[0] );
    SW_EXPECT_EQUAL( 0x01, arrReport[1] ); // 모터 깃발만 — 라이트바는 건드리지 않는다
    SW_EXPECT_EQUAL( 51, arrReport[4] );
    SW_EXPECT_EQUAL( 255, arrReport[5] );

    SonyPadProtocol bluetooth;
    bluetooth._model      = SonyPadModel::DualShock4;
    bluetooth._bBluetooth = true;
    bluetooth.setVibration( 1.0f, 0.2f );
    SW_REQUIRE_EQUAL( 78u, bluetooth.takeOutputReport( report ) );
    SW_EXPECT_EQUAL( 0x11, arrReport[0] );
    SW_EXPECT_EQUAL( 0xC4, arrReport[1] ); // HID · CRC · 간격 4 ms
    SW_EXPECT_EQUAL( 0x01, arrReport[3] );
    SW_EXPECT_EQUAL( 51, arrReport[6] );
    SW_EXPECT_EQUAL( 255, arrReport[7] );
    SW_EXPECT_EQUAL( 0x273445BDu, SonyPadProtocol::computeOutputChecksum( arrReport ) ); // zlib.crc32(a2 11 c4 00 01 00 00 33 ff …)
    SW_EXPECT_EQUAL( 0xBD, arrReport[74] );
    SW_EXPECT_EQUAL( 0x27, arrReport[77] );
}

/** @brief [GamepadGyroTest] 패드는 방아쇠 효과를 끊긴 동안 적어 두었다가 하드웨어가 붙을 때 다시 보내고, 지원하지 않는 패드면 거절을 돌려준다 */
SW_TEST_CASE( GamepadGyroTest, TriggerEffectIsResentOnConnect )
{
    unique_ptr<RecordingPadBackend> pBackend = make_unique<RecordingPadBackend>();
    RecordingPadBackend* const      pRecord  = pBackend.get();
    GamepadDevice                   pad( 0, std::move( pBackend ) );

    GamepadTriggerEffect weapon;
    weapon._mode     = GamepadTriggerEffectMode::Weapon;
    weapon._strength = 1.0f;
    SW_EXPECT_TRUE( pad.setTriggerEffect( GamepadTrigger::Right, weapon ) ); // 끊긴 동안에는 값만 적는다
    SW_EXPECT_EQUAL( 0u, pRecord->_effectCount );

    pad.setHardwareConnected( true );
    SW_EXPECT_EQUAL( 1u, pRecord->_effectCount ); // 꺼진 왼쪽은 보내지 않는다
    SW_EXPECT_TRUE( pRecord->_lastTrigger == GamepadTrigger::Right );
    SW_EXPECT_TRUE( pRecord->_lastEffect == weapon );
    pad.setHardwareConnected( true );
    SW_EXPECT_EQUAL( 1u, pRecord->_effectCount ); // 이미 붙어 있으면 다시 보내지 않는다

    SW_EXPECT_TRUE( pad.setTriggerEffect( GamepadTrigger::Right, GamepadTriggerEffect{} ) );
    SW_EXPECT_TRUE( pRecord->_lastEffect._mode == GamepadTriggerEffectMode::Off );
    pRecord->_bSupported = false;
    SW_EXPECT_FALSE( pad.setTriggerEffect( GamepadTrigger::Left, weapon ) );
}

/**
 * @brief [GamepadGyroTest] 폴링을 쉬는 패드는 장치의 진동 · 방아쇠 효과를 끄고 프레임마다 내보낸다. 든 값과 쉬는 동안 바뀐 값은 다시 폴링할 때 나간다
 * @details 회귀: HID 패드는 읽을 때만 명령을 써서, 창을 벗어나면 끄기가 나가지 않아 계속 떨렸다.
 */
SW_TEST_CASE( GamepadGyroTest, PausedPadIsSilentUntilPolledAgain )
{
    unique_ptr<RecordingPadBackend> pBackend = make_unique<RecordingPadBackend>();
    RecordingPadBackend* const      pRecord  = pBackend.get();
    GamepadDevice                   pad( 0, std::move( pBackend ) );
    GamepadTriggerEffect            weapon;
    weapon._mode     = GamepadTriggerEffectMode::Weapon;
    weapon._strength = 1.0f;
    pad.setHardwareConnected( true );
    SW_EXPECT_TRUE( pad.setVibration( 0.5f, 0.0f ) );
    SW_EXPECT_TRUE( pad.setTriggerEffect( GamepadTrigger::Right, weapon ) );
    SW_EXPECT_EQUAL( 0.5f, pRecord->_lowFrequency );

    pad.pauseOutput( 0.016f );
    SW_EXPECT_EQUAL( 0.0f, pRecord->_lowFrequency );
    SW_EXPECT_TRUE( pRecord->_lastEffect == GamepadTriggerEffect{} );
    SW_EXPECT_TRUE( pad.getTriggerEffect( GamepadTrigger::Right ) == weapon ); // 든 값은 남는다
    SW_EXPECT_EQUAL( 1u, pRecord->_flushCount );
    SW_EXPECT_EQUAL( 0u, pRecord->_pollCount );

    const uint32 sentCount = pRecord->_effectCount;
    weapon._strength       = 0.5f;
    SW_EXPECT_TRUE( pad.setTriggerEffect( GamepadTrigger::Right, weapon ) );
    SW_EXPECT_TRUE( pad.setVibration( 0.25f, 0.0f ) );
    pad.setHardwareConnected( false );
    pad.setHardwareConnected( true ); // 쉬는 동안의 연결도 켜지 않는다
    pad.pauseOutput( 0.016f );
    SW_EXPECT_EQUAL( sentCount, pRecord->_effectCount );
    SW_EXPECT_EQUAL( 0.0f, pRecord->_lowFrequency );
    SW_EXPECT_EQUAL( 2u, pRecord->_flushCount ); // 앞 쓰기에 밀린 끄기가 나가도록 프레임마다 부른다

    pad.poll( 0.016f );
    SW_EXPECT_EQUAL( 1u, pRecord->_pollCount );
    SW_EXPECT_EQUAL( 0.25f, pRecord->_lowFrequency );
    SW_EXPECT_TRUE( pRecord->_lastEffect == weapon );
}

/** @brief [GamepadGyroTest] 배타 가상 입력이 붙은 동안 실물 패드의 방아쇠 효과는 꺼지고 건 값은 남는다. 떼면 다시 나가고, 앱이 멈추면 프레임을 기다리지 않고 끈다 */
SW_TEST_CASE( GamepadGyroTest, HardwareIsSilentWhilePollingIsSkipped )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    unique_ptr<RecordingPadBackend> pBackend = make_unique<RecordingPadBackend>();
    RecordingPadBackend* const      pRecord  = pBackend.get();
    unique_ptr<GamepadDevice>       pPad     = make_unique<GamepadDevice>( 0u, std::move( pBackend ) );
    pPad->setTriggerSettings( 0.1f, 0.5f );
    pPad->setHardwareConnected( true );
    InputSubsystemTestAccess::unregisterDevice( input, input.getGamepad( 0 ) ); // 이 컴퓨터에 꽂힌 패드 대신 기록하는 패드를 둔다
    InputSubsystemTestAccess::registerDevice( input, std::move( pPad ) );
    SW_REQUIRE_NOT_NULL( input.getGamepad( 0 ) );

    GamepadTriggerEffect weapon;
    weapon._mode       = GamepadTriggerEffectMode::Weapon;
    weapon._strength   = 1.0f;
    Subscription claim = input.claimTriggerEffects( 0, GamepadTriggerEffect{}, weapon );
    SW_EXPECT_TRUE( pRecord->_lastEffect == weapon );

    VirtualInputScript script;
    Subscription       attachment = input.attachVirtualInput( script, VirtualInputMode::Exclusive );
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_EQUAL( 0u, pRecord->_pollCount );
    SW_EXPECT_EQUAL( 1u, pRecord->_flushCount );
    SW_EXPECT_TRUE( pRecord->_lastEffect == GamepadTriggerEffect{} );
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == weapon );
    input.endFrame();

    attachment.reset();
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_EQUAL( 1u, pRecord->_pollCount );
    SW_EXPECT_TRUE( pRecord->_lastEffect == weapon );
    input.endFrame();

    input.onAppSuspended();
    SW_EXPECT_EQUAL( 2u, pRecord->_flushCount );
    SW_EXPECT_TRUE( pRecord->_lastEffect == GamepadTriggerEffect{} );
    claim.reset();
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [GamepadGyroTest] evdev 버튼 · 축은 코드로 옮기고, Sony · 닌텐도는 위 · 왼 얼굴 버튼 코드가 xpad 와 반대다 */
SW_TEST_CASE( GamepadGyroTest, EvdevCodesMapByVendor )
{
    SW_EXPECT_TRUE( EvdevGamepadLayout::mapButton( 0x133, EvdevGamepadLayout::kSonyVendorID ) == GamepadButton::Y );
    SW_EXPECT_TRUE( EvdevGamepadLayout::mapButton( 0x133, 0x045E ) == GamepadButton::X );
    SW_EXPECT_TRUE( EvdevGamepadLayout::mapButton( 0x13B, EvdevGamepadLayout::kNintendoVendorID ) == GamepadButton::Start );
    SW_EXPECT_FALSE( EvdevGamepadLayout::mapButton( 0x138, 0x045E ).has_value() ); // 디지털 방아쇠(BTN_TL2)는 엔진 버튼이 없다 — 축으로 간다
    SW_EXPECT_TRUE( EvdevGamepadLayout::mapTriggerButton( 0x138 ) == GamepadDevice::Axis::LeftTrigger );
    SW_EXPECT_TRUE( EvdevGamepadLayout::mapAxis( 3 ) == GamepadDevice::Axis::RightX );

    // 커널 자이로 축: Sony 는 센서 좌표 그대로, 닌텐도는 Switch 순서를 옮긴다(Linux · Android 가 함께 쓴다)
    const float3 kernelAxes{ 1.0f, 2.0f, 3.0f };
    SW_EXPECT_EQUAL( 2.0f, EvdevGamepadLayout::toSensorGyro( kernelAxes, EvdevGamepadLayout::kSonyVendorID )._y );
    SW_EXPECT_EQUAL( -2.0f, EvdevGamepadLayout::toSensorGyro( kernelAxes, EvdevGamepadLayout::kNintendoVendorID )._x );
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
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    GamepadDevice* pPad = input.getGamepad( 0 );
    if ( pPad == nullptr )
    {
        InputSubsystemTestAccess::shutdown( input );
        return; // 이 플랫폼에는 게임패드 장치가 없다
    }
    pPad->setVirtualSession( true );
    pPad->setVirtualConnected( true );

    InputMap            map;
    const hashed_string look( "Look" );
    map.setInputSubsystem( &input );
    const hashed_string aim( "Hold" );
    map.editDef()->bind( aim, InputKey::fromGamepadButton( GamepadButton::LeftShoulder ), ActionTrigger::Down, hashed_string( "Gameplay" ) );
    map.editDef()->bindGamepadGyro( look, 2.0f, 1.0f, aim, hashed_string( "Gameplay" ) );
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
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [GamepadGyroTest] 기기 본체의 자이로는 패드 없이도 돈다. "조준 중" 설정은 화면에 댄 손가락이 조준 액션을 누른다 */
SW_TEST_CASE( GamepadGyroTest, DeviceGyroDrivesActionWithoutPad )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    GamepadDevice* pSlot = input.getGamepad( 0 );
    if ( pSlot == nullptr )
    {
        InputSubsystemTestAccess::shutdown( input );
        return;
    }
    pSlot->setVirtualSession( true ); // 실제 패드가 붙은 기계에서도 끊긴 칸으로 둔다

    InputMap            map;
    const hashed_string look( "Look" );
    map.setInputSubsystem( &input );
    const hashed_string aim( "Hold" );
    map.editDef()->bind( aim, InputKey::fromTouch( 0 ), ActionTrigger::Down, hashed_string( "Gameplay" ) );
    map.editDef()->bindGamepadGyro( look, 2.0f, 1.0f, aim, hashed_string( "Gameplay" ) );
    constexpr float32 kFrameSeconds = 1.0f / 60.0f;

    // 폰이 넣는 길 그대로다 — 연결되지 않은 칸에 원시 축 이벤트를 넣고 입력 프레임이 적용한다
    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( GamepadDevice::Axis::DeviceGyroYaw ), 90.0f, 0 ) ) );
    input.beginFrame( RealSeconds{ kFrameSeconds } );
    SW_EXPECT_FALSE( pSlot->isConnected() );
    map.update( kFrameSeconds );
    SW_EXPECT_NEAR( 0.0f, map.getVector2D( look )._x, 1e-6f );

    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeTouch( RawInputEventType::TouchDown, 0, 10, 10 ) ) );
    input.beginFrame( RealSeconds{ kFrameSeconds } );
    map.update( kFrameSeconds );
    SW_EXPECT_NEAR( 3.0f, map.getVector2D( look )._x, 1e-4f );

    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeTouch( RawInputEventType::TouchUp, 0, 10, 10 ) ) );
    input.beginFrame( RealSeconds{ kFrameSeconds } );
    map.update( kFrameSeconds );
    SW_EXPECT_NEAR( 0.0f, map.getVector2D( look )._x, 1e-6f );

    map.getMutableAccessibilitySettings()._gyroMode = GyroAimMode::Always;
    map.update( kFrameSeconds );
    SW_EXPECT_NEAR( 3.0f, map.getVector2D( look )._x, 1e-4f );

    pSlot->setVirtualSession( false );
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()

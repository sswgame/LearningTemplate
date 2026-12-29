#include "pch.h"

#include "Engine/Platform/Input/Core/SwitchPadProtocol.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/HidPadState.h"

namespace sw
{
    namespace
    {
        struct SwitchPadProtocolInternal
        {
            static constexpr uint8 kUsbCommandReportID        = 0x80;
            static constexpr uint8 kUsbReplyReportID          = 0x81;
            static constexpr uint8 kSubcommandReportID        = 0x01;
            static constexpr uint8 kSubcommandReplyID         = 0x21;
            static constexpr uint8 kFullReportID              = 0x30;
            static constexpr uint8 kUsbHandshake              = 0x02;
            static constexpr uint8 kUsbHighSpeed              = 0x03;
            static constexpr uint8 kUsbNoTimeout              = 0x04;
            static constexpr uint8 kSubcommandDeviceInfo      = 0x02; ///< 답의 셋째 바이트가 종류다(1 왼 Joy-Con · 2 오른 Joy-Con · 3 Pro)
            static constexpr uint8 kSubcommandMode            = 0x03;
            static constexpr uint8 kSubcommandReadFlash       = 0x10;
            static constexpr uint8 kSubcommandEnableMotion    = 0x40;
            static constexpr uint8 kSubcommandEnableVibration = 0x48;
            static constexpr uint8 kVibrationReportID         = 0x10;

            static constexpr uint32 kUserMotionAddress   = 0x8026; ///< 매직 2 + 공장 보정과 같은 24 바이트
            static constexpr uint32 kUserMotionSize      = 26;
            static constexpr uint32 kUserStickAddress    = 0x8010; ///< 매직 2 + 왼 9, 매직 2 + 오른 9
            static constexpr uint32 kUserStickSize       = 22;
            static constexpr uint32 kUserStickBlockSize  = 11;
            static constexpr uint32 kStickBlockSize      = 9;
            static constexpr uint32 kMagicSize           = 2;
            static constexpr uint8  kArrUserMagic[]      = { 0xB2, 0xA1 };
            static constexpr uint32 kVibrationReportSize = 10;

            static constexpr float32 kVibrationHighAmplitude = 0.23f; ///< 이 위는 log2(amp * 8.7) * 32
            static constexpr float32 kVibrationLowAmplitude  = 0.12f; ///< 이 위는 log2(amp * 17) * 16, 아래는 진폭 표(2 배마다 4)에 맞춘 log2(amp * 118) * 4
            static constexpr float32 kVibrationHighGain      = 8.7f;
            static constexpr float32 kVibrationHighScale     = 32.0f;
            static constexpr float32 kVibrationMidGain       = 17.0f;
            static constexpr float32 kVibrationMidScale      = 16.0f;
            static constexpr float32 kVibrationLowGain       = 118.0f;
            static constexpr float32 kVibrationLowScale      = 4.0f;
            static constexpr uint8   kHighFrequencyByte      = 0x74; ///< 320 Hz
            static constexpr uint8   kLowFrequencyByte       = 0x3D; ///< 160 Hz
            static constexpr uint8   kLowAmplitudeOddBit     = 0x80; ///< 저주파 진폭의 홀수 자리(주파수 바이트에 싣는다)
            static constexpr uint8   kLowAmplitudeBase       = 0x40;

            static constexpr uint32 kGyroCalibrationAddress  = 0x6020; ///< 가속도 오프셋 · 배율, 자이로 오프셋 · 배율(각 int16 셋)
            static constexpr uint32 kGyroCalibrationSize     = 24;
            static constexpr uint32 kStickCalibrationAddress = 0x603D; ///< 왼 9 바이트, 오른 9 바이트
            static constexpr uint32 kStickCalibrationSize    = 18;

            static constexpr uint32 kMotorOffset          = 2;
            static constexpr uint32 kSubcommandOffset     = 10;
            static constexpr uint32 kAckOffset            = 13;
            static constexpr uint32 kReplyIDOffset        = 14;
            static constexpr uint32 kReplyDataOffset      = 15; ///< 플래시 읽기 답: 주소(4) · 길이(1) · 데이터
            static constexpr uint32 kReplyFlashDataOffset = 20;
            static constexpr uint32 kDeviceTypeOffset     = kReplyDataOffset + 2;
            static constexpr uint8  kDeviceJoyConLeft     = 1;
            static constexpr uint8  kDeviceJoyConRight    = 2;

            static constexpr uint32 kButtonOffset      = 3;
            static constexpr uint32 kLeftStickOffset   = 6;
            static constexpr uint32 kStickSize         = 3;
            static constexpr uint32 kMotionOffset      = 13;
            static constexpr uint32 kMotionSampleSize  = 12; ///< 가속도 셋 · 자이로 셋
            static constexpr uint32 kMotionGyroOffset  = 6;
            static constexpr uint32 kMotionSampleCount = 3;
            static constexpr uint32 kFullReportSize    = kMotionOffset + kMotionSampleSize * kMotionSampleCount;

            static constexpr uint32 kGyroOffsetAt      = 12;   ///< 보정 블록 안의 자이로 오프셋 자리
            static constexpr uint32 kGyroSensitivityAt = 18;   ///< 보정 블록 안의 자이로 배율 자리
            static constexpr uint8  kNibbleMask        = 0x0F; ///< 12 비트 값의 위 4 비트 · 순번 0 ~ 15
            static constexpr uint8  kAckBit            = 0x80;
            static constexpr uint8  kEnableArgument    = 0x01;
            static constexpr uint8  kArrMotorIdle[]    = { 0x00, 0x01, 0x40, 0x40 }; ///< 쉬는 진동 값(왼 · 오른 한 벌씩)
            static constexpr uint32 kMotorSize         = 4;

            static constexpr float32 kDefaultStickCenter = 2000.0f;
            static constexpr float32 kDefaultStickRange  = 1500.0f;
            static constexpr uint32  kUnsetStickValue    = 0xFFF;
            static constexpr float32 kGyroResolution     = 14247.0f; ///< hid-nintendo `JC_IMU_GYRO_RES_PER_DPS`
            static constexpr float32 kGyroPrecision      = 1000.0f;

            /** @brief 버튼 바이트 셋을 24 비트로 읽은 자리와 엔진 버튼입니다. 얼굴 버튼은 자리로 옮긴다(아래 B → `A`) — 다른 패드와 같은 손 위치다. */
            struct ButtonBit
            {
                uint32        _bit;
                GamepadButton _button;
            };

            static constexpr ButtonBit kArrButtonBit[] = {
                { 0,             GamepadButton::X}, // Y(왼쪽)
                { 1,             GamepadButton::Y}, // X(위)
                { 2,             GamepadButton::A}, // B(아래)
                { 3,             GamepadButton::B}, // A(오른쪽)
                { 6, GamepadButton::RightShoulder},
                { 8,          GamepadButton::Back}, // -
                { 9,         GamepadButton::Start}, // +
                {10,    GamepadButton::RightThumb},
                {11,     GamepadButton::LeftThumb},
                {16,      GamepadButton::DPadDown},
                {17,        GamepadButton::DPadUp},
                {18,     GamepadButton::DPadRight},
                {19,      GamepadButton::DPadLeft},
                {22,  GamepadButton::LeftShoulder},
            };
            static constexpr uint32 kRightTriggerBit = 7;  ///< ZR 은 디지털이다
            static constexpr uint32 kLeftTriggerBit  = 23; ///< ZL

            /** @brief 가로로 쥔 왼쪽 Joy-Con. 방향 버튼이 얼굴 버튼이 되고 SL · SR 이 어깨 버튼이다(SDL `HandleMiniControllerStateL`). */
            static constexpr ButtonBit kArrLeftSidewaysBit[] = {
                { 8,         GamepadButton::Start}, // -
                {11,     GamepadButton::LeftThumb},
                {16,             GamepadButton::B}, // 아래 방향
                {17,             GamepadButton::X}, // 위 방향
                {18,             GamepadButton::Y}, // 오른 방향
                {19,             GamepadButton::A}, // 왼 방향
                {20, GamepadButton::RightShoulder}, // SR
                {21,  GamepadButton::LeftShoulder}, // SL
            };
            /** @brief 가로로 쥔 오른쪽 Joy-Con(SDL `HandleMiniControllerStateR`). */
            static constexpr ButtonBit kArrRightSidewaysBit[] = {
                { 0,             GamepadButton::Y}, // Y
                { 1,             GamepadButton::B}, // X
                { 2,             GamepadButton::X}, // B
                { 3,             GamepadButton::A}, // A
                { 4, GamepadButton::RightShoulder}, // SR
                { 5,  GamepadButton::LeftShoulder}, // SL
                { 9,         GamepadButton::Start}, // +
                {10,     GamepadButton::LeftThumb},
            };

            template <uint32 Count>
            static uint32 makeMask( const ButtonBit ( &arrButtonBit )[Count], uint32 bits )
            {
                uint32 mask = 0;
                for ( const ButtonBit& entry : arrButtonBit )
                {
                    if ( ( bits & ( 1u << entry._bit ) ) != 0 )
                        mask |= EnumUtil::bit<uint32>( entry._button );
                }
                return mask;
            }

            /** @brief 진폭 [0, 1] 의 부호 값(0 ~ 100)입니다. */
            static uint32 encodeAmplitude( float32 amplitude )
            {
                if ( amplitude <= 0.0f )
                    return 0;
                const float32 clamped = MathUtil::min( amplitude, 1.0f );
                float32       encoded = 0.0f;
                if ( clamped > kVibrationHighAmplitude )
                    encoded = MathUtil::log2( clamped * kVibrationHighGain ) * kVibrationHighScale;
                else if ( clamped > kVibrationLowAmplitude )
                    encoded = MathUtil::log2( clamped * kVibrationMidGain ) * kVibrationMidScale;
                else
                    encoded = MathUtil::log2( clamped * kVibrationLowGain ) * kVibrationLowScale;
                return static_cast<uint32>( MathUtil::max( MathUtil::roundToInt<int32>( encoded ), 1 ) );
            }

            static int32 readInt16( const uint8* pData )
            {
                return ByteReader{ pData, sizeof( int16 ) }.readInt16();
            }

            static float3 readInt16Vector( const uint8* pData )
            {
                return float3{ static_cast<float32>( readInt16( pData ) ), static_cast<float32>( readInt16( pData + 2 ) ), static_cast<float32>( readInt16( pData + 4 ) ) };
            }

            /** @brief 3 바이트에 든 12 비트 값 둘입니다. */
            static void unpackPair( const uint8* pData, uint32& outFirst, uint32& outSecond )
            {
                outFirst  = static_cast<uint32>( pData[0] ) | ( static_cast<uint32>( pData[1] & kNibbleMask ) << 8 );
                outSecond = static_cast<uint32>( pData[1] >> 4 ) | ( static_cast<uint32>( pData[2] ) << 4 );
            }
        };
    } // namespace

    float32 SwitchPadProtocol::StickAxis::normalize( uint32 raw ) const
    {
        const float32 offset = static_cast<float32>( raw ) - _center;
        return MathUtil::clamp( offset / ( offset >= 0.0f ? _above : _below ), -1.0f, 1.0f );
    }

    SwitchPadProtocol::SwitchPadProtocol()
        : _gyroOffset{}
        , _gyroScale{}
        , _arrStick{}
        , _waited{}
        , _sinceVibration{}
        , _vibrationLow{ 0.0f }
        , _vibrationHigh{ 0.0f }
        , _attempts{ 0 }
        , _step{ Step::Handshake }
        , _type{ SwitchPadType::Pro }
        , _packetNumber{ 0 }
        , _bSideways{ SW_FALSE }
        , _bVibrationDirty{ SW_FALSE }
    {
        reset();
    }

    optional<SwitchPadType> SwitchPadProtocol::findType( uint16 productID )
    {
        if ( productID == kProductID )
            return SwitchPadType::Pro;
        if ( productID == kJoyConLeftID )
            return SwitchPadType::JoyConLeft;
        if ( productID == kJoyConRightID )
            return SwitchPadType::JoyConRight;
        if ( productID == kChargingGripID )
            return SwitchPadType::ChargingGrip;
        return nullopt;
    }

    bool SwitchPadProtocol::canPair( SwitchPadType first, SwitchPadType second )
    {
        const bool bGrip = first == SwitchPadType::ChargingGrip || second == SwitchPadType::ChargingGrip;
        if ( bGrip )
            return first == second;
        const bool bBothJoyCon = first != SwitchPadType::Pro && second != SwitchPadType::Pro;
        return bBothJoyCon && first != second;
    }

    void SwitchPadProtocol::reset( SwitchPadType type )
    {
        using Internal      = SwitchPadProtocolInternal;
        _gyroOffset         = float3{};
        const float32 scale = Internal::kGyroPrecision / Internal::kGyroResolution;
        _gyroScale          = float3{ scale, scale, scale };
        for ( StickAxis& axis : _arrStick )
        {
            axis = StickAxis{ Internal::kDefaultStickCenter, Internal::kDefaultStickRange, Internal::kDefaultStickRange };
        }
        // 블루투스뿐인 Joy-Con 한 짝만 USB 핸드셰이크를 건너뛰고 가로로 읽는다. Pro 와 충전 그립은 USB 부터 묻는다
        const bool bBluetoothJoyCon = type == SwitchPadType::JoyConLeft || type == SwitchPadType::JoyConRight;
        _waited                     = Duration::zero();
        _attempts                   = 0;
        _type                       = type;
        _step                       = bBluetoothJoyCon ? Step::ReadGyroCalibration : Step::Handshake;
        _packetNumber               = 0;
        _bSideways                  = bBluetoothJoyCon ? SW_TRUE : SW_FALSE;
        _sinceVibration             = kVibrationRefresh;
        _vibrationLow               = 0.0f;
        _vibrationHigh              = 0.0f;
        _bVibrationDirty            = SW_FALSE;
    }

    bool SwitchPadProtocol::isOptionalStep( Step step )
    {
        const bool bUsbSpeed  = step == Step::HighSpeed || step == Step::HandshakeAgain;
        const bool bUserFlash = step == Step::ReadUserMotionCalibration || step == Step::ReadUserStickCalibration;
        return bUsbSpeed || bUserFlash;
    }

    void SwitchPadProtocol::advance()
    {
        _step = static_cast<Step>( static_cast<uint8>( _step ) + 1 );
        // 장치 정보는 좌우를 모르는 충전 그립만 읽는다
        if ( _step == Step::ReadDeviceInfo && _type != SwitchPadType::ChargingGrip )
            _step = Step::ReadGyroCalibration;
        _attempts = 0;
        _waited   = Duration::zero();
    }

    uint32 SwitchPadProtocol::takeCommand( float32 deltaSeconds, span<uint8> outBytes )
    {
        using Internal = SwitchPadProtocolInternal;
        if ( outBytes.size() < kMaxCommandSize || _step == Step::Failed )
            return 0;
        if ( _step == Step::Ready )
            return takeVibration( deltaSeconds, outBytes );

        if ( _attempts > 0 )
        {
            _waited += Duration::fromSeconds( deltaSeconds );
            if ( _waited < kReplyTimeout )
                return 0;
            _waited = Duration::zero();
        }
        if ( _attempts >= kMaxAttempts )
        {
            // USB 핸드셰이크에 답이 없으면 블루투스 패드다(hid-nintendo). 속도 올리기와 두 번째 핸드셰이크는 실패해도 된다(SDL `BTrySetupUSB`).
            // 충전 그립은 USB 뿐이라 답이 없으면 Joy-Con 이 빠진 칸이다(hid-nintendo "Failed charging grip handshake").
            if ( _step == Step::Handshake )
                _step = _type == SwitchPadType::ChargingGrip ? Step::Failed : Step::ReadGyroCalibration;
            // 사용자 보정은 없어도 되는 값이라 답이 없으면 공장 보정으로 넘어간다
            else if ( isOptionalStep( _step ) )
                _step = static_cast<Step>( static_cast<uint8>( _step ) + 1 );
            else
                _step = Step::Failed;
            _attempts = 0;
            if ( _step == Step::Failed )
                return 0;
        }
        ++_attempts;

        for ( uint32 index = 0; index < kMaxCommandSize; ++index )
        {
            outBytes[index] = 0;
        }

        uint8  subcommand = 0;
        uint32 address    = 0;
        uint32 readSize   = 0;
        uint8  argument   = 0;
        switch ( _step )
        {
            case Step::Handshake:
            case Step::HandshakeAgain:
            {
                outBytes[0] = Internal::kUsbCommandReportID;
                outBytes[1] = Internal::kUsbHandshake;
                return 2;
            }
            case Step::HighSpeed:
            {
                outBytes[0] = Internal::kUsbCommandReportID;
                outBytes[1] = Internal::kUsbHighSpeed;
                return 2;
            }
            case Step::NoTimeout:
            {
                outBytes[0] = Internal::kUsbCommandReportID;
                outBytes[1] = Internal::kUsbNoTimeout;
                advance(); // 답이 없는 명령이다
                return 2;
            }
            case Step::ReadDeviceInfo:
            {
                subcommand = Internal::kSubcommandDeviceInfo;
                break;
            }
            case Step::ReadGyroCalibration:
            {
                subcommand = Internal::kSubcommandReadFlash;
                address    = Internal::kGyroCalibrationAddress;
                readSize   = Internal::kGyroCalibrationSize;
                break;
            }
            case Step::ReadStickCalibration:
            {
                subcommand = Internal::kSubcommandReadFlash;
                address    = Internal::kStickCalibrationAddress;
                readSize   = Internal::kStickCalibrationSize;
                break;
            }
            case Step::ReadUserMotionCalibration:
            {
                subcommand = Internal::kSubcommandReadFlash;
                address    = Internal::kUserMotionAddress;
                readSize   = Internal::kUserMotionSize;
                break;
            }
            case Step::ReadUserStickCalibration:
            {
                subcommand = Internal::kSubcommandReadFlash;
                address    = Internal::kUserStickAddress;
                readSize   = Internal::kUserStickSize;
                break;
            }
            case Step::EnableMotion:
            {
                subcommand = Internal::kSubcommandEnableMotion;
                argument   = Internal::kEnableArgument;
                break;
            }
            case Step::EnableVibration:
            {
                subcommand = Internal::kSubcommandEnableVibration;
                argument   = Internal::kEnableArgument;
                break;
            }
            case Step::SetReportMode:
            {
                subcommand = Internal::kSubcommandMode;
                argument   = Internal::kFullReportID;
                break;
            }
            case Step::Ready:
            case Step::Failed:
            {
                return 0;
            }
        }

        // 부명령 보고: ID, 순번, 진동 8 바이트(쉬는 값 00 01 40 40 두 벌), 부명령, 인자
        outBytes[0]   = Internal::kSubcommandReportID;
        outBytes[1]   = _packetNumber;
        _packetNumber = static_cast<uint8>( ( _packetNumber + 1 ) & Internal::kNibbleMask );
        for ( uint32 side = 0; side < 2; ++side )
        {
            uint8* pMotor = outBytes.data() + Internal::kMotorOffset + static_cast<size_t>( side ) * Internal::kMotorSize;
            for ( uint32 byteIndex = 0; byteIndex < Internal::kMotorSize; ++byteIndex )
            {
                pMotor[byteIndex] = Internal::kArrMotorIdle[byteIndex];
            }
        }
        outBytes[Internal::kSubcommandOffset] = subcommand;
        uint8* pArgument                      = outBytes.data() + Internal::kSubcommandOffset + 1;
        if ( readSize == 0 )
        {
            pArgument[0] = argument;
            return Internal::kSubcommandOffset + 2;
        }
        for ( uint32 byteIndex = 0; byteIndex < 4; ++byteIndex )
        {
            pArgument[byteIndex] = static_cast<uint8>( ( address >> ( byteIndex * 8 ) ) & 0xFF );
        }
        pArgument[4] = static_cast<uint8>( readSize );
        return Internal::kSubcommandOffset + 6;
    }

    void SwitchPadProtocol::setVibration( float32 low, float32 high )
    {
        const bool bChanged = low != _vibrationLow || high != _vibrationHigh;
        _vibrationLow       = low;
        _vibrationHigh      = high;
        _bVibrationDirty    = bChanged || _bVibrationDirty == SW_TRUE ? SW_TRUE : SW_FALSE;
    }

    void SwitchPadProtocol::encodeVibration( float32 low, float32 high, uint8* pOutFour )
    {
        using Internal           = SwitchPadProtocolInternal;
        const uint32 highEncoded = Internal::encodeAmplitude( high ) * 2; // 0 ~ 0xC8
        const uint32 lowEncoded  = Internal::encodeAmplitude( low );      // 0 ~ 100
        const bool   bIdle       = highEncoded == 0 && lowEncoded == 0;
        if ( bIdle )
        {
            for ( uint32 index = 0; index < Internal::kMotorSize; ++index )
            {
                pOutFour[index] = Internal::kArrMotorIdle[index];
            }
            return;
        }
        // 저주파 진폭은 기준값 + 반값이고 홀수면 주파수 바이트의 최상위 비트에 싣는다
        pOutFour[0] = Internal::kHighFrequencyByte;
        pOutFour[1] = static_cast<uint8>( highEncoded );
        pOutFour[2] = static_cast<uint8>( Internal::kLowFrequencyByte | ( ( lowEncoded & 1u ) != 0 ? Internal::kLowAmplitudeOddBit : 0 ) );
        pOutFour[3] = static_cast<uint8>( Internal::kLowAmplitudeBase + lowEncoded / 2 );
    }

    uint32 SwitchPadProtocol::takeVibration( float32 deltaSeconds, span<uint8> outBytes )
    {
        using Internal = SwitchPadProtocolInternal;
        _sinceVibration += Duration::fromSeconds( deltaSeconds );
        const bool bActive  = _vibrationLow > 0.0f || _vibrationHigh > 0.0f;
        const bool bChanged = _bVibrationDirty == SW_TRUE && _sinceVibration >= kVibrationInterval;
        const bool bRefresh = bActive && _sinceVibration >= kVibrationRefresh;
        if ( bChanged == false && bRefresh == false )
            return 0;
        _sinceVibration  = Duration::zero();
        _bVibrationDirty = SW_FALSE;

        outBytes[0]   = Internal::kVibrationReportID;
        outBytes[1]   = _packetNumber;
        _packetNumber = static_cast<uint8>( ( _packetNumber + 1 ) & Internal::kNibbleMask );
        encodeVibration( _vibrationLow, _vibrationHigh, outBytes.data() + Internal::kMotorOffset );
        encodeVibration( _vibrationLow, _vibrationHigh, outBytes.data() + Internal::kMotorOffset + Internal::kMotorSize );
        return Internal::kVibrationReportSize;
    }

    HidPadState SwitchPadProtocol::mergeJoyConStates( const HidPadState& left, const HidPadState& right )
    {
        HidPadState merged{};
        merged._buttonMask   = left._buttonMask | right._buttonMask;
        merged._leftStick    = left._leftStick;
        merged._rightStick   = right._rightStick;
        merged._leftTrigger  = left._leftTrigger;
        merged._rightTrigger = right._rightTrigger;
        merged._sensorGyro   = right._sensorGyro;
        return merged;
    }

    void SwitchPadProtocol::readGyroCalibration( const uint8* pData )
    {
        using Internal           = SwitchPadProtocolInternal;
        const float3 offset      = Internal::readInt16Vector( pData + Internal::kGyroOffsetAt );
        const float3 sensitivity = Internal::readInt16Vector( pData + Internal::kGyroSensitivityAt );
        const auto   scale       = []( float32 value, float32 zero )
        {
            const float32 range = value - zero;
            // 지운 플래시(0xFFFF)처럼 폭이 0 이하면 기본 배율을 쓴다
            return ( range > 0.0f ? value / range : 1.0f ) * Internal::kGyroPrecision / Internal::kGyroResolution;
        };
        _gyroOffset = offset;
        _gyroScale  = float3{ scale( sensitivity._x, offset._x ), scale( sensitivity._y, offset._y ), scale( sensitivity._z, offset._z ) };
    }

    void SwitchPadProtocol::readStick( uint32 stickIndex, const uint8* pData )
    {
        using Internal = SwitchPadProtocolInternal;
        uint32 arrValue[6]{};
        for ( size_t pairIndex = 0; pairIndex < 3; ++pairIndex )
        {
            Internal::unpackPair( pData + pairIndex * 3, arrValue[pairIndex * 2], arrValue[pairIndex * 2 + 1] );
        }
        // 왼쪽은 (위 폭, 중심, 아래 폭), 오른쪽은 (중심, 아래 폭, 위 폭) 순서이고 각각 X · Y 다
        const uint32 centerAt = stickIndex == 0 ? 2 : 0;
        const uint32 aboveAt  = stickIndex == 0 ? 0 : 4;
        const uint32 belowAt  = stickIndex == 0 ? 4 : 2;
        for ( uint32 axisIndex = 0; axisIndex < 2; ++axisIndex )
        {
            const uint32 center      = arrValue[centerAt + axisIndex];
            const uint32 above       = arrValue[aboveAt + axisIndex];
            const uint32 below       = arrValue[belowAt + axisIndex];
            const bool   bEmptyWidth = above == 0 || below == 0;
            if ( center == Internal::kUnsetStickValue || bEmptyWidth )
                continue;
            _arrStick[stickIndex * 2 + axisIndex] = StickAxis{ static_cast<float32>( center ), static_cast<float32>( above ), static_cast<float32>( below ) };
        }
    }

    void SwitchPadProtocol::readUserStickCalibration( const uint8* pData )
    {
        using Internal = SwitchPadProtocolInternal;
        for ( uint32 stickIndex = 0; stickIndex < 2; ++stickIndex )
        {
            const uint8* pBlock = pData + static_cast<size_t>( stickIndex ) * Internal::kUserStickBlockSize;
            if ( pBlock[0] == Internal::kArrUserMagic[0] && pBlock[1] == Internal::kArrUserMagic[1] )
                readStick( stickIndex, pBlock + Internal::kMagicSize );
        }
    }

    void SwitchPadProtocol::parseReply( span<const uint8> report )
    {
        using Internal = SwitchPadProtocolInternal;
        if ( report[0] == Internal::kUsbReplyReportID )
        {
            const bool bHandshake = ( _step == Step::Handshake || _step == Step::HandshakeAgain ) && report.size() > 1 && report[1] == Internal::kUsbHandshake;
            const bool bHighSpeed = _step == Step::HighSpeed && report.size() > 1 && report[1] == Internal::kUsbHighSpeed;
            if ( bHandshake || bHighSpeed )
                advance();
            return;
        }
        const bool bSubcommandReply = report[0] == Internal::kSubcommandReplyID && report.size() > Internal::kReplyIDOffset;
        if ( bSubcommandReply == false || ( report[Internal::kAckOffset] & Internal::kAckBit ) == 0 )
            return;

        const uint8 subcommand = report[Internal::kReplyIDOffset];
        uint32      address    = 0;
        uint32      size       = 0;
        switch ( _step )
        {
            case Step::ReadDeviceInfo:
            {
                if ( subcommand != Internal::kSubcommandDeviceInfo || report.size() <= Internal::kDeviceTypeOffset )
                    return;
                const uint8 deviceType = report[Internal::kDeviceTypeOffset];
                const bool  bJoyCon    = deviceType == Internal::kDeviceJoyConLeft || deviceType == Internal::kDeviceJoyConRight;
                if ( bJoyCon == false )
                {
                    _step = Step::Failed; // 그립에 꽂히는 것은 Joy-Con 뿐이다
                    return;
                }
                _type = deviceType == Internal::kDeviceJoyConLeft ? SwitchPadType::JoyConLeft : SwitchPadType::JoyConRight;
                advance();
                return;
            }
            case Step::ReadGyroCalibration:
            {
                address = Internal::kGyroCalibrationAddress;
                size    = Internal::kGyroCalibrationSize;
                break;
            }
            case Step::ReadStickCalibration:
            {
                address = Internal::kStickCalibrationAddress;
                size    = Internal::kStickCalibrationSize;
                break;
            }
            case Step::ReadUserMotionCalibration:
            {
                address = Internal::kUserMotionAddress;
                size    = Internal::kUserMotionSize;
                break;
            }
            case Step::ReadUserStickCalibration:
            {
                address = Internal::kUserStickAddress;
                size    = Internal::kUserStickSize;
                break;
            }
            case Step::EnableMotion:
            {
                if ( subcommand == Internal::kSubcommandEnableMotion )
                    advance();
                return;
            }
            case Step::EnableVibration:
            {
                if ( subcommand == Internal::kSubcommandEnableVibration )
                    advance();
                return;
            }
            case Step::SetReportMode:
            {
                if ( subcommand == Internal::kSubcommandMode )
                    advance();
                return;
            }
            case Step::Handshake:
            case Step::HighSpeed:
            case Step::HandshakeAgain:
            case Step::NoTimeout:
            case Step::Ready:
            case Step::Failed:
            {
                return;
            }
        }

        if ( subcommand != Internal::kSubcommandReadFlash || report.size() < Internal::kReplyFlashDataOffset + size )
            return;
        const uint8* pAddress = report.data() + Internal::kReplyDataOffset;
        const uint32 replied  = ByteReader{ pAddress, sizeof( uint32 ) }.readUint32();
        if ( replied != address )
            return;

        const uint8* pData = report.data() + Internal::kReplyFlashDataOffset;
        if ( _step == Step::ReadGyroCalibration )
        {
            readGyroCalibration( pData );
        }
        else if ( _step == Step::ReadStickCalibration )
        {
            readStick( 0, pData );
            readStick( 1, pData + Internal::kStickBlockSize );
        }
        else if ( _step == Step::ReadUserStickCalibration )
        {
            readUserStickCalibration( pData );
        }
        else if ( pData[0] == Internal::kArrUserMagic[0] && pData[1] == Internal::kArrUserMagic[1] )
        {
            readGyroCalibration( pData + Internal::kMagicSize );
        }
        advance();
    }

    bool SwitchPadProtocol::parseInput( span<const uint8> report, HidPadState& outState )
    {
        using Internal = SwitchPadProtocolInternal;
        if ( report.empty() )
            return false;
        if ( report[0] != Internal::kFullReportID )
        {
            parseReply( report );
            return false;
        }
        if ( isReady() == false || report.size() < Internal::kFullReportSize )
            return false;

        const uint8* pButtons = report.data() + Internal::kButtonOffset;
        const uint32 bits     = static_cast<uint32>( pButtons[0] ) | ( static_cast<uint32>( pButtons[1] ) << 8 ) | ( static_cast<uint32>( pButtons[2] ) << 16 );

        float32 arrAxis[4];
        for ( size_t stickIndex = 0; stickIndex < 2; ++stickIndex )
        {
            uint32 rawX = 0;
            uint32 rawY = 0;
            Internal::unpackPair( report.data() + Internal::kLeftStickOffset + stickIndex * Internal::kStickSize, rawX, rawY );
            arrAxis[stickIndex * 2]     = _arrStick[stickIndex * 2].normalize( rawX );
            arrAxis[stickIndex * 2 + 1] = _arrStick[stickIndex * 2 + 1].normalize( rawY ); // 원시 Y 는 위가 +
        }

        const bool bLeft = _type == SwitchPadType::JoyConLeft;
        if ( _bSideways == SW_TRUE )
        {
            // 한 짝을 가로로 쥐면 제 스틱 하나가 왼 스틱이 된다. 왼쪽은 반시계, 오른쪽은 시계 방향으로 90 도 돌아 있다
            outState._buttonMask   = bLeft ? Internal::makeMask( Internal::kArrLeftSidewaysBit, bits ) : Internal::makeMask( Internal::kArrRightSidewaysBit, bits );
            outState._leftTrigger  = 0.0f;
            outState._rightTrigger = 0.0f;
            outState._leftStick    = bLeft ? float2{ -arrAxis[1], arrAxis[0] } : float2{ arrAxis[3], -arrAxis[2] };
            outState._rightStick   = float2{};
        }
        else
        {
            outState._buttonMask   = Internal::makeMask( Internal::kArrButtonBit, bits );
            outState._leftTrigger  = ( bits & ( 1u << Internal::kLeftTriggerBit ) ) != 0 ? 1.0f : 0.0f;
            outState._rightTrigger = ( bits & ( 1u << Internal::kRightTriggerBit ) ) != 0 ? 1.0f : 0.0f;
            outState._leftStick    = float2{ arrAxis[0], arrAxis[1] };
            outState._rightStick   = float2{ arrAxis[2], arrAxis[3] };
        }

        // 보고 하나에 5 ms 간격 표본 셋이 든다 — 평균을 낸다
        float3 sum{};
        for ( uint32 sampleIndex = 0; sampleIndex < Internal::kMotionSampleCount; ++sampleIndex )
        {
            const float3 raw = Internal::readInt16Vector( report.data() + Internal::kMotionOffset + static_cast<size_t>( sampleIndex ) * Internal::kMotionSampleSize + Internal::kMotionGyroOffset );
            sum._x += ( raw._x - _gyroOffset._x ) * _gyroScale._x;
            sum._y += ( raw._y - _gyroOffset._y ) * _gyroScale._y;
            sum._z += ( raw._z - _gyroOffset._z ) * _gyroScale._z;
        }
        const float32 inverse = 1.0f / static_cast<float32>( Internal::kMotionSampleCount );
        float3        rate    = toSensorGyro( float3{ sum._x * inverse, sum._y * inverse, sum._z * inverse } );
        if ( _type == SwitchPadType::JoyConRight )
            rate = float3{ -rate._x, -rate._y, rate._z }; // 오른쪽 Joy-Con 은 IMU 가 반대로 달려 있다
        if ( _bSideways == SW_TRUE )
            rate = bLeft ? float3{ rate._z, rate._y, -rate._x } : float3{ -rate._z, rate._y, rate._x };
        outState._sensorGyro = rate;
        return true;
    }
} // namespace sw

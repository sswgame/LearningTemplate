#include "pch.h"

#include "Engine/Platform/Input/Core/DualSenseCalibration.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"

namespace sw
{
    namespace
    {
        struct DualSenseCalibrationInternal
        {
            // 보정 보고 안의 자리(첫 바이트는 보고 ID). 축 순서는 피치 · 요 · 롤이고 값은 int16 LE 다
            static constexpr uint32 kAxisCount        = 3;
            static constexpr uint32 kValueBytes       = 2;
            static constexpr uint32 kBiasOffset       = 1; ///< 축마다 한 값
            static constexpr uint32 kPlusOffset       = 7; ///< 축마다 +, - 두 값
            static constexpr uint32 kMinusOffset      = 9;
            static constexpr uint32 kSpeedPlusOffset  = 19;
            static constexpr uint32 kSpeedMinusOffset = 21;

            // 입력 보고 안 구조체의 자리(보고 ID 뒤부터 센다. 블루투스는 순번 바이트가 하나 더 있다)
            static constexpr uint32 kUsbDataOffset       = 1;
            static constexpr uint32 kBluetoothDataOffset = 2;
            static constexpr uint32 kStickOffset         = 0; ///< 왼 X · Y, 오른 X · Y
            static constexpr uint32 kTriggerOffset       = 4; ///< L2, R2
            static constexpr uint32 kButtonOffset        = 7;
            static constexpr uint32 kGyroOffset          = 15; ///< 피치 · 요 · 롤
            static constexpr uint32 kHatBits             = 0x0F;

            static constexpr float32 kStickCenter = 127.5f;
            static constexpr float32 kByteMax     = 255.0f;

            /** @brief 버튼 바이트 셋 안의 자리와 엔진 버튼입니다. */
            struct ButtonBit
            {
                uint8         _byte;
                uint8         _bit;
                GamepadButton _button;
            };

            static constexpr ButtonBit kArrButtonBit[] = {
                {0, 0x10,             GamepadButton::X}, // 네모
                {0, 0x20,             GamepadButton::A}, // 엑스
                {0, 0x40,             GamepadButton::B}, // 동그라미
                {0, 0x80,             GamepadButton::Y}, // 세모
                {1, 0x01,  GamepadButton::LeftShoulder},
                {1, 0x02, GamepadButton::RightShoulder},
                {1, 0x10,          GamepadButton::Back}, // Create
                {1, 0x20,         GamepadButton::Start}, // Options
                {1, 0x40,     GamepadButton::LeftThumb},
                {1, 0x80,    GamepadButton::RightThumb},
            };

            static int32 readInt16( const uint8* pData )
            {
                return ByteReader{ pData, sizeof( int16 ) }.readInt16(); // 범위는 부르는 쪽이 보고 길이로 먼저 본다
            }

            static float32 toStick( uint8 value ) { return ( static_cast<float32>( value ) - kStickCenter ) / kStickCenter; }

            /** @brief 방향 패드는 4 비트 해트입니다(0 = 위, 시계 방향으로 7 까지, 8 = 놓음). */
            static uint32 makeHatMask( uint32 hat )
            {
                const uint32 up    = EnumUtil::bit<uint32>( GamepadButton::DPadUp );
                const uint32 right = EnumUtil::bit<uint32>( GamepadButton::DPadRight );
                const uint32 down  = EnumUtil::bit<uint32>( GamepadButton::DPadDown );
                const uint32 left  = EnumUtil::bit<uint32>( GamepadButton::DPadLeft );

                const uint32 arrMask[] = { up, up | right, right, down | right, down, down | left, left, up | left };
                return hat < SW_COUNT_OF( arrMask ) ? arrMask[hat] : 0u;
            }
        };
    } // namespace

    bool DualSenseCalibration::parse( span<const uint8> report, DualSenseCalibration& outCalibration )
    {
        using Internal = DualSenseCalibrationInternal;
        if ( report.size() < kReportSize || report[0] != kReportID )
            return false;
        const uint8* pData    = report.data();
        const int32  speedSum = Internal::readInt16( pData + Internal::kSpeedPlusOffset ) + Internal::readInt16( pData + Internal::kSpeedMinusOffset );
        float32      arrScale[Internal::kAxisCount];
        for ( uint32 axisIndex = 0; axisIndex < Internal::kAxisCount; ++axisIndex )
        {
            const uint32 pairOffset = axisIndex * Internal::kValueBytes * 2;
            const int32  bias       = Internal::readInt16( pData + Internal::kBiasOffset + axisIndex * Internal::kValueBytes );
            const int32  plus       = Internal::readInt16( pData + Internal::kPlusOffset + pairOffset );
            const int32  minus      = Internal::readInt16( pData + Internal::kMinusOffset + pairOffset );
            const int32  range      = MathUtil::abs( plus - bias ) + MathUtil::abs( minus - bias );
            if ( range == 0 || speedSum <= 0 )
                return false;
            arrScale[axisIndex] = static_cast<float32>( speedSum ) / static_cast<float32>( range );
        }
        outCalibration._gyroScale = float3{ arrScale[0], arrScale[1], arrScale[2] };
        return true;
    }

    bool DualSenseCalibration::parseInput( span<const uint8> report, bool bBluetooth, DualSenseState& outState ) const
    {
        using Internal          = DualSenseCalibrationInternal;
        const uint8  reportID   = bBluetooth ? kBluetoothReportID : kUsbReportID;
        const uint32 reportSize = bBluetooth ? kBluetoothReportSize : kUsbReportSize;
        if ( report.size() < reportSize || report[0] != reportID )
            return false;

        const uint8* pData   = report.data() + ( bBluetooth ? Internal::kBluetoothDataOffset : Internal::kUsbDataOffset );
        const uint8* pSticks = pData + Internal::kStickOffset;

        outState._leftStick    = float2{ Internal::toStick( pSticks[0] ), -Internal::toStick( pSticks[1] ) };
        outState._rightStick   = float2{ Internal::toStick( pSticks[2] ), -Internal::toStick( pSticks[3] ) };
        outState._leftTrigger  = static_cast<float32>( pData[Internal::kTriggerOffset] ) / Internal::kByteMax;
        outState._rightTrigger = static_cast<float32>( pData[Internal::kTriggerOffset + 1] ) / Internal::kByteMax;

        const uint8* pButtons = pData + Internal::kButtonOffset;
        uint32       mask     = Internal::makeHatMask( pButtons[0] & Internal::kHatBits );
        for ( const Internal::ButtonBit& entry : Internal::kArrButtonBit )
        {
            if ( ( pButtons[entry._byte] & entry._bit ) != 0 )
                mask |= EnumUtil::bit<uint32>( entry._button );
        }
        outState._buttonMask = mask;

        const uint8* pRate   = pData + Internal::kGyroOffset;
        outState._sensorGyro = float3{ static_cast<float32>( Internal::readInt16( pRate ) ) * _gyroScale._x,
                                       static_cast<float32>( Internal::readInt16( pRate + Internal::kValueBytes ) ) * _gyroScale._y,
                                       static_cast<float32>( Internal::readInt16( pRate + Internal::kValueBytes * 2 ) ) * _gyroScale._z };
        return true;
    }
} // namespace sw

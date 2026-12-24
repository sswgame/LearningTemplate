#include "pch.h"

#include "Engine/Platform/Input/Core/SonyPadProtocol.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"

namespace sw
{
    namespace
    {
        struct SonyPadProtocolInternal
        {
            // 보정 보고 안의 자리(첫 바이트는 보고 ID). 축 순서는 피치 · 요 · 롤이고 값은 int16 LE 다
            static constexpr uint32 kAxisCount        = 3;
            static constexpr uint32 kValueBytes       = 2;
            static constexpr uint32 kBiasOffset       = 1; ///< 축마다 한 값
            static constexpr uint32 kRangeOffset      = 7;
            static constexpr uint32 kSpeedPlusOffset  = 19;
            static constexpr uint32 kSpeedMinusOffset = 21;

            // 입력 보고 공통 구조체의 자리(보고 ID · 블루투스 앞머리 뒤부터 센다)
            static constexpr uint32 kStickOffset = 0; ///< 왼 X · Y, 오른 X · Y
            static constexpr uint32 kHatBits     = 0x0F;

            static constexpr uint8  kInputChecksumSeed     = 0xA1; ///< HIDP 입력 머리(DATA | INPUT)
            static constexpr uint32 kChecksumSize          = 4;
            static constexpr uint32 kDongleStatusOffset    = 31;
            static constexpr uint8  kDongleAbsentBit       = 0x04;
            static constexpr uint32 kDualShock4PresenceAt  = 1;    ///< DualShock 4 블루투스 0x11 의 둘째 바이트
            static constexpr uint8  kDualShock4HasStateBit = 0x80; ///< 이 비트가 없는 보고에는 패드 상태가 없다
            static constexpr uint32 kSerialOffset          = 1;
            static constexpr uint32 kSerialSize            = 6;

            static constexpr float32 kStickCenter = 127.5f;
            static constexpr float32 kByteMax     = 255.0f;

            static constexpr uint8 kCalibrationReportID              = 0x05;
            static constexpr uint8 kDualShock4UsbCalibrationReportID = 0x02;
            static constexpr uint8 kDualSenseBluetoothReportID       = 0x31;
            static constexpr uint8 kDualShock4BluetoothReportID      = 0x11;

            /** @brief 모델 · 연결 방식마다 다른 자리입니다. */
            struct Layout
            {
                uint32 _dataOffset; ///< 공통 구조체가 시작하는 바이트
                uint32 _triggerOffset;
                uint32 _buttonOffset;
                uint32 _gyroOffset;
            };

            static constexpr Layout kDualSenseUsbLayout{ 1u, 4u, 7u, 15u };
            static constexpr Layout kDualSenseBluetoothLayout{ 2u, 4u, 7u, 15u };
            static constexpr Layout kDualShock4UsbLayout{ 1u, 7u, 4u, 12u };
            static constexpr Layout kDualShock4BluetoothLayout{ 3u, 7u, 4u, 12u };

            static Layout getLayout( const SonyPadProtocol& pad )
            {
                if ( pad._model == SonyPadModel::DualSense )
                    return pad._bBluetooth ? kDualSenseBluetoothLayout : kDualSenseUsbLayout;
                return pad._bBluetooth ? kDualShock4BluetoothLayout : kDualShock4UsbLayout;
            }

            /** @brief 버튼 바이트 셋 안의 자리와 엔진 버튼입니다(DualShock 4 · DualSense 가 같다). */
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
                {1, 0x10,          GamepadButton::Back}, // Create · Share
                {1, 0x20,         GamepadButton::Start}, // Options
                {1, 0x40,     GamepadButton::LeftThumb},
                {1, 0x80,    GamepadButton::RightThumb},
            };

            static int32 readInt16( const uint8* pData )
            {
                return static_cast<int16>( static_cast<uint16>( pData[0] | ( pData[1] << 8 ) ) );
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

    optional<SonyPadModel> SonyPadProtocol::findModel( uint16 productID )
    {
        if ( productID == kDualSenseProductID || productID == kDualSenseEdgeProductID )
            return SonyPadModel::DualSense;
        const bool bDualShock4 = productID == kDualShock4ProductID || productID == kDualShock4V2ProductID || productID == kDualShock4DongleProductID;
        if ( bDualShock4 )
            return SonyPadModel::DualShock4;
        return nullopt;
    }

    uint8 SonyPadProtocol::getCalibrationReportID() const
    {
        // DualShock 4 는 USB 0x02, 블루투스 0x05. DualSense 는 둘 다 0x05.
        using Internal = SonyPadProtocolInternal;
        return _model == SonyPadModel::DualShock4 && _bBluetooth == false ? Internal::kDualShock4UsbCalibrationReportID : Internal::kCalibrationReportID;
    }

    uint32 SonyPadProtocol::getCalibrationReportSize() const
    {
        return _model == SonyPadModel::DualShock4 && _bBluetooth == false ? kDualShock4UsbCalibrationSize : kCalibrationSize;
    }

    uint8 SonyPadProtocol::getInputReportID() const
    {
        if ( _bBluetooth == false )
            return kUsbReportID;
        using Internal = SonyPadProtocolInternal;
        return _model == SonyPadModel::DualSense ? Internal::kDualSenseBluetoothReportID : Internal::kDualShock4BluetoothReportID;
    }

    bool SonyPadProtocol::parseCalibration( span<const uint8> report )
    {
        using Internal = SonyPadProtocolInternal;
        if ( report.size() < getCalibrationReportSize() || report[0] != getCalibrationReportID() )
            return false;
        const uint8* pData    = report.data();
        const int32  speedSum = Internal::readInt16( pData + Internal::kSpeedPlusOffset ) + Internal::readInt16( pData + Internal::kSpeedMinusOffset );
        // DualShock 4 블루투스 · 동글은 + 셋, - 셋 순서이고 나머지는 축마다 +, - 쌍이다
        const bool bGrouped = _model == SonyPadModel::DualShock4 && ( _bBluetooth || _bDongle );
        float32    arrScale[Internal::kAxisCount];
        for ( uint32 axisIndex = 0; axisIndex < Internal::kAxisCount; ++axisIndex )
        {
            const uint32 plusOffset  = Internal::kRangeOffset + axisIndex * Internal::kValueBytes * ( bGrouped ? 1 : 2 );
            const uint32 minusOffset = plusOffset + Internal::kValueBytes * ( bGrouped ? Internal::kAxisCount : 1 );
            const int32  bias        = Internal::readInt16( pData + Internal::kBiasOffset + axisIndex * Internal::kValueBytes );
            const int32  range       = MathUtil::abs( Internal::readInt16( pData + plusOffset ) - bias ) + MathUtil::abs( Internal::readInt16( pData + minusOffset ) - bias );
            if ( range == 0 || speedSum <= 0 )
                return false;
            arrScale[axisIndex] = static_cast<float32>( speedSum ) / static_cast<float32>( range );
        }
        _gyroScale = float3{ arrScale[0], arrScale[1], arrScale[2] };
        return true;
    }

    bool SonyPadProtocol::parseInput( span<const uint8> report, HidPadState& outState ) const
    {
        using Internal            = SonyPadProtocolInternal;
        const uint32 reportSize   = _bBluetooth ? kBluetoothReportSize : kUsbReportSize;
        const bool   bWrongReport = report.size() < reportSize || report[0] != getInputReportID();
        if ( bWrongReport || isPadAbsent( report ) )
            return false;
        if ( _bBluetooth )
        {
            const bool bNoState = _model == SonyPadModel::DualShock4 && ( report[Internal::kDualShock4PresenceAt] & Internal::kDualShock4HasStateBit ) == 0;
            // Windows 의 보고 버퍼는 더 길 수 있어 CRC 는 버퍼 끝이 아니라 78 바이트 보고의 끝에 있다
            const uint8* pTail  = report.data() + kBluetoothReportSize - Internal::kChecksumSize;
            const uint32 stored = static_cast<uint32>( pTail[0] ) | ( static_cast<uint32>( pTail[1] ) << 8 ) | ( static_cast<uint32>( pTail[2] ) << 16 ) |
                                  ( static_cast<uint32>( pTail[3] ) << 24 );
            if ( bNoState || stored != computeInputChecksum( report.data() ) )
                return false;
        }

        const Internal::Layout layout  = Internal::getLayout( *this );
        const uint8*           pData   = report.data() + layout._dataOffset;
        const uint8*           pSticks = pData + Internal::kStickOffset;

        outState._leftStick    = float2{ Internal::toStick( pSticks[0] ), -Internal::toStick( pSticks[1] ) };
        outState._rightStick   = float2{ Internal::toStick( pSticks[2] ), -Internal::toStick( pSticks[3] ) };
        outState._leftTrigger  = static_cast<float32>( pData[layout._triggerOffset] ) / Internal::kByteMax;
        outState._rightTrigger = static_cast<float32>( pData[layout._triggerOffset + 1] ) / Internal::kByteMax;

        const uint8* pButtons = pData + layout._buttonOffset;
        uint32       mask     = Internal::makeHatMask( pButtons[0] & Internal::kHatBits );
        for ( const Internal::ButtonBit& entry : Internal::kArrButtonBit )
        {
            if ( ( pButtons[entry._byte] & entry._bit ) != 0 )
                mask |= EnumUtil::bit<uint32>( entry._button );
        }
        outState._buttonMask = mask;

        const uint8* pRate   = pData + layout._gyroOffset;
        outState._sensorGyro = float3{ static_cast<float32>( Internal::readInt16( pRate ) ) * _gyroScale._x,
                                       static_cast<float32>( Internal::readInt16( pRate + Internal::kValueBytes ) ) * _gyroScale._y,
                                       static_cast<float32>( Internal::readInt16( pRate + Internal::kValueBytes * 2 ) ) * _gyroScale._z };
        return true;
    }

    bool SonyPadProtocol::isPadAbsent( span<const uint8> report ) const
    {
        using Internal = SonyPadProtocolInternal;
        return _bDongle && report.size() > Internal::kDongleStatusOffset && report[0] == kUsbReportID &&
               ( report[Internal::kDongleStatusOffset] & Internal::kDongleAbsentBit ) != 0;
    }

    bool SonyPadProtocol::hasPairedSerial( span<const uint8> report )
    {
        using Internal = SonyPadProtocolInternal;
        if ( report.size() < Internal::kSerialOffset + Internal::kSerialSize || report[0] != kPairingReportID )
            return false;
        for ( uint32 index = 0; index < Internal::kSerialSize; ++index )
        {
            if ( report[Internal::kSerialOffset + index] != 0 )
                return true;
        }
        return false;
    }

    uint32 SonyPadProtocol::computeInputChecksum( const uint8* pReport )
    {
        using Internal = SonyPadProtocolInternal;
        uint8 arrBytes[1 + kBluetoothReportSize - Internal::kChecksumSize];
        arrBytes[0] = Internal::kInputChecksumSeed;
        for ( uint32 index = 0; index < kBluetoothReportSize - Internal::kChecksumSize; ++index )
        {
            arrBytes[index + 1] = pReport[index];
        }
        return Hash::compute<HashAlgorithm::CRC32>( arrBytes, sizeof( arrBytes ) );
    }
} // namespace sw

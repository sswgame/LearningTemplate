#include "pch.h"

#include "Engine/Platform/Input/Core/SonyPadProtocol.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/HidPadState.h"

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
            static constexpr uint8 kDualSenseBluetoothReportID       = 0x31; ///< 입력 · 출력 보고가 같은 번호다
            static constexpr uint8 kDualShock4BluetoothReportID      = 0x11; ///< 입력 · 출력 보고가 같은 번호다

            // 출력 보고. 공통 구조체는 USB 가 보고 ID 바로 뒤, 블루투스가 앞머리 두 바이트 뒤에서 시작한다
            static constexpr uint8  kOutputChecksumSeed          = 0xA2; ///< HIDP 출력 머리(DATA | OUTPUT)
            static constexpr uint32 kUsbOutputOffset             = 1;
            static constexpr uint32 kBluetoothOutputOffset       = 3;
            static constexpr uint8  kDualSenseUsbOutputReportID  = 0x02;
            static constexpr uint32 kDualSenseUsbOutputSize      = 48;   ///< 보고 ID + 공통 구조체 47 바이트(HID 서술자의 출력 보고 길이)
            static constexpr uint8  kDualSenseOutputTag          = 0x10; ///< 블루투스 셋째 바이트. 없으면 패드가 보고를 버린다
            static constexpr uint8  kSequenceMask                = 0x0F; ///< 블루투스 둘째 바이트의 위 4 비트가 순번이다
            static constexpr uint8  kDualShock4UsbOutputReportID = 0x05;
            static constexpr uint32 kDualShock4UsbOutputSize     = 32;
            static constexpr uint8  kDualShock4HardwareControl   = 0xC0 | 0x04; ///< HID 데이터 있음 · CRC 있음 · 입력 보고 간격 4 ms(커널 기본값)

            // DualSense 공통 구조체 안의 자리와 깃발
            static constexpr uint32 kDualSenseFlag0At         = 0;
            static constexpr uint32 kDualSenseMotorRightAt    = 2;
            static constexpr uint32 kDualSenseMotorLeftAt     = 3;
            static constexpr uint32 kDualSenseRightTriggerAt  = 10;
            static constexpr uint32 kDualSenseLeftTriggerAt   = 21;
            static constexpr uint32 kDualSenseFlag2At         = 38;
            static constexpr uint8  kFlag0CompatibleVibration = 0x01; ///< 옛 진동 방식
            static constexpr uint8  kFlag0VibrationSelect     = 0x02; ///< 소리 햅틱 대신 모터 진동을 고른다
            static constexpr uint8  kFlag0RightTrigger        = 0x04;
            static constexpr uint8  kFlag0LeftTrigger         = 0x08;
            static constexpr uint8  kFlag2VibrationV2         = 0x04;

            // DualShock 4 공통 구조체. 모터 깃발만 켜면 라이트바는 그대로다
            static constexpr uint32 kDualShock4Flag0At      = 0;
            static constexpr uint32 kDualShock4MotorRightAt = 3;
            static constexpr uint32 kDualShock4MotorLeftAt  = 4;
            static constexpr uint8  kDualShock4MotorFlag    = 0x01;

            static constexpr uint32 kFeatureVersionOffset = 44;     ///< 기능 판(uint16 LE). 위 바이트가 주 판이다
            static constexpr uint32 kVibrationV2Version   = 0x0215; ///< 2.21

            // 방아쇠 효과 11 바이트: 종류, 켠 구역 비트(2), 구역마다 3 비트 세기(4), 빈 칸(2), 주파수, 빈 칸
            static constexpr uint8  kTriggerOff          = 0x05;
            static constexpr uint8  kTriggerFeedback     = 0x21;
            static constexpr uint8  kTriggerWeapon       = 0x25;
            static constexpr uint8  kTriggerVibration    = 0x26;
            static constexpr int32  kTriggerZoneMax      = 9; ///< 당김 구역 0 ~ 9
            static constexpr int32  kTriggerStrengthMax  = 8; ///< 세기 1 ~ 8(0 은 꺼짐)
            static constexpr uint32 kTriggerForceBits    = 3;
            static constexpr int32  kWeaponStartMin      = 2; ///< 걸림은 구역 2 ~ 7 에서 시작하고
            static constexpr int32  kWeaponStartMax      = 7;
            static constexpr int32  kWeaponEndMax        = 8; ///< 시작 다음 구역 ~ 8 에서 풀린다
            static constexpr uint32 kTriggerFrequencyAt  = 9;
            static constexpr int32  kTriggerFrequencyMax = 255;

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
                return ByteReader{ pData, sizeof( int16 ) }.readInt16();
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

            /** @brief [0, 1] 값을 0 ~ @p stepMax 의 눈금으로 옮깁니다. */
            static int32 toStep( float32 value, int32 stepMax )
            {
                return MathUtil::clamp( MathUtil::roundToInt<int32>( value * static_cast<float32>( stepMax ) ), 0, stepMax );
            }

            static uint8 toMotorByte( float32 strength )
            {
                return static_cast<uint8>( MathUtil::roundToInt<int32>( MathUtil::clamp( strength, 0.0f, 1.0f ) * kByteMax ) );
            }

            /** @brief 구역 @p startZone 부터 끝 구역까지를 켜고 구역마다 세기 @p strength (1 ~ 8)를 채웁니다. */
            static void writeTriggerZones( uint8 mode, int32 startZone, int32 strength, uint8* pOutEffect )
            {
                uint32 activeZones = 0;
                uint32 forceZones  = 0;
                for ( int32 zone = startZone; zone <= kTriggerZoneMax; ++zone )
                {
                    activeZones |= 1u << zone;
                    forceZones |= static_cast<uint32>( strength - 1 ) << ( static_cast<uint32>( zone ) * kTriggerForceBits );
                }
                pOutEffect[0] = mode;
                pOutEffect[1] = static_cast<uint8>( activeZones & 0xFF );
                pOutEffect[2] = static_cast<uint8>( activeZones >> 8 );
                for ( uint32 byteIndex = 0; byteIndex < sizeof( uint32 ); ++byteIndex )
                {
                    pOutEffect[3 + byteIndex] = static_cast<uint8>( ( forceZones >> ( byteIndex * 8 ) ) & 0xFF );
                }
            }

            static uint32 computeChecksum( uint8 seed, const uint8* pReport )
            {
                uint8 arrBytes[1 + SonyPadProtocol::kBluetoothReportSize - kChecksumSize];
                arrBytes[0] = seed;
                for ( uint32 index = 0; index < SonyPadProtocol::kBluetoothReportSize - kChecksumSize; ++index )
                {
                    arrBytes[index + 1] = pReport[index];
                }
                return Hash::compute<HashAlgorithm::CRC32>( arrBytes, sizeof( arrBytes ) );
            }

            /** @brief 진동 @p low · @p high 와 방아쇠 효과 둘(@p pArrTrigger, `GamepadTrigger` 순서)을 싣는 출력 보고를 씁니다. 버퍼가 작으면 0 입니다. */
            static uint32 writeOutputReport( SonyPadProtocol& pad, float32 low, float32 high, const GamepadTriggerEffect* pArrTrigger, span<uint8> outBytes )
            {
                const bool   bDualSense = pad._model == SonyPadModel::DualSense;
                const uint32 usbSize    = bDualSense ? kDualSenseUsbOutputSize : kDualShock4UsbOutputSize;
                const uint32 size       = pad._bBluetooth ? SonyPadProtocol::kBluetoothReportSize : usbSize;
                if ( outBytes.size() < size )
                    return 0;
                for ( uint32 index = 0; index < size; ++index )
                {
                    outBytes[index] = 0;
                }
                uint8* const pCommon = outBytes.data() + ( pad._bBluetooth ? kBluetoothOutputOffset : kUsbOutputOffset );
                if ( bDualSense )
                {
                    outBytes[0] = pad._bBluetooth ? kDualSenseBluetoothReportID : kDualSenseUsbOutputReportID;
                    if ( pad._bBluetooth )
                    {
                        outBytes[1]         = static_cast<uint8>( pad._outputSequence << 4 );
                        outBytes[2]         = kDualSenseOutputTag;
                        pad._outputSequence = static_cast<uint8>( ( pad._outputSequence + 1 ) & kSequenceMask );
                    }
                    const uint32 changeFlags        = kFlag0VibrationSelect | kFlag0RightTrigger | kFlag0LeftTrigger;
                    pCommon[kDualSenseFlag0At]      = static_cast<uint8>( changeFlags | ( pad._bVibrationV2 ? 0u : kFlag0CompatibleVibration ) );
                    pCommon[kDualSenseFlag2At]      = pad._bVibrationV2 ? kFlag2VibrationV2 : uint8{ 0 };
                    pCommon[kDualSenseMotorRightAt] = toMotorByte( high );
                    pCommon[kDualSenseMotorLeftAt]  = toMotorByte( low );
                    SonyPadProtocol::encodeTriggerEffect( pArrTrigger[static_cast<uint32>( GamepadTrigger::Right )], pCommon + kDualSenseRightTriggerAt );
                    SonyPadProtocol::encodeTriggerEffect( pArrTrigger[static_cast<uint32>( GamepadTrigger::Left )], pCommon + kDualSenseLeftTriggerAt );
                }
                else
                {
                    outBytes[0] = pad._bBluetooth ? kDualShock4BluetoothReportID : kDualShock4UsbOutputReportID;
                    if ( pad._bBluetooth )
                        outBytes[1] = kDualShock4HardwareControl;
                    pCommon[kDualShock4Flag0At]      = kDualShock4MotorFlag;
                    pCommon[kDualShock4MotorRightAt] = toMotorByte( high );
                    pCommon[kDualShock4MotorLeftAt]  = toMotorByte( low );
                }
                if ( pad._bBluetooth )
                {
                    const uint32 checksum = SonyPadProtocol::computeOutputChecksum( outBytes.data() );
                    uint8* const pTail    = outBytes.data() + size - kChecksumSize;
                    for ( uint32 byteIndex = 0; byteIndex < kChecksumSize; ++byteIndex )
                    {
                        pTail[byteIndex] = static_cast<uint8>( ( checksum >> ( byteIndex * 8 ) ) & 0xFF );
                    }
                }
                return size;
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
            const int32  bias        = Internal::readInt16( pData + Internal::kBiasOffset + static_cast<size_t>( axisIndex ) * Internal::kValueBytes );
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
            const uint32 stored = ByteReader{ pTail, Internal::kChecksumSize }.readUint32();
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
                                       static_cast<float32>( Internal::readInt16( pRate + static_cast<size_t>( Internal::kValueBytes ) * 2 ) ) * _gyroScale._z };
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
        return SonyPadProtocolInternal::computeChecksum( SonyPadProtocolInternal::kInputChecksumSeed, pReport );
    }

    uint32 SonyPadProtocol::computeOutputChecksum( const uint8* pReport )
    {
        return SonyPadProtocolInternal::computeChecksum( SonyPadProtocolInternal::kOutputChecksumSeed, pReport );
    }

    bool SonyPadProtocol::usesVibrationV2( uint16 productID, span<const uint8> versionReport )
    {
        using Internal = SonyPadProtocolInternal;
        if ( productID == kDualSenseEdgeProductID )
            return true;
        const bool bReport = versionReport.size() >= Internal::kFeatureVersionOffset + sizeof( uint16 ) && versionReport[0] == kVersionReportID;
        if ( productID != kDualSenseProductID || bReport == false )
            return false;
        const uint32 version = ByteReader{ versionReport.data() + Internal::kFeatureVersionOffset, sizeof( uint16 ) }.readUint16();
        return version >= Internal::kVibrationV2Version;
    }

    void SonyPadProtocol::encodeTriggerEffect( const GamepadTriggerEffect& effect, uint8* pOutEffect )
    {
        using Internal = SonyPadProtocolInternal;
        for ( uint32 index = 0; index < kTriggerEffectSize; ++index )
        {
            pOutEffect[index] = 0;
        }
        pOutEffect[0]        = Internal::kTriggerOff;
        const int32 strength = Internal::toStep( effect._strength, Internal::kTriggerStrengthMax );
        if ( strength == 0 )
            return;
        const int32 startZone = Internal::toStep( effect._start, Internal::kTriggerZoneMax );
        switch ( effect._mode )
        {
            case GamepadTriggerEffectMode::Off:
            {
                return;
            }
            case GamepadTriggerEffectMode::Feedback:
            {
                Internal::writeTriggerZones( Internal::kTriggerFeedback, startZone, strength, pOutEffect );
                return;
            }
            case GamepadTriggerEffectMode::Weapon:
            {
                const int32  weaponStart = MathUtil::clamp( startZone, Internal::kWeaponStartMin, Internal::kWeaponStartMax );
                const int32  weaponEnd   = MathUtil::clamp( Internal::toStep( effect._end, Internal::kTriggerZoneMax ), weaponStart + 1, Internal::kWeaponEndMax );
                const uint32 zoneBits    = ( 1u << weaponStart ) | ( 1u << weaponEnd );
                pOutEffect[0]            = Internal::kTriggerWeapon;
                pOutEffect[1]            = static_cast<uint8>( zoneBits & 0xFF );
                pOutEffect[2]            = static_cast<uint8>( zoneBits >> 8 );
                pOutEffect[3]            = static_cast<uint8>( strength - 1 );
                return;
            }
            case GamepadTriggerEffectMode::Vibration:
            {
                const int32 frequency = MathUtil::clamp( MathUtil::roundToInt<int32>( effect._frequency ), 0, Internal::kTriggerFrequencyMax );
                if ( frequency == 0 )
                    return;
                Internal::writeTriggerZones( Internal::kTriggerVibration, startZone, strength, pOutEffect );
                pOutEffect[Internal::kTriggerFrequencyAt] = static_cast<uint8>( frequency );
                return;
            }
        }
    }

    void SonyPadProtocol::setVibration( float32 low, float32 high )
    {
        const bool bChanged = low != _lowMotor || high != _highMotor;
        _lowMotor           = low;
        _highMotor          = high;
        _bOutputDirty       = _bOutputDirty || bChanged;
    }

    bool SonyPadProtocol::setTriggerEffect( GamepadTrigger trigger, const GamepadTriggerEffect& effect )
    {
        if ( supportsTriggerEffect() == false )
            return false;
        GamepadTriggerEffect& current = _arrTriggerEffect[static_cast<uint32>( trigger )];
        _bOutputDirty                 = _bOutputDirty || current != effect;
        current                       = effect;
        return true;
    }

    uint32 SonyPadProtocol::takeOutputReport( span<uint8> outBytes )
    {
        if ( _bOutputDirty == false )
            return 0;
        const uint32 size = SonyPadProtocolInternal::writeOutputReport( *this, _lowMotor, _highMotor, _arrTriggerEffect, outBytes );
        if ( size == 0 )
            return 0;
        _bOutputDirty = false;
        _bOutputSent  = true;
        return size;
    }

    uint32 SonyPadProtocol::takeResetReport( span<uint8> outBytes )
    {
        if ( _bOutputSent == false )
            return 0;
        _lowMotor  = 0.0f;
        _highMotor = 0.0f;
        for ( GamepadTriggerEffect& effect : _arrTriggerEffect )
        {
            effect = GamepadTriggerEffect{};
        }
        _bOutputDirty = false;
        _bOutputSent  = false;
        return SonyPadProtocolInternal::writeOutputReport( *this, _lowMotor, _highMotor, _arrTriggerEffect, outBytes );
    }
} // namespace sw

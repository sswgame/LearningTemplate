/**
 * @file DualSenseCalibration.h
 * @brief DualSense(PS5 패드)의 HID 모션 보정 feature report 와 입력 보고를 읽습니다. 장치 없이 돌아 단위 테스트가 본다.
 * @details 배치와 보정식의 출처는 Linux `hid-playstation`(https://github.com/torvalds/linux/blob/master/drivers/hid/hid-playstation.c)입니다. 코드는 옮기지 않고 배치만 따랐다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /** @brief 입력 보고 하나의 패드 상태입니다. 스틱은 [-1, 1](위가 +), 트리거는 [0, 1], 각속도는 센서 좌표의 도/초(`GamepadDevice::setSensorGyro`)입니다. */
    struct DualSenseState
    {
        float3  _sensorGyro{};
        float2  _leftStick{};
        float2  _rightStick{};
        float32 _leftTrigger{ 0.0f };
        float32 _rightTrigger{ 0.0f };
        uint32  _buttonMask{ 0 }; ///< `1 << GamepadButton` 비트
    };

    /**
     * @struct DualSenseCalibration
     * @brief 패드마다 다른 자이로 보정값입니다(feature report 0x05). 원시 값에 `_gyroScale` 을 곱하면 도/초입니다.
     */
    struct SW_API DualSenseCalibration
    {
        static constexpr uint16 kVendorID            = 0x054C;
        static constexpr uint16 kProductID           = 0x0CE6;
        static constexpr uint16 kEdgeID              = 0x0DF2; ///< DualSense Edge
        static constexpr uint8  kReportID            = 0x05;
        static constexpr uint32 kReportSize          = 41;
        static constexpr uint8  kUsbReportID         = 0x01;
        static constexpr uint32 kUsbReportSize       = 64;
        static constexpr uint8  kBluetoothReportID   = 0x31;
        static constexpr uint32 kBluetoothReportSize = 78;

        float3 _gyroScale{};

        /** @brief 보정 보고(@p report, 첫 바이트가 보고 ID)를 읽습니다. ID · 크기가 다르거나 범위가 0 이면 false 입니다. */
        [[nodiscard]] static bool parse( span<const uint8> report, DualSenseCalibration& outCalibration );

        /**
         * @brief 입력 보고 하나를 이 보정값으로 읽습니다.
         * @param bBluetooth 연결 방식입니다. 블루투스는 0x31 만 받습니다 — 보정 보고를 읽기 전의 짧은 0x01 은 Windows 가 길이를 채워 주므로 USB 보고로 읽으면 안 된다.
         * @return 보고 ID · 크기가 다르면 false 입니다.
         * shortcut: 블루투스 보고 끝의 CRC32 는 확인하지 않는다. 튀는 값이 보이면 확인을 붙인다.
         */
        [[nodiscard]] bool parseInput( span<const uint8> report, bool bBluetooth, DualSenseState& outState ) const;
    };
} // namespace sw

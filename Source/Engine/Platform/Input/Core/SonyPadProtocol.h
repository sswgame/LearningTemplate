/**
 * @file SonyPadProtocol.h
 * @brief DualSense(PS5) · DualShock 4(PS4)의 HID 모션 보정 feature report 와 입력 보고를 읽습니다. 장치 없이 돌아 단위 테스트가 본다.
 * @details 배치와 보정식의 출처는 Linux `hid-playstation`(https://github.com/torvalds/linux/blob/master/drivers/hid/hid-playstation.c)입니다. 코드는 옮기지 않고 배치만 따랐다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"

#include "Engine/Platform/Input/Core/HidPadState.h"

namespace sw
{
    /** @brief 패드 모델입니다. 모델마다 보고 배치가 다릅니다. */
    enum class SonyPadModel : uint8
    {
        DualSense = 0,
        DualShock4,
    };

    /**
     * @struct SonyPadProtocol
     * @brief 패드 하나의 보고 해석기입니다. 연결 방식(USB · 블루투스)과 패드마다 다른 자이로 보정값을 듭니다.
     */
    struct SW_API SonyPadProtocol
    {
        static constexpr uint16 kVendorID                     = 0x054C;
        static constexpr uint16 kDualSenseProductID           = 0x0CE6;
        static constexpr uint16 kDualSenseEdgeProductID       = 0x0DF2;
        static constexpr uint16 kDualShock4ProductID          = 0x05C4;
        static constexpr uint16 kDualShock4V2ProductID        = 0x09CC;
        static constexpr uint32 kUsbReportSize                = 64;
        static constexpr uint32 kBluetoothReportSize          = 78;
        static constexpr uint32 kDualShock4UsbCalibrationSize = 37;
        static constexpr uint32 kCalibrationSize              = 41; ///< DualSense(USB · BT)와 DualShock 4 BT
        static constexpr uint8  kUsbReportID                  = 0x01;

        /** @brief 제품 번호의 모델입니다. 모르는 번호는 없음입니다(USB 무선 동글 0x0BA0 은 넣지 않았다). */
        [[nodiscard]] static optional<SonyPadModel> findModel( uint16 productID );

        SonyPadModel _model{ SonyPadModel::DualSense };
        bool         _bBluetooth{ false };
        float3       _gyroScale{};

        uint8  getCalibrationReportID() const;
        uint32 getCalibrationReportSize() const;
        uint8  getInputReportID() const;

        /** @brief 보정 보고(@p report, 첫 바이트가 보고 ID)를 읽습니다. ID · 크기가 다르거나 범위가 0 이면 false 입니다. */
        [[nodiscard]] bool parseCalibration( span<const uint8> report );

        /**
         * @brief 입력 보고 하나를 읽습니다. 블루투스는 전체 보고(DualSense 0x31, DualShock 4 0x11)만 받습니다 —
         *        보정 보고를 읽기 전의 짧은 0x01 은 Windows 가 길이를 채워 주므로 USB 보고로 읽으면 안 된다.
         * @return 보고 ID · 크기가 다르면 false 입니다.
         * shortcut: 블루투스 보고 끝의 CRC32 는 확인하지 않는다. 튀는 값이 보이면 확인을 붙인다.
         */
        [[nodiscard]] bool parseInput( span<const uint8> report, HidPadState& outState ) const;
    };
} // namespace sw

/**
 * @file SonyPadProtocol.h
 * @brief DualSense(PS5) · DualShock 4(PS4)의 HID 모션 보정 feature report 와 입력 보고를 읽습니다. 장치 없이 돌아 단위 테스트가 본다.
 * @details 배치와 보정식의 출처는 Linux `hid-playstation`(https://github.com/torvalds/linux/blob/master/drivers/hid/hid-playstation.c)입니다. 코드는 옮기지 않고 배치만 따랐다.
 *          블루투스 CRC32 · USB 무선 동글의 배치는 SDL 3.2.0(zlib) `SDL_hidapi_ps4.c` · `SDL_hidapi_ps5.c` 를 따랐습니다:
 *          https://github.com/libsdl-org/SDL/blob/release-3.2.0/src/joystick/hidapi/SDL_hidapi_ps4.c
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
        static constexpr uint16 kDualShock4DongleProductID    = 0x0BA0; ///< USB 무선 동글. 패드가 없어도 열거된다
        static constexpr uint32 kUsbReportSize                = 64;
        static constexpr uint32 kBluetoothReportSize          = 78;
        static constexpr uint32 kDualShock4UsbCalibrationSize = 37;
        static constexpr uint32 kCalibrationSize              = 41; ///< DualSense(USB · BT)와 DualShock 4 BT
        static constexpr uint8  kUsbReportID                  = 0x01;

        static constexpr uint8 kPairingReportID = 0x12; ///< 동글에 붙은 패드의 일련번호 feature report

        /** @brief 제품 번호의 모델입니다. 동글은 DualShock 4 이고 모르는 번호는 없음입니다. */
        [[nodiscard]] static optional<SonyPadModel> findModel( uint16 productID );

        SonyPadModel _model{ SonyPadModel::DualSense };
        bool         _bBluetooth{ false };
        bool         _bDongle{ false }; ///< DualShock 4 USB 무선 동글. 배치는 USB 이고 보정 값 순서는 블루투스와 같다
        float3       _gyroScale{};

        uint8  getCalibrationReportID() const;
        uint32 getCalibrationReportSize() const;
        uint8  getInputReportID() const;

        /** @brief 보정 보고(@p report, 첫 바이트가 보고 ID)를 읽습니다. ID · 크기가 다르거나 범위가 0 이면 false 입니다. */
        [[nodiscard]] bool parseCalibration( span<const uint8> report );

        /**
         * @brief 입력 보고 하나를 읽습니다. 블루투스는 전체 보고(DualSense 0x31, DualShock 4 0x11)만 받습니다 —
         *        보정 보고를 읽기 전의 짧은 0x01 은 Windows 가 길이를 채워 주므로 USB 보고로 읽으면 안 된다.
         * @return 보고 ID · 크기가 다르거나, 블루투스 CRC32 가 틀리거나, 패드가 없는 동글의 보고면 false 입니다.
         */
        [[nodiscard]] bool parseInput( span<const uint8> report, HidPadState& outState ) const;

        /** @brief 동글의 입력 보고가 패드 없음을 알립니다(31 번째 바이트의 비트 2). 동글이 아니면 늘 false 입니다. */
        bool isPadAbsent( span<const uint8> report ) const;

        /** @brief `kPairingReportID` 보고에 붙은 패드의 일련번호가 있습니다(여섯 바이트 중 0 아닌 것). 빈 동글은 0 만 준다. */
        static bool hasPairedSerial( span<const uint8> report );

        /**
         * @brief 블루투스 입력 보고의 CRC32 입니다. HIDP 머리 바이트 0xA1 과 보고 앞 74 바이트를 잇고, 그 뒤 4 바이트(리틀 엔디언)와 견줍니다.
         * @details @p pReport 는 `kBluetoothReportSize` 바이트 이상입니다.
         */
        static uint32 computeInputChecksum( const uint8* pReport );
    };
} // namespace sw

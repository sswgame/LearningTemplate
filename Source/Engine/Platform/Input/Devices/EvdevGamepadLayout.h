/**
 * @file EvdevGamepadLayout.h
 * @brief Linux 입력 코드(joydev 버튼 · 축 맵의 `BTN_*` · `ABS_*`)를 엔진 버튼 · 축으로 옮기는 순수 표입니다. 장치 없이 돌아 단위 테스트가 본다.
 * @details 조이스틱 번호는 드라이버마다 달라(DualShock 4 는 L2 · R2 버튼이 끼고, Switch Pro 는 방아쇠 축이 없다) 번호가 아니라 코드로 옮긴다.
 *          얼굴 버튼 코드는 `hid-playstation` · `hid-nintendo` 가 자리(`BTN_NORTH` = 위)를 뜻하고, `xpad` 는 X 버튼을 `BTN_X`(= `BTN_NORTH`)로 낸다.
 *          출처: https://www.kernel.org/doc/html/latest/input/gamepad.html ,
 *          https://github.com/torvalds/linux/blob/master/drivers/hid/hid-nintendo.c (`procon_button_mappings`),
 *          https://github.com/torvalds/linux/blob/master/drivers/hid/hid-playstation.c
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"

#include "Engine/Platform/Input/Devices/GamepadDevice.h"

namespace sw
{
    /** @struct EvdevGamepadLayout @brief evdev 코드 표입니다. */
    struct SW_API EvdevGamepadLayout
    {
        static constexpr uint16 kSonyVendorID     = 0x054C;
        static constexpr uint16 kNintendoVendorID = 0x057E;

        /** @brief 버튼 코드의 엔진 버튼입니다. 없으면 비어 있습니다. @p vendorID 가 얼굴 버튼 코드의 뜻을 정합니다. */
        [[nodiscard]] static optional<GamepadButton> mapButton( uint16 code, uint16 vendorID );
        /** @brief 버튼 코드가 디지털 방아쇠(`BTN_TL2` · `BTN_TR2`)면 그 방아쇠 축입니다. 아날로그 방아쇠 축(`ABS_Z` · `ABS_RZ`)이 있는 패드는 부르는 쪽이 버립니다. */
        [[nodiscard]] static optional<GamepadDevice::Axis> mapTriggerButton( uint16 code );
        /** @brief 축 코드의 엔진 스틱 · 방아쇠 축입니다. 해트(`ABS_HAT0X/Y`)와 그 밖은 없음입니다. */
        [[nodiscard]] static optional<GamepadDevice::Axis> mapAxis( uint8 code );

        /**
         * @brief 커널 패드 드라이버의 자이로 축 순서를 센서 좌표(`GamepadDevice::setSensorGyro`)로 옮깁니다. Linux 의 evdev 모션 노드와 Android 의 패드 센서가 씁니다.
         * @details `hid-playstation` 은 센서 좌표 그대로이고 `hid-nintendo` 는 Switch 의 축 순서입니다.
         */
        static float3 toSensorGyro( const float3& kernelAxes, uint16 vendorID );

        static constexpr uint8 kHatX = 0x10; ///< `ABS_HAT0X`
        static constexpr uint8 kHatY = 0x11; ///< `ABS_HAT0Y`
    };
} // namespace sw

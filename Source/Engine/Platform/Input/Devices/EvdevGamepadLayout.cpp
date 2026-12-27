#include "pch.h"

#include "Engine/Platform/Input/Devices/EvdevGamepadLayout.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/SwitchPadProtocol.h"

namespace sw
{
    namespace
    {
        struct EvdevGamepadLayoutInternal
        {
            // linux/input-event-codes.h 의 값이다.
            static constexpr uint16 kButtonSouth         = 0x130; // BTN_SOUTH
            static constexpr uint16 kButtonEast          = 0x131; // BTN_EAST
            static constexpr uint16 kButtonNorth         = 0x133; // BTN_NORTH (xpad 의 BTN_X)
            static constexpr uint16 kButtonWest          = 0x134; // BTN_WEST (xpad 의 BTN_Y)
            static constexpr uint16 kButtonLeftShoulder  = 0x136; // BTN_TL
            static constexpr uint16 kButtonRightShoulder = 0x137; // BTN_TR
            static constexpr uint16 kButtonLeftTrigger   = 0x138; // BTN_TL2
            static constexpr uint16 kButtonRightTrigger  = 0x139; // BTN_TR2
            static constexpr uint16 kButtonSelect        = 0x13A; // BTN_SELECT
            static constexpr uint16 kButtonStart         = 0x13B; // BTN_START
            static constexpr uint16 kButtonLeftThumb     = 0x13D; // BTN_THUMBL
            static constexpr uint16 kButtonRightThumb    = 0x13E; // BTN_THUMBR
            static constexpr uint16 kButtonDPadUp        = 0x220; // BTN_DPAD_UP
            static constexpr uint16 kButtonDPadDown      = 0x221; // BTN_DPAD_DOWN
            static constexpr uint16 kButtonDPadLeft      = 0x222; // BTN_DPAD_LEFT
            static constexpr uint16 kButtonDPadRight     = 0x223; // BTN_DPAD_RIGHT

            static constexpr uint8 kAbsLeftX        = 0x00; // ABS_X
            static constexpr uint8 kAbsLeftY        = 0x01; // ABS_Y
            static constexpr uint8 kAbsLeftTrigger  = 0x02; // ABS_Z
            static constexpr uint8 kAbsRightX       = 0x03; // ABS_RX
            static constexpr uint8 kAbsRightY       = 0x04; // ABS_RY
            static constexpr uint8 kAbsRightTrigger = 0x05; // ABS_RZ
        };
    } // namespace

    float3 EvdevGamepadLayout::toSensorGyro( const float3& kernelAxes, uint16 vendorID )
    {
        return vendorID == kNintendoVendorID ? SwitchPadProtocol::toSensorGyro( kernelAxes ) : kernelAxes;
    }

    GamepadButton EvdevGamepadLayout::mapButton( uint16 code, uint16 vendorID )
    {
        using Internal              = EvdevGamepadLayoutInternal;
        const bool bPositionalFaces = vendorID == kSonyVendorID || vendorID == kNintendoVendorID;
        switch ( code )
        {
            case Internal::kButtonSouth:
                return GamepadButton::A;
            case Internal::kButtonEast:
                return GamepadButton::B;
            case Internal::kButtonNorth:
                return bPositionalFaces ? GamepadButton::Y : GamepadButton::X;
            case Internal::kButtonWest:
                return bPositionalFaces ? GamepadButton::X : GamepadButton::Y;
            case Internal::kButtonLeftShoulder:
                return GamepadButton::LeftShoulder;
            case Internal::kButtonRightShoulder:
                return GamepadButton::RightShoulder;
            case Internal::kButtonSelect:
                return GamepadButton::Back;
            case Internal::kButtonStart:
                return GamepadButton::Start;
            case Internal::kButtonLeftThumb:
                return GamepadButton::LeftThumb;
            case Internal::kButtonRightThumb:
                return GamepadButton::RightThumb;
            case Internal::kButtonDPadUp:
                return GamepadButton::DPadUp;
            case Internal::kButtonDPadDown:
                return GamepadButton::DPadDown;
            case Internal::kButtonDPadLeft:
                return GamepadButton::DPadLeft;
            case Internal::kButtonDPadRight:
                return GamepadButton::DPadRight;
            default:
                return GamepadButton::Count;
        }
    }

    optional<GamepadDevice::Axis> EvdevGamepadLayout::mapTriggerButton( uint16 code )
    {
        using Internal = EvdevGamepadLayoutInternal;
        if ( code == Internal::kButtonLeftTrigger )
            return GamepadDevice::Axis::LeftTrigger;
        if ( code == Internal::kButtonRightTrigger )
            return GamepadDevice::Axis::RightTrigger;
        return nullopt;
    }

    optional<GamepadDevice::Axis> EvdevGamepadLayout::mapAxis( uint8 code )
    {
        using Internal = EvdevGamepadLayoutInternal;
        using Axis     = GamepadDevice::Axis;
        switch ( code )
        {
            case Internal::kAbsLeftX:
                return Axis::LeftX;
            case Internal::kAbsLeftY:
                return Axis::LeftY;
            case Internal::kAbsLeftTrigger:
                return Axis::LeftTrigger;
            case Internal::kAbsRightX:
                return Axis::RightX;
            case Internal::kAbsRightY:
                return Axis::RightY;
            case Internal::kAbsRightTrigger:
                return Axis::RightTrigger;
            default:
                return nullopt;
        }
    }
} // namespace sw

#include "pch.h"

#include "Engine/Platform/Input/Device/EvdevGamepadLayout.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/SwitchPadProtocol.h"

namespace sw
{
    namespace
    {
        // linux/input-event-codes.h 의 값이다.
        constexpr uint16 kButtonSouth                    = 0x130; // BTN_SOUTH
        constexpr uint16 kButtonEast                     = 0x131; // BTN_EAST
        constexpr uint16 kButtonNorth                    = 0x133; // BTN_NORTH (xpad 의 BTN_X)
        constexpr uint16 kButtonWest                     = 0x134; // BTN_WEST (xpad 의 BTN_Y)
        constexpr uint16 kButtonLeftShoulder             = 0x136; // BTN_TL
        constexpr uint16 kButtonRightShoulder            = 0x137; // BTN_TR
        constexpr uint16 kButtonLeftTrigger              = 0x138; // BTN_TL2
        constexpr uint16 kButtonRightTrigger             = 0x139; // BTN_TR2
        constexpr uint16 kEvdevGamepadLayoutButtonSelect = 0x13A; // BTN_SELECT
        constexpr uint16 kEvdevGamepadLayoutButtonStart  = 0x13B; // BTN_START
        constexpr uint16 kButtonLeftThumb                = 0x13D; // BTN_THUMBL
        constexpr uint16 kButtonRightThumb               = 0x13E; // BTN_THUMBR
        constexpr uint16 kButtonDPadUp                   = 0x220; // BTN_DPAD_UP
        constexpr uint16 kButtonDPadDown                 = 0x221; // BTN_DPAD_DOWN
        constexpr uint16 kButtonDPadLeft                 = 0x222; // BTN_DPAD_LEFT
        constexpr uint16 kButtonDPadRight                = 0x223; // BTN_DPAD_RIGHT

        constexpr uint8 kAbsLeftX        = 0x00; // ABS_X
        constexpr uint8 kAbsLeftY        = 0x01; // ABS_Y
        constexpr uint8 kAbsLeftTrigger  = 0x02; // ABS_Z
        constexpr uint8 kAbsRightX       = 0x03; // ABS_RX
        constexpr uint8 kAbsRightY       = 0x04; // ABS_RY
        constexpr uint8 kAbsRightTrigger = 0x05; // ABS_RZ
    } // namespace

    float3 EvdevGamepadLayout::toSensorGyro( const float3& kernelAxes, uint16 vendorID )
    {
        return vendorID == kNintendoVendorID ? SwitchPadProtocol::toSensorGyro( kernelAxes ) : kernelAxes;
    }

    optional<GamepadButton> EvdevGamepadLayout::mapButton( uint16 code, uint16 vendorID )
    {
        const bool bPositionalFaces = vendorID == kSonyVendorID || vendorID == kNintendoVendorID;
        switch ( code )
        {
            case kButtonSouth:
                return GamepadButton::A;
            case kButtonEast:
                return GamepadButton::B;
            case kButtonNorth:
                return bPositionalFaces ? GamepadButton::Y : GamepadButton::X;
            case kButtonWest:
                return bPositionalFaces ? GamepadButton::X : GamepadButton::Y;
            case kButtonLeftShoulder:
                return GamepadButton::LeftShoulder;
            case kButtonRightShoulder:
                return GamepadButton::RightShoulder;
            case kEvdevGamepadLayoutButtonSelect:
                return GamepadButton::Back;
            case kEvdevGamepadLayoutButtonStart:
                return GamepadButton::Start;
            case kButtonLeftThumb:
                return GamepadButton::LeftThumb;
            case kButtonRightThumb:
                return GamepadButton::RightThumb;
            case kButtonDPadUp:
                return GamepadButton::DPadUp;
            case kButtonDPadDown:
                return GamepadButton::DPadDown;
            case kButtonDPadLeft:
                return GamepadButton::DPadLeft;
            case kButtonDPadRight:
                return GamepadButton::DPadRight;
            default:
                return nullopt;
        }
    }

    optional<GamepadDevice::Axis> EvdevGamepadLayout::mapTriggerButton( uint16 code )
    {
        if ( code == kButtonLeftTrigger )
            return GamepadDevice::Axis::LeftTrigger;
        if ( code == kButtonRightTrigger )
            return GamepadDevice::Axis::RightTrigger;
        return nullopt;
    }

    optional<GamepadDevice::Axis> EvdevGamepadLayout::mapAxis( uint8 code )
    {
        using Axis = GamepadDevice::Axis;
        switch ( code )
        {
            case kAbsLeftX:
                return Axis::LeftX;
            case kAbsLeftY:
                return Axis::LeftY;
            case kAbsLeftTrigger:
                return Axis::LeftTrigger;
            case kAbsRightX:
                return Axis::RightX;
            case kAbsRightY:
                return Axis::RightY;
            case kAbsRightTrigger:
                return Axis::RightTrigger;
            default:
                return nullopt;
        }
    }
} // namespace sw

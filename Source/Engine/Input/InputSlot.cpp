#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Engine/Input/Devices/MouseDevice.h"
#include "Engine/Input/IInputDevice.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct InputSlotInternal
        {
            static constexpr string_view kKeyPrefix     = "Key";
            static constexpr string_view kMousePrefix   = "Mouse";
            static constexpr string_view kGamepadPrefix = "Gamepad";
            static constexpr string_view kTouchPrefix   = "Touch";
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool InputSlot::tryParse( string_view text, InputSlot& outSlot )
    {
        const size_t dotPosition        = text.find( '.' );
        const bool   bMalformedSlotText = dotPosition == string_view::npos || dotPosition == 0 || dotPosition + 1 >= text.size();
        if ( bMalformedSlotText )
            return false;
        const string_view device = text.substr( 0, dotPosition );
        const string_view name   = text.substr( dotPosition + 1 );

        if ( StringUtil::equals( device, InputSlotInternal::kKeyPrefix ) )
        {
            const Key key = findKeyByName( name );
            if ( key == Key::Unknown )
                return false;
            outSlot = InputSlot::fromKey( key );
            return true;
        }
        if ( StringUtil::equals( device, InputSlotInternal::kMousePrefix ) )
        {
            const MouseButton button = findMouseButtonByName( name );
            if ( button == MouseButton::Count )
                return false;
            outSlot = InputSlot::fromMouseButton( button );
            return true;
        }
        if ( StringUtil::equals( device, InputSlotInternal::kTouchPrefix ) )
        {
            int32      pointerIndex = 0;
            const bool bParsed      = StringUtil::parseInt( name, pointerIndex );
            const bool bInRange     = 0 <= pointerIndex && pointerIndex < static_cast<int32>( TouchDevice::kMaxPointerCount );
            if ( bParsed == false || bInRange == false )
                return false;
            outSlot = InputSlot::fromTouch( static_cast<uint16>( pointerIndex ) );
            return true;
        }
        if ( StringUtil::startsWith( device, InputSlotInternal::kGamepadPrefix, TextCase::IgnoreCase ) )
        {
            int32             padIndex   = 0;
            const string_view padNumber  = device.substr( InputSlotInternal::kGamepadPrefix.size() );
            const bool        bHasNumber = padNumber.empty() == false;
            if ( bHasNumber && StringUtil::parseInt( padNumber, padIndex ) == false )
                return false;
            const bool bPadInRange = 0 <= padIndex && padIndex < static_cast<int32>( kMaxGamepadSlot );
            if ( bPadInRange == false )
                return false;
            const GamepadButton button = findGamepadButtonByName( name );
            if ( button == GamepadButton::Count )
                return false;
            outSlot = InputSlot::fromGamepadButton( button, static_cast<uint8>( padIndex ) );
            return true;
        }
        return false;
    }

    string InputSlot::toText( const InputSlot& slot )
    {
        switch ( slot._deviceKind )
        {
            case InputDeviceKind::Keyboard:
            {
                StringBuilder<constant::buffer::kMax64> builder;
                builder.appendFormat( "%#.%#", InputSlotInternal::kKeyPrefix, getEnumName( static_cast<Key>( slot._controlIndex ) ) );
                return string( builder.view() );
            }
            case InputDeviceKind::Mouse:
            {
                StringBuilder<constant::buffer::kMax64> builder;
                builder.appendFormat( "%#.%#", InputSlotInternal::kMousePrefix, getEnumName( static_cast<MouseButton>( slot._controlIndex ) ) );
                return string( builder.view() );
            }
            case InputDeviceKind::Gamepad:
            {
                StringBuilder<constant::buffer::kMax64> builder;
                builder.append( InputSlotInternal::kGamepadPrefix );
                if ( slot._deviceIndex != 0 )
                    builder.appendFormat( "%#", static_cast<uint32>( slot._deviceIndex ) );
                builder.appendFormat( ".%#", getEnumName( static_cast<GamepadButton>( slot._controlIndex ) ) );
                return string( builder.view() );
            }
            case InputDeviceKind::Touch:
            {
                StringBuilder<constant::buffer::kMax64> builder;
                builder.appendFormat( "%#.%#", InputSlotInternal::kTouchPrefix, static_cast<uint32>( slot._controlIndex ) );
                return string( builder.view() );
            }
            case InputDeviceKind::Custom:
            case InputDeviceKind::Count:
            {
                return {};
            }
        }
        return {};
    }
} // namespace sw

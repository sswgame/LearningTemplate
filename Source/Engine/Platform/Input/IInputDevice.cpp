#include "pch.h"

#include "Engine/Platform/Input/IInputDevice.h"

#include "Core/String/StringUtil.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/Devices/MouseDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"

#include "Foundation/Reflection/EnumNameCache.h"

/**
 * @file IInputDevice.cpp
 * @brief 입력 슬롯의 글 표기(`InputKey`), 로컬 사용자의 패드 짝짓기(`InputUserDevices`), UI 프롬프트 글리프 조회(`InputGlyphResolver`)를 구현합니다.
 *
 * findActionGlyph() 는 현재 활성 장치(키보드, Xbox, PlayStation, Switch)에 맞는 표기를 고릅니다.
 * style 을 직접 넘기는 오버로드는 실제 장치와 상관없이 특정 플랫폼 표기를 미리 볼 때 씁니다
 * (에디터의 Glyph Previewer 탭이 이것으로 플랫폼별 표기를 나란히 비교해 보여 줍니다).
 */

namespace sw
{
    namespace
    {
        struct IInputDeviceInternal
        {
            static constexpr string_view kKeyPrefix     = "Key";
            static constexpr string_view kMousePrefix   = "Mouse";
            static constexpr string_view kGamepadPrefix = "Gamepad";
            static constexpr string_view kTouchPrefix   = "Touch";

            static string slotToGlyph( const InputKey& slot, InputGlyphStyle device )
            {
                if ( slot._deviceKind == InputDeviceKind::Keyboard )
                {
                    const Key key = static_cast<Key>( slot._controlIndex );
                    if ( key != Key::Unknown )
                        return getEnumName( key );
                }
                else if ( slot._deviceKind == InputDeviceKind::Mouse )
                {
                    const MouseButton btn = static_cast<MouseButton>( slot._controlIndex );
                    if ( btn != MouseButton::Count )
                        return getEnumName( btn );
                }
                else if ( slot._deviceKind == InputDeviceKind::Gamepad )
                {
                    // 방아쇠를 버튼으로 읽는 컨트롤은 버튼 열거 밖의 번호다 — 축 이름으로 적는다
                    const optional<GamepadDevice::Axis> triggerAxis = GamepadDevice::findTriggerAxis( slot._controlIndex );
                    if ( triggerAxis.has_value() )
                        return getEnumName( *triggerAxis );
                    const GamepadButton btn = static_cast<GamepadButton>( slot._controlIndex );
                    if ( btn != GamepadButton::Count )
                    {
                        // 앞면 버튼(A · B · X · Y 열거자 순)의 스타일별 표기. 닌텐도 배치는 Xbox 기준으로 A/B, X/Y 위치가 서로 뒤바뀐다.
                        static constexpr const utf8* kArrPlayStationFace[] = { "X", "Circle", "Square", "Triangle" };
                        static constexpr const utf8* kArrSwitchFace[]      = { "B", "A", "Y", "X" };
                        const size_t                 faceIndex             = static_cast<size_t>( btn );
                        const bool                   bFaceButton           = faceIndex < SW_COUNT_OF( kArrSwitchFace );
                        if ( bFaceButton && device == InputGlyphStyle::GamepadPlayStation )
                            return kArrPlayStationFace[faceIndex];
                        if ( bFaceButton && device == InputGlyphStyle::GamepadSwitch )
                            return kArrSwitchFace[faceIndex];
                        return getEnumName( btn );
                    }
                }
                return "?";
            }

            /** @brief 표기 한 줄(`[ … ]` 꼴 형식 글)을 만듭니다. */
            template <typename... TArgs>
            static string formatGlyph( const utf8* pFormat, const TArgs&... args )
            {
                StringBuilder<constant::buffer::kMax128> builder;
                builder.appendFormat( pFormat, args... );
                return builder.toString();
            }

            /** @brief 슬롯이 키보드나 마우스 장치인지 반환합니다. */
            static bool isKeyboardOrMouseSlot( const InputKey& slot )
            {
                return slot._deviceKind == InputDeviceKind::Keyboard || slot._deviceKind == InputDeviceKind::Mouse;
            }

            /**
             * @brief 키보드와 마우스 장치에서 바인딩 하나의 표기를 반환합니다. 이 장치로 보일 것이 없으면 빈 문자열이며, 다음 바인딩을 봅니다.
             * @details `BindingKind` 를 빠짐없이 다룬다. `-Werror=switch` 가 빠진 종류를 알려 준다.
             */
            static string makeKeyboardMouseGlyph( const ActionBinding& binding, InputGlyphStyle device )
            {
                switch ( binding._kind )
                {
                    case BindingKind::SingleSlot:
                    {
                        if ( isKeyboardOrMouseSlot( binding._arrSlot[0] ) == false )
                            return {};
                        const string glyph = slotToGlyph( binding._arrSlot[0], device );
                        if ( glyph == "?" )
                            return {};
                        return formatGlyph( "[ %# ]", glyph );
                    }
                    case BindingKind::Axis1DComposite:
                    {
                        if ( isKeyboardOrMouseSlot( binding._arrSlot[0] ) == false )
                            return {};
                        return formatGlyph( "[ %# / %# ]", slotToGlyph( binding._arrSlot[0], device ), slotToGlyph( binding._arrSlot[1], device ) );
                    }
                    case BindingKind::Vector2DComposite:
                    {
                        return formatGlyph( "[ %#%#%#%# ]", slotToGlyph( binding._arrSlot[0], device ), slotToGlyph( binding._arrSlot[1], device ), slotToGlyph( binding._arrSlot[2], device ),
                                            slotToGlyph( binding._arrSlot[3], device ) );
                    }
                    case BindingKind::Chord:
                    {
                        return formatGlyph( "[ %# + %# ]", slotToGlyph( binding._arrSlot[0], device ), slotToGlyph( binding._arrSlot[1], device ) );
                    }
                    case BindingKind::MouseDelta2D:
                    {
                        return "[ Mouse Look ]";
                    }
                    case BindingKind::MouseWheel1D:
                    {
                        return "[ Mouse Wheel ]";
                    }
                    case BindingKind::VirtualJoystick2D:
                    {
                        return formatGlyph( "[ Drag %# ]", slotToGlyph( binding._arrSlot[0], device ) );
                    }
                    case BindingKind::Shortcut:
                    {
                        StringBuilder<constant::buffer::kMax128> builder;
                        builder.append( "[ " );
                        for ( const ModifierKey::Info& info : ModifierKey::kArrInfo )
                        {
                            if ( ( binding._modifierMask & info._bit ) != 0 )
                                builder.appendFormat( "%# + ", info._pGlyph );
                        }
                        builder.appendFormat( "%# ]", slotToGlyph( binding._arrSlot[0], device ) );
                        return builder.toString();
                    }
                    case BindingKind::AnyKey:
                    {
                        return "[ Any Key ]";
                    }
                    case BindingKind::GamepadStick2D: // 게임패드 전용이라 키보드 표기가 없다
                    case BindingKind::GamepadGyro2D:
                    case BindingKind::Count:
                    {
                        return {};
                    }
                }
            }

            /**
             * @brief 게임패드 장치에서 바인딩 하나의 표기를 반환합니다. 이 장치로 보일 것이 없으면 빈 문자열이며, 다음 바인딩을 봅니다.
             * @details `BindingKind` 를 빠짐없이 다룬다. `-Werror=switch` 가 빠진 종류를 알려 준다.
             */
            static string makeGamepadGlyph( const ActionBinding& binding, InputGlyphStyle device )
            {
                switch ( binding._kind )
                {
                    case BindingKind::SingleSlot:
                    {
                        if ( binding._arrSlot[0]._deviceKind != InputDeviceKind::Gamepad )
                            return {};
                        const string glyph = slotToGlyph( binding._arrSlot[0], device );
                        if ( glyph == "?" )
                            return {};
                        return formatGlyph( "[ %# ]", glyph );
                    }
                    case BindingKind::GamepadStick2D:
                    {
                        return ( binding._stick == GamepadStick::Left ) ? "[ L-Stick ]" : "[ R-Stick ]";
                    }
                    case BindingKind::Chord:
                    {
                        return formatGlyph( "[ %# + %# ]", slotToGlyph( binding._arrSlot[0], device ), slotToGlyph( binding._arrSlot[1], device ) );
                    }
                    case BindingKind::AnyKey:
                    {
                        return "[ Any Button ]";
                    }
                    case BindingKind::GamepadGyro2D:
                    {
                        return "[ Gyro ]";
                    }
                    case BindingKind::Axis1DComposite:
                    {
                        if ( binding._arrSlot[0]._deviceKind != InputDeviceKind::Gamepad )
                            return {};
                        return formatGlyph( "[ %# / %# ]", slotToGlyph( binding._arrSlot[0], device ), slotToGlyph( binding._arrSlot[1], device ) );
                    }
                    case BindingKind::Vector2DComposite: // 키보드와 마우스 전용 종류라 게임패드 표기가 없다
                    case BindingKind::MouseDelta2D:
                    case BindingKind::MouseWheel1D:
                    case BindingKind::VirtualJoystick2D:
                    case BindingKind::Shortcut:
                    case BindingKind::Count:
                    {
                        return {};
                    }
                }
            }
        };
    } // namespace

    bool InputKey::tryParse( string_view text, InputKey& outSlot )
    {
        const size_t dotPosition        = text.find( '.' );
        const bool   bMalformedSlotText = dotPosition == string_view::npos || dotPosition == 0 || dotPosition + 1 >= text.size();
        if ( bMalformedSlotText )
            return false;
        const string_view device = text.substr( 0, dotPosition );
        const string_view name   = text.substr( dotPosition + 1 );

        if ( StringUtil::equals( device, IInputDeviceInternal::kKeyPrefix ) )
        {
            const Key key = findKeyByName( name );
            if ( key == Key::Unknown )
                return false;
            outSlot = InputKey::fromKey( key );
            return true;
        }
        if ( StringUtil::equals( device, IInputDeviceInternal::kMousePrefix ) )
        {
            const MouseButton button = findMouseButtonByName( name );
            if ( button == MouseButton::Count )
                return false;
            outSlot = InputKey::fromMouseButton( button );
            return true;
        }
        if ( StringUtil::equals( device, IInputDeviceInternal::kTouchPrefix ) )
        {
            int32      pointerIndex = 0;
            const bool bParsed      = StringUtil::parseInt( name, pointerIndex );
            const bool bInRange     = 0 <= pointerIndex && pointerIndex < static_cast<int32>( TouchDevice::kMaxPointerCount );
            if ( bParsed == false || bInRange == false )
                return false;
            outSlot = InputKey::fromTouch( static_cast<uint16>( pointerIndex ) );
            return true;
        }
        if ( StringUtil::startsWith( device, IInputDeviceInternal::kGamepadPrefix, TextCase::IgnoreCase ) )
        {
            int32             padIndex   = 0;
            const string_view padNumber  = device.substr( IInputDeviceInternal::kGamepadPrefix.size() );
            const bool        bHasNumber = padNumber.empty() == false;
            if ( bHasNumber && StringUtil::parseInt( padNumber, padIndex ) == false )
                return false;
            const bool bPadInRange = 0 <= padIndex && padIndex < static_cast<int32>( kMaxGamepadSlot );
            if ( bPadInRange == false )
                return false;
            const GamepadButton button = findGamepadButtonByName( name );
            if ( button != GamepadButton::Count )
            {
                outSlot = InputKey::fromGamepadButton( button, static_cast<uint8>( padIndex ) );
                return true;
            }
            // 방아쇠를 버튼으로 읽는 컨트롤(`Gamepad.RightTrigger`)
            const optional<GamepadDevice::Axis> axis = tryParseEnum<GamepadDevice::Axis>( name );
            if ( axis.has_value() == false )
                return false;
            const optional<uint16> control = GamepadDevice::findTriggerControl( *axis );
            if ( control.has_value() == false )
                return false;
            outSlot = InputKey::fromCustom( InputDeviceKind::Gamepad, *control, static_cast<uint8>( padIndex ) );
            return true;
        }
        return false;
    }

    string InputKey::toText( const InputKey& slot )
    {
        switch ( slot._deviceKind )
        {
            case InputDeviceKind::Keyboard:
            {
                StringBuilder<constant::buffer::kMax64> builder;
                builder.appendFormat( "%#.%#", IInputDeviceInternal::kKeyPrefix, getEnumName( static_cast<Key>( slot._controlIndex ) ) );
                return builder.toString();
            }
            case InputDeviceKind::Mouse:
            {
                StringBuilder<constant::buffer::kMax64> builder;
                builder.appendFormat( "%#.%#", IInputDeviceInternal::kMousePrefix, getEnumName( static_cast<MouseButton>( slot._controlIndex ) ) );
                return builder.toString();
            }
            case InputDeviceKind::Gamepad:
            {
                StringBuilder<constant::buffer::kMax64> builder;
                builder.append( IInputDeviceInternal::kGamepadPrefix );
                if ( slot._deviceIndex != 0 )
                    builder.appendFormat( "%#", static_cast<uint32>( slot._deviceIndex ) );
                const optional<GamepadDevice::Axis> triggerAxis = GamepadDevice::findTriggerAxis( slot._controlIndex );
                if ( triggerAxis.has_value() )
                    builder.appendFormat( ".%#", getEnumName( *triggerAxis ) );
                else
                    builder.appendFormat( ".%#", getEnumName( static_cast<GamepadButton>( slot._controlIndex ) ) );
                return builder.toString();
            }
            case InputDeviceKind::Touch:
            {
                StringBuilder<constant::buffer::kMax64> builder;
                builder.appendFormat( "%#.%#", IInputDeviceInternal::kTouchPrefix, static_cast<uint32>( slot._controlIndex ) );
                return builder.toString();
            }
            case InputDeviceKind::Custom:
            case InputDeviceKind::Count:
            {
                return {};
            }
        }
        return {};
    }

    void InputUserDevices::pairDevices( vector<InputUserDevices>& inoutListUser, const vector<uint32>& listConnectedPad )
    {
        for ( const uint32 padIndex : listConnectedPad )
        {
            InputUserDevices* pUnpaired = nullptr;
            bool              bTaken    = false;
            for ( size_t index = 0; index < inoutListUser.size(); ++index )
            {
                InputUserDevices& user = inoutListUser[index];
                if ( user._padIndex.has_value() )
                    bTaken = bTaken || *user._padIndex == padIndex;
                else if ( pUnpaired == nullptr || pUnpaired == &inoutListUser.front() )
                    pUnpaired = &user; // 사용자 0 은 키보드 · 마우스가 있으므로 맨 뒤다
            }
            if ( bTaken == false && pUnpaired != nullptr )
                pUnpaired->_padIndex = padIndex;
        }
    }

    string InputGlyphResolver::findActionGlyph( const InputMap& map, const hashed_string& action )
    {
        const InputSubsystem* pInput = map.getInputSubsystem();
        const InputGlyphStyle style  = pInput != nullptr ? pInput->getActiveGlyphStyle() : InputGlyphStyle::KeyboardMouse;
        return findActionGlyph( map, action, style );
    }

    string InputGlyphResolver::findActionGlyph( const InputMap& map, const hashed_string& action, InputGlyphStyle style )
    {
        const uint32 bindCount = map.getBindingCount( action );
        for ( uint32 bindIndex = 0; bindIndex < bindCount; ++bindIndex )
        {
            const ActionBinding& binding = *map.getBinding( action, bindIndex ); // 개수 안의 인덱스라 늘 있다
            const string         glyph   = ( style == InputGlyphStyle::KeyboardMouse ) ? IInputDeviceInternal::makeKeyboardMouseGlyph( binding, style )
                                                                                       : IInputDeviceInternal::makeGamepadGlyph( binding, style );
            if ( glyph.empty() == false )
                return glyph;
        }
        return "[ ? ]";
    }

    string InputGlyphResolver::makeSlotGlyph( const InputKey& slot, InputGlyphStyle style )
    {
        StringBuilder<constant::buffer::kMax128> builder;
        builder.appendFormat( "[ %# ]", IInputDeviceInternal::slotToGlyph( slot, style ) );
        return builder.toString();
    }
} // namespace sw

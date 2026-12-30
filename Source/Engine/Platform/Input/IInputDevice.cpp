#include "pch.h"

#include "Engine/Platform/Input/IInputDevice.h"

#include "Core/Container/EnumArray.h"
#include "Core/String/StringUtil.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/InputKeyTable.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/Device/MouseDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/RawInputEvent.h"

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
            static string makeKeyName( uint16 controlIndex ) { return EnumNameCache::getEnumName( static_cast<Key>( controlIndex ) ); }

            static string makeMouseButtonName( uint16 controlIndex ) { return EnumNameCache::getEnumName( static_cast<MouseButton>( controlIndex ) ); }

            static string makeGamepadControlName( uint16 controlIndex )
            {
                // 방아쇠를 버튼으로 읽는 컨트롤은 버튼 열거 밖의 번호다 — 축 이름으로 적는다
                const optional<GamepadDevice::Axis> triggerAxis = GamepadDevice::findTriggerAxis( controlIndex );
                return triggerAxis.has_value() ? EnumNameCache::getEnumName( *triggerAxis ) : EnumNameCache::getEnumName( static_cast<GamepadButton>( controlIndex ) );
            }

            static string makeTouchName( uint16 controlIndex )
            {
                StringBuilder<constant::buffer::kMax64> builder;
                builder.appendFormat( "%#", static_cast<uint32>( controlIndex ) );
                return builder.toString();
            }

            static optional<InputKey> findKeyControl( string_view name, uint8 /*padIndex*/ )
            {
                const Key key = InputKeyTable::findKeyByName( name );
                if ( key == Key::Unknown )
                    return nullopt;
                return InputKey::fromKey( key );
            }

            static optional<InputKey> findMouseControl( string_view name, uint8 /*padIndex*/ )
            {
                const optional<MouseButton> button = InputKeyTable::findMouseButtonByName( name );
                if ( button.has_value() == false )
                    return nullopt;
                return InputKey::fromMouseButton( *button );
            }

            static optional<InputKey> findGamepadControl( string_view name, uint8 padIndex )
            {
                const optional<GamepadButton> button = InputKeyTable::findGamepadButtonByName( name );
                if ( button.has_value() )
                    return InputKey::fromGamepadButton( *button, padIndex );
                // 방아쇠는 눌림 문턱을 넘으면 버튼으로 읽는다(`GamepadDevice::isControlDown`). 이름은 축 이름이다(`LeftTrigger` · `RightTrigger`)
                const optional<GamepadDevice::Axis> axis = EnumNameCache::tryParseEnum<GamepadDevice::Axis>( name );
                if ( axis.has_value() == false )
                    return nullopt;
                const optional<uint16> control = GamepadDevice::findTriggerControl( *axis );
                if ( control.has_value() == false )
                    return nullopt;
                return IInputDeviceInternal::fromCustom( InputDeviceType::Gamepad, *control, padIndex );
            }

            static optional<InputKey> findTouchControl( string_view name, uint8 /*padIndex*/ )
            {
                int32      pointerIndex = 0;
                const bool bParsed      = StringUtil::parseInt( name, pointerIndex );
                const bool bInRange     = 0 <= pointerIndex && pointerIndex < static_cast<int32>( TouchDevice::kMaxPointerCount );
                if ( bParsed == false || bInRange == false )
                    return nullopt;
                return InputKey::fromTouch( static_cast<uint16>( pointerIndex ) );
            }

            static string makeKeyGlyph( uint16 controlIndex, InputGlyphStyle /*style*/ )
            {
                const Key key = static_cast<Key>( controlIndex );
                return key != Key::Unknown ? EnumNameCache::getEnumName( key ) : "?";
            }

            static string makeMouseButtonGlyph( uint16 controlIndex, InputGlyphStyle /*style*/ )
            {
                const MouseButton button = static_cast<MouseButton>( controlIndex );
                return button != MouseButton::Count ? EnumNameCache::getEnumName( button ) : "?";
            }

            static string makeGamepadControlGlyph( uint16 controlIndex, InputGlyphStyle style )
            {
                const optional<GamepadDevice::Axis> triggerAxis = GamepadDevice::findTriggerAxis( controlIndex );
                if ( triggerAxis.has_value() )
                    return EnumNameCache::getEnumName( *triggerAxis );
                const GamepadButton button = static_cast<GamepadButton>( controlIndex );
                if ( button == GamepadButton::Count )
                    return "?";
                /** @brief 앞면 버튼의 스타일별 표기입니다. 닌텐도 배치는 Xbox 기준으로 A/B, X/Y 위치가 서로 뒤바뀐다. */
                struct FaceGlyph
                {
                    const utf8*   _pPlayStation;
                    const utf8*   _pSwitch;
                    GamepadButton _button;
                };
                static constexpr FaceGlyph kArrFaceGlyph[] = {
                    {       "X", "B", GamepadButton::A},
                    {  "Circle", "A", GamepadButton::B},
                    {  "Square", "Y", GamepadButton::X},
                    {"Triangle", "X", GamepadButton::Y},
                };
                for ( const FaceGlyph& face : kArrFaceGlyph )
                {
                    if ( face._button != button )
                        continue;
                    if ( style == InputGlyphStyle::GamepadPlayStation )
                        return face._pPlayStation;
                    if ( style == InputGlyphStyle::GamepadSwitch )
                        return face._pSwitch;
                }
                return EnumNameCache::getEnumName( button );
            }

            static bool tryMakeKeyEvent( const InputKey& slot, int32 /*pointerX*/, int32 /*pointerY*/, bool bDown, RawInputEvent& outEvent )
            {
                if ( slot._controlIndex >= static_cast<uint16>( Key::Count ) )
                    return false;
                const Key key = static_cast<Key>( slot._controlIndex );
                outEvent      = bDown ? RawInputEvent::makeKeyDown( key ) : RawInputEvent::makeKeyUp( key );
                return true;
            }

            static bool tryMakeMouseButtonEvent( const InputKey& slot, int32 pointerX, int32 pointerY, bool bDown, RawInputEvent& outEvent )
            {
                if ( slot._controlIndex >= static_cast<uint16>( MouseButton::Count ) )
                    return false;
                const MouseButton button = static_cast<MouseButton>( slot._controlIndex );
                outEvent                 = bDown ? RawInputEvent::makeMouseButtonDown( button, pointerX, pointerY ) : RawInputEvent::makeMouseButtonUp( button, pointerX, pointerY );
                return true;
            }

            static bool tryMakeGamepadButtonEvent( const InputKey& slot, int32 /*pointerX*/, int32 /*pointerY*/, bool bDown, RawInputEvent& outEvent )
            {
                // 트리거(100, 101)와 스틱은 축이다. `VirtualInputScript::addGamepadAxis` 로 낸다.
                if ( slot._controlIndex >= static_cast<uint16>( GamepadButton::Count ) )
                    return false;
                const GamepadButton button = static_cast<GamepadButton>( slot._controlIndex );
                outEvent                   = bDown ? RawInputEvent::makeGamepadButtonDown( button, slot._deviceIndex ) : RawInputEvent::makeGamepadButtonUp( button, slot._deviceIndex );
                return true;
            }

            static bool tryMakeTouchEvent( const InputKey& slot, int32 pointerX, int32 pointerY, bool bDown, RawInputEvent& outEvent )
            {
                if ( slot._controlIndex >= kMaxTouchPointerCount )
                    return false;
                outEvent = RawInputEvent::makeTouch( bDown ? RawInputEventType::TouchDown : RawInputEventType::TouchUp, slot._controlIndex, pointerX, pointerY );
                return true;
            }

            static InputKey fromCustom( InputDeviceType type, uint16 index, uint8 deviceIndex = 0 )
            {
                return InputKey{ type, deviceIndex, index };
            }
        };

        using Device = IInputDeviceInternal;

        // 칸 차례는 `InputDeviceTypeInfo` 선언 차례다: 접두사, 패드 번호, 이름, 이름 찾기, 화면 표기, 가상 이벤트
        // clang-format off
        constexpr auto kArrDeviceTypeInfo = EnumArray<InputDeviceType, InputDeviceTypeInfo>::makeKeyed( {
            { InputDeviceType::Keyboard, { "Key", false,
                                           &Device::makeKeyName, &Device::findKeyControl, &Device::makeKeyGlyph, &Device::tryMakeKeyEvent } },
            { InputDeviceType::Mouse, { "Mouse", false,
                                        &Device::makeMouseButtonName, &Device::findMouseControl, &Device::makeMouseButtonGlyph, &Device::tryMakeMouseButtonEvent } },
            { InputDeviceType::Gamepad, { "Gamepad", true,
                                          &Device::makeGamepadControlName, &Device::findGamepadControl, &Device::makeGamepadControlGlyph, &Device::tryMakeGamepadButtonEvent } },
            { InputDeviceType::Touch, { "Touch", false,
                                        &Device::makeTouchName, &Device::findTouchControl, nullptr, &Device::tryMakeTouchEvent } },
            { InputDeviceType::Custom, { nullptr, false, nullptr, nullptr, nullptr, nullptr } },
        } );
        // clang-format on
    } // namespace

    const InputDeviceTypeInfo* InputDeviceTypeInfo::find( InputDeviceType type )
    {
        return type < InputDeviceType::Count ? &kArrDeviceTypeInfo[type] : nullptr;
    }

    bool InputKey::tryParse( string_view text, InputKey& outSlot )
    {
        const size_t dotPosition        = text.find( '.' );
        const bool   bMalformedSlotText = dotPosition == string_view::npos || dotPosition == 0 || dotPosition + 1 >= text.size();
        if ( bMalformedSlotText )
            return false;
        const string_view device = text.substr( 0, dotPosition );
        const string_view name   = text.substr( dotPosition + 1 );

        for ( const InputDeviceTypeInfo& info : kArrDeviceTypeInfo )
        {
            if ( info._pTextPrefix == nullptr )
                continue;
            const string_view prefix{ info._pTextPrefix };
            int32             padIndex = 0;
            if ( info._bPadIndex )
            {
                if ( StringUtil::startsWith( device, prefix, TextCase::IgnoreCase ) == false )
                    continue;
                const string_view padNumber  = device.substr( prefix.size() );
                const bool        bHasNumber = padNumber.empty() == false;
                if ( bHasNumber && StringUtil::parseInt( padNumber, padIndex ) == false )
                    return false;
                const bool bPadInRange = 0 <= padIndex && padIndex < static_cast<int32>( kMaxGamepadSlot );
                if ( bPadInRange == false )
                    return false;
            }
            else if ( StringUtil::equals( device, prefix ) == false )
            {
                continue;
            }
            const optional<InputKey> slot = info._pFindControl( name, static_cast<uint8>( padIndex ) );
            if ( slot.has_value() == false )
                return false;
            outSlot = *slot;
            return true;
        }
        return false;
    }

    string InputKey::toText( const InputKey& slot )
    {
        const InputDeviceTypeInfo* pInfo = InputDeviceTypeInfo::find( slot._deviceType );
        if ( pInfo == nullptr || pInfo->_pTextPrefix == nullptr )
            return {};
        StringBuilder<constant::buffer::kMax64> builder;
        builder.append( pInfo->_pTextPrefix );
        if ( pInfo->_bPadIndex && slot._deviceIndex != 0 )
            builder.appendFormat( "%#", static_cast<uint32>( slot._deviceIndex ) );
        builder.appendFormat( ".%#", pInfo->_pMakeControlName( slot._controlIndex ) );
        return builder.toString();
    }

    string InputKey::toGlyphText( const InputKey& slot, InputGlyphStyle style )
    {
        const InputDeviceTypeInfo* pInfo = InputDeviceTypeInfo::find( slot._deviceType );
        if ( pInfo == nullptr || pInfo->_pMakeControlGlyph == nullptr )
            return "?";
        return pInfo->_pMakeControlGlyph( slot._controlIndex, style );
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
        const uint32 bindCount = map.getDef().getBindingCount( action );
        for ( uint32 bindIndex = 0; bindIndex < bindCount; ++bindIndex )
        {
            const ActionBinding&                     binding = *map.getDef().getBinding( action, bindIndex ); // 개수 안의 인덱스라 늘 있다
            const BindingTypes::TypeInfo&            info    = *BindingTypes::find( binding._type );          // 맵의 바인딩은 표의 종류다
            const BindingTypes::TypeInfo::GlyphMaker pMake   = style == InputGlyphStyle::KeyboardMouse ? info._pMakeKeyboardMouseGlyph : info._pMakeGamepadGlyph;
            if ( pMake == nullptr )
                continue;
            const string glyph = pMake( binding, style );
            if ( glyph.empty() == false )
                return glyph;
        }
        return "[ ? ]";
    }

    string InputGlyphResolver::makeSlotGlyph( const InputKey& slot, InputGlyphStyle style )
    {
        StringBuilder<constant::buffer::kMax128> builder;
        builder.appendFormat( "[ %# ]", InputKey::toGlyphText( slot, style ) );
        return builder.toString();
    }
} // namespace sw

#include "pch.h"

#include "Engine/Platform/Input/Map/ActionBinding.h"

#include "Core/Container/EnumArray.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/Map/InputRemapSerializer.h"
#include "Engine/Platform/Input/RawInputEvent.h"

/**
 * @file ActionBinding.cpp
 * @brief 바인딩 종류 표(`BindingTypes` — XML 이름 · 슬롯 · 상대값 · 표기 · 읽기 · 쓰기)와 종류마다의 표기를 구현합니다.
 */

namespace sw
{
    namespace
    {
        struct ActionBindingInternal
        {
            /** @brief 표기 한 줄(`[ … ]` 꼴 형식 글)을 만듭니다. */
            template <typename... TArgs>
            static string formatGlyph( const utf8* pFormat, const TArgs&... args )
            {
                StringBuilder<constant::buffer::kMax128> builder;
                builder.appendFormat( pFormat, args... );
                return builder.toString();
            }

            static bool isKeyboardOrMouseSlot( const InputKey& slot )
            {
                return slot._deviceType == InputDeviceType::Keyboard || slot._deviceType == InputDeviceType::Mouse;
            }

            static string makeSingleGlyph( const InputKey& slot, InputGlyphStyle style )
            {
                const string glyph = InputKey::toGlyphText( slot, style );
                if ( glyph == "?" )
                    return {};
                return formatGlyph( "[ %# ]", glyph );
            }

            static string makePairGlyph( const utf8* pFormat, const ActionBinding& binding, InputGlyphStyle style )
            {
                return formatGlyph( pFormat, InputKey::toGlyphText( binding._slots[0], style ), InputKey::toGlyphText( binding._slots[1], style ) );
            }

            static string makeKeyboardSingleGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return isKeyboardOrMouseSlot( binding._slots[0] ) ? makeSingleGlyph( binding._slots[0], style ) : string{};
            }

            static string makeKeyboardAxisGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return isKeyboardOrMouseSlot( binding._slots[0] ) ? makePairGlyph( "[ %# / %# ]", binding, style ) : string{};
            }

            static string makeVector2DGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return formatGlyph( "[ %#%#%#%# ]", InputKey::toGlyphText( binding._slots[0], style ), InputKey::toGlyphText( binding._slots[1], style ),
                                    InputKey::toGlyphText( binding._slots[2], style ), InputKey::toGlyphText( binding._slots[3], style ) );
            }

            static string makeChordGlyph( const ActionBinding& binding, InputGlyphStyle style ) { return makePairGlyph( "[ %# + %# ]", binding, style ); }

            static string makeMouseLookGlyph( const ActionBinding& /*binding*/, InputGlyphStyle /*style*/ ) { return "[ Mouse Look ]"; }

            static string makeMouseWheelGlyph( const ActionBinding& /*binding*/, InputGlyphStyle /*style*/ ) { return "[ Mouse Wheel ]"; }

            static string makeDragGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return formatGlyph( "[ Drag %# ]", InputKey::toGlyphText( binding._slots[0], style ) );
            }

            static string makeShortcutGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                StringBuilder<constant::buffer::kMax128> builder;
                builder.append( "[ " );
                for ( const ModifierKey::Info& info : ModifierKey::kInfos )
                {
                    if ( ( binding._modifierMask & info._bit ) != 0 )
                        builder.appendFormat( "%# + ", info._pGlyph );
                }
                builder.appendFormat( "%# ]", InputKey::toGlyphText( binding._slots[0], style ) );
                return builder.toString();
            }

            static string makeAnyKeyGlyph( const ActionBinding& /*binding*/, InputGlyphStyle /*style*/ ) { return "[ Any Key ]"; }

            static string makeGamepadSingleGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return binding._slots[0]._deviceType == InputDeviceType::Gamepad ? makeSingleGlyph( binding._slots[0], style ) : string{};
            }

            static string makeGamepadAxisGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return binding._slots[0]._deviceType == InputDeviceType::Gamepad ? makePairGlyph( "[ %# / %# ]", binding, style ) : string{};
            }

            static string makeStickGlyph( const ActionBinding& binding, InputGlyphStyle /*style*/ ) { return binding._stick == GamepadStick::Left ? "[ L-Stick ]" : "[ R-Stick ]"; }

            static string makeAnyButtonGlyph( const ActionBinding& /*binding*/, InputGlyphStyle /*style*/ ) { return "[ Any Button ]"; }

            static string makeGyroGlyph( const ActionBinding& /*binding*/, InputGlyphStyle /*style*/ ) { return "[ Gyro ]"; }
        };

        constexpr uint32          kNoRebind  = constant::invalid_index::kUint32; // 표 칸의 없음 — 밖으로는 `BindingTypes::findRebindSlotIndex` 가 optional 로 낸다
        constexpr InputDeviceType kAnyDevice = InputDeviceType::Count;
        constexpr InputDeviceType kSlot0     = InputDeviceType::Count; // 읽는 장치 = 첫 슬롯의 장치

        using Glyph = ActionBindingInternal;
        using XML   = InputMapBindingXML;

        // 칸 차례는 `BindingTypeInfo` 선언 차례다: 이름, 충돌 슬롯, 리바인드 슬롯, 누름 슬롯, 소비 슬롯(시작, 수), 슬롯 장치, 읽는 장치, 상대값, 연속값, 축, 키보드 표기, 패드 표기, 읽기, 쓰기
        // clang-format off
        constexpr auto kBindingTypeInfos = EnumArray<BindingType, BindingTypeInfo>::makeKeyed( {
            { BindingType::SingleSlot, { "bind", 1, 0, 1, 0, 1, kAnyDevice, kSlot0, false, false, false,
                                         &Glyph::makeKeyboardSingleGlyph, &Glyph::makeGamepadSingleGlyph, &XML::readBind, &XML::writeBind } },
            { BindingType::Axis1DComposite, { "axis1d", 2, kNoRebind, 0, 0, 2, kAnyDevice, kSlot0, false, false, true,
                                              &Glyph::makeKeyboardAxisGlyph, &Glyph::makeGamepadAxisGlyph, &XML::readAxis1D, &XML::writeAxis1D } },
            { BindingType::Vector2DComposite, { "vector2d", 4, kNoRebind, 0, 0, 4, InputDeviceType::Keyboard, kSlot0, false, true, true,
                                                &Glyph::makeVector2DGlyph, nullptr, &XML::readVector2D, &XML::writeVector2D } },
            { BindingType::GamepadStick2D, { "stick", 0, kNoRebind, 0, 0, 0, kAnyDevice, InputDeviceType::Gamepad, false, true, true,
                                             nullptr, &Glyph::makeStickGlyph, &XML::readStick, &XML::writeStick } },
            { BindingType::Chord, { "chord", 2, 1, 2, 1, 1, InputDeviceType::Keyboard, kSlot0, false, false, false,
                                    &Glyph::makeChordGlyph, &Glyph::makeChordGlyph, &XML::readChord, &XML::writeChord } },
            { BindingType::MouseDelta2D, { "mouseDelta", 0, kNoRebind, 0, 0, 0, kAnyDevice, InputDeviceType::Mouse, true, true, true,
                                           &Glyph::makeMouseLookGlyph, nullptr, &XML::readMouseDelta, &XML::writeMouseAxis } },
            { BindingType::Shortcut, { "bind", 1, 0, 1, 0, 1, InputDeviceType::Keyboard, kSlot0, false, false, false,
                                       &Glyph::makeShortcutGlyph, nullptr, &XML::readBind, &XML::writeBind } },
            { BindingType::AnyKey, { "anyKey", 0, kNoRebind, 0, 0, 0, kAnyDevice, kSlot0, false, false, false,
                                     &Glyph::makeAnyKeyGlyph, &Glyph::makeAnyButtonGlyph, &XML::readAnyKey, &XML::writeAnyKey } },
            { BindingType::VirtualJoystick2D, { "virtualJoystick", 1, kNoRebind, 0, 0, 0, InputDeviceType::Mouse, InputDeviceType::Mouse, false, true, false,
                                                &Glyph::makeDragGlyph, nullptr, &XML::readVirtualJoystick, &XML::writeVirtualJoystick } },
            { BindingType::MouseWheel1D, { "mouseWheel", 0, kNoRebind, 0, 0, 0, kAnyDevice, InputDeviceType::Mouse, true, true, false,
                                           &Glyph::makeMouseWheelGlyph, nullptr, &XML::readMouseWheel, &XML::writeMouseAxis } },
            { BindingType::GamepadGyro2D, { "gyro", 0, kNoRebind, 0, 0, 0, InputDeviceType::Gamepad, InputDeviceType::Gamepad, true, true, true,
                                            nullptr, &Glyph::makeGyroGlyph, &XML::readGyro, &XML::writeGyro } },
        } );
        // clang-format on
    } // namespace

    const BindingTypeInfo* BindingTypes::find( BindingType type )
    {
        return type < BindingType::Count ? &kBindingTypeInfos[type] : nullptr;
    }

    const utf8* BindingTypes::toName( BindingType type )
    {
        const BindingTypeInfo* pInfo = find( type );
        // 이름이 없으면 저장이 조용히 망가지므로, 모르는 종류는 빈 문자열로 눈에 띄게 둔다.
        return ( pInfo != nullptr ) ? pInfo->_pXMLName : "";
    }

    optional<BindingType> BindingTypes::fromName( string_view name )
    {
        for ( const BindingType type : EnumRange<BindingType>{} )
        {
            // string_view 오버로드를 쓴다. `name.data()` 는 널 종료가 보장되지 않는다.
            if ( StringUtil::equals( name, string_view{ kBindingTypeInfos[type]._pXMLName } ) )
                return type;
        }
        return nullopt;
    }

    optional<uint32> BindingTypes::findRebindSlotIndex( BindingType type )
    {
        const BindingTypeInfo* pInfo = find( type );
        if ( pInfo == nullptr || pInfo->_rebindSlotIndex == kNoRebind )
            return nullopt;
        return pInfo->_rebindSlotIndex;
    }

    bool BindingTypes::canHoldSlot( BindingType type, const InputKey& slot )
    {
        const BindingTypeInfo* pInfo = find( type );
        if ( pInfo == nullptr )
            return false;
        return pInfo->_slotDevice == kAnyDevice || pInfo->_slotDevice == slot._deviceType;
    }

    uint32 BindingTypes::getConflictSlotCount( BindingType type )
    {
        const BindingTypeInfo* pInfo = find( type );
        return ( pInfo != nullptr ) ? pInfo->_conflictSlotCount : 0;
    }

    bool BindingTypes::isRelative( BindingType type )
    {
        const BindingTypeInfo* pInfo = find( type );
        return pInfo != nullptr && pInfo->_bRelative;
    }

    bool BindingTypes::isRelative( const ActionBinding& binding )
    {
        if ( isRelative( binding._type ) )
            return true;
        return binding._type == BindingType::GamepadStick2D && ( binding._bScaleByDelta || binding._axisScale._x != 1.0f || binding._axisScale._y != 1.0f );
    }

    bool ActionBinding::isAxis() const
    {
        const BindingTypeInfo* pInfo = BindingTypes::find( _type );
        return pInfo != nullptr && pInfo->_bAxis;
    }

    InputDeviceType ActionBinding::getDeviceType() const
    {
        const BindingTypeInfo* pInfo        = BindingTypes::find( _type );
        const bool             bFixedDevice = pInfo != nullptr && pInfo->_readDevice != kSlot0;
        return bFixedDevice ? pInfo->_readDevice : _slots[0]._deviceType;
    }
} // namespace sw

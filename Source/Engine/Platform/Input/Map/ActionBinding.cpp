#include "pch.h"

#include "Engine/Platform/Input/Map/ActionBinding.h"

#include "Core/Container/EnumArray.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Map/InputRemapSerializer.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"

/**
 * @file ActionBinding.cpp
 * @brief 바인딩 종류 표(`BindingTypes` — XML 이름 · 슬롯 · 상대값 · 가상 축 입력 · 표기 · 읽기 · 쓰기)와 종류마다의 가상 축 입력 · 표기를 구현합니다.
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
                return formatGlyph( pFormat, InputKey::toGlyphText( binding._arrSlot[0], style ), InputKey::toGlyphText( binding._arrSlot[1], style ) );
            }

            static string makeKeyboardSingleGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return isKeyboardOrMouseSlot( binding._arrSlot[0] ) ? makeSingleGlyph( binding._arrSlot[0], style ) : string{};
            }

            static string makeKeyboardAxisGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return isKeyboardOrMouseSlot( binding._arrSlot[0] ) ? makePairGlyph( "[ %# / %# ]", binding, style ) : string{};
            }

            static string makeVector2DGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return formatGlyph( "[ %#%#%#%# ]", InputKey::toGlyphText( binding._arrSlot[0], style ), InputKey::toGlyphText( binding._arrSlot[1], style ),
                                    InputKey::toGlyphText( binding._arrSlot[2], style ), InputKey::toGlyphText( binding._arrSlot[3], style ) );
            }

            static string makeChordGlyph( const ActionBinding& binding, InputGlyphStyle style ) { return makePairGlyph( "[ %# + %# ]", binding, style ); }

            static string makeMouseLookGlyph( const ActionBinding& /*binding*/, InputGlyphStyle /*style*/ ) { return "[ Mouse Look ]"; }

            static string makeMouseWheelGlyph( const ActionBinding& /*binding*/, InputGlyphStyle /*style*/ ) { return "[ Mouse Wheel ]"; }

            static string makeDragGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return formatGlyph( "[ Drag %# ]", InputKey::toGlyphText( binding._arrSlot[0], style ) );
            }

            static string makeShortcutGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                StringBuilder<constant::buffer::kMax128> builder;
                builder.append( "[ " );
                for ( const ModifierKeyTable::Info& info : ModifierKeyTable::kArrInfo )
                {
                    if ( EnumUtil::hasAnyFlag( binding._modifierMask, info._bit ) )
                        builder.appendFormat( "%# + ", info._pGlyph );
                }
                builder.appendFormat( "%# ]", InputKey::toGlyphText( binding._arrSlot[0], style ) );
                return builder.toString();
            }

            static string makeAnyKeyGlyph( const ActionBinding& /*binding*/, InputGlyphStyle /*style*/ ) { return "[ Any Key ]"; }

            static string makeGamepadSingleGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return binding._arrSlot[0]._deviceType == InputDeviceType::Gamepad ? makeSingleGlyph( binding._arrSlot[0], style ) : string{};
            }

            static string makeGamepadAxisGlyph( const ActionBinding& binding, InputGlyphStyle style )
            {
                return binding._arrSlot[0]._deviceType == InputDeviceType::Gamepad ? makePairGlyph( "[ %# / %# ]", binding, style ) : string{};
            }

            static string makeStickGlyph( const ActionBinding& binding, InputGlyphStyle /*style*/ ) { return binding._stick == GamepadStick::Left ? "[ L-Stick ]" : "[ R-Stick ]"; }

            static string makeAnyButtonGlyph( const ActionBinding& /*binding*/, InputGlyphStyle /*style*/ ) { return "[ Any Button ]"; }

            static string makeGyroGlyph( const ActionBinding& /*binding*/, InputGlyphStyle /*style*/ ) { return "[ Gyro ]"; }

            // 아래는 `BindingTypes::TypeInfo::_pAddAxisValue` — 바인딩이 그 축 값을 읽게 장치 층에서 가상 입력을 낸다.
            static bool addAxis1D( VirtualInputScript& script, const InputMap& /*inputMap*/, const ActionBinding& binding, uint32 frameIndex, uint32 holdFrameCount, const float2& value )
            {
                // 슬롯: 0 음 · 1 양
                return value._x == 0.0f || script.addTap( frameIndex, binding._arrSlot[value._x < 0.0f ? 0 : 1], holdFrameCount );
            }

            static bool addVector2D( VirtualInputScript& script, const InputMap& /*inputMap*/, const ActionBinding& binding, uint32 frameIndex, uint32 holdFrameCount, const float2& value )
            {
                // 슬롯: 0 위 · 1 아래 · 2 왼쪽 · 3 오른쪽. 떼기는 구간의 끝이다(조건 대기가 시계를 멈춰도 제 프레임에 뗀다).
                const bool bPressed[] = { value._y > 0.0f, value._y < 0.0f, value._x < 0.0f, value._x > 0.0f };
                bool       bOk        = true;
                for ( uint32 slotIndex = 0; slotIndex < 4; ++slotIndex )
                {
                    if ( bPressed[slotIndex] )
                        bOk = bOk && script.addTap( frameIndex, binding._arrSlot[slotIndex], holdFrameCount );
                }
                return bOk;
            }

            static bool addStick( VirtualInputScript& script, const InputMap& /*inputMap*/, const ActionBinding& binding, uint32 frameIndex, uint32 holdFrameCount, const float2& value )
            {
                const uint16 axisX = binding._stick == GamepadStick::Left ? RawInputEvent::kLeftStickAxisX : RawInputEvent::kRightStickAxisX;
                // 한 성분 바인딩(`axis="Y"`, 1D 액션)은 x 값이 그 성분이다 — 액션 값과 같은 규칙(InputMapEvaluate).
                const bool    bYOnly = binding._stickAxis == GamepadStickAxis::Y;
                const bool    bXOnly = binding._stickAxis == GamepadStickAxis::X;
                const float32 stickX = bYOnly ? 0.0f : value._x;
                const float32 stickY = bYOnly ? value._x : ( bXOnly ? 0.0f : value._y );
                script.addGamepadConnection( frameIndex, binding._deviceIndex );
                script.addGamepadAxisHold( frameIndex, holdFrameCount, axisX, stickX, binding._deviceIndex );
                script.addGamepadAxisHold( frameIndex, holdFrameCount, static_cast<uint16>( axisX + 1 ), stickY, binding._deviceIndex );
                return true;
            }

            static bool addMouseDelta( VirtualInputScript& script, const InputMap& /*inputMap*/, const ActionBinding& /*binding*/, uint32 frameIndex, uint32 holdFrameCount, const float2& value )
            {
                for ( uint32 frame = 0; frame < holdFrameCount; ++frame )
                {
                    script.addMouseDelta( frameIndex + frame, value._x, value._y );
                }
                return true;
            }

            static bool addGyro( VirtualInputScript& script, const InputMap& inputMap, const ActionBinding& binding, uint32 frameIndex, uint32 holdFrameCount, const float2& value )
            {
                // 값은 도/초이고 방향은 마우스와 같다(x 오른쪽, y 아래). 조준 액션이 걸린 바인딩은 그 액션의 패드 버튼을 함께 누른다.
                const uint8 pad = binding._deviceIndex;
                script.addGamepadConnection( frameIndex, pad );
                script.addGamepadAxisHold( frameIndex, holdFrameCount, static_cast<uint16>( GamepadDevice::Axis::GyroYaw ), value._x, pad );
                script.addGamepadAxisHold( frameIndex, holdFrameCount, static_cast<uint16>( GamepadDevice::Axis::GyroPitch ), -value._y, pad );
                if ( binding._holdAction.empty() )
                    return true;
                const ActionBinding* const pHold = inputMap.getDef().findFirstBinding( binding._holdAction, &ActionBinding::isButton, InputDeviceType::Gamepad );
                return pHold != nullptr && script.addTap( frameIndex, pHold->_arrSlot[0], holdFrameCount );
            }
        };

        constexpr uint32          kNoRebind  = constant::InvalidIndex::kUint32; // 표 칸의 없음 — 밖으로는 `BindingTypes::findRebindSlotIndex` 가 optional 로 낸다
        constexpr InputDeviceType kAnyDevice = InputDeviceType::Count;
        constexpr InputDeviceType kSlot0     = InputDeviceType::Count; // 읽는 장치 = 첫 슬롯의 장치

        using Glyph = ActionBindingInternal;
        using XML   = InputMapBindingXML;

        // 칸 차례는 `BindingTypes::TypeInfo` 선언 차례다: 이름, 충돌 슬롯, 리바인드 슬롯, 누름 슬롯, 소비 슬롯(시작, 수), 슬롯 장치, 읽는 장치, 상대값, 연속값, 가상 축 입력, 키보드 표기, 패드 표기, 읽기, 쓰기
        // clang-format off
        constexpr auto kArrBindingTypeInfo = EnumArray<BindingType, BindingTypes::TypeInfo>::makeKeyed( {
            { BindingType::SingleSlot, { "bind", 1, 0, 1, 0, 1, kAnyDevice, kSlot0, false, false, nullptr,
                                         &Glyph::makeKeyboardSingleGlyph, &Glyph::makeGamepadSingleGlyph, &XML::readBind, &XML::writeBind } },
            { BindingType::Axis1DComposite, { "axis1d", 2, kNoRebind, 0, 0, 2, kAnyDevice, kSlot0, false, false, &Glyph::addAxis1D,
                                              &Glyph::makeKeyboardAxisGlyph, &Glyph::makeGamepadAxisGlyph, &XML::readAxis1D, &XML::writeAxis1D } },
            { BindingType::Vector2DComposite, { "vector2d", 4, kNoRebind, 0, 0, 4, InputDeviceType::Keyboard, kSlot0, false, true, &Glyph::addVector2D,
                                                &Glyph::makeVector2DGlyph, nullptr, &XML::readVector2D, &XML::writeVector2D } },
            { BindingType::GamepadStick2D, { "stick", 0, kNoRebind, 0, 0, 0, kAnyDevice, InputDeviceType::Gamepad, false, true, &Glyph::addStick,
                                             nullptr, &Glyph::makeStickGlyph, &XML::readStick, &XML::writeStick } },
            { BindingType::Chord, { "chord", 2, 1, 2, 1, 1, InputDeviceType::Keyboard, kSlot0, false, false, nullptr,
                                    &Glyph::makeChordGlyph, &Glyph::makeChordGlyph, &XML::readChord, &XML::writeChord } },
            { BindingType::MouseDelta2D, { "mouseDelta", 0, kNoRebind, 0, 0, 0, kAnyDevice, InputDeviceType::Mouse, true, true, &Glyph::addMouseDelta,
                                           &Glyph::makeMouseLookGlyph, nullptr, &XML::readMouseDelta, &XML::writeMouseAxis } },
            { BindingType::Shortcut, { "bind", 1, 0, 1, 0, 1, InputDeviceType::Keyboard, kSlot0, false, false, nullptr,
                                       &Glyph::makeShortcutGlyph, nullptr, &XML::readBind, &XML::writeBind } },
            { BindingType::AnyKey, { "anyKey", 0, kNoRebind, 0, 0, 0, kAnyDevice, kSlot0, false, false, nullptr,
                                     &Glyph::makeAnyKeyGlyph, &Glyph::makeAnyButtonGlyph, &XML::readAnyKey, &XML::writeAnyKey } },
            { BindingType::VirtualJoystick2D, { "virtualJoystick", 1, kNoRebind, 0, 0, 0, InputDeviceType::Mouse, InputDeviceType::Mouse, false, true, nullptr,
                                                &Glyph::makeDragGlyph, nullptr, &XML::readVirtualJoystick, &XML::writeVirtualJoystick } },
            { BindingType::MouseWheel1D, { "mouseWheel", 0, kNoRebind, 0, 0, 0, kAnyDevice, InputDeviceType::Mouse, true, true, nullptr,
                                           &Glyph::makeMouseWheelGlyph, nullptr, &XML::readMouseWheel, &XML::writeMouseAxis } },
            { BindingType::GamepadGyro2D, { "gyro", 0, kNoRebind, 0, 0, 0, InputDeviceType::Gamepad, InputDeviceType::Gamepad, true, true, &Glyph::addGyro,
                                            nullptr, &Glyph::makeGyroGlyph, &XML::readGyro, &XML::writeGyro } },
        } );
        // clang-format on
    } // namespace

    const BindingTypes::TypeInfo* BindingTypes::find( BindingType type )
    {
        return type < BindingType::Count ? &kArrBindingTypeInfo[type] : nullptr;
    }

    const utf8* BindingTypes::toName( BindingType type )
    {
        const TypeInfo* pInfo = find( type );
        // 이름이 없으면 저장이 조용히 망가지므로, 모르는 종류는 빈 문자열로 눈에 띄게 둔다.
        return ( pInfo != nullptr ) ? pInfo->_pXMLName : "";
    }

    optional<BindingType> BindingTypes::fromName( string_view name )
    {
        for ( const BindingType type : EnumRange<BindingType>{} )
        {
            // string_view 오버로드를 쓴다. `name.data()` 는 널 종료가 보장되지 않는다.
            if ( StringUtil::equals( name, string_view{ kArrBindingTypeInfo[type]._pXMLName } ) )
                return type;
        }
        return nullopt;
    }

    optional<uint32> BindingTypes::findRebindSlotIndex( BindingType type )
    {
        const TypeInfo* pInfo = find( type );
        if ( pInfo == nullptr || pInfo->_rebindSlotIndex == kNoRebind )
            return nullopt;
        return pInfo->_rebindSlotIndex;
    }

    bool BindingTypes::canHoldSlot( BindingType type, const InputKey& slot )
    {
        const TypeInfo* pInfo = find( type );
        if ( pInfo == nullptr )
            return false;
        return pInfo->_slotDevice == kAnyDevice || pInfo->_slotDevice == slot._deviceType;
    }

    uint32 BindingTypes::getConflictSlotCount( BindingType type )
    {
        const TypeInfo* pInfo = find( type );
        return ( pInfo != nullptr ) ? pInfo->_conflictSlotCount : 0;
    }

    bool BindingTypes::isRelative( BindingType type )
    {
        const TypeInfo* pInfo = find( type );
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
        const BindingTypes::TypeInfo* pInfo = BindingTypes::find( _type );
        return pInfo != nullptr && pInfo->_pAddAxisValue != nullptr;
    }

    InputDeviceType ActionBinding::getDeviceType() const
    {
        const BindingTypes::TypeInfo* pInfo        = BindingTypes::find( _type );
        const bool                    bFixedDevice = pInfo != nullptr && pInfo->_readDevice != kSlot0;
        return bFixedDevice ? pInfo->_readDevice : _arrSlot[0]._deviceType;
    }
} // namespace sw

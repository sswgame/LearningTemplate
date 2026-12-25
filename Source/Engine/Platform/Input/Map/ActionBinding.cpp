#include "pch.h"

#include "Engine/Platform/Input/Map/ActionBinding.h"

#include "Core/Container/EnumArray.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/IInputDevice.h"

/**
 * @file ActionBinding.cpp
 * @brief 바인딩 종류 표(`BindingKinds` — XML 이름 · 충돌 슬롯 · 리바인드 슬롯 · 상대값)를 구현합니다.
 */

namespace sw
{
    namespace
    {
        /**
         * @brief `BindingKind` 한 종류에 딸린 값입니다.
         * @details 이 테이블에 없는 값은 종류마다 실제로 다른 것(어떤 특성을 읽고 쓰는가, 어떻게 평가하는가)이고,
         *          그것들은 각자의 switch 에 남는다(`default:` 없이 열거자를 다 적어 `-Werror=switch` 가 빠진 종류를 막는다).
         */
        struct BindingKindInfo
        {
            const utf8*     _pXMLName;          ///< 입력 맵 XML 의 바인딩 원소 이름입니다(`InputMapXML` 이 읽기 · 쓰기에 쓴다). 단축키는 `<bind modifier=…>` 라 단일 슬롯과 같다.
            uint32          _conflictSlotCount; ///< 키 충돌 검사가 훑을 슬롯 수입니다(0 이면 특정 키를 점유하지 않음).
            uint32          _rebindSlotIndex;   ///< 키 하나로 다시 잡을 때 바뀌는 슬롯입니다(`kNoRebind` 이면 키 하나로는 못 바꿈).
            bool            _bRelative;         ///< 이번 프레임의 이동량인지 나타냅니다. 묶지 않고, 액션 값 단계에서 반전하지 않습니다(`BindingKinds::isRelative`).
            InputDeviceKind _slotDevice;        ///< 슬롯이 받는 장치입니다. `Count` 면 아무 장치나 받는다(`BindingKinds::canHoldSlot`).
        };

        constexpr uint32          kNoRebind  = constant::invalid_index::kUint32; // 표 칸의 없음 — 밖으로는 `BindingKinds::findRebindSlotIndex` 가 optional 로 낸다
        constexpr InputDeviceKind kAnyDevice = InputDeviceKind::Count;

        // 종류를 추가하면 이 테이블에 한 줄을 더한다. 빠뜨리거나 순서를 틀리면 EnumArray::makeKeyed 이 컴파일을 막는다(이름과 충돌 슬롯 수가 여기서 온다).
        // 키보드 · 마우스 전용 칸은 파일 형식(`<chord>` · `<vector2d>` · `<virtualJoystick>`)이 슬롯을 키 · 마우스 버튼 이름으로만 적어서다.
        constexpr auto kArrBindingKindInfo = EnumArray<BindingKind, BindingKindInfo>::makeKeyed( {
            {       BindingKind::SingleSlot,                                { "bind", 1, 0, false, kAnyDevice }},
            {  BindingKind::Axis1DComposite,                      { "axis1d", 2, kNoRebind, false, kAnyDevice }},
            {BindingKind::Vector2DComposite,     { "vector2d", 4, kNoRebind, false, InputDeviceKind::Keyboard }},
            {   BindingKind::GamepadStick2D,                       { "stick", 0, kNoRebind, false, kAnyDevice }},
            {            BindingKind::Chord,                { "chord", 2, 1, false, InputDeviceKind::Keyboard }},
            {     BindingKind::MouseDelta2D,                   { "mouseDelta", 0, kNoRebind, true, kAnyDevice }},
            {         BindingKind::Shortcut,                 { "bind", 1, 0, false, InputDeviceKind::Keyboard }},
            {           BindingKind::AnyKey,                      { "anyKey", 0, kNoRebind, false, kAnyDevice }},
            {BindingKind::VirtualJoystick2D, { "virtualJoystick", 1, kNoRebind, false, InputDeviceKind::Mouse }},
            {     BindingKind::MouseWheel1D,                   { "mouseWheel", 0, kNoRebind, true, kAnyDevice }},
            {    BindingKind::GamepadGyro2D,           { "gyro", 0, kNoRebind, true, InputDeviceKind::Gamepad }},
        } );

        /** @brief 테이블에서 종류에 해당하는 줄을 찾습니다. 범위 밖이면 nullptr 입니다. */
        const BindingKindInfo* findBindingKindInfo( BindingKind kind )
        {
            return kind < BindingKind::Count ? &kArrBindingKindInfo[kind] : nullptr;
        }
    } // namespace

    const utf8* BindingKinds::toName( BindingKind kind )
    {
        const BindingKindInfo* pInfo = findBindingKindInfo( kind );
        // 이름이 없으면 저장이 조용히 망가지므로, 모르는 종류는 빈 문자열로 눈에 띄게 둔다.
        return ( pInfo != nullptr ) ? pInfo->_pXMLName : "";
    }

    BindingKind BindingKinds::fromName( string_view name )
    {
        for ( const BindingKind kind : EnumRange<BindingKind>{} )
        {
            // string_view 오버로드를 쓴다. `name.data()` 는 널 종료가 보장되지 않는다.
            if ( StringUtil::equals( name, string_view{ kArrBindingKindInfo[kind]._pXMLName } ) )
                return kind;
        }
        return BindingKind::Count;
    }

    optional<uint32> BindingKinds::findRebindSlotIndex( BindingKind kind )
    {
        const BindingKindInfo* pInfo = findBindingKindInfo( kind );
        if ( pInfo == nullptr || pInfo->_rebindSlotIndex == kNoRebind )
            return nullopt;
        return pInfo->_rebindSlotIndex;
    }

    bool BindingKinds::canHoldSlot( BindingKind kind, const InputKey& slot )
    {
        const BindingKindInfo* pInfo = findBindingKindInfo( kind );
        if ( pInfo == nullptr )
            return false;
        return pInfo->_slotDevice == kAnyDevice || pInfo->_slotDevice == slot._deviceKind;
    }

    uint32 BindingKinds::getConflictSlotCount( BindingKind kind )
    {
        const BindingKindInfo* pInfo = findBindingKindInfo( kind );
        return ( pInfo != nullptr ) ? pInfo->_conflictSlotCount : 0;
    }

    bool BindingKinds::isRelative( BindingKind kind )
    {
        const BindingKindInfo* pInfo = findBindingKindInfo( kind );
        return pInfo != nullptr && pInfo->_bRelative;
    }

    bool BindingKinds::isRelative( const ActionBinding& binding )
    {
        if ( isRelative( binding._kind ) )
            return true;
        return binding._kind == BindingKind::GamepadStick2D && ( binding._bScaleByDelta || binding._axisScale._x != 1.0f || binding._axisScale._y != 1.0f );
    }
} // namespace sw

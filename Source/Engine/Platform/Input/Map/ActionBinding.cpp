#include "pch.h"

#include "Engine/Platform/Input/Map/ActionBinding.h"

#include "Core/Container/EnumArray.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/IInputDevice.h"

/**
 * @file ActionBinding.cpp
 * @brief 바인딩 종류 표(`BindingTypes` — XML 이름 · 충돌 슬롯 · 리바인드 슬롯 · 상대값)를 구현합니다.
 */

namespace sw
{
    namespace
    {
        /**
         * @brief `BindingType` 한 종류에 딸린 값입니다(목록 `SW_BINDING_TYPE_LIST` 의 칸).
         * @details 이 테이블에 없는 값은 종류마다 실제로 다른 것(어떤 특성을 읽고 쓰는가, 어떻게 평가하는가)이고,
         *          그것들은 각자의 switch 에 남는다(`default:` 없이 열거자를 다 적어 `-Werror=switch` 가 빠진 종류를 막는다).
         */
        struct BindingTypeInfo
        {
            const utf8*     _pXMLName;          ///< 입력 맵 XML 의 바인딩 원소 이름입니다(`InputMapXML` 이 읽기 · 쓰기에 쓴다). 단축키는 `<bind modifier=…>` 라 단일 슬롯과 같다.
            uint32          _conflictSlotCount; ///< 키 충돌 검사가 훑을 슬롯 수입니다(0 이면 특정 키를 점유하지 않음).
            uint32          _rebindSlotIndex;   ///< 키 하나로 다시 잡을 때 바뀌는 슬롯입니다(`kNoRebind` 이면 키 하나로는 못 바꿈).
            bool            _bRelative;         ///< 이번 프레임의 이동량인지 나타냅니다. 묶지 않고, 액션 값 단계에서 반전하지 않습니다(`BindingTypes::isRelative`).
            InputDeviceType _slotDevice;        ///< 슬롯이 받는 장치입니다. `Count` 면 아무 장치나 받는다(`BindingTypes::canHoldSlot`).
        };

        constexpr uint32          kNoRebind  = constant::invalid_index::kUint32; // 표 칸의 없음 — 밖으로는 `BindingTypes::findRebindSlotIndex` 가 optional 로 낸다
        constexpr InputDeviceType kAnyDevice = InputDeviceType::Count;

        // 줄은 열거자와 같은 목록(`SW_BINDING_TYPE_LIST`, `ActionBinding.h`)에서 나온다 — 종류를 추가하면 그 목록의 한 줄이다.
        // clang-format off
#define SW_BINDING_TYPE_INFO( id, xmlName, conflictSlotCount, rebindSlotIndex, bRelative, slotDevice ) { BindingType::id, { xmlName, conflictSlotCount, rebindSlotIndex, bRelative, slotDevice } },
        constexpr auto kArrBindingTypeInfo = EnumArray<BindingType, BindingTypeInfo>::makeKeyed( { SW_BINDING_TYPE_LIST( SW_BINDING_TYPE_INFO ) } );
#undef SW_BINDING_TYPE_INFO
        // clang-format on

        /** @brief 테이블에서 종류에 해당하는 줄을 찾습니다. 범위 밖이면 nullptr 입니다. */
        const BindingTypeInfo* findBindingTypeInfo( BindingType type )
        {
            return type < BindingType::Count ? &kArrBindingTypeInfo[type] : nullptr;
        }
    } // namespace

    const utf8* BindingTypes::toName( BindingType type )
    {
        const BindingTypeInfo* pInfo = findBindingTypeInfo( type );
        // 이름이 없으면 저장이 조용히 망가지므로, 모르는 종류는 빈 문자열로 눈에 띄게 둔다.
        return ( pInfo != nullptr ) ? pInfo->_pXMLName : "";
    }

    BindingType BindingTypes::fromName( string_view name )
    {
        for ( const BindingType type : EnumRange<BindingType>{} )
        {
            // string_view 오버로드를 쓴다. `name.data()` 는 널 종료가 보장되지 않는다.
            if ( StringUtil::equals( name, string_view{ kArrBindingTypeInfo[type]._pXMLName } ) )
                return type;
        }
        return BindingType::Count;
    }

    optional<uint32> BindingTypes::findRebindSlotIndex( BindingType type )
    {
        const BindingTypeInfo* pInfo = findBindingTypeInfo( type );
        if ( pInfo == nullptr || pInfo->_rebindSlotIndex == kNoRebind )
            return nullopt;
        return pInfo->_rebindSlotIndex;
    }

    bool BindingTypes::canHoldSlot( BindingType type, const InputKey& slot )
    {
        const BindingTypeInfo* pInfo = findBindingTypeInfo( type );
        if ( pInfo == nullptr )
            return false;
        return pInfo->_slotDevice == kAnyDevice || pInfo->_slotDevice == slot._deviceType;
    }

    uint32 BindingTypes::getConflictSlotCount( BindingType type )
    {
        const BindingTypeInfo* pInfo = findBindingTypeInfo( type );
        return ( pInfo != nullptr ) ? pInfo->_conflictSlotCount : 0;
    }

    bool BindingTypes::isRelative( BindingType type )
    {
        const BindingTypeInfo* pInfo = findBindingTypeInfo( type );
        return pInfo != nullptr && pInfo->_bRelative;
    }

    bool BindingTypes::isRelative( const ActionBinding& binding )
    {
        if ( isRelative( binding._type ) )
            return true;
        return binding._type == BindingType::GamepadStick2D && ( binding._bScaleByDelta || binding._axisScale._x != 1.0f || binding._axisScale._y != 1.0f );
    }
} // namespace sw

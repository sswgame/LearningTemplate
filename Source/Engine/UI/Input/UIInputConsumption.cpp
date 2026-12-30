#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Map/InputTriggerEvaluator.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/WidgetTree/UIReply.h"

namespace sw
{
    namespace
    {
        struct UIInputConsumptionInternal
        {
            static bool isSlotDown( const InputSubsystem& input, const InputKey& slot )
            {
                const IInputDevice* pDevice = input.getDevice( slot._deviceType, slot._deviceIndex );
                return pDevice != nullptr && pDevice->isConnected() && pDevice->isControlDown( slot._controlIndex );
            }

            static uint8 makeStickBit( const ActionBinding& binding )
            {
                const uint32 bitIndex = static_cast<uint32>( binding._deviceIndex ) * 2u + ( binding._stick == GamepadStick::Right ? 1u : 0u );
                return bitIndex < 8u ? static_cast<uint8>( 1u << bitIndex ) : uint8{ 0 };
            }

            static float32 computeStickMagnitude( const InputSubsystem& input, uint8 padIndex, GamepadStick stick )
            {
                const GamepadDevice* pPad = input.getGamepad( padIndex );
                if ( pPad == nullptr || pPad->isConnected() == false )
                    return 0.0f;
                const float2 value = stick == GamepadStick::Right ? pPad->getRightStick() : pPad->getLeftStick();
                return MathUtil::sqrt( value._x * value._x + value._y * value._y );
            }

            /** @brief 스틱이 소비할 만큼 기울었는지입니다. 이 아래로 돌아오면 놓은 것으로 본다(엔진 입력 설정 `_uiStickReleaseMagnitude`). */
            static bool isStickTilted( const InputSubsystem& input, uint8 padIndex, GamepadStick stick )
            {
                return computeStickMagnitude( input, padIndex, stick ) >= input.getTriggerRules().getSettings()._uiStickReleaseMagnitude;
            }
        };
    } // namespace

    UIInputRouter::Consumption::Consumption()
        : _listConsumedSlot{}
        , _consumedStickMask{ 0 }
    {
    }

    void UIInputRouter::Consumption::update( const InputSubsystem& input )
    {
        // 뗀 프레임은 남기고(뗌으로 발화하는 액션도 막는다) 그 다음 프레임에 뺀다. 그 사이 다시 눌렀으면 새 누름이므로 뺀다.
        VectorUtil::removeIf( _listConsumedSlot, [&input]( ConsumedSlot& entry )
        {
            if ( entry._bReleased == SW_TRUE )
                return true;
            if ( UIInputConsumptionInternal::isSlotDown( input, entry._slot ) == false )
                entry._bReleased = SW_TRUE;
            return false;
        } );
        for ( uint32 bitIndex = 0; bitIndex < 8u; ++bitIndex )
        {
            const uint8 bit = static_cast<uint8>( 1u << bitIndex );
            if ( ( _consumedStickMask & bit ) == 0 )
                continue;
            const GamepadStick stick = ( bitIndex % 2u ) == 1u ? GamepadStick::Right : GamepadStick::Left;
            if ( UIInputConsumptionInternal::isStickTilted( input, static_cast<uint8>( bitIndex / 2u ), stick ) == false )
                _consumedStickMask = static_cast<uint8>( _consumedStickMask & ~bit );
        }
    }

    void UIInputRouter::Consumption::consumeAction( const InputMap& inputMap, const InputSubsystem& input, const hashed_string& action )
    {
        const uint32 bindingCount = inputMap.getDef().getBindingCount( action );
        for ( uint32 bindIndex = 0; bindIndex < bindingCount; ++bindIndex )
        {
            const ActionBinding* pBinding = inputMap.getDef().getBinding( action, bindIndex );
            if ( pBinding == nullptr )
                continue;
            if ( pBinding->_type == BindingType::GamepadStick2D )
            {
                if ( UIInputConsumptionInternal::isStickTilted( input, pBinding->_deviceIndex, pBinding->_stick ) )
                    _consumedStickMask = static_cast<uint8>( _consumedStickMask | UIInputConsumptionInternal::makeStickBit( *pBinding ) );
                continue;
            }
            const BindingTypes::TypeInfo& info = *BindingTypes::find( pBinding->_type ); // 맵의 바인딩은 표의 종류만 든다
            for ( uint32 slotIndex = info._consumeSlotFirst; slotIndex < info._consumeSlotFirst + info._consumeSlotCount; ++slotIndex )
            {
                const InputKey& slot = pBinding->_arrSlot[slotIndex];
                if ( UIInputConsumptionInternal::isSlotDown( input, slot ) )
                    consumeSlot( slot );
            }
        }
    }

    void UIInputRouter::Consumption::consumeMouseButton( const UIPointerEvent& event )
    {
        const InputKey slot = InputKey::fromMouseButton( event._button );
        consumeSlot( slot );
        if ( event._type != UIPointerEventType::Up )
            return;
        for ( ConsumedSlot& entry : _listConsumedSlot )
        {
            if ( entry._slot == slot )
                entry._bReleased = SW_TRUE; // 뗀 프레임 — 다음 update 에서 빠진다
        }
    }

    bool UIInputRouter::Consumption::isActionConsumed( const InputMap& inputMap, const InputSubsystem& input, const hashed_string& action ) const
    {
        if ( hasConsumedInput() == false )
            return false;
        bool         bSawConsumed = false;
        bool         bSawFree     = false;
        const uint32 bindingCount = inputMap.getDef().getBindingCount( action );
        for ( uint32 bindIndex = 0; bindIndex < bindingCount; ++bindIndex )
        {
            const ActionBinding* pBinding = inputMap.getDef().getBinding( action, bindIndex );
            if ( pBinding == nullptr )
                continue;
            if ( pBinding->_type == BindingType::GamepadStick2D )
            {
                const bool bConsumed = ( _consumedStickMask & UIInputConsumptionInternal::makeStickBit( *pBinding ) ) != 0;
                const bool bTilted   = UIInputConsumptionInternal::isStickTilted( input, pBinding->_deviceIndex, pBinding->_stick );
                bSawConsumed         = bSawConsumed || bConsumed;
                bSawFree             = bSawFree || ( bTilted && bConsumed == false );
                continue;
            }
            const BindingTypes::TypeInfo& info = *BindingTypes::find( pBinding->_type ); // 맵의 바인딩은 표의 종류만 든다
            for ( uint32 slotIndex = info._consumeSlotFirst; slotIndex < info._consumeSlotFirst + info._consumeSlotCount; ++slotIndex )
            {
                const InputKey& slot = pBinding->_arrSlot[slotIndex];
                // 소비된 슬롯은 뗀 프레임까지 "소비된 쪽" 으로 센다. 소비되지 않은 슬롯은 눌려 있을 때만 "보이는 쪽" 으로 센다.
                if ( isSlotOrCursorConsumed( slot, input ) )
                    bSawConsumed = true;
                else if ( UIInputConsumptionInternal::isSlotDown( input, slot ) )
                    bSawFree = true;
            }
        }
        return bSawConsumed && bSawFree == false;
    }

    bool UIInputRouter::Consumption::isSlotConsumed( const InputKey& slot ) const
    {
        return VectorUtil::containsBy<&ConsumedSlot::_slot>( _listConsumedSlot, slot );
    }

    bool UIInputRouter::Consumption::isSlotOrCursorConsumed( const InputKey& slot, const InputSubsystem& input ) const
    {
        if ( isSlotConsumed( slot ) )
            return true;
        const VirtualCursor& cursor = input.getVirtualCursor();
        if ( cursor.isEnabled() == false || slot._deviceType != InputDeviceType::Mouse )
            return false;
        if ( slot._controlIndex == static_cast<uint16>( MouseButton::Left ) )
            return isSlotConsumed( InputKey::fromGamepadButton( VirtualCursorSettings::kPrimaryButton, VirtualCursorSettings::kPadIndex ) );
        if ( slot._controlIndex == static_cast<uint16>( MouseButton::Right ) )
            return isSlotConsumed( InputKey::fromGamepadButton( VirtualCursorSettings::kSecondaryButton, VirtualCursorSettings::kPadIndex ) );
        return false;
    }

    void UIInputRouter::Consumption::clear()
    {
        _listConsumedSlot.clear();
        _consumedStickMask = 0;
    }

    void UIInputRouter::Consumption::consumeSlot( const InputKey& slot )
    {
        for ( ConsumedSlot& entry : _listConsumedSlot )
        {
            if ( entry._slot == slot )
            {
                entry._bReleased = SW_FALSE;
                return;
            }
        }
        _listConsumedSlot.push_back( ConsumedSlot{ slot, SW_FALSE } );
    }
} // namespace sw

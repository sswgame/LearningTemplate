#include "pch.h"

#include "Engine/Platform/Input/InputCapturedControls.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/Device/KeyboardDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"

namespace sw
{
    namespace
    {
        struct InputCapturedControlsInternal
        {
            static constexpr uint32 kLeftTriggerBit  = EnumUtil::bit<uint32>( GamepadButton::Count );
            static constexpr uint32 kRightTriggerBit = kLeftTriggerBit << 1;

            /** @brief 컨트롤 하나의 가림 비트입니다(버튼은 열거자 번호, 트리거는 버튼 뒤 두 비트). 모르는 컨트롤은 0 입니다. */
            static uint32 makeGamepadControlBit( uint16 controlIndex )
            {
                if ( controlIndex == GamepadDevice::kLeftTriggerControl )
                    return kLeftTriggerBit;
                if ( controlIndex == GamepadDevice::kRightTriggerControl )
                    return kRightTriggerBit;
                if ( controlIndex < static_cast<uint16>( GamepadButton::Count ) )
                    return 1u << controlIndex;
                return 0;
            }

            /** @brief 패드 하나에서 눌려 있는 컨트롤(버튼과 두 트리거)의 비트를 모읍니다. 패드가 없으면 0 입니다. */
            static uint32 collectDownMask( const GamepadDevice* pPad )
            {
                if ( pPad == nullptr )
                    return 0;
                uint32 mask = 0;
                for ( uint16 control = 0; control < kEnumCount<GamepadButton>; ++control )
                {
                    if ( pPad->isControlDown( control ) )
                        mask |= makeGamepadControlBit( control );
                }
                if ( pPad->isControlDown( GamepadDevice::kLeftTriggerControl ) )
                    mask |= kLeftTriggerBit;
                if ( pPad->isControlDown( GamepadDevice::kRightTriggerControl ) )
                    mask |= kRightTriggerBit;
                return mask;
            }
        };
    } // namespace

    InputCapturedControls::InputCapturedControls()
        : _arrKeyMask{}
        , _arrGamepadMask{}
    {
    }

    void InputCapturedControls::trackKeyPress( Key key, bool bGameOwnsKeyboard )
    {
        const size_t keyIndex = static_cast<size_t>( key );
        if ( keyIndex >= kEnumCount<Key> )
            return;
        const uint64 keyBit = uint64{ 1 } << ( keyIndex % kKeyMaskWordBits );
        if ( bGameOwnsKeyboard )
            _arrKeyMask[keyIndex / kKeyMaskWordBits] &= ~keyBit;
        else
            _arrKeyMask[keyIndex / kKeyMaskWordBits] |= keyBit;
    }

    void InputCapturedControls::captureHeldGamepadControls( const InputSubsystem& input )
    {
        for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
        {
            _arrGamepadMask[padIndex] |= InputCapturedControlsInternal::collectDownMask( input.getGamepad( padIndex ) );
        }
    }

    void InputCapturedControls::releaseKeys( const InputSubsystem& input )
    {
        const KeyboardDevice* const pKeyboard = input.getKeyboard();
        if ( pKeyboard == nullptr )
            return;
        for ( size_t wordIndex = 0; wordIndex < kKeyMaskWordCount; ++wordIndex )
        {
            MathUtil::forEachSetBit( _arrKeyMask[wordIndex], [this, pKeyboard, wordIndex]( uint32 bitIndex )
            {
                const Key key = static_cast<Key>( wordIndex * kKeyMaskWordBits + bitIndex );
                if ( pKeyboard->isKeyDown( key ) == false )
                    _arrKeyMask[wordIndex] &= ~( uint64{ 1 } << bitIndex );
            } );
        }
    }

    void InputCapturedControls::releaseGamepadControls( const InputSubsystem& input )
    {
        for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
        {
            if ( _arrGamepadMask[padIndex] != 0 )
                _arrGamepadMask[padIndex] &= InputCapturedControlsInternal::collectDownMask( input.getGamepad( padIndex ) );
        }
    }

    void InputCapturedControls::clear()
    {
        for ( uint64& word : _arrKeyMask )
        {
            word = 0;
        }
        for ( uint32& mask : _arrGamepadMask )
        {
            mask = 0;
        }
    }

    bool InputCapturedControls::isKeyCaptured( Key key ) const
    {
        const size_t keyIndex = static_cast<size_t>( key );
        return keyIndex < kEnumCount<Key> && ( _arrKeyMask[keyIndex / kKeyMaskWordBits] & ( uint64{ 1 } << ( keyIndex % kKeyMaskWordBits ) ) ) != 0;
    }

    bool InputCapturedControls::isGamepadControlCaptured( uint32 padIndex, uint16 controlIndex ) const
    {
        return padIndex < kMaxGamepadSlot && ( _arrGamepadMask[padIndex] & InputCapturedControlsInternal::makeGamepadControlBit( controlIndex ) ) != 0;
    }
} // namespace sw

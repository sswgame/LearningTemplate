/**
 * @file InputSubsystemAndroid.cpp
 * @brief Android 의 입력 플랫폼 훅 가운데 Android 만의 것(`AKEYCODE_*` 키 · 패드 키와 `AMOTION_EVENT_AXIS_*` 축)입니다. 웹과 같은 훅은 `PlatformInputSubsystem.cpp` 에 있습니다.
 */
#include "pch.h"

#include "Engine/Platform/Input/Core/InputKeyTable.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/PlatformInputConverter.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Platform/Window/PlatformInputEvent.h"

#include <android/input.h>

namespace sw
{
    namespace
    {
        struct InputSubsystemAndroidInternal
        {
            /** @brief 해트 축 하나(@p value)를 D패드 두 버튼(@p negative · @p positive)의 원시 이벤트로 냅니다 — 해트 값 하나가 두 버튼의 상태를 다 정한다. */
            static void postHatAxis( InputSubsystem& input, float32 value, GamepadButton negative, GamepadButton positive, uint8 padIndex )
            {
                bool bNegative = false;
                bool bPositive = false;
                PlatformGamepadLayout::splitHatAxis( value, bNegative, bPositive );
                input.postRawEvent( bNegative ? RawInputEvent::makeGamepadButtonDown( negative, padIndex ) : RawInputEvent::makeGamepadButtonUp( negative, padIndex ) );
                input.postRawEvent( bPositive ? RawInputEvent::makeGamepadButtonDown( positive, padIndex ) : RawInputEvent::makeGamepadButtonUp( positive, padIndex ) );
            }

            /** @brief 패드 축 하나를 원시 이벤트의 축 번호(`GamepadDevice::Axis`)로 냅니다. */
            static void postEngineAxis( InputSubsystem& input, GamepadDevice::Axis axis, float32 value, uint8 padIndex )
            {
                input.postRawEvent( RawInputEvent::makeGamepadAxis( static_cast<uint16>( axis ), value, padIndex ) );
            }

            /** @brief 패드 축 하나를 엔진 축 · D패드로 옮겨 원시 이벤트로 냅니다. 엔진이 쓰지 않는 축은 버린다. */
            static void postGamepadAxis( InputSubsystem& input, int32 axis, float32 value, uint8 padIndex )
            {
                switch ( axis )
                {
                    case AMOTION_EVENT_AXIS_X:
                        postEngineAxis( input, GamepadDevice::Axis::LeftX, value, padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_Y:
                        postEngineAxis( input, GamepadDevice::Axis::LeftY, PlatformGamepadLayout::toEngineStickY( value ), padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_Z:
                        postEngineAxis( input, GamepadDevice::Axis::RightX, value, padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_RZ:
                        postEngineAxis( input, GamepadDevice::Axis::RightY, PlatformGamepadLayout::toEngineStickY( value ), padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_LTRIGGER: // 창이 BRAKE 와 합쳐 보낸다(`AndroidWindow::queueGamepadMotion`)
                        postEngineAxis( input, GamepadDevice::Axis::LeftTrigger, value, padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_RTRIGGER: // GAS 와 합쳐 보낸다
                        postEngineAxis( input, GamepadDevice::Axis::RightTrigger, value, padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_HAT_X:
                        postHatAxis( input, value, GamepadButton::DPadLeft, GamepadButton::DPadRight, padIndex );
                        break;
                    case AMOTION_EVENT_AXIS_HAT_Y:
                        postHatAxis( input, value, GamepadButton::DPadUp, GamepadButton::DPadDown, padIndex );
                        break;
                    default:
                        break;
                }
            }
        };
    } // namespace

    Key PlatformInputConverter::toKey( const PlatformInputEvent& event )
    {
        return InputKeyTable::mapAndroidKeyCode( event._keyCode );
    }

    void PlatformInputConverter::postGamepadEvent( InputSubsystem& input, const PlatformInputEvent& event )
    {
        const uint8 padIndex = static_cast<uint8>( event._pointerIndex );
        if ( event._type == PlatformInputType::GamepadAxis )
        {
            InputSubsystemAndroidInternal::postGamepadAxis( input, event._keyCode, event._wheel, padIndex );
            return;
        }
        const optional<GamepadButton> button = InputKeyTable::mapAndroidGamepadKeyCode( event._keyCode );
        if ( button.has_value() )
            input.postRawEvent( event._type == PlatformInputType::GamepadKeyDown ? RawInputEvent::makeGamepadButtonDown( *button, padIndex ) : RawInputEvent::makeGamepadButtonUp( *button, padIndex ) );
    }

    void InputSubsystem::registerPlatformGamepads()
    {
        registerGamepadSlots(); // 창이 연결(`GamepadDevice::setHardwareConnected`)과 원시 이벤트를 밀어 준다
    }
} // namespace sw

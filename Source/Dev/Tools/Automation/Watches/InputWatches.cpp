/**
 * @file InputWatches.cpp
 * @brief 입력 관리자의 자동화 감시 값입니다 — `Input.OSDeviceInputBlocked` · `Input.VirtualCursorEnabled` · `Input.MouseX` · `Input.MouseY` · `Input.RawMouseEvents` · `Input.MouseLockActive` · `Input.WindowFocused` · `Input.TriggerEffect`.
 * @details 입력 폴더(층 3)는 감시 값 레지스트리(`Automation/Watch`, 층 5)보다 아래라 이 파일만 층 표에 파일 키(층 5)로 올려 주인 곁에서 등록합니다. 읽기는 `InputSubsystem` 의 공개 getter 뿐입니다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Platform/Input/Devices/GamepadDevice.h"
#include "Engine/Platform/Input/Devices/MouseDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 입력 관리자가 켜짐 · 꺼짐으로 답하는 감시 값입니다(켜짐이 1). 엔진 서비스가 묶이기 전이면 값이 없다. */
        template <bool ( InputSubsystem::*kRead )() const>
        [[nodiscard]] bool tryGetInputFlag( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const InputSubsystem* const pInput = engine::findSubsystem<InputSubsystem>();
            if ( pInput == nullptr )
                return false;
            outValue = ( pInput->*kRead )() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 감시 값 `Input.VirtualCursorEnabled` 입니다. 패드 가상 커서가 켜져 있으면 1 입니다(명령형 디렉터가 플레이 동안 켠다). */
        [[nodiscard]] bool tryGetVirtualCursorEnabled( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const InputSubsystem* const pInput = engine::findSubsystem<InputSubsystem>();
            if ( pInput == nullptr )
                return false;
            outValue = pInput->getVirtualCursor().isEnabled() ? 1.0 : 0.0;
            return true;
        }

        /** @brief 감시 값 `Input.MouseX` · `Input.MouseY` 입니다. 마우스(가상 커서가 옮긴 것 포함)의 창 클라이언트 픽셀 위치입니다. */
        template <int32 int2::* kAxis>
        [[nodiscard]] bool tryGetMousePosition( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const InputSubsystem* const pInput = engine::findSubsystem<InputSubsystem>();
            const MouseDevice* const    pMouse = pInput != nullptr ? pInput->getMouse() : nullptr;
            if ( pMouse == nullptr )
                return false;
            outValue = static_cast<float64>( pMouse->getPosition().*kAxis );
            return true;
        }

        /** @brief 감시 값 `Input.RawMouseEvents` 입니다. OS 에서 받은 원시 마우스 이동 보고 수입니다(Win32 WM_INPUT — 커서 잠금 중에만 등록한다). 늘기만 한다. */
        [[nodiscard]] bool tryGetRawMouseEvents( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const InputSubsystem* const pInput = engine::findSubsystem<InputSubsystem>();
            if ( pInput == nullptr )
                return false;
            outValue = static_cast<float64>( pInput->getRawMouseEventCount().get() );
            return true;
        }

        /**
         * @brief 감시 값 `Input.TriggerEffect` 입니다. 0 번 패드의 방아쇠(`key` 가 `Left` · `Right`)에 걸린 적응형 효과의 종류 이름입니다.
         * @details 패드는 연결되지 않아도 걸어 둔 값을 들고 있어(`GamepadDevice::getTriggerEffect`) 장치 없는 시나리오가 게임이 건 효과를 본다. 모르는 `key` 면 값이 없다.
         */
        [[nodiscard]] bool tryGetTriggerEffect( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
        {
            const InputSubsystem* const    pInput  = engine::findSubsystem<InputSubsystem>();
            const GamepadDevice* const     pPad    = pInput != nullptr ? pInput->getGamepad( 0 ) : nullptr;
            const optional<GamepadTrigger> trigger = tryParseEnum<GamepadTrigger>( query._key );
            if ( pPad == nullptr || trigger.has_value() == false )
                return false;
            outValue.setEnum( pPad->getTriggerEffect( *trigger )._mode );
            return true;
        }
    } // namespace

    // 무인 자동화가 사람의 마우스와 키보드를 창 메시지 단계에서 버리는 중이면 1 이다.
    SW_AUTOMATION_WATCH( inputOSDeviceInputBlocked, "Input.OSDeviceInputBlocked", "1 while unattended automation drops the person's mouse and keyboard window events",
                         &tryGetInputFlag<&InputSubsystem::isOSDeviceInputBlocked>, Simulation );
    SW_AUTOMATION_WATCH( inputVirtualCursorEnabled, "Input.VirtualCursorEnabled", "1 while the gamepad virtual cursor is on (command directors turn it on for play)",
                         &tryGetVirtualCursorEnabled, Simulation );
    SW_AUTOMATION_WATCH( inputMouseX, "Input.MouseX", "Mouse pointer X in window client pixels (the gamepad virtual cursor moves it too)", &tryGetMousePosition<&int2::_x>, Simulation );
    SW_AUTOMATION_WATCH( inputMouseY, "Input.MouseY", "Mouse pointer Y in window client pixels (the gamepad virtual cursor moves it too)", &tryGetMousePosition<&int2::_y>, Simulation );
    SW_AUTOMATION_WATCH( inputRawMouseEvents, "Input.RawMouseEvents", "Raw mouse motion reports the OS delivered so far (Win32 WM_INPUT, registered only while the cursor is locked); only grows",
                         &tryGetRawMouseEvents, Simulation );
    // 시나리오가 잠금 · 풀림(`InputSubsystem::isMouseLockActive`)과 보낸 포커스 메시지의 처리를 고정 대기 없이 기다린다.
    SW_AUTOMATION_WATCH( inputMouseLockActive, "Input.MouseLockActive", "1 while the engine wants the OS mouse lock on (a lock mode is requested and the game owns the pointer)",
                         &tryGetInputFlag<&InputSubsystem::isMouseLockActive>, Simulation );
    SW_AUTOMATION_WATCH( inputWindowFocused, "Input.WindowFocused", "1 while the input manager holds window focus (updated by focus messages; true without a window)",
                         &tryGetInputFlag<&InputSubsystem::isWindowFocused>, Simulation );
    // 시나리오가 무기 · 상태에 따라 게임이 건 방아쇠 효과를 장치 없이 본다.
    SW_AUTOMATION_QUERY_WATCH( inputTriggerEffect, "Input.TriggerEffect", "GamepadTriggerEffectMode name of the adaptive effect held on a trigger of gamepad 0 (key: Left or Right)",
                               &tryGetTriggerEffect, false, true, Simulation );
} // namespace sw

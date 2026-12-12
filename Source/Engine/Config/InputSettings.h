/**
 * @file InputSettings.h
 * @brief 입력 판정의 시간 · 거리 문턱, 스틱 바인딩의 기본 데드존, 패드 트리거 문턱, 가상 커서 응답입니다. 값은 엔진 설정(`Config/Engine/EngineConfig.json` 의 `_input`)에 있고 이 헤더는 모양만 둡니다(언리얼 `UInputSettings` 자리).
 * @details 입력 맵 파일은 이 값을 적지 못한다. 읽은 값은 `InputSubsystem::initialize` 가 받아 `InputTriggerRules` 를 만들고, 그 서비스에 붙은 맵이 모두 같은 문턱으로 판정한다.
 *          발화 규칙 헤더(`InputTriggerRules.h`)가 엔진 설정 전체를 끌어오지 않게 섹션 형식만 따로 둔다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    /**
     * @struct InputSettings
     * @brief 입력 판정 문턱입니다(모든 칸이 필수). 빠진 칸은 엔진 설정 읽기 오류다.
     */
    REFLECT()
    struct SW_API InputSettings
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.05, Max = 2.0, Tooltip = "Longest gap between the two presses of a double click (also the DoubleTap and MultiTap window of a binding without its own time)", Units = s )
        Duration _doubleClickSeconds{};
        PROPERTY( Required, Min = 0.0, Max = 64.0, Tooltip = "Pointer travel in pixels allowed between the two presses of a mouse double click" )
        float32 _doubleClickMaxDistance{ 0.0f };
        PROPERTY( Required, Min = 0.0, Max = 64.0, Tooltip = "Pointer travel in pixels that turns a press into a drag (Click and Drag triggers, editor UI)" )
        float32 _dragThreshold{ 0.0f };
        PROPERTY( Required, Min = 0.05, Max = 10.0, Tooltip = "Hold time of HoldThreshold and HoldAndRelease bindings without their own time", Units = s )
        Duration _holdThresholdSeconds{};
        PROPERTY( Required, Min = 0.01, Max = 2.0, Tooltip = "Longest press that still counts as a Tap for a binding without its own time", Units = s )
        Duration _tapMaxSeconds{};
        PROPERTY( Required, Min = 0.01, Max = 2.0, Tooltip = "Interval between Pulse fires for a binding without its own time", Units = s )
        Duration _pulseIntervalSeconds{};
        PROPERTY( Required, Min = 0.01, Max = 2.0, Tooltip = "Delay before a held Repeat binding starts repeating (UI navigation)", Units = s )
        Duration _navRepeatDelaySeconds{};
        PROPERTY( Required, Min = 0.01, Max = 2.0, Tooltip = "Interval between Repeat fires once repeating", Units = s )
        Duration _navRepeatRateSeconds{};
        PROPERTY( Required, Min = 0.0, Max = 0.9, Tooltip = "Inner deadzone of a gamepad stick binding that does not write its own deadzone" )
        float32 _stickDeadzone{ 0.0f };
        PROPERTY( Required, Min = 0.0, Max = 0.5, Tooltip = "Gamepad trigger travel below this reads as zero (filters resting noise)" )
        float32 _triggerDeadzone{ 0.0f };
        PROPERTY( Required, Min = 0.05, Max = 1.0, Tooltip = "Gamepad trigger travel at which the trigger counts as a pressed button" )
        float32 _triggerPressThreshold{ 0.0f };
        PROPERTY( Required, Min = 1.0, Max = 10000.0, Tooltip = "Virtual cursor speed in pixels per second with the stick fully tilted" )
        float32 _virtualCursorSpeed{ 0.0f };
        PROPERTY( Required, Min = 0.0, Max = 0.9, Tooltip = "Inner deadzone of the stick that moves the virtual cursor" )
        float32 _virtualCursorDeadzone{ 0.0f };
        PROPERTY( Required, Min = 1.0, Max = 4.0, Tooltip = "Response curve exponent of the virtual cursor stick (above 1 gives finer control near the center)" )
        float32 _virtualCursorExponent{ 0.0f };
        PROPERTY( Required, Min = 0.01, Max = 1.0, Tooltip = "Left stick tilt above which the gamepad becomes the active device (button glyphs switch to the pad)" )
        float32 _activeDeviceStickMagnitude{ 0.0f };
        PROPERTY( Required, Min = 0.01, Max = 1.0, Tooltip = "Trigger travel above which the gamepad becomes the active device (button glyphs switch to the pad)" )
        float32 _activeDeviceTriggerMagnitude{ 0.0f };
        PROPERTY( Required, Min = 0.01, Max = 1.0, Tooltip = "Gamepad axis value at which UI switches to navigation mode (smaller stick drift does not)" )
        float32 _uiNavigationAxisMagnitude{ 0.0f };
        PROPERTY( Required, Min = 0.01, Max = 1.0, Tooltip = "Stick tilt at which UI stick navigation moves focus one step" )
        float32 _uiStickNavigateMagnitude{ 0.0f };
        PROPERTY( Required, Min = 0.01, Max = 1.0, Tooltip = "Stick tilt below which a stick consumed by UI counts as released and reaches the game again" )
        float32 _uiStickReleaseMagnitude{ 0.0f };

        /**
         * @brief 짝을 이루는 문턱의 순서를 봅니다(`EngineConfig::validate` 가 부른다). 칸 하나의 범위는 `PROPERTY( Min/Max )` 가 본다.
         * @details 뗌 문턱이 누름 문턱 이상이면 같은 기울기에서 누름 · 뗌이 틱마다 번갈아 난다(이력 폭 없음). 트리거 누름 문턱이 데드존 이하면 쉬는 잡음이 누름이 된다.
         */
        void validate( ValidationContext& context ) const;
    };
} // namespace sw

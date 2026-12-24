/**
 * @file HidPadState.h
 * @brief HID 로 직접 읽는 패드(DualShock 4 · DualSense · Switch Pro)가 입력 보고에서 뽑은 상태입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /** @brief 입력 보고 하나의 패드 상태입니다. 스틱은 [-1, 1](위가 +), 트리거는 [0, 1], 각속도는 센서 좌표의 도/초(`GamepadDevice::setSensorGyro`)입니다. */
    struct HidPadState
    {
        float3  _sensorGyro{};
        float2  _leftStick{};
        float2  _rightStick{};
        float32 _leftTrigger{ 0.0f };
        float32 _rightTrigger{ 0.0f };
        uint32  _buttonMask{ 0 }; ///< `1 << GamepadButton` 비트
    };
} // namespace sw

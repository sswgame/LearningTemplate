/**
 * @file GamepadButton.h
 * @brief 디지털 게임패드 버튼 열거형과 이름 읽기입니다(플랫폼 래퍼와 분리). 이름 쓰기는 getEnumName 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @brief 게임패드 슬롯 수입니다. XInput 규격이 네 개이고, 조이스틱도 `js0`~`js3` 로 맞춥니다.
     * @details 패드 번호의 범위는 이 상수 하나가 정한다. 슬롯을 만드는 `InputSubsystem` 와 파일의 `pad` 속성을 읽는 `InputMap` 이 같이 쓴다.
     */
    inline constexpr uint32 kMaxGamepadSlot = 4;
    /** @brief 파일의 `pad` 속성이 받는 가장 큰 번호입니다(`PROPERTY( Max = … )` 가 읽는 자리에서 범위 밖을 거절한다). */
    inline constexpr int32 kMaxGamepadPadIndex = static_cast<int32>( kMaxGamepadSlot ) - 1;

    /** @brief InputMap 이 쓰는 디지털 게임패드 버튼입니다. */
    ENUM( Invalid = Count )
    enum class GamepadButton : uint8
    {
        A = 0,
        B,
        X,
        Y,
        DPadUp,
        DPadDown,
        DPadLeft,
        DPadRight,
        Start,
        Back,
        LeftShoulder,
        RightShoulder,
        LeftThumb,
        RightThumb,
        Count
    };

    /** @brief 이름(열거자 철자 그대로)의 GamepadButton 입니다. 모르는 이름이거나 엔진 서비스가 없으면 Count 입니다(`Key.h` 와 같은 꼴). */
    SW_API GamepadButton findGamepadButtonByName( string_view name );
} // namespace sw

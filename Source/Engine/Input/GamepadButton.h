/**
 * @file GamepadButton.h
 * @brief 디지털 게임패드 버튼 열거형과 이름 변환입니다(플랫폼 래퍼와 분리).
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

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

    /** @brief GamepadButton 을 안정적인 열거형 이름으로 바꿉니다. Count 나 범위 밖이면 nullptr 입니다(열거형 옆 자유 함수 — `Key.h` 와 같은 꼴). */
    SW_API const utf8* getGamepadButtonName( GamepadButton button );
    /** @brief 대소문자를 무시하고 열거형 이름을 GamepadButton 으로 바꿉니다. 모르는 이름이면 Count 입니다. */
    SW_API GamepadButton findGamepadButtonByName( string_view name );
} // namespace sw

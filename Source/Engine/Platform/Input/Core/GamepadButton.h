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

    /** @brief 아날로그 방아쇠 한쪽입니다(`GamepadDevice::setTriggerEffect`). 값은 배열 번호로도 씁니다. */
    ENUM()
    enum class GamepadTrigger : uint8
    {
        Left = 0,
        Right,
    };

    /** @brief 적응형 방아쇠가 내는 힘의 종류입니다. */
    ENUM()
    enum class GamepadTriggerEffectMode : uint8
    {
        Off = 0,
        Feedback,  ///< `_start` 부터 끝까지 `_strength` 로 버틴다
        Weapon,    ///< `_start` 와 `_end` 사이에서 버티다 `_end` 를 지나면 풀린다(총 방아쇠의 걸림)
        Vibration, ///< `_start` 부터 `_frequency` 로 떤다
    };

    /**
     * @struct GamepadTriggerEffect
     * @brief 적응형 방아쇠(DualSense) 한쪽의 효과입니다. 위치 · 세기는 [0, 1] 이고 패드가 제 눈금으로 옮깁니다.
     * @details 언리얼 `UInputDeviceTriggerFeedbackProperty` · `UInputDeviceTriggerResistanceProperty` · `UInputDeviceTriggerVibrationProperty` 의 세 갈래와 같은 값이다.
     *          다시 둘 때까지 패드에 남으므로 무기를 바꾸거나 메뉴로 나갈 때 `Off` 로 되돌린다.
     */
    struct GamepadTriggerEffect
    {
        GamepadTriggerEffectMode _mode{ GamepadTriggerEffectMode::Off };
        float32                  _start{ 0.0f };     ///< 효과가 시작하는 당김 위치
        float32                  _end{ 1.0f };       ///< `Weapon` 만: 걸림이 풀리는 당김 위치
        float32                  _strength{ 0.0f };  ///< 버티는 힘 · 떨림의 세기. 0 이면 `Off` 와 같다
        float32                  _frequency{ 0.0f }; ///< `Vibration` 만: 떨림 주파수(Hz)

        bool operator==( const GamepadTriggerEffect& other ) const
        {
            const bool bSameRange = _start == other._start && _end == other._end;
            const bool bSameForce = _strength == other._strength && _frequency == other._frequency;
            return _mode == other._mode && bSameRange && bSameForce;
        }
        bool operator!=( const GamepadTriggerEffect& other ) const { return ( *this == other ) == false; }
    };
} // namespace sw

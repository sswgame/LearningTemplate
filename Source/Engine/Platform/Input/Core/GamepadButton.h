/**
 * @file GamepadButton.h
 * @brief 디지털 게임패드 버튼 열거형과 이름 읽기입니다(플랫폼 래퍼와 분리). 이름 쓰기는 getEnumName 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"

#include "Foundation/Reflection/ReflectionMacros.h"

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
    ENUM()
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
        Count,
    };

    /** @brief 이름(열거자 철자 그대로)의 GamepadButton 입니다. 모르는 이름이거나 엔진 서비스가 없으면 비어 있습니다(`Key.h` 와 같은 꼴). */
    SW_API optional<GamepadButton> findGamepadButtonByName( string_view name );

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
     *          다시 둘 때까지 패드에 남는다. 게임은 패드에 직접 두지 않고 `InputSubsystem::claimTriggerEffects` 로 걸어, 구독이 풀릴 때 꺼지게 한다.
     *          칸이 리플렉션 칸이라 데이터 줄(`TriggerEffectDef`)이 같은 칸을 그대로 읽는다(값을 두 형식에 따로 적지 않는다).
     */
    REFLECT()
    struct SW_API GamepadTriggerEffect
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Force the trigger gives back" )
        GamepadTriggerEffectMode _mode{ GamepadTriggerEffectMode::Off };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Pull position where the effect starts" )
        float32 _start{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Weapon only: pull position where the catch lets go" )
        float32 _end{ 1.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Resistance or shake strength; 0 is the same as Off" )
        float32 _strength{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Vibration only: shake frequency in Hz" )
        float32 _frequency{ 0.0f };

        bool operator==( const GamepadTriggerEffect& other ) const
        {
            const bool bSameRange = _start == other._start && _end == other._end;
            const bool bSameForce = _strength == other._strength && _frequency == other._frequency;
            return _mode == other._mode && bSameRange && bSameForce;
        }
        bool operator!=( const GamepadTriggerEffect& other ) const { return ( *this == other ) == false; }
    };

    /**
     * @struct TriggerEffectDef
     * @brief 데이터에 적는 방아쇠 효과 한 줄입니다(`<TriggerEffect trigger="Right" mode="Weapon" start="0.3" end="0.6" strength="0.8"/>`). 효과 값에 어느 방아쇠인지를 더합니다.
     * @details 언리얼의 방아쇠 효과 속성이 AffectedTriggers 를 드는 것처럼 데이터가 방아쇠를 고른다. 무기 표(`WeaponDef`)의 줄이 쓴다.
     */
    REFLECT()
    struct SW_API TriggerEffectDef : public GamepadTriggerEffect
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Trigger the effect goes to" )
        GamepadTrigger _trigger{ GamepadTrigger::Right }; ///< 줄마다 적는다 — 카탈로그 상속이 이 값으로 줄을 맞춘다
    };
} // namespace sw

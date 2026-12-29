/**
 * @file InputMapParams.h
 * @brief 입력 맵 파일(`*.input.xml`)의 원소마다 적을 수 있는 칸의 스키마입니다(`<InputMap>` · `<layer>` · `<action>` · 바인딩 원소 일곱 — `bind` · `axis1d` · `chord` 는 `layer` · `time` · `negate` · `taps` 를 함께 받는다).
 * @details 속성 이름 · 필수 · 범위 · 기본값은 여기 `PROPERTY` 가 정본이고 `XMLFields::readProperties` · `writeProperties` 가 읽고 쓴다(언리얼 Input Mapping Context 의 UPROPERTY 자리).
 *          열거 값은 열거자 이름 그대로다(`trigger="Pressed"`, `source="Keyboard"`). 키 · 마우스 · 패드 버튼 이름은 `Key` · `MouseButton` · `GamepadButton` 열거자 이름이다.
 *          장치마다 뜻이 다른 `code` · `negative` · `positive` 만 글로 두고 `source` 를 보고 읽는다. 칸 사이 의미(가상 커서 충돌, 같은 레이어 충돌)는 `InputMap` 이 본다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/Map/ActionBinding.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `<action>` · `<override>` 입니다. 바인딩이 자기 `layer` · `trigger` 를 적지 않으면 이 값을 쓴다. `<override>` 가 `layer` 를 적지 않으면 덮는 액션의 레이어다. */
    REFLECT()
    struct SW_API InputMapActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        hashed_string _layer{};
        PROPERTY()
        optional<ActionTrigger> _trigger{}; ///< 비면 바인딩 종류가 정한다(단일 키 · 조합은 Pressed, 축 합성은 Down)
        PROPERTY()
        optional<InputActionValueType> _valueType{}; ///< 비면 바인딩이 정한다
    };

    /** @brief `<bind>` 입니다. `modifier` 를 적으면 단축키(수정 키 + 키)다. */
    REFLECT()
    struct SW_API InputMapBindParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _layer{};
        /** @brief 홀드 · 펄스 같은 트리거의 시간입니다. 0 이면 엔진 입력 설정의 값이다. */
        PROPERTY( Min = 0.0, Units = s )
        Duration _time{};
        PROPERTY()
        bool _bNegate{ SW_FALSE };
        /** @brief MultiTap 의 누름 수입니다. */
        PROPERTY( Min = 2, Max = 255 )
        int32 _taps{ 2 };
        PROPERTY( Required )
        InputDeviceType _source{ InputDeviceType::Keyboard };
        /** @brief `source` 는 입력 장치(`InputDeviceType`, 묶을 수 없는 `Custom` 은 오류)다. 키 이름(`Key`) · 패드 버튼 이름 · 마우스 버튼 이름(`MouseButton`) · 손가락 번호 중 `source` 의 것입니다. 패드의 `LeftStick` · `RightStick` 은 스틱 2D 다. */
        PROPERTY( Required )
        string _code{};
        /** @brief 단축키의 수정 키(`Ctrl+Shift`)입니다. */
        PROPERTY()
        string _modifier{};
        PROPERTY()
        optional<ActionTrigger> _trigger{}; ///< 비면 액션의 `trigger` 를 따른다
        /** @brief `LeftStick` · `RightStick` 의 안쪽 데드존입니다. 적지 않으면 엔진 입력 설정 `_stickDeadzone` 을 따른다. */
        PROPERTY( Min = 0.0, Max = 1.0 )
        optional<float32> _deadzone{};
        PROPERTY( Min = 0, Max = kMaxGamepadPadIndex )
        int32 _pad{ 0 };
    };

    /** @brief `<axis1d>` 입니다. 음 · 양 두 슬롯으로 1D 축을 합성한다(키 둘 또는 패드 버튼 둘). */
    REFLECT()
    struct SW_API InputMapAxis1DParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _layer{};
        /** @brief 홀드 · 펄스 같은 트리거의 시간입니다. 0 이면 엔진 입력 설정의 값이다. */
        PROPERTY( Min = 0.0, Units = s )
        Duration _time{};
        PROPERTY()
        bool _bNegate{ SW_FALSE };
        /** @brief MultiTap 의 누름 수입니다. */
        PROPERTY( Min = 2, Max = 255 )
        int32 _taps{ 2 };
        PROPERTY()
        InputDeviceType _source{ InputDeviceType::Keyboard };
        PROPERTY( Required )
        string _negative{};
        PROPERTY( Required )
        string _positive{};
        PROPERTY()
        optional<ActionTrigger> _trigger{}; ///< 비면 액션의 `trigger` 를 따른다
        PROPERTY( Min = 0, Max = kMaxGamepadPadIndex )
        int32 _pad{ 0 };
    };

    /** @brief `<chord>` 입니다. 수정 키 하나를 누른 채 다른 키를 누른다. */
    REFLECT()
    struct SW_API InputMapChordParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _layer{};
        /** @brief 홀드 · 펄스 같은 트리거의 시간입니다. 0 이면 엔진 입력 설정의 값이다. */
        PROPERTY( Min = 0.0, Units = s )
        Duration _time{};
        PROPERTY()
        bool _bNegate{ SW_FALSE };
        /** @brief MultiTap 의 누름 수입니다. */
        PROPERTY( Min = 2, Max = 255 )
        int32 _taps{ 2 };
        PROPERTY( Required )
        Key _modifier{ Key::Unknown };
        PROPERTY( Required )
        Key _trigger{ Key::Unknown };
        PROPERTY()
        optional<ActionTrigger> _triggerMode{}; ///< 비면 액션의 `trigger` 를 따른다
    };
} // namespace sw

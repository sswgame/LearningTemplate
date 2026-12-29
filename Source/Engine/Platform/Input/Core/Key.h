/**
 * @file Key.h
 * @brief 키보드와 마우스 바인드 ID 를 정의합니다. ENUM() 이 Key.gen.cpp 에 등록합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 따로 추적하는 손가락 수입니다(`Touch.0` ~ `Touch.9`). 터치 장치와 콜백 창(웹 · Android)의 손가락 칸이 같이 쓴다. 넘는 번호는 무시한다. */
    inline constexpr uint16 kMaxTouchPointerCount = 10;

    /// @brief Key 종류를 정의하는 열거형입니다.
    ENUM( Invalid = Unknown )
    enum class Key : uint8
    {
        Unknown = 0,

        // 영문 키
        A,
        B,
        C,
        D,
        E,
        F,
        G,
        H,
        I,
        J,
        K,
        L,
        M,
        N,
        O,
        P,
        Q,
        R,
        S,
        T,
        U,
        V,
        W,
        X,
        Y,
        Z,

        // 상단 숫자열
        Digit0,
        Digit1,
        Digit2,
        Digit3,
        Digit4,
        Digit5,
        Digit6,
        Digit7,
        Digit8,
        Digit9,

        // 기능 키
        F1,
        F2,
        F3,
        F4,
        F5,
        F6,
        F7,
        F8,
        F9,
        F10,
        F11,
        F12,

        // 탐색 / 편집
        Escape,
        Tab,
        CapsLock,
        Enter,
        Space,
        Backspace,
        Insert,
        Delete,
        Home,
        End,
        PageUp,
        PageDown,
        Left,
        Right,
        Up,
        Down,
        PrintScreen,
        ScrollLock,
        Pause,

        // 수정 키
        LeftShift,
        RightShift,
        LeftControl,
        RightControl,
        LeftAlt,
        RightAlt,
        LeftSuper, // Win / Cmd 키
        RightSuper,
        Menu,

        // 구두점 (US)
        Minus,
        Equal,
        LeftBracket,
        RightBracket,
        Backslash,
        Semicolon,
        Apostrophe,
        Grave,
        Comma,
        Period,
        Slash,

        // 숫자 패드
        NumLock,
        Numpad0,
        Numpad1,
        Numpad2,
        Numpad3,
        Numpad4,
        Numpad5,
        Numpad6,
        Numpad7,
        Numpad8,
        Numpad9,
        NumpadDivide,
        NumpadMultiply,
        NumpadSubtract,
        NumpadAdd,
        NumpadDecimal,
        NumpadEnter,

        Count,
    };

    /// @brief 마우스 버튼입니다. 차례는 ImGui 단추 번호와 같습니다(에디터 입력이 그대로 넘긴다).
    ENUM()
    enum class MouseButton : uint8
    {
        Left = 0,
        Right,
        Middle,
        X1, ///< 뒤로 단추
        X2, ///< 앞으로 단추
        Count,
    };

    // 열거형은 멤버를 가질 수 없어 이름 읽기는 열거형 옆 자유 함수다(Godot find_keycode). 이름 쓰기는 getEnumName 이다.

    /** @brief 이름(열거자 철자 그대로)의 Key 입니다. 모르는 이름이거나 엔진 서비스가 없으면 `Key::Unknown` 입니다. */
    SW_API Key findKeyByName( string_view name );

    /** @brief 이름의 MouseButton 입니다. 모르는 이름이거나 엔진 서비스가 없으면 비어 있습니다. */
    SW_API optional<MouseButton> findMouseButtonByName( string_view name );
} // namespace sw

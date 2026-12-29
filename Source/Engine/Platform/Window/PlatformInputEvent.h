/**
 * @file PlatformInputEvent.h
 * @brief 콜백으로 입력을 받는 플랫폼 창(웹 · Android · Wayland)이 입력 관리자에 넘기는 입력 하나입니다(`NativeWindowEvent::kMessagePlatformInput` 의 `_lParam`).
 * @details 창 층과 입력 층은 같은 층(3)이라 서로의 형식을 모른다 — 창이 기록을 채우고 입력 관리자의 플랫폼 파일
 *          (`Input/Web` · `Input/Android` · `Input/Linux`)이 엔진 키 · 버튼 · 손가락으로 옮긴다. 좌표는 창 클라이언트 물리 픽셀이다.
 *          Wayland 는 장치마다 콜백이라 X11 처럼 넘길 한 덩어리가 없어 창이 콜백을 이 값 하나로 모은다. 버튼은 창이 DOM 순서로 옮겨 싣는다(리눅스 `BTN_*` 번호는 창 안에서 끝난다).
 *          글(조합 · 확정)은 여기 실리지 않는다 — 데스크톱 창과 같은 글 메시지(`NativeWindowEvent::kMessageTextInput`, `CallbackInputWindow::queueTextInput`)로 온다.
 *          고정 크기 칸에 실으면 긴 확정 글이 잘린다(감사 P-4).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 플랫폼 입력의 종류입니다. */
    ENUM()
    enum class PlatformInputType : uint8
    {
        KeyDown = 0, ///< `_keyCode` 가 눌렸다(웹 · Android 의 키 번호 — 입력 플랫폼 파일이 옮긴다)
        KeyUp,
        PointerMove, ///< 마우스가 (`_x`, `_y`)로 움직였다
        PointerDown, ///< 마우스 버튼 `_button` 이 눌렸다(0 왼쪽 · 1 가운데 · 2 오른쪽 · 3 뒤로 · 4 앞으로 — DOM `MouseEvent.button` 순서). 좌표는 `_x` · `_y`
        PointerUp,
        Wheel,     ///< 바퀴가 `_wheel` 만큼(위가 +, 한 칸 1), `_horizontalWheel` 만큼 가로로 돌았다
        TouchDown, ///< 손가락 `_pointerIndex` 가 닿았다
        TouchMove,
        TouchUp,
        PointerRelative,     ///< 포인터가 잠긴 동안의 이동량(`_relativeX` · `_relativeY`, 물리 픽셀) — 위치는 서 있다(웹 Pointer Lock 의 movementX/Y)
        GamepadKeyDown,      ///< 패드 칸 `_pointerIndex` 의 버튼 `_keyCode`(Android `AKEYCODE_BUTTON_*` · D패드 키)가 눌렸다
        GamepadKeyUp,        ///< 그 버튼을 뗐다
        GamepadAxis,         ///< 패드 칸 `_pointerIndex` 의 축 `_keyCode`(Android `AMOTION_EVENT_AXIS_*`)가 `_wheel` 값이다(플랫폼 부호 그대로)
        GamepadConnected,    ///< 패드 칸 `_pointerIndex` 에 패드가 붙었다
        GamepadDisconnected, ///< 그 칸의 패드가 떨어졌다
        FocusGained,         ///< 창이 포커스를 얻었다(웹 `focus` · Android `APP_CMD_GAINED_FOCUS`)
        FocusLost,           ///< 창이 포커스를 잃었다 — 입력 관리자가 눌린 키 · 버튼을 놓는다(Win32 `WM_KILLFOCUS` 와 같은 길)
        PointerEnter,        ///< 포인터가 창 안으로 들어왔다(Wayland `wl_pointer.enter`)
        PointerLeave,        ///< 포인터가 창 밖으로 나갔다
        DeviceGyro,          ///< 기기 본체의 각속도(도/초, 기기 기본 방향의 센서 좌표): `_relativeX` · `_relativeY` · `_wheel` = X · Y · Z, `_button` = 화면 회전(90 도 단위 0 ~ 3)
        GamepadGyro,         ///< 패드 칸 `_pointerIndex` 의 자체 자이로(도/초, 커널 드라이버의 축 순서): `_relativeX` · `_relativeY` · `_wheel` = X · Y · Z, `_keyCode` = 패드의 USB vendor id
    };

    /** @brief 플랫폼 입력 하나입니다. 키 번호의 뜻은 플랫폼마다다(웹은 `_arrText` 에 DOM `KeyboardEvent.code`, Android 는 `AKEYCODE_*`, Wayland 는 `_keySym` · `_keyCode`). */
    struct PlatformInputEvent
    {
        static constexpr uint32 kTextCapacity = 32;

        PlatformInputType _type{ PlatformInputType::PointerMove };
        uint8             _button{ 0 };
        uint16            _pointerIndex{ 0 }; ///< 손가락 칸(0 ~ `kMaxTouchPointerCount` - 1, `CallbackInputWindow::mapTouchSlot`), 패드 종류에서는 패드 칸(0 ~ `kMaxGamepadSlot` - 1)
        int32             _x{ 0 };
        int32             _y{ 0 };
        int32             _keyCode{ 0 };             ///< Wayland 에서는 xkb 키 코드(evdev + 8, X11 키 코드와 같다) - `InputKeyTable::mapX11Key`
        uint32            _keySym{ 0 };              ///< Wayland 의 xkb keysym(= X11 KeySym)
        float32           _wheel{ 0.0f };            ///< 바퀴 칸 수, 패드 축 종류에서는 축 값
        float32           _horizontalWheel{ 0.0f };  ///< `Wheel` 의 가로 칸 수(오른쪽이 +)
        float32           _relativeX{ 0.0f };        ///< `PointerRelative` 의 가로 이동량(물리 픽셀)
        float32           _relativeY{ 0.0f };        ///< 세로 이동량(아래가 +)
        utf8              _arrText[kTextCapacity]{}; ///< 웹 키의 DOM code("KeyA" · "ArrowLeft")

        /** @brief 마우스 · 손가락 이동 · 버튼 · 휠 입력인지 반환합니다(손가락도 포인터 입력이다 — 에디터 UI(ImGui)가 마우스로 받는다). */
        [[nodiscard]] bool isMouse() const
        {
            return _type == PlatformInputType::PointerMove || _type == PlatformInputType::PointerDown || _type == PlatformInputType::PointerUp || _type == PlatformInputType::Wheel ||
                   _type == PlatformInputType::TouchDown || _type == PlatformInputType::TouchMove || _type == PlatformInputType::TouchUp;
        }
        /** @brief 키 입력인지 반환합니다. */
        [[nodiscard]] bool isKeyboard() const { return _type == PlatformInputType::KeyDown || _type == PlatformInputType::KeyUp; }
        /** @brief 키 · 버튼 · 손가락을 뗀 입력인지 반환합니다. */
        [[nodiscard]] bool isRelease() const { return _type == PlatformInputType::KeyUp || _type == PlatformInputType::PointerUp || _type == PlatformInputType::TouchUp; }
    };
} // namespace sw

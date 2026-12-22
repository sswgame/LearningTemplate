/**
 * @file NativeWindowEvent.cpp
 * @brief 콜백 입력 창(웹 · Android)의 네이티브 창 이벤트 판정입니다(`NativeWindowEvent::isMouseInput` 등 — 플랫폼마다 한 벌인 함수).
 */
#include "pch.h"

#include "Engine/Platform/Window/NativeWindowEvent.h"

#include "Engine/Platform/Window/PlatformInputEvent.h"

#if defined( SW_PLATFORM_WEB ) || defined( SW_PLATFORM_ANDROID )

namespace sw
{
    bool NativeWindowEvent::isMouseInput() const
    {
        const PlatformInputEvent* const pInput = tryGetPlatformInput();
        return pInput != nullptr && pInput->isMouse();
    }

    bool NativeWindowEvent::isKeyboardInput() const
    {
        if ( _message == kMessageTextInput )
            return true; // 조합 · 확정 글(`CallbackInputWindow::queueTextInput`) — X11 짝과 같다
        const PlatformInputEvent* const pInput = tryGetPlatformInput();
        return pInput != nullptr && pInput->isKeyboard();
    }

    bool NativeWindowEvent::isInputRelease() const
    {
        const PlatformInputEvent* const pInput = tryGetPlatformInput();
        return pInput != nullptr && pInput->isRelease();
    }
} // namespace sw

#endif

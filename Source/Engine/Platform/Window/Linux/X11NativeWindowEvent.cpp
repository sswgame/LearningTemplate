#include "pch.h"

#include "Core/Base/PlatformOSHeaders.h"

#include "Engine/Platform/Window/NativeWindowEvent.h"
#include "Engine/Platform/Window/PlatformInputEvent.h"

#if defined( SW_PLATFORM_LINUX )
    #include "Core/Base/X11Headers.h"

namespace sw
{
    // Wayland 창은 `PlatformInputEvent` 로 싣는다(`tryGetPlatformInput`), X11 창은 `XEvent` 를 그대로 싣는다.
    bool NativeWindowEvent::isMouseInput() const
    {
        if ( const PlatformInputEvent* pInput = tryGetPlatformInput() )
            return pInput->isMouse();
        if ( _message != kMessageX11 || _lParam == 0 )
            return false;
        const XEvent* pXev = reinterpret_cast<const XEvent*>( _lParam );
        return pXev->type == ButtonPress || pXev->type == ButtonRelease || pXev->type == MotionNotify;
    }

    bool NativeWindowEvent::isKeyboardInput() const
    {
        if ( _message == kMessageTextInput )
            return true;
        if ( const PlatformInputEvent* pInput = tryGetPlatformInput() )
            return pInput->isKeyboard();
        if ( _message != kMessageX11 || _lParam == 0 )
            return false;
        const XEvent* pXev = reinterpret_cast<const XEvent*>( _lParam );
        return pXev->type == KeyPress || pXev->type == KeyRelease;
    }

    bool NativeWindowEvent::isInputRelease() const
    {
        if ( const PlatformInputEvent* pInput = tryGetPlatformInput() )
            return pInput->isRelease();
        if ( _message != kMessageX11 || _lParam == 0 )
            return false;
        const XEvent* pXev = reinterpret_cast<const XEvent*>( _lParam );
        return pXev->type == ButtonRelease || pXev->type == KeyRelease;
    }
} // namespace sw

#endif

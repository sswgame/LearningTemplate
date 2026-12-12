#include "pch.h"

#include "Engine/Window/WindowPlatform.h"
#include "Engine/Window/Windows/Win32SplashBackend.h"
#include "Engine/Window/Windows/Win32Window.h"

namespace sw
{
    namespace
    {
        const WindowPlatformFactory s_win32WindowFactory{
            []() -> unique_ptr<GenericWindow>
        { return make_unique<Win32Window>(); },
            []() -> unique_ptr<ISplashBackend>
        { return make_unique<Win32SplashBackend>(); },
            []()
        { return true; } };
        const WindowPlatform::Registrar s_win32WindowRegistrar{ &s_win32WindowFactory };
    } // namespace
} // namespace sw

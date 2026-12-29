#include "pch.h"

#include "Engine/Platform/Window/WindowPlatform.h"
#include "Engine/Platform/Window/Windows/Win32SplashBackend.h"
#include "Engine/Platform/Window/Windows/Win32Window.h"

namespace sw
{
    namespace
    {
        const WindowPlatform::Factory s_win32WindowFactory{
            []() -> unique_ptr<GenericWindow>
        { return make_unique<Win32Window>(); },
            []() -> unique_ptr<ISplashBackend>
        { return make_unique<Win32SplashBackend>(); } };
        const WindowPlatform::AutoRegister s_win32WindowAutoRegister{ &s_win32WindowFactory };
    } // namespace
} // namespace sw

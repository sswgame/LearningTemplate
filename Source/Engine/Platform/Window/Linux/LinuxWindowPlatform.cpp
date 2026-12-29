#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"

#include "Engine/Platform/Window/Linux/LinuxWindowBackend.h"
#include "Engine/Platform/Window/Linux/Wayland/WaylandSplashBackend.h"
#include "Engine/Platform/Window/Linux/Wayland/WaylandWindow.h"
#include "Engine/Platform/Window/Linux/X11SplashBackend.h"
#include "Engine/Platform/Window/Linux/X11Window.h"
#include "Engine/Platform/Window/WindowPlatform.h"

namespace sw
{
    namespace
    {
        struct LinuxWindowPlatformInternal
        {
            static unique_ptr<GenericWindow> createWindow()
            {
                // 창 계층은 환경 변수 하나가 고른다(`SW_WINDOW_BACKEND` = x11 | wayland, 없으면 x11 — XWayland 데스크톱의 지금까지의 길). 모르는 값 · 짓지 않은 계층은 오류로 멈춘다.
                // 읽는 곳은 스플래시 창과 같다(`GenericWindow::tryReadLinuxWindowBackend`).
                LinuxWindowBackend backend = LinuxWindowBackend::X11;
                if ( GenericWindow::tryReadLinuxWindowBackend( backend ) == false )
                    return nullptr;
                if ( backend == LinuxWindowBackend::X11 )
                    return make_unique<X11Window>();
#if defined( SW_WITH_WAYLAND )
                SW_LOG_INFO_ID( "Window.WindowBackendWaylandSW", "Window backend: Wayland (SW_WINDOW_BACKEND=wayland)" );
                return make_unique<WaylandWindow>();
#else
                SW_LOG_ERROR_ID( "Window.SWWINDOWBACKENDWayland", "SW_WINDOW_BACKEND=wayland but this build has no Wayland window layer (configure with -DSW_ENABLE_WAYLAND=ON)" );
                return nullptr;
#endif
            }

            static unique_ptr<ISplashBackend> createSplash()
            {
                // 메인 창과 같은 계층을 고른다(`SW_WINDOW_BACKEND`). 모르는 값이면 읽는 쪽이 오류를 남기고 nullptr 이다.
                // 그 계층의 서버가 없으면 스플래시 없이 기동한다(nullptr — `SplashWindow::open` 이 한 번 알린다).
                LinuxWindowBackend backend = LinuxWindowBackend::X11;
                if ( GenericWindow::tryReadLinuxWindowBackend( backend ) == false )
                    return nullptr;
                string display;
                if ( backend == LinuxWindowBackend::Wayland )
                {
#if defined( SW_WITH_WAYLAND )
                    // Wayland 스플래시는 `wl_display_connect( nullptr )` 로 연결한다 — `WAYLAND_DISPLAY` 가 없으면 기본 소켓 이름을 찾지만, 메인 창과 같은 조건(변수 있음)으로 맞춘다.
                    if ( Process::tryReadEnvironmentNonEmpty( "WAYLAND_DISPLAY", display ) == false )
                        return nullptr;
                    return make_unique<WaylandSplashBackend>();
#else
                    return nullptr; // 이 빌드에 Wayland 창 계층이 없다(메인 창 생성이 오류로 알린다)
#endif
                }
                // X11 스플래시는 `XOpenDisplay( nullptr )` 로 연결한다 — `DISPLAY` 가 없으면 열 수 없다(순수 Wayland 세션에서 X11 을 골랐을 때).
                if ( Process::tryReadEnvironmentNonEmpty( "DISPLAY", display ) == false )
                    return nullptr;
                return make_unique<X11SplashBackend>();
            }
        };

        const WindowPlatform::Factory      s_linuxWindowFactory{ &LinuxWindowPlatformInternal::createWindow, &LinuxWindowPlatformInternal::createSplash };
        const WindowPlatform::AutoRegister s_linuxWindowAutoRegister{ &s_linuxWindowFactory };
    } // namespace
} // namespace sw

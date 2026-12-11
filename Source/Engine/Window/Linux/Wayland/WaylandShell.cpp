#include "pch.h"

#include "Engine/Window/Linux/Wayland/WaylandShell.h"

#if defined( SW_WITH_WAYLAND )
    #include "Core/String/StringUtil.h"
    #include "Core/Time/IClock.h"

    #include <poll.h>
    #include <wayland-client.h>

    // 구성 때 wayland-scanner 가 만든다(cmake/Toolchain/Platform/Linux.cmake 의 프로토콜 XML 목록)
    #include "xdg-shell-client-protocol.h"

namespace sw
{
    namespace
    {
        struct WaylandShellInternal
        {
            /** @brief 바인드할 판 상한입니다. 리스너 구조체가 이 판까지의 이벤트만 채운다(xdg_toplevel 판 1 은 configure · close 둘뿐이다). */
            static constexpr uint32 kCompositorVersion = 4;
            static constexpr uint32 kShmVersion        = 1;
            static constexpr uint32 kWmBaseVersion     = 1;
            /** @brief 첫 configure 를 기다리는 시한입니다. 컴포지터가 멎으면 기동이 영영 서지 않게 끊는다. 스플래시 준비 시한(`ISplashBackend::kStartupTimeout`)보다 짧아야 스플래시가 이 오류를 먼저 남긴다. */
            static constexpr Duration kFirstConfigureTimeout = Duration::fromSeconds( 5 );
            /** @brief libwayland 의 dispatch · read 함수가 연결 오류를 알리는 값입니다. */
            static constexpr int32 kDispatchFailed = -1;

            static void onRegistryGlobal( void* pData, wl_registry* pRegistry, uint32 name, const utf8* pInterface, uint32 version )
            {
                WaylandShell& shell = *static_cast<WaylandShell*>( pData );
                if ( StringUtil::equals( pInterface, wl_compositor_interface.name ) )
                    shell._pCompositor = static_cast<wl_compositor*>( wl_registry_bind( pRegistry, name, &wl_compositor_interface, version < kCompositorVersion ? version : kCompositorVersion ) );
                else if ( StringUtil::equals( pInterface, wl_shm_interface.name ) )
                    shell._pShm = static_cast<wl_shm*>( wl_registry_bind( pRegistry, name, &wl_shm_interface, kShmVersion ) );
                else if ( StringUtil::equals( pInterface, xdg_wm_base_interface.name ) )
                    shell._pWmBase = static_cast<xdg_wm_base*>( wl_registry_bind( pRegistry, name, &xdg_wm_base_interface, kWmBaseVersion ) );
                else if ( shell._pOnGlobal != nullptr )
                    shell._pOnGlobal( shell, pRegistry, name, pInterface, version );
            }

            static void onRegistryGlobalRemove( void* pData, wl_registry* pRegistry, uint32 name )
            {
                (void)pRegistry;
                // 합성기 · 셸이 사라지는 일은 세션 끝이다. 다음 요청이 실패로 알린다.
                WaylandShell& shell = *static_cast<WaylandShell*>( pData );
                if ( shell._pOnGlobalRemove != nullptr )
                    shell._pOnGlobalRemove( shell, name );
            }

            static void onWmBasePing( void* pData, xdg_wm_base* pWmBase, uint32 serial )
            {
                (void)pData;
                xdg_wm_base_pong( pWmBase, serial );
            }

            static void onXdgSurfaceConfigure( void* pData, xdg_surface* pXdgSurface, uint32 serial )
            {
                xdg_surface_ack_configure( pXdgSurface, serial );
                static_cast<WaylandShell*>( pData )->_bConfigured = true;
            }

            static void onToplevelConfigure( void* pData, xdg_toplevel* pToplevel, int32 width, int32 height, wl_array* pStates )
            {
                (void)pToplevel;
                (void)pStates;
                WaylandShell& shell     = *static_cast<WaylandShell*>( pData );
                shell._configuredWidth  = width;
                shell._configuredHeight = height;
            }

            static void onToplevelClose( void* pData, xdg_toplevel* pToplevel )
            {
                (void)pToplevel;
                static_cast<WaylandShell*>( pData )->_bCloseRequested = true;
            }

            static wl_registry_listener makeRegistryListener()
            {
                wl_registry_listener listener{};
                listener.global        = &onRegistryGlobal;
                listener.global_remove = &onRegistryGlobalRemove;
                return listener;
            }

            static xdg_wm_base_listener makeWmBaseListener()
            {
                xdg_wm_base_listener listener{};
                listener.ping = &onWmBasePing;
                return listener;
            }

            static xdg_surface_listener makeXdgSurfaceListener()
            {
                xdg_surface_listener listener{};
                listener.configure = &onXdgSurfaceConfigure;
                return listener;
            }

            static xdg_toplevel_listener makeToplevelListener()
            {
                // 판 1 의 두 이벤트만 채운다. 판 1 로 바인드해 그 뒤 이벤트(configure_bounds · wm_capabilities)는 오지 않는다.
                xdg_toplevel_listener listener{};
                listener.configure = &onToplevelConfigure;
                listener.close     = &onToplevelClose;
                return listener;
            }
        };

        // 리스너는 객체가 사는 동안 그 자리에 있어야 한다. 상태를 갖지 않는 정적 상수로 둔다.
        const wl_registry_listener  s_registryListener   = WaylandShellInternal::makeRegistryListener();
        const xdg_wm_base_listener  s_wmBaseListener     = WaylandShellInternal::makeWmBaseListener();
        const xdg_surface_listener  s_xdgSurfaceListener = WaylandShellInternal::makeXdgSurfaceListener();
        const xdg_toplevel_listener s_toplevelListener   = WaylandShellInternal::makeToplevelListener();
    } // namespace

    bool WaylandShell::connect( GlobalFunction pOnGlobal, GlobalRemoveFunction pOnGlobalRemove )
    {
        _pOnGlobal       = pOnGlobal;
        _pOnGlobalRemove = pOnGlobalRemove;
        _pDisplay        = wl_display_connect( nullptr );
        if ( _pDisplay == nullptr )
            return false;
        _pRegistry = wl_display_get_registry( _pDisplay );
        wl_registry_add_listener( _pRegistry, &s_registryListener, this );
        wl_display_roundtrip( _pDisplay ); // 전역 객체 목록
        // 응답하지 않는 창은 컴포지터가 멈춘 것으로 본다.
        if ( _pWmBase != nullptr )
            xdg_wm_base_add_listener( _pWmBase, &s_wmBaseListener, nullptr );
        return true;
    }

    void WaylandShell::createToplevel( const utf8* pAppID )
    {
        _pXdgSurface = xdg_wm_base_get_xdg_surface( _pWmBase, _pSurface );
        xdg_surface_add_listener( _pXdgSurface, &s_xdgSurfaceListener, this );
        _pToplevel = xdg_surface_get_toplevel( _pXdgSurface );
        xdg_toplevel_add_listener( _pToplevel, &s_toplevelListener, this );
        xdg_toplevel_set_app_id( _pToplevel, pAppID );
    }

    bool WaylandShell::waitForFirstConfigure()
    {
        // `wl_display_dispatch` 는 시한 없이 막는다. 읽기 준비 → poll(남은 시간) → 읽기 · 취소로 나눠 기다림을 묶는다.
        // 출처: https://wayland.freedesktop.org/docs/html/apb.html (wl_display_prepare_read_queue 의 예 — 준비했으면 read_events 나 cancel_read 둘 중 하나를 꼭 부른다)
        using Internal          = WaylandShellInternal;
        const Deadline deadline = Deadline::after( SystemMonotonicClock::get(), Internal::kFirstConfigureTimeout );
        while ( _bConfigured == false )
        {
            while ( wl_display_prepare_read( _pDisplay ) != 0 )
            {
                if ( wl_display_dispatch_pending( _pDisplay ) == Internal::kDispatchFailed )
                    return false;
            }
            if ( _bConfigured )
            {
                wl_display_cancel_read( _pDisplay ); // 쌓여 있던 이벤트에 configure 가 있었다
                break;
            }
            (void)wl_display_flush( _pDisplay );
            const int64 remainingMs = deadline.getRemaining().toMilliseconds();
            pollfd      pollEntry{ wl_display_get_fd( _pDisplay ), POLLIN, 0 };
            if ( remainingMs <= 0 || poll( &pollEntry, 1, static_cast<int32>( remainingMs ) ) <= 0 )
            {
                wl_display_cancel_read( _pDisplay );
                if ( deadline.isExpired() == false )
                    continue; // 시그널에 깼다
                SW_LOG_ERROR_ID( "WaylandShell.FirstConfigureTimedOut", "Wayland: the compositor did not configure the window within %# ms", Internal::kFirstConfigureTimeout.toMilliseconds() );
                return false;
            }
            if ( wl_display_read_events( _pDisplay ) == Internal::kDispatchFailed || wl_display_dispatch_pending( _pDisplay ) == Internal::kDispatchFailed )
                return false;
        }
        return true;
    }

    bool WaylandShell::pollEvents()
    {
        wl_display_dispatch_pending( _pDisplay );
        while ( wl_display_prepare_read( _pDisplay ) != 0 )
        {
            wl_display_dispatch_pending( _pDisplay );
        }
        wl_display_flush( _pDisplay );
        pollfd pollEntry{ wl_display_get_fd( _pDisplay ), POLLIN, 0 };
        if ( poll( &pollEntry, 1, 0 ) > 0 )
            (void)wl_display_read_events( _pDisplay ); // 실패는 다음 dispatch 가 -1 로 알린다
        else
            wl_display_cancel_read( _pDisplay );
        return wl_display_dispatch_pending( _pDisplay ) != -1;
    }

    void WaylandShell::releaseShell()
    {
        // 역할 객체가 먼저다(toplevel → xdg_surface → surface). 표면이 남은 채 xdg_wm_base 를 지우면 프로토콜 오류다.
        if ( _pToplevel != nullptr )
            xdg_toplevel_destroy( _pToplevel );
        if ( _pXdgSurface != nullptr )
            xdg_surface_destroy( _pXdgSurface );
        if ( _pSurface != nullptr )
            wl_surface_destroy( _pSurface );
        if ( _pWmBase != nullptr )
            xdg_wm_base_destroy( _pWmBase );
        if ( _pShm != nullptr )
            wl_shm_destroy( _pShm );
        if ( _pCompositor != nullptr )
            wl_compositor_destroy( _pCompositor );
        if ( _pRegistry != nullptr )
            wl_registry_destroy( _pRegistry );
        if ( _pDisplay != nullptr )
        {
            (void)wl_display_flush( _pDisplay ); // 지우기 요청을 보내고 닫는다
            wl_display_disconnect( _pDisplay );
        }
        *this = WaylandShell{};
    }
} // namespace sw
#endif

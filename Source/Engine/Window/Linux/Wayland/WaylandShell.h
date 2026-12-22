/**
 * @file WaylandShell.h
 * @brief 창(`WaylandWindow`)과 스플래시(`WaylandSplashBackend`)가 같이 쓰는 xdg-shell 연결 틀입니다. 연결 · 레지스트리 · 셸 전역 바인드, 핑 응답,
 *        최상위 창 만들기와 configure · 닫기 받기, 첫 configure 대기, 막지 않는 이벤트 펌프, 내리기를 한 곳에 둔다.
 * @details 창마다 다른 것(셸 전역 밖의 확장 전역, 입력, 그리기)만 각자 둔다. 두 창의 상태가 `WaylandShell` 을 물려받아 셸 리스너가 같은 값을 채운다.
 *          라이브러리 헤더는 .cpp 에만 있다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

struct wl_compositor;
struct wl_display;
struct wl_registry;
struct wl_shm;
struct wl_surface;
struct xdg_surface;
struct xdg_toplevel;
struct xdg_wm_base;

namespace sw
{
    /**
     * @struct WaylandShell
     * @brief 연결 · 셸 전역 · 최상위 창 객체와 셸 리스너가 채우는 값입니다. 창 상태가 물려받고, 셸 리스너는 이 값의 주소를 사용자 값으로 받는다.
     */
    struct WaylandShell
    {
        /** @brief 셸 전역(합성기 · 공유 메모리 · xdg_wm_base) 밖의 전역을 받습니다. 창이 쓰는 확장을 바인드한다. @p shell 은 그 창의 상태다. */
        using GlobalFunction = void ( * )( WaylandShell& shell, wl_registry* pRegistry, uint32 name, const utf8* pInterface, uint32 version );
        /** @brief 전역이 사라졌다는 알림입니다(모니터를 뺐다). */
        using GlobalRemoveFunction = void ( * )( WaylandShell& shell, uint32 name );
        /** @brief libwayland 의 dispatch · read 함수가 연결 오류를 알리는 값입니다. */
        static constexpr int32 kDispatchFailed = -1;

        wl_display*          _pDisplay{ nullptr };
        wl_registry*         _pRegistry{ nullptr };
        wl_compositor*       _pCompositor{ nullptr };
        wl_shm*              _pShm{ nullptr };
        xdg_wm_base*         _pWmBase{ nullptr };
        wl_surface*          _pSurface{ nullptr };
        xdg_surface*         _pXdgSurface{ nullptr };
        xdg_toplevel*        _pToplevel{ nullptr };
        GlobalFunction       _pOnGlobal{ nullptr };       ///< `connect` 가 받은 값. 없으면 셸 밖 전역은 버린다
        GlobalRemoveFunction _pOnGlobalRemove{ nullptr }; ///< 위와 같다
        int32                _configuredWidth{ 0 };       ///< 컴포지터가 정한 크기(0 이면 클라이언트가 정한다)
        int32                _configuredHeight{ 0 };
        bool                 _bConfigured{ false };     ///< 표면 configure 를 한 번이라도 받아 확인했다
        bool                 _bCloseRequested{ false }; ///< 컴포지터가 최상위 창을 닫으라고 했다

        /**
         * @brief 컴포지터(WAYLAND_DISPLAY)에 붙어 레지스트리를 한 번 왕복으로 읽고, 셸 전역을 바인드하고, xdg_wm_base 가 있으면 핑에 응답하게 합니다.
         *        셸 밖 전역은 @p pOnGlobal 로 넘긴다. 어느 셸 전역이 있어야 하는지는 부른 쪽이 본다.
         * @return 붙을 컴포지터가 없으면 false 입니다.
         */
        [[nodiscard]] bool connect( GlobalFunction pOnGlobal, GlobalRemoveFunction pOnGlobalRemove );
        /** @brief 부른 쪽이 만든 `_pSurface` 에 xdg_surface 와 최상위 창을 붙이고 configure · 닫기를 받게 합니다. 처음 commit 은 부른 쪽이 한다. */
        void createToplevel( const utf8* pAppID );
        /** @brief 첫 configure 를 기다립니다(그 전에는 그림을 붙이면 안 된다 — xdg-shell 규약). 받기 전에 연결이 끊기거나 시한(5 초)이 지나면 false 입니다. */
        [[nodiscard]] bool waitForFirstConfigure();
        /**
         * @brief 쌓인 이벤트를 처리하고 읽을 준비를 합니다. true 면 부른 쪽이 `wl_display_read_events` 나 `wl_display_cancel_read` 하나를 꼭 부른다.
         * @return 연결이 끊겼으면 false 입니다. 끊긴 연결은 큐를 비우지 못해 `wl_display_prepare_read` 가 계속 실패하므로 처리 결과를 봐야 반복이 끝난다.
         */
        [[nodiscard]] bool prepareRead();
        /**
         * @brief 쌓인 연결 이벤트를 막지 않고 처리합니다: 쌓인 것 처리 → 읽을 준비 → 보낼 것 보냄 → 읽을 것이 있으면 읽음(없으면 취소) → 다시 처리.
         * @return 연결이 끊겼으면 false 입니다.
         */
        [[nodiscard]] bool pollEvents();
        /** @brief 최상위 창 → xdg_surface → 표면 → 셸 전역 → 레지스트리 순으로 지우고 연결을 닫은 뒤 이 값을 비웁니다. 창이 따로 만든 객체는 그 앞에 지운다. */
        void releaseShell();
    };
} // namespace sw

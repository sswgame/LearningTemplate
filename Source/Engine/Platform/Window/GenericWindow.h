/**
 * @file GenericWindow.h
 * @brief 플랫폼 독립적인 창(OS 디스플레이 창) 생성과 메시지 처리 인터페이스입니다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Platform/Window/CursorShape.h"
#include "Engine/Platform/Window/IRenderSurface.h"
#include "Engine/Platform/Window/WindowFileDropEvent.h"
#include "Engine/Platform/Window/WindowTextInputEvent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct NativeWindowEvent;
    struct PlatformInputEvent;
    struct WindowMonitor;
    struct WindowMonitorRect;

    class CommandLine;

#if defined( SW_PLATFORM_LINUX )
    enum class LinuxWindowBackend : uint8;
#endif

    /**
     * @brief 표면 · 앱 수명 이벤트입니다. 데스크톱은 오지 않고, 모바일 · 웹의 플랫폼 창이 냅니다(`GenericWindow::notifyLifecycleEvent`).
     * @details Android 는 `onPause` 에서 프로세스가 산 채 표면이 사라지고 브라우저도 탭을 숨기면 프레임이 멈춘다. 언리얼 `FAppEventManager`(기억) 자리다.
     */
    ENUM()
    enum class WindowLifecycleEvent : uint8
    {
        SurfaceLost = 0, ///< 네이티브 표면이 사라진다. 이 통보가 돌아오면 더는 그 표면에 그리면 안 된다
        SurfaceRestored, ///< 네이티브 표면이 다시 생겼다
        AppSuspended,    ///< 앱이 배경으로 갔다
        AppResumed,      ///< 앱이 앞으로 왔다
    };

    SW_DECLARE_DELEGATE( void, WindowLifecycleDelegate, WindowLifecycleEvent event );
    SW_DECLARE_DELEGATE( bool, WindowMessageHandlerDelegate, const NativeWindowEvent& event );
    SW_DECLARE_DELEGATE( void, WindowResizeDelegate, uint32 width, uint32 height );
    SW_DECLARE_DELEGATE( void, WindowModalLoopUpdateDelegate, void );
    SW_DECLARE_DELEGATE( bool, WindowCloseQueryDelegate, void );
    SW_DECLARE_DELEGATE( bool, WindowAccessibilityQueryDelegate, uintptr_t wParam, intptr_t lParam, intptr_t& outResult );

    /**
     * @brief 창을 화면에 놓는 방식입니다.
     * @details 전용 전체 화면(디스플레이 모드 변경)은 두지 않는다. 플립 모델과 티어링 스왑체인을 함께 쓰면 Present 규칙이 달라지고 Alt+Tab 이
     *          모드를 되돌리므로, 전체 화면은 모니터를 덮는 테두리 없는 창 하나로 처리한다(Unreal `WindowedFullscreen`, Unity `FullScreenWindow`).
     */
    ENUM()
    enum class WindowDisplayMode : uint8
    {
        Windowed = 0,         ///< 테두리와 제목 줄이 있는 창입니다. 클라이언트 크기를 그대로 씁니다.
        BorderlessFullscreen, ///< 창이 놓인 모니터를 덮는 테두리 없는 창. 크기는 모니터 크기입니다.
    };

    /**
     * @brief 포인터를 창에 묶는 방식입니다(`GenericWindow::setPointerLock` · 게임이 마우스를 잠그는 `InputSubsystem::claimMouseLock`).
     * @details `Released` 는 `None` 이라 쓰지 않는다 — 입력 관리자가 X11 헤더(`None` 매크로) 뒤에 이 헤더를 읽는다.
     */
    ENUM()
    enum class WindowPointerLock : uint8
    {
        Released = 0, ///< 묶지 않는다.
        Confined,     ///< 포인터가 창 밖으로 나가지 못한다. 움직임은 그대로 온다.
        Locked,       ///< 포인터가 제자리에 서고 상대 이동만 온다.
    };

    /**
     * @brief 창 틀(비클라이언트 영역 — 제목 줄 · 테두리)이 클라이언트 영역 네 변 밖으로 나온 두께(물리 픽셀)입니다. `GenericWindow::tryGetFrameExtents` 가 채웁니다.
     * @details 틀 왼쪽 위(`setFramePosition` · `-WinX` 가 놓는 점)에서 클라이언트 왼쪽 위까지가 (`_left`, `_top`)이고, 틀 전체 크기는 클라이언트 + 양쪽 두께다.
     *          SDL `SDL_GetWindowBordersSize` · GLFW `glfwGetWindowFrameSize` 와 같은 자리다.
     */
    struct WindowFrameExtents
    {
        int32 _left{ 0 };
        int32 _top{ 0 };
        int32 _right{ 0 };
        int32 _bottom{ 0 };
    };

    /** @brief 창 바둑판의 한 칸입니다(`-WinTile` · `-WinTileColumns`). */
    struct WindowTileSlot
    {
        int32 _index{ 0 };       ///< 칸 번호(0 부터, 행 우선)
        int32 _columnCount{ 0 }; ///< 열 수(1 이상)

        /** @brief 칸 번호 · 열 수가 명령줄 범위(`EngineDevArgumentList.xxx` 의 `WindowTile` · `WindowTileColumns`) 안이면 true 입니다. */
        [[nodiscard]] SW_API bool isValid() const;
    };

    /** @brief X11 창의 서버 연결과 창 ID 입니다. `GenericWindow::tryGetX11Surface` 가 X11 창일 때만 채웁니다. */
    struct X11SurfaceHandles
    {
        void*  _pDisplay{ nullptr }; ///< X11 `Display*`
        uint64 _window{ 0 };         ///< X11 `Window`
    };

    /**
     * @class GenericWindow
     * @brief 애플리케이션의 주 화면이나 보조 화면을 추상화하는 기본 인터페이스입니다.
     * @details 플랫폼별(Windows, Linux) 구체 클래스가 이 인터페이스를 상속해 구현합니다.
     *          `IRenderSurface` 를 구현하므로 RHI 는 창을 표면으로만 봅니다. `Graphics` 가 `Window` 를
     *          include 하지 않는 이유입니다(Engine/Platform/Window/IRenderSurface.h).
     */
    REFLECT( DevReflect )
    class SW_API GenericWindow : public IRenderSurface
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 빈 창 인터페이스로 만듭니다. */
        GenericWindow();
        /** @brief 가상 소멸자입니다. 활성 창이면 전역 포인터도 끊습니다. */
        ~GenericWindow() override;
        /** @brief 복사를 금지합니다. */
        GenericWindow( const GenericWindow& ) = delete;
        /** @brief 대입을 금지합니다. */
        GenericWindow& operator=( const GenericWindow& ) = delete;
        /** @brief 이동을 금지합니다. */
        GenericWindow( GenericWindow&& ) = delete;
        /** @brief 이동 대입을 금지합니다. */
        GenericWindow& operator=( GenericWindow&& ) = delete;

        /**
         * @brief 창을 만듭니다. Win32 와 X11 은 여기서 띄우지 않으므로 `showWindow( true )` 를 불러야 보입니다.
         * @param pTitle 창 캡션(제목 줄)
         * @param width 클라이언트 영역 가로 크기
         * @param height 클라이언트 영역 세로 크기
         * @return 만들었으면 true 입니다.
         */
        [[nodiscard]] virtual bool initializeWindow( const utf8* pTitle, uint32 width, uint32 height ) = 0;

#if defined( SW_PLATFORM_LINUX )
        /**
         * @brief 리눅스 창 계층을 고르는 환경 변수 `SW_WINDOW_BACKEND`(= `x11` | `wayland`, 없으면 `x11`)를 읽어 @p outBackend 에 담습니다. 메인 창과 스플래시 창(`SplashWindow`)이 함께 부릅니다.
         * @details 빈 값(`SW_WINDOW_BACKEND=`)은 정해진 값이라 모르는 값이다 — 없음일 때만 기본 X11 이다. 모르는 값이면 오류를 남기고 false 입니다(기본 계층으로 대신하지 않는다).
         *          이 빌드가 짓지 않은 계층(`SW_WITH_WAYLAND` 없이 `wayland`)을 거절하는 것은 호출 쪽이다.
         */
        [[nodiscard]] static bool tryReadLinuxWindowBackend( LinuxWindowBackend& outBackend );
#endif

        /** @brief 창 리소스를 놓고 화면에서 없앱니다. */
        virtual void destroy() = 0;

        /**
         * @brief 같은 크기, 제목, 위치, 표시 상태로 네이티브 창을 다시 만듭니다(OpenGL↔DXGI 핫스왑용).
         *
         * @details 절차는 여기 한 벌뿐이다. `_bRecreating` 을 켜서 다시 만드는 동안의 리사이즈와 닫기 통보를 막고,
         *          보이던 창을 다시 보이게 한다. 백엔드 교체(`RHI::recreateDevice` → `recreateSurface`)가 이 함수를 부른다.
         *          플랫폼마다 정말로 다른 두 가지는 아래 훅으로 분리했다.
         *
         * @note 플랫폼이 이 기능을 지원하지 않으면 이 함수를 재정의해 `false` 를 반환합니다.
         *       재정의해서 절차를 다시 적지는 마십시오 — 벌마다 조용히 어긋납니다.
         */
        [[nodiscard]] virtual bool recreate();

        /**
         * @brief 플랫폼 메시지 루프를 한 번 돕니다. 매 프레임 불러야 합니다.
         * @return 계속 실행해야 하면 true, 종료 요청(WM_CLOSE 등)이 있으면 false 입니다.
         */
        virtual bool processMessages() = 0;

        /**
         * @brief 창 메시지가 오거나 @p timeoutMilliseconds 가 지날 때까지 이 스레드를 재웁니다. 메시지를 꺼내지는 않는다(다음 `processMessages` 가 처리한다).
         * @details 최소화된 동안 앱 루프가 헛돌지 않게 `FramePacer` 가 부른다(Win32 `MsgWaitForMultipleObjects`, X11 · Wayland 는 연결 소켓의 `poll`).
         */
        virtual void waitForMessages( uint32 timeoutMilliseconds ) = 0;

        /**
         * @brief 다음 프레임을 @p deadline(`MonotonicClock` 시각)까지 미룹니다. `FramePacer::endFrame` 이 전속 · 배경 프레임마다 부른다 — 기다릴 것이 없으면 마감이 @p frameStart 와 같다.
         * @details 기본은 이 스레드를 마감까지 재운다. 메인 스레드를 막으면 안 되는 창(브라우저 — Emscripten 의 메인 스레드 잠은 바쁜 대기다)은 재정의해
         *          다음 프레임을 그 간격 뒤로 미룬다(감사 P-5, `WebFrame.js`). 창 메시지에는 깨지 않는다 — 배경 상한이 마우스 이동에 풀리지 않는다.
         */
        virtual void waitForNextFrame( MonotonicNanoseconds frameStart, MonotonicNanoseconds deadline );

        /**
         * @brief 창이 최소화되어 있는지입니다. `processMessages` 가 창 이벤트(Win32 `WM_SIZE`, X11 `UnmapNotify` · `MapNotify`)로 갱신합니다.
         * @details Wayland 는 클라이언트에 최소화를 알리지 않는다(xdg-shell 판 1) — 그 창에서는 늘 false 다.
         */
        [[nodiscard]] bool isMinimized() const { return _bMinimized == SW_TRUE; }
        /** @brief 표면이 없거나 앱이 멈춰 프레임을 돌면 안 되는 때입니다. 최소화와 다르다 — 최소화는 프레임을 돌되 늦춘다(`FramePacer`). */
        [[nodiscard]] bool isRenderPaused() const { return _bSurfaceLost == SW_TRUE || _bAppSuspended == SW_TRUE; }
        /** @brief `isRenderPaused` 인 채 지난 메인 루프 틱의 누적입니다(`advanceLifecycleTick`). */
        [[nodiscard]] const DevCounter& getRenderPausedTickCount() const { return _renderPausedTickCount; }
        /**
         * @brief 플랫폼 창이 수명 이벤트를 받으면 부릅니다. 상태가 실제로 바뀔 때만 구독자에게 알립니다(같은 이벤트가 겹쳐 와도 한 번).
         * @details 창 스레드(메인 스레드)에서 부른다. `SurfaceLost` 는 구독자가 돌아온 뒤에 표면이 사라진다.
         */
        void notifyLifecycleEvent( WindowLifecycleEvent event );
        /** @brief 메인 루프가 틱마다 한 번 부릅니다. 멈춘 틱을 세고, 흉내 낸 멈춤(`simulateAppInterruption`)의 끝을 냅니다. */
        void advanceLifecycleTick();
        /**
         * @brief 표면을 잃고 앱이 멈췄다가 @p tickCount 틱 뒤 돌아오는 순서를 흉내 냅니다. 플랫폼 이벤트가 없는 데스크톱에서 멈춤 경로를 시나리오로 태우는 입구입니다(`SimulateAppSuspend`).
         * @details 멈춘 동안에는 시나리오 단계도 돌지 않으므로 끝나는 틱을 미리 받는다.
         */
        void simulateAppInterruption( uint32 tickCount );
        /**
         * @brief 이 앱의 창이 창 시스템의 키보드 입력 자리(전경)를 가졌는지입니다. 프레임 페이싱의 전경 · 배경(`FramePacer`)이 읽는다.
         * @details 규칙은 플랫폼마다 같다. 창 시스템 전체에 하나뿐인 사실을 따르고(Win32 전경 창의 프로세스, X11 입력 포커스, Wayland 키보드 enter · leave, Android 창 포커스,
         *          웹 `document.hasFocus()` · window `focus` · `blur`), 창 하나가 아니라 앱 단위로 본다(에디터의 떠 있는 ImGui 창으로 옮겨도 배경이 아니다).
         *          Win32 의 활성화 메시지(`WM_ACTIVATEAPP` · `WM_ACTIVATE`)는 스레드 메시지 큐 안의 사실이라 따르지 않는다 — 전경 권한 없이 띄운 창도 제 큐에서는 활성이라
         *          창 넷이 함께 포커스를 쥔 것으로 남았다(`Win32Window::processMessages`).
         *          처음에는 false 이고 창 시스템이 알려야 true 가 된다. Android 만 창을 만들 때 true 로 둔다(창 포커스 통보를 창 객체가 서기 전의 글루가 먼저 꺼낸다 — `AndroidWindow::waitForInitialSurface`).
         */
        [[nodiscard]] bool hasFocus() const { return _bFocused == SW_TRUE; }

        /**
         * @brief Win32 창이면 `HWND` 를 `void*` 로 반환하고, 아니면(X11 · Wayland) 또는 핸들이 아직 없으면 nullptr 입니다. 호출처가 `static_cast<HWND>` 로 읽는다.
         * @details 핸들 포인터는 창 시스템마다 뜻이 다르다(X11 은 창 ID, Wayland 는 `wl_surface*`). `HWND` 로 읽는 호출이 종류를 확인하지 않으면 다른 창 시스템의 값을 Win32 호출에 넘긴다.
         *          그래서 핸들만 꺼내는 길(`getNativeHandle`)은 보호 구역에만 두고, Win32 호출은 종류 확인과 값 확인이 함께 있는 이 함수로만 얻는다(`tryGetX11Surface` 와 같은 모양).
         *          반환값을 버리면 안 되고, nullptr 이면 호출처가 건너뛰거나 오류로 멈춘다(다른 핸들로 대신하지 않는다).
         */
        [[nodiscard]] void* tryGetWin32Handle() const;
        /**
         * @brief X11 창이면 서버 연결(`Display*`)과 창 ID 를 @p outHandles 에 담고 true 입니다.
         * @details 연결 포인터는 창 시스템마다 다른 것이다(Wayland 는 `wl_display*`). 이를 `Display*` 로 읽으면 `DefaultScreen` 에서 죽는다(CI Wayland 스모크 SIGSEGV).
         *          그래서 연결만 따로 꺼내는 길(`findNativeDisplay`)은 보호 구역에만 두고, X11 호출은 종류 확인과 값 확인이 함께 있는 이 함수로만 얻는다.
         * @return X11 창이 아니거나(Wayland · Win32) 연결 · 창 ID 가 아직 없으면 false 이며 @p outHandles 는 비어 있다.
         */
        [[nodiscard]] bool tryGetX11Surface( X11SurfaceHandles& outHandles ) const;
        /**
         * @brief 창 틀(비클라이언트 영역)의 두께를 @p outExtents 에 담습니다. 창을 만든 뒤(`initializeWindow`)라면 띄우기 전에도 부를 수 있습니다.
         * @details Win32 는 `GetWindowRect` 와 화면 좌표의 클라이언트 사각형 차이다 — 위치 API(`CreateWindowExW` · `SetWindowPos`)가 그 사각형을 받기 때문이다
         *          (`DWMWA_EXTENDED_FRAME_BOUNDS` 의 보이는 틀은 보이지 않는 크기 조절 테두리를 빼서 위치와 단위가 맞지 않는다).
         *          X11 은 창 관리자가 적는 `_NET_FRAME_EXTENTS` 이고, 띄우기 전이면 `_NET_REQUEST_FRAME_EXTENTS` 로 청해 기다린다. Wayland 는 장식을 그리지 않으니 0 이다.
         * @return 두께를 알아내지 못하면(창이 없다 · 창 관리자가 알리지 않는다) 오류를 남기고 false 입니다 — 대략 값으로 대신하지 않는다.
         */
        [[nodiscard]] virtual bool tryGetFrameExtents( WindowFrameExtents& outExtents ) const = 0;
        /**
         * @brief 클라이언트가 창 자리를 정할 수 있는 창 시스템인지입니다(`setFramePosition` · `-WinX` · `-WinTile`).
         * @details Wayland(xdg-shell)는 자리를 컴포지터가 정한다 — 그 창에서는 위치 요청을 하지 않는다(GLFW `glfwSetWindowPos` 도 Wayland 에서는 하지 않는다).
         */
        [[nodiscard]] virtual bool canPlaceWindow() const = 0;
        /**
         * @brief 창 틀의 왼쪽 위를 화면 좌표 (@p x, @p y)로 옮깁니다. 크기는 그대로다. 창 스레드(메인 스레드)에서만 부릅니다.
         * @return 창이 없거나 `canPlaceWindow` 가 아니면 false 입니다.
         */
        [[nodiscard]] virtual bool setFramePosition( int32 x, int32 y ) = 0;
        /**
         * @brief 명령줄로 주 창을 만듭니다 — 플랫폼 창을 고르고(`createPlatformWindow`), 위치(`-WinX` · `-WinY`)를 건 뒤 만들고(`initializeWindow`), 바둑판 칸(`-WinTile`)이면
         *        자기 틀 두께(`tryGetFrameExtents`)로 자리를 정해 옮깁니다. 띄우지는 않는다(`showWindow`).
         * @details 주 창을 만드는 곳(RHI 기동 · 헤드리스 App)이 모두 이 길로 만든다 — 위치 인자를 읽는 규칙이 한 곳이다.
         * @return 인자가 틀렸거나(반쪽 좌표 · 칸과 좌표를 함께 · 열 수 없음) 창을 만들지 못하거나 틀 두께를 모르면 오류를 남기고 nullptr 입니다.
         */
        static unique_ptr<GenericWindow> createMainWindow( const utf8* pTitle, uint32 width, uint32 height, const CommandLine& commandLine );
        /** @brief 클라이언트 너비를 반환합니다. */
        virtual uint32 getWidth() const { return _width; }
        /** @brief 클라이언트 높이를 반환합니다. */
        virtual uint32 getHeight() const { return _height; }
        /**
         * @brief OS 가 이 창에 권하는 배율입니다(96 DPI = 1). Win32 는 `GetDpiForWindow`(PerMonitorV2 매니페스트이며 모니터를 옮기면 따라갑니다)를,
         *        X11 은 `Xft.dpi` 리소스를 씁니다. 모르면 1 입니다.
         * @details 게임 UI 는 기본으로 곱하지 않는다(해상도 규칙이 이미 창 크기를 따른다. `UIScaleSettings::_bApplyContentScale` 참고).
         */
        virtual float32 getContentScale() const = 0;
        /**
         * @brief 그리면 가려지는 가장자리(왼쪽, 위, 오른쪽, 아래, 물리 픽셀)입니다 — 노치 · 둥근 모서리 · 시스템 바. 데스크톱 창은 0 이다.
         * @details UI 의 안전 영역(`UIScaleSettings::makeViewport` → `SafeZonePanel`)이 읽는다. 회전하면 변이 바뀌므로 플랫폼 창이 크기 · 회전 통보 때 다시 읽는다.
         *          언리얼 `FDisplayMetrics::TitleSafePaddingSize` · 유니티 `Screen.safeArea` 자리다(기억).
         */
        virtual float4 getSafeAreaInsets() const = 0;

        /** @brief 배율 1 에 해당하는 DPI 입니다(Windows 와 X11 의 기준). */
        static constexpr float32 kReferenceDPI = 96.0f;

        /**
         * @brief 창 시스템의 모니터를 @p outListMonitor 에 담습니다(주 모니터가 0 번). OS 에 묻는 일이라 프레임마다 부르지 않는다 - `getMonitorGeneration` 이 바뀔 때 다시 읽는다.
         * @details Win32 는 `EnumDisplayMonitors`, X11 은 RandR(없으면 X screen 하나 - `X11Monitors.h`), Wayland 는 `wl_output` 이다.
         * @return 창이 없어 물을 곳이 없으면 false 입니다. true 인데 목록이 비면 그 창 시스템에 지금 출력이 없는 것이다(모니터 없는 Wayland 컴포지터는 정상이다). 받는 쪽은 값을 지어내지 않는다.
         */
        [[nodiscard]] virtual bool tryGetMonitors( vector<WindowMonitor>& outListMonitor ) const = 0;
        /** @brief 모니터 값이 바뀌거나(모니터 연결 · 해상도 · 작업 영역 · 배율) 창이 다른 모니터로 옮겨질 때마다 올라가는 수입니다. 값을 들고 있는 쪽은 이것이 달라질 때 `tryGetMonitors` 를 다시 부릅니다. */
        [[nodiscard]] uint32 getMonitorGeneration() const { return _monitorGeneration; }

        // ---- 창이 스스로 하는 포인터 동작(리눅스 입력 관리자가 읽는다) ----
        // 입력 관리자는 창 종류가 아니라 이 질의로 가른다. 커서 모양 · 숨기기는 두 창 모두 스스로 한다(커서는 창의 Display 리소스라 창이 소유하고 창과 함께 내린다).
        // 포인터 묶기는 X11 서버 호출을 입력 관리자가 직접 하므로(`tryGetX11Surface`) X11 창은 하지 않고(기본: 지원 안 함) Wayland 만 컴포지터 확장으로 한다.
        // 새 확장이 더해져도 입력 관리자는 질의 하나만 읽는다.
        // "지원 안 함"이 정상인 곳(해당 없는 창)과 청했는데 안 되는 곳(오류)은 호출 쪽이 가른다 — 여기서는 대신하지 않고 false 로 알린다.
        // 아래 능력 질의 · 요청은 모두 순수 가상이다 — 기본 구현(조용히 아무것도 안 함)이 있으면 새 플랫폼 창이 빠뜨려도 컴파일된다(웹 · Android 의 글 입력이 그랬다, 감사 P-4).
        // 하지 않는 창은 재정의해 false 로 답하고 그 까닭을 적는다.

        /**
         * @brief 이 창에 입력 초점을 요청합니다. 키 · 마우스를 전제하는 시나리오가 시작할 때 부릅니다(앞 단계의 다른 창 · 자식 프로세스 창이 초점을 가져갔을 수 있다).
         * @details 창 관리자가 초점을 돌려주지 않는 곳(X11 의 창 관리자 없는 화면)만 뜻이 있다 — Windows 는 다른 창이 닫히면 OS 가 돌려주고, 쓰고 있는 사람의 전경을 뺏지 않습니다.
         * @return 초점을 청했으면 true, 이 창 시스템에서 앱이 청하지 않거나(OS 가 맡는다) 지금 청할 수 없으면 false 입니다.
         */
        [[nodiscard]] virtual bool requestInputFocus() = 0;
        /** @brief 창이 커서 모양을 스스로 바꾸는지(`setCursorShape` 가 되는지)입니다. */
        [[nodiscard]] virtual bool supportsCursorShape() const = 0;
        /** @brief 커서 모양을 바꿉니다. `supportsCursorShape` 가 아니면 아무것도 하지 않고 false 입니다. */
        [[nodiscard]] virtual bool setCursorShape( CursorShape shape ) = 0;
        /** @brief 창이 포인터를 스스로 묶는지(`setPointerLock` 의 Locked 가 되는지)입니다. 컴포지터 확장이 없으면 false 입니다. */
        [[nodiscard]] virtual bool supportsPointerLock() const = 0;
        /**
         * @brief 포인터를 묶거나 풉니다. 같은 방식을 다시 부르면 아무것도 하지 않는다.
         * @return 요청대로 되었으면(`Released` 는 항상) true, 못 했으면 false 입니다.
         */
        [[nodiscard]] virtual bool setPointerLock( WindowPointerLock lock ) = 0;
        /**
         * @brief 창이 운영체제 글 클립보드를 스스로 잇는지입니다(X11 은 CLIPBOARD 선택의 주인, Wayland 는 `wl_data_device` 선택 — 데이터 장치가 있어야 한다).
         *        아니면 `PlatformClipboard::isAvailable` 이 false 라서 UI 가 엔진 안 클립보드를 쓴다(Windows · 웹 · Android 는 `PlatformClipboard` 가 창 없이 OS 를 연다).
         */
        [[nodiscard]] virtual bool supportsClipboard() const = 0;
        /** @brief 클립보드의 글을 @p outText 에 담습니다. 글이 없거나 시간 안에 답이 없거나 `supportsClipboard` 가 아니면 false 입니다. */
        [[nodiscard]] virtual bool readClipboardText( string& outText ) = 0;
        /** @brief 클립보드 글 한 번 받기의 상한(바이트)과 전체 시한입니다. X11 INCR · Wayland 파이프가 같이 쓴다. 조각마다 기다림만 재면 한 바이트씩 흘리는 상대가 주 스레드를 끝없이 붙든다. */
        static constexpr size_t   kClipboardMaxBytes        = 16u * constant::memory::kBytesPerMegabyte;
        static constexpr Duration kClipboardTransferTimeout = Duration::fromSeconds( 1 );
        /** @brief 클립보드 상대의 답 하나(X11 `SelectionNotify` · Wayland 파이프 읽기 · 쓰기 한 번)를 기다리는 한도입니다. 붙여넣기 한 번이 주 스레드를 이만큼 멈출 수 있다(GLFW · SDL 도 같은 동기 대기다). */
        static constexpr Duration kClipboardReplyTimeout = Duration::fromMilliseconds( 200 );
        /** @brief 받은 조각을 @p inoutText 에 잇습니다. 합이 `kClipboardMaxBytes` 를 넘으면 잇지 않고 false 입니다(받기를 그만둔다). */
        [[nodiscard]] static bool appendClipboardChunk( string& inoutText, string_view chunk );
        /** @brief 클립보드에 글을 씁니다. 못 쓰면(선택 주인이 못 되거나 컴포지터가 일련번호를 거절) false 입니다. */
        [[nodiscard]] virtual bool writeClipboardText( string_view text ) = 0;
        /** @brief 커서를 숨기거나 보입니다. 창이 스스로 하지 않으면 false 입니다. */
        [[nodiscard]] virtual bool setCursorVisible( bool bVisible ) = 0;
        /**
         * @brief 이 창이 OS 파일 끌어 놓기를 어디까지 받는지입니다(능력 표 — `WindowFileDropEvent.h`). 사건은 `registerFileDropHandler` 의 처리기로 온다.
         * @details 순수 가상이다 — 기본값(받지 않음)이 있으면 새 플랫폼 창이 끌어 놓기 길을 빠뜨려도 조용히 컴파일된다(`applyTextInputWanted` 와 같은 까닭). 받지 않는 창은 `None` 을 돌려주며 까닭을 적는다.
         */
        [[nodiscard]] virtual WindowFileDropSupport getFileDropSupport() const = 0;
        /** @brief OS 파일 끌어 놓기 처리기를 겁니다(칸 하나 — 이미 차 있으면 단언). 창 스레드(메인 스레드)에서 걸고 부른다. 받지 않는 창(`getFileDropSupport` 가 `None`)에서는 불리지 않는다. */
        void registerFileDropHandler( WindowFileDropDelegate handler )
        {
            SW_ASSERT( _onFileDrop.isBound() == false );
            _onFileDrop = std::move( handler );
        }
        /** @brief 건 파일 끌어 놓기 처리기를 뗍니다. */
        void unregisterFileDropHandler() { _onFileDrop = {}; }

        // ---- 입력기(IME). 모양은 `WindowTextInputEvent.h` 머리말. 글은 `NativeWindowEvent::kMessageTextInput` 으로 외부 처리기에 온다 ----
        /**
         * @brief @p client 가 글 입력을 원하는지 알립니다. 어느 쪽이든 원하면 입력기가 켜집니다. 가상이 아니다 - 원하는 쪽을 세는 일을 플랫폼이 빠뜨릴 수 없게 하고, 실제 켜고 끄기만 `applyTextInputWanted` 로 내려간다.
         * @details 꺼진 동안 입력기는 키를 가져가지 않는다(게임의 WASD 가 한글 조합에 먹히지 않는다). 키가 낸 글자는 입력기가 꺼져도 확정 글로 온다. 창 스레드(메인 스레드)에서만 부릅니다.
         */
        void requestTextInput( WindowTextInputClient client, bool bWanted );
        /** @brief 입력기를 원하는 쪽이 있는지입니다. */
        [[nodiscard]] bool isTextInputWanted() const { return _textInputClientMask != 0; }
        /** @brief 글 커서의 자리를 알립니다. 같은 자리면 아무것도 하지 않는다. 다시 만든 창에도 그대로 적용된다. 창 스레드(메인 스레드)에서만 부릅니다. */
        void setTextInputArea( const WindowTextInputArea& area );

        // ---- 모션 센서(기기 본체 자이로). 값은 `PlatformInputType::DeviceGyro` 로 온다 ----
        /**
         * @brief 자이로(기기 본체 · 패드 자체)를 쓰려는지 알립니다. 가상이 아니다 - 값이 바뀔 때만 `applyMotionSensorWanted` 로 내려간다.
         * @details 원할 때만 센서를 켜고(Android 전력) 웹은 그때만 권한을 청한다. 창 스레드(메인 스레드)에서만 부릅니다.
         */
        void requestMotionSensor( bool bWanted );
        /** @brief 자이로를 원하는지입니다. */
        [[nodiscard]] bool isMotionSensorWanted() const { return _bMotionSensorWanted == SW_TRUE; }

        /**
         * @brief 창 방식과 (창 모드일 때의) 클라이언트 크기를 바꿉니다.
         * @details 크기가 바뀌면 플랫폼의 크기 통보가 대기 크기를 적고, 다음 프레임 시작의 `applyPendingResize` 가 `registerResizeCallback` 의 콜백을 부른다.
         *          스왑체인은 이 경로(Engine::onMainWindowResize 가 렌더 스레드를 기다린 뒤 resize)로만 바뀐다.
         *          창 스레드(메인 스레드)에서만 부른다. `BorderlessFullscreen` 이면 @p width 와 @p height 는 무시하고 모니터 크기를 쓴다.
         * @return 지원하지 않는 플랫폼이면 false 입니다.
         */
        virtual bool setDisplayMode( WindowDisplayMode mode, uint32 width, uint32 height ) = 0;
        /** @brief 이 데스크톱에서 창을 최소화할 수 있으면 true 입니다. 창 관리자가 없는 X 서버(Xvfb)는 요청해도 아무 일도 없어 false 입니다. */
        [[nodiscard]] virtual bool canMinimize() const = 0;

        /**
         * @brief 창을 최소화하거나 되돌립니다. 최소화 상태(`isMinimized`)는 플랫폼의 통보가 바꾼다.
         * @details 자동화 시나리오(`MinimizeWindow` · `RestoreWindow`)가 최소화 중의 프레임 · 스왑체인 경로를 볼 때 쓴다. 창 스레드(메인 스레드)에서만 부른다.
         * @return 지원하지 않는 플랫폼이면 false 입니다(Wayland 는 되돌리기 요청이 프로토콜에 없다).
         */
        virtual bool setMinimized( bool bMinimized ) = 0;
        /**
         * @brief 자기 창에 포커스를 잃거나(@p bFocused false) 얻는 OS 이벤트를 보내 실제 이벤트 경로를 타게 합니다. OS 포커스는 그대로입니다. 창 스레드(메인 스레드)에서만 부른다.
         * @details 자동화 시나리오(`PostWindowMessage` 의 `KillFocus` · `SetFocus`)가 부른다. Win32 는 이 호출 안에서 처리기가 돌고(`SendMessageW`), X11 은 다음 `processMessages` 가 받는다.
         *          받은 뒤에는 `hasFocus` 도 @p bFocused 다 — 창이 화면에 보여 포커스를 쥔 실행에서도 시나리오가 배경 상태를 만든다. 창 시스템의 포커스가 실제로 바뀌면 그 값이 다시 덮는다
         *          (통보를 받는 창은 다음 통보, 물어서 아는 Win32 는 물은 값이 바뀔 때 — `syncPlatformFocus`).
         *          언리얼 `FGenericWindow` · Godot `DisplayServer` 처럼 창 시스템 일은 창의 가상 함수에 두어 자동화 층이 플랫폼을 모른다.
         * @return 지원하지 않는 플랫폼이면 false 입니다(Wayland 는 클라이언트가 자기 키보드 enter · leave 를 보낼 길이 없다).
         */
        [[nodiscard]] virtual bool sendFocusEvent( bool bFocused ) = 0;
        /** @brief 마지막 `setDisplayMode` 가 고른 창 방식입니다. */
        WindowDisplayMode getDisplayMode() const { return _displayMode; }
        /**
         * @brief 사용자가 창을 줄일 수 있는 가장 작은 클라이언트 크기(물리 픽셀)를 정합니다. 0 이면 제한하지 않습니다.
         * @details 창 모드에만 적용한다(Win32 `WM_GETMINMAXINFO`, X11 `WM_NORMAL_HINTS` 최소 크기). 지금 창이 이보다 작으면 이 크기로 키운다.
         *          다시 만든 창(`recreate`)에도 그대로 적용된다. 창 스레드(메인 스레드)에서만 부른다.
         */
        void setMinimumClientSize( uint32 width, uint32 height );
        /** @brief `setMinimumClientSize` 의 가로 크기입니다. 0 이면 제한이 없습니다. */
        uint32 getMinimumClientWidth() const { return _minClientWidth; }
        /** @brief `setMinimumClientSize` 의 세로 크기입니다. 0 이면 제한이 없습니다. */
        uint32 getMinimumClientHeight() const { return _minClientHeight; }

    private:
        /** 제목을 거는 길을 하나로 만든다 — 호출할 수 있는 곳은 `MainWindowSubsystem`(개발 도구의 제목 추적기가 `applyWindowTitle` 로 부른다) 뿐이다. 다른 곳은 컴파일 오류다. */
        friend class MainWindowSubsystem;
        /**
         * @brief 창 제목을 바꿉니다(UTF-8). 같은 제목이거나 빈 제목이면 아무것도 하지 않습니다. 창 스레드(메인 스레드)에서만 부릅니다.
         * @details 제목은 `_arrTitle` 에 남아 `recreate` 가 같은 제목으로 다시 만듭니다(빈 제목은 `recreate` 가 거절하므로 받지 않습니다).
         *          `kTitleCapacity` 를 넘는 제목은 오류를 남기고 받지 않습니다(지금 제목이 그대로 남습니다).
         */
        void setTitle( const utf8* pTitle );

        /**
         * @brief 바둑판 칸 @p slot 에 놓을 틀 왼쪽 위 좌표입니다. 원점은 주 모니터의 작업 영역 @p workArea 왼쪽 위다(작업 표시줄 · 패널 밖).
         * @details 칸 간격은 클라이언트 크기 + 틀 양쪽 두께라 이웃 창의 틀이 겹치지 않는다. 작업 영역이 모자라면 창 크기를 줄이지 않고(시나리오 그림 해상도다)
         *          가로 간격을 열 수에 맞게 좁혀 겹침을 고르게 나누고, 아래로 넘치는 행은 작업 영역 아래끝에 붙인다 — 모든 창이 작업 영역 안에 보인다.
         */
        FUNCTION( TestCallable )
        static void computeTilePosition( const WindowTileSlot& slot, uint32 clientWidth, uint32 clientHeight, const WindowFrameExtents& extents, const WindowMonitorRect& workArea, int32& outX,
                                         int32& outY );

    public:
        /** @brief 지금 제목입니다(UTF-8, 널 종료). 창이 직접 들고 있어 힙을 쓰지 않습니다. */
        const utf8* getTitle() const { return _arrTitle; }
        /** @brief 제목이 담기는 최대 바이트(널 포함)입니다. 넘는 제목은 `setTitle` · `initializeWindow` 가 오류로 거절합니다. */
        static constexpr uint32 kTitleCapacity = constant::buffer::kMax256;

        // ------------------------------------------------------------------------------
        // IRenderSurface: RHI 가 창 시스템을 모르는 채로 묻는 다섯 가지
        // ------------------------------------------------------------------------------
        void*              getSurfaceHandle() const override { return getNativeHandle(); }
        void*              findSurfaceDisplay() const override { return findNativeDisplay(); }
        RHILogicalExtent   getSurfaceExtent() const override { return RHILogicalExtent{ getWidth(), getHeight() }; }
        [[nodiscard]] bool recreateSurface() override { return recreate(); }
        /**
         * @brief 창을 화면에 띄우거나 숨깁니다. "보이기로 했다" 는 사실을 기억합니다.
         * @details 이 함수는 가상이 아니다. 의도를 기록하는 일을 플랫폼이 빠뜨릴 수 없게 하기 위해서다.
         *          실제로 창을 띄우고 내리는 일만 `applyWindowVisibility` 로 내려간다.
         */
        void showWindow( bool bShow )
        {
            _bVisibleRequested = bShow ? SW_TRUE : SW_FALSE;
            applyWindowVisibility( bShow );
        }

        /**
         * @brief 지금 화면에 보이는지 플랫폼에 직접 묻습니다.
         * @warning 이 함수는 `isVisibleRequested()` 와 다른 질문입니다. X11 에서는 `XMapWindow` 가
         *          요청일 뿐이고 창 관리자가 실제로 매핑하기 전까지 `IsViewable` 이 아닙니다.
         *          즉 방금 보이라고 한 창도 여기서는 false 입니다. 최소화나 다른 워크스페이스도 같습니다.
         *          "다시 만든 뒤 복원할까" 같은 판단에는 쓰지 마십시오(그래서 `recreate` 는 의도를 봅니다).
         */
        virtual bool isVisible() const = 0;

        /**
         * @brief 보이기로 정해져 있는지 반환합니다. 마지막 `showWindow()` 의 인자입니다.
         * @details 창 관리자의 사정과 상관없이 바로 답합니다. 창을 다시 만들 때 복원할지를 정하는
         *          것은 이 값입니다. 화면 상태가 아니라 우리가 원한 상태가 기준이어야 합니다.
         */
        bool isVisibleRequested() const { return _bVisibleRequested == SW_TRUE; }

        // 아래 처리기는 칸마다 주인이 하나다(이미 차 있으면 단언). 건 쪽이 창보다 먼저 사라지면 자기 종료에서 `unregister…` 로 뗀다. 창 스레드(메인 스레드)에서 걸고 떼고 부른다.

        /** @brief 외부 이벤트 처리기(예: ImGui)를 겁니다. */
        void registerCustomMessageHandler( WindowMessageHandlerDelegate handler )
        {
            SW_ASSERT( _customHandler.isBound() == false );
            _customHandler = std::move( handler );
        }
        /** @brief 건 외부 이벤트 처리기를 뗍니다. */
        void unregisterCustomMessageHandler() { _customHandler = {}; }

        /**
         * @brief 접근성 클라이언트(스크린 리더)의 객체 요청에 답하는 처리기를 겁니다(Win32 `WM_GETOBJECT`). X11 은 보내는 메시지가 없어 부르지 않는다.
         * @details 외부 이벤트 처리기(`registerCustomMessageHandler`)와 따로 둔다 — 그쪽은 결과 값을 돌려줄 수 없고(처리하면 늘 1), 접근성 요청은 결과(제공자 핸들)가 답이다.
         *          처리기는 @p outResult 에 창 프로시저가 돌려줄 값을 적고 true 를 돌려준다. false 면 기본 처리로 간다.
         */
        void registerAccessibilityQueryHandler( WindowAccessibilityQueryDelegate handler )
        {
            SW_ASSERT( _accessibilityQuery.isBound() == false );
            _accessibilityQuery = std::move( handler );
        }
        /** @brief 건 접근성 요청 처리기를 뗍니다. */
        void unregisterAccessibilityQueryHandler() { _accessibilityQuery = {}; }

        /** @brief 창 크기가 바뀔 때 부를 콜백을 겁니다. 플랫폼 통보 안에서가 아니라 `applyPendingResize`(프레임 시작)에서 마지막 크기로 한 번 불린다. */
        void registerResizeCallback( WindowResizeDelegate callback )
        {
            SW_ASSERT( _onResize.isBound() == false );
            _onResize = std::move( callback );
        }
        /** @brief 건 크기 콜백을 뗍니다. */
        void unregisterResizeCallback() { _onResize = {}; }
        /**
         * @brief 지난 적용 뒤 크기가 바뀌었으면 크기 콜백을 마지막 크기로 한 번 부릅니다. 메인 루프가 프레임 시작에 부른다(모달 루프 틱도 같다).
         * @details 창 메시지마다 스왑체인을 바꾸면 끌기 한 번에 `waitIdle` + `resize` 가 메시지 수만큼 돌았다(감사 P-2). 언리얼 `FSlateApplication` 도
         *          크기 통보를 모아 프레임에서 뷰포트를 바꾼다. 창 스레드(메인 스레드)에서만 부릅니다.
         */
        void applyPendingResize();
        /**
         * @brief 플랫폼 모달 루프(Win32 창 끌기 · 크기 조절) 동안 메인 루프 대신 프레임을 돌릴 콜백을 겁니다.
         * @details 그 루프 안에서는 메인 루프의 `processMessages` 가 돌아오지 않아 게임 · 리슨 호스트 · 오디오가 멈췄다(감사 P-2). Godot 은 `WM_ENTERSIZEMOVE` 에
         *          타이머를 걸어 `WM_TIMER` 에서 `Main::iteration()` 을 부른다 — 같은 모양이다. 재진입은 `updateModalLoop` 가 막는다.
         */
        void registerModalLoopUpdateCallback( WindowModalLoopUpdateDelegate callback )
        {
            SW_ASSERT( _onModalLoopUpdate.isBound() == false );
            _onModalLoopUpdate = std::move( callback );
        }
        /** @brief 건 모달 루프 틱 콜백을 뗍니다. */
        void unregisterModalLoopUpdateCallback() { _onModalLoopUpdate = {}; }
        /** @brief 모달 루프 틱 콜백이 도는 중인지입니다. 그 안에서는 창을 다시 만들면 안 된다(그 창의 모달 루프가 아직 돈다). */
        [[nodiscard]] bool isInModalLoopUpdate() const { return _bInModalLoopUpdate == SW_TRUE; }
        /** @brief 렌더러의 수명 이벤트 처리기를 겁니다(`notifyLifecycleEvent`). 표면을 놓고 다시 짓는 쪽이라 구독자(`registerLifecycleListener`) 뒤에 마지막으로 불린다. */
        void registerLifecycleCallback( WindowLifecycleDelegate callback )
        {
            SW_ASSERT( _onLifecycle.isBound() == false );
            _onLifecycle = std::move( callback );
        }
        /** @brief 건 렌더러 수명 처리기를 뗍니다. */
        void unregisterLifecycleCallback() { _onLifecycle = {}; }
        /**
         * @brief 수명 이벤트 구독자를 더합니다 — 앱이 멈추면 입력 리셋 · 진동 정지 · 오디오 멈춤을 거는 자리다(감사 P-6).
         * @details 언리얼 `ApplicationWillEnterBackgroundDelegate`(멀티캐스트) · 유니티 `OnApplicationPause` 자리다. 렌더러 처리기(`registerLifecycleCallback`)보다 먼저, 더한 차례로 불린다.
         */
        [[nodiscard]] Subscription registerLifecycleListener( const WindowLifecycleDelegate& listener ) { return _lifecycleListeners.add( listener ); }

        /** @brief 닫기 전에 불리는 처리기를 겁니다. false 를 반환하면 닫기를 보류합니다. */
        void registerCloseQueryHandler( WindowCloseQueryDelegate handler )
        {
            SW_ASSERT( _closeQuery.isBound() == false );
            _closeQuery = std::move( handler );
        }
        /** @brief 건 닫기 처리기를 뗍니다. */
        void unregisterCloseQueryHandler() { _closeQuery = {}; }
        /** @brief 확인 없이 종료 플래그를 켭니다. */
        void forceClose();
        /** @brief 닫기 쿼리를 거쳐 종료를 시도합니다. 허용되면 true 입니다. */
        [[nodiscard]] bool tryBeginClose();

    protected:
        /**
         * @brief 네이티브 윈도우 핸들을 반환합니다. 어느 창 시스템의 것인지는 `getSurfaceType` 가 말한다(Win32 `HWND` · X11 창 ID · Wayland `wl_surface*`).
         * @details 보호 구역이다 — 바깥에서 `HWND` 나 X11 `Window` 로 읽을 수 있으면 종류를 확인하지 않은 호출이 다시 생긴다. 바깥은 `tryGetWin32Handle` · `tryGetX11Surface` 나 `getSurfaceHandle`(종류와 함께 읽는 RHI) 를 쓴다.
         */
        virtual void* getNativeHandle() const = 0;

        /**
         * @brief 네이티브 디스플레이 연결을 반환합니다. 없으면 nullptr. 어느 창 시스템의 것인지는 `getSurfaceType` 가 말한다.
         * @details 보호 구역이다 — 바깥에서 `Display*` 로 읽을 수 있으면 Wayland 의 `wl_display*` 를 읽는 호출이 다시 생긴다. 바깥은 `tryGetX11Surface` 나 `findSurfaceDisplay`(종류와 함께 읽는 RHI) 를 쓴다.
         */
        virtual void* findNativeDisplay() const { return nullptr; }

        /** @brief 실제로 창을 띄우거나 내립니다. 의도 기록은 기반이 이미 했습니다. */
        virtual void applyWindowVisibility( bool /*bShow*/ ) {}

        /**
         * @brief 창 틀 왼쪽 위의 지금 화면 좌표입니다(`recreate` 가 새 창을 같은 자리에 놓으려고 읽는다).
         * @details 플랫폼마다 묻는 API 가 다르다(`GetWindowRect`, `XGetWindowAttributes`). 창이 없거나 이 창 시스템이 알려 주지 않으면(Wayland) 없음이고, 그러면 새 창은 플랫폼이 놓는다.
         */
        [[nodiscard]] virtual optional<int2> tryReadFramePosition() const { return nullopt; }
        /**
         * @brief 최소 크기를 플랫폼에 알립니다. 값은 `_minClientWidth` 와 `_minClientHeight` 에 이미 있습니다.
         * @details 메시지를 받을 때마다 값을 읽는 플랫폼(Win32 `WM_GETMINMAXINFO`)은 할 일이 없다.
         */
        virtual void applyMinimumClientSize() {}
        /** @brief 창 모드 크기를 `setMinimumClientSize` 의 하한 위로 올립니다. OS 가 막아 주지 않는 플랫폼의 `setDisplayMode` 가 부른다(X11 의 힌트는 사용자 조작용이라 프로그램의 크기 바꾸기를 막지 않고, Wayland 는 크기를 클라이언트가 정한다). */
        void clampToMinimumClientSize( uint32& inoutWidth, uint32& inoutHeight ) const
        {
            inoutWidth  = inoutWidth < _minClientWidth ? _minClientWidth : inoutWidth;
            inoutHeight = inoutHeight < _minClientHeight ? _minClientHeight : inoutHeight;
        }
        /** @brief `_arrTitle` 을 플랫폼 창의 제목 줄에 겁니다. 창이 아직 없으면 아무것도 하지 않습니다(만들 때 `_arrTitle` 로 겁니다). */
        virtual void applyTitle() {}
        /**
         * @brief 입력기를 켜거나 끕니다(모바일 · 웹은 화면 키보드). 값이 바뀔 때만 불린다. 창을 만들 때는 플랫폼의 `initializeWindow` 가 `isTextInputWanted` 로 맞춘다.
         * @details 순수 가상이다 — 기본 구현(아무것도 안 함)이 있으면 새 플랫폼 창이 글 입력 길을 빠뜨려도 컴파일된다(웹 · Android 가 그랬다, 감사 P-4).
         *          못 하는 플랫폼은 재정의해 그 까닭을 적는다(SDL `SDL_StartTextInput` 도 백엔드마다 구현한다).
         */
        virtual void applyTextInputWanted( bool bWanted ) = 0;
        /** @brief 입력기에 글 커서의 자리를 알립니다. 순수 가상인 까닭은 `applyTextInputWanted` 와 같다 — 자리를 받는 API 가 없는 플랫폼은 재정의해 그렇다고 적는다. */
        virtual void applyTextInputArea( const WindowTextInputArea& area ) = 0;
        /** @brief 기기 자이로를 켜거나 끕니다. 값이 바뀔 때만 불린다. 순수 가상인 까닭은 `applyTextInputWanted` 와 같다 — 본체 센서가 없는 플랫폼은 재정의해 그렇다고 적는다. */
        virtual void applyMotionSensorWanted( bool bWanted ) = 0;
        /** @brief 조합 · 확정 글을 외부 처리기(`registerCustomMessageHandler`)에 넘깁니다. 플랫폼 창만 부른다. */
        void dispatchTextInput( WindowTextInputType type, string_view text );
        /** @brief 입력 하나(`PlatformInputEvent`)를 외부 처리기(`registerCustomMessageHandler`)에 넘깁니다. 처리기가 없으면 버린다. 콜백 입력 창(웹 · Android)과 Wayland 창만 부른다. */
        void dispatchPlatformInput( const PlatformInputEvent& input );
        /** @brief 파일 끌어 놓기 사건을 처리기(`registerFileDropHandler`)에 넘깁니다. 처리기가 없으면 버린다. 플랫폼 창만 부른다. */
        void dispatchFileDrop( const WindowFileDropEvent& event );

        /**
         * @brief @p pTitle 을 `_arrTitle` 에 담습니다(nullptr 은 빈 제목). 플랫폼의 `initializeWindow` 가 처음에 부릅니다.
         * @return `kTitleCapacity` 를 넘으면 오류를 남기고 false 입니다(제목을 자르지 않는다 — 창을 만들지 않는다).
         */
        [[nodiscard]] bool storeTitle( const utf8* pTitle );

        /**
         * @brief 플랫폼 메시지 처리가 새 클라이언트 크기를 받으면 부릅니다. 크기를 적고 적용 대기만 켠다 — 콜백은 `applyPendingResize` 가 부른다.
         * @details 0 크기(최소화)는 플랫폼이 거른다. 다시 만드는 중(`_bRecreating`)이면 크기만 적는다. 같은 크기면 아무것도 하지 않는다.
         */
        void notifyResized( uint32 width, uint32 height );
        /** @brief 플랫폼 모달 루프 안의 타이머가 부릅니다. 모달 루프 틱 콜백(프레임 하나 — 대기 크기 적용도 그 안이다)을 부른다. 콜백 안에서 다시 오면(중첩 메시지 펌프) 건너뛴다. */
        void updateModalLoop();
        /** @brief 플랫폼 메시지 처리가 최소화 이벤트를 받으면 부릅니다(`isMinimized`). */
        void setMinimizedState( bool bMinimized ) { _bMinimized = bMinimized ? SW_TRUE : SW_FALSE; }
        /** @brief 플랫폼 메시지 처리가 포커스 이벤트를 받으면 부릅니다(`hasFocus`). */
        void setFocusState( bool bFocused ) { _bFocused = bFocused ? SW_TRUE : SW_FALSE; }
        /**
         * @brief 포커스 통보가 없어 창 시스템에 물어 아는 플랫폼(Win32 전경 창)이 `processMessages` 마다 물은 값을 넘깁니다. 물은 값이 바뀐 때만 포커스 상태를 바꿉니다.
         * @details 바뀜만 통보로 삼아야 통보를 받는 창(X11 `FocusIn` · `FocusOut`)과 같은 규칙이 된다 — 그 사이 `sendFocusEvent` 가 적은 상태는 창 시스템의 포커스가 실제로 바뀔 때까지 남는다.
         *          물을 때마다 덮으면 전경에 있는 창에서 시나리오의 `KillFocus` 가 다음 프레임에 지워진다.
         */
        void syncPlatformFocus( bool bPlatformFocused );
        /** @brief 플랫폼 메시지 처리가 모니터 변화를 받으면 부릅니다(`getMonitorGeneration`). */
        void notifyMonitorsChanged() { ++_monitorGeneration; }

    private:
        /**
         * @brief 다음 `initializeWindow` 가 창 틀의 왼쪽 위를 놓을 화면 좌표를 정합니다. 부르지 않으면 플랫폼이 놓습니다(Win32 `CW_USEDEFAULT`).
         * @details 다시 만들기(`recreate`)는 그때의 창 위치를 다시 잡으므로 이 값은 처음 만들 때만 뜻이 있다.
         */
        void setInitialPosition( int32 x, int32 y ) { _restorePosition = int2{ x, y }; }

    protected:
        /**
         * @brief `recreate` 가 같은 제목으로 다시 만들 제목입니다.
         * @details 창 안의 고정 버퍼다. 창은 엔진 종료 뒤에 파괴되므로, 힙 문자열이면 기동 뒤에 바꾼 제목(에디터)이 엔진 종료 누수 보고에 그 태그의 증가로 남았다.
         */
        utf8                                            _arrTitle[kTitleCapacity];
        WindowMessageHandlerDelegate                    _customHandler;
        WindowAccessibilityQueryDelegate                _accessibilityQuery;
        WindowLifecycleDelegate                         _onLifecycle;
        MulticastDelegate<void( WindowLifecycleEvent )> _lifecycleListeners; ///< `registerLifecycleListener` — 렌더러 처리기보다 먼저 불린다
        WindowCloseQueryDelegate                        _closeQuery;
        WindowFileDropDelegate                          _onFileDrop; ///< `registerFileDropHandler`
        uint32                                          _width;
        uint32                                          _height;
        uint8                                           _bShouldClose : 1;
        /**
         * @brief 다시 만드는 중인지 나타냅니다.
         * @details 플랫폼 메시지 처리기가 이 플래그를 보고 그 사이의 리사이즈와 닫기 통보를 삼킨다.
         *          다시 만드는 과정의 `destroy()` 가 앱 종료로 오해되면 안 되기 때문이다.
         *          절차가 이 클래스로 올라왔으므로 플래그도 같이 올라왔다.
         */
        uint8               _bRecreating         : 1;
        uint8               _bVisibleRequested   : 1; /**< 마지막 showWindow() 의 인자. 화면 상태가 아니라 의도. */
        uint8               _bMinimized          : 1; /**< 창 이벤트가 알린 최소화 상태(`isMinimized`). */
        uint8               _bFocused            : 1; /**< 창 이벤트가 알린 포커스 상태(`hasFocus`). */
        uint8               _bSurfaceLost        : 1; /**< 표면을 잃은 상태(`isRenderPaused`). */
        uint8               _bAppSuspended       : 1; /**< 앱이 멈춘 상태(`isRenderPaused`). */
        uint8               _bMotionSensorWanted : 1; /**< 마지막 `requestMotionSensor` 의 값. */
        WindowDisplayMode   _displayMode;             /**< 마지막 `setDisplayMode` 가 고른 방식. */
        uint8               _textInputClientMask;     /**< 입력기를 원하는 쪽(`WindowTextInputClient` 비트). */
        uint8               _arrReserved[5];
        WindowTextInputArea _textInputArea; /**< 마지막 `setTextInputArea` 의 값. */
        /** @brief 다음 `initializeWindow` 가 놓을 위치입니다(`setInitialPosition` · `recreate`). 없으면 플랫폼이 놓습니다. */
        optional<int2> _restorePosition;
        uint32         _minClientWidth;             /**< 사용자가 줄일 수 있는 가장 작은 클라이언트 가로(물리 픽셀)입니다. 0 이면 제한이 없습니다. */
        uint32         _minClientHeight;            /**< 위와 같습니다(세로). */
        DevCounter     _renderPausedTickCount;      /**< `getRenderPausedTickCount` 의 값입니다. */
        uint32         _monitorGeneration;          /**< `getMonitorGeneration` 의 값입니다. */
        uint32         _simulatedInterruptionTicks; /**< 흉내 낸 멈춤의 남은 틱입니다(`simulateAppInterruption`). 0 이면 흉내 내지 않습니다. */

    private:
        // 크기 콜백 칸은 기반만 만진다 — 플랫폼이 메시지 처리 안에서 바로 부르는 길(감사 P-2)을 형식으로 막는다. 플랫폼은 `notifyResized` 만 부른다.
        WindowResizeDelegate          _onResize;
        WindowModalLoopUpdateDelegate _onModalLoopUpdate;
        PROPERTY( NoSave )
        uint8                  _bResizePending     : 1; /**< 적용을 기다리는 크기 변경(`applyPendingResize`). */
        uint8                  _bInModalLoopUpdate : 1; /**< 모달 루프 틱 콜백이 도는 중(`updateModalLoop` 의 재진입 가드). */
        uint8                  _bPlatformFocused   : 1; /**< 창 시스템에 마지막으로 물은 포커스(`syncPlatformFocus`). `_bFocused` 와 달리 `sendFocusEvent` 가 바꾸지 않는다. */
        [[maybe_unused]] uint8 _reservedResize     : 5;
    };
} // namespace sw

#include "pch.h"

#include "Engine/Platform/Window/Windows/Win32Window.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Module/DynamicLibrary.h"

#include "Engine/Platform/Window/NativeWindowEvent.h"
#include "Engine/Platform/Window/WindowMonitor.h"

#include <imm.h>
#include <shellapi.h>

#pragma comment( lib, "imm32.lib" )

namespace sw
{
    namespace
    {
        struct Win32WindowInternal
        {
            static constexpr uint32 kMinDisplayBitsPerPixel = 32;

            /** @brief 창 끌기 · 크기 조절 모달 루프 동안 프레임을 돌리는 타이머의 id 입니다(`WM_ENTERSIZEMOVE` 에 걸고 `WM_EXITSIZEMOVE` 에 끈다). */
            static constexpr UINT_PTR kModalLoopTimerID = 1;

            using PfnGetDpiForMonitor = HRESULT( WINAPI* )( HMONITOR, int32, UINT*, UINT* );

            /** @brief Shcore.dll 의 `GetDpiForMonitor` 입니다. Engine 은 Shcore 를 링크하지 않는다(imgui_impl_win32 도 올려 쓴다). 프로세스 끝까지 둔다. */
            static PfnGetDpiForMonitor findGetDpiForMonitor()
            {
                const DynamicLibraryView shellCore = DynamicLibrary::loadSystem( "Shcore.dll" ).leakForProcessLifetime();
                return reinterpret_cast<PfnGetDpiForMonitor>( shellCore.findSymbol( "GetDpiForMonitor" ) ); // 빈 뷰면 nullptr
            }

            static WindowMonitorRect toRect( const RECT& rect )
            {
                return WindowMonitorRect{
                    int2{             rect.left,               rect.top},
                    int2{rect.right - rect.left, rect.bottom - rect.top}
                };
            }

            static BOOL CALLBACK onEnumMonitor( HMONITOR hMonitor, HDC /*hdc*/, LPRECT /*pClip*/, LPARAM userData )
            {
                static const PfnGetDpiForMonitor s_pfnGetDpiForMonitor = findGetDpiForMonitor();

                MONITORINFOEXW info{};
                info.cbSize = sizeof( info );
                if ( GetMonitorInfoW( hMonitor, &info ) == FALSE )
                    return TRUE; // 그 사이 빠진 모니터다 - 나머지를 읽는다

                WindowMonitor monitor;
                monitor._name                    = StringUtil::utf16ToUTF8( info.szDevice );
                monitor._area                    = toRect( info.rcMonitor );
                monitor._workArea                = toRect( info.rcWork );
                monitor._bPrimary                = ( info.dwFlags & MONITORINFOF_PRIMARY ) != 0;
                UINT            dpiX             = 0;
                UINT            dpiY             = 0;
                constexpr int32 kMdtEffectiveDpi = 0; // MDT_EFFECTIVE_DPI(shellscalingapi.h 를 끌어오지 않는다)
                const bool      bGotDPI          = s_pfnGetDpiForMonitor != nullptr && SUCCEEDED( s_pfnGetDpiForMonitor( hMonitor, kMdtEffectiveDpi, &dpiX, &dpiY ) );
                if ( bGotDPI && dpiX > 0 )
                    monitor._contentScale = static_cast<float32>( dpiX ) / GenericWindow::kReferenceDPI;

                DEVMODEW mode{};
                mode.dmSize = sizeof( mode );
                for ( DWORD modeIndex = 0; EnumDisplaySettingsW( info.szDevice, modeIndex, &mode ) != FALSE; ++modeIndex )
                {
                    if ( mode.dmBitsPerPel >= kMinDisplayBitsPerPixel )
                        monitor._listResolution.push_back( int2{ static_cast<int32>( mode.dmPelsWidth ), static_cast<int32>( mode.dmPelsHeight ) } );
                }
                monitor.normalizeResolutions();
                reinterpret_cast<vector<WindowMonitor>*>( userData )->push_back( std::move( monitor ) );
                return TRUE;
            }

            /**
             * @brief 클라이언트 크기에 테두리 · 제목 줄을 더한 창 사각형입니다. @p dpi 의 테두리 두께로 잰다 — `AdjustWindowRect` 는 시스템 DPI 로 재서
             *        배율이 다른 모니터에서 클라이언트 크기가 어긋났다(감사 P-12, 언리얼 · SDL 의 `AdjustWindowRectExForDpi`).
             */
            static RECT computeFrameRect( uint32 clientWidth, uint32 clientHeight, UINT dpi )
            {
                RECT frameRect = { 0, 0, static_cast<LONG>( clientWidth ), static_cast<LONG>( clientHeight ) };
                AdjustWindowRectExForDpi( &frameRect, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi );
                return frameRect;
            }

            /**
             * @brief 전경 창(사용자가 지금 쓰는 창)이 이 프로세스의 것이면 true 입니다. 창 하나가 아니라 프로세스로 견준다 — 에디터의 떠 있는 ImGui 창 · 파일 대화 상자가 전경이어도 앱은 전경이다
             *        (언리얼 `FWindowsPlatformApplicationMisc::IsThisApplicationForeground` 와 같은 질의).
             * @details 활성 창은 스레드 메시지 큐마다 하나씩 있고(`GetActiveWindow`) 전경 창은 시스템에 하나다. `ShowWindow( SW_SHOWNORMAL )` 은 창을 활성화하지만 `SetForegroundWindow` 는 전경 권한이 없으면
             *          작업 표시줄만 깜박이고 거절된다 — 그 창은 제 큐에서만 활성이고 `WM_ACTIVATEAPP( FALSE )` 도 받지 않는다. 전경이 넘어가는 사이에는 전경 창이 없을 수 있다(nullptr — 우리 것이 아니다).
             *          출처: https://learn.microsoft.com/en-us/windows/win32/winmsg/window-features#foreground-and-background-windows ("To check if your application window is the foreground window, compare the handle
             *          returned by GetForegroundWindow"), https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getforegroundwindow ("can be NULL ... when a window is losing activation"),
             *          https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setforegroundwindow (거절 조건), https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getwindowthreadprocessid
             */
            static bool isForegroundProcess()
            {
                const HWND hForeground = GetForegroundWindow();
                DWORD      processID   = 0;
                return hForeground != nullptr && GetWindowThreadProcessId( hForeground, &processID ) != 0 && processID == GetCurrentProcessId();
            }
        };
    } // namespace

    Win32Window::Win32Window()
        : _hWnd{ nullptr }
        , _hMonitor{ nullptr }
        , _reservedWin32{ 0 }
        , _padding{ 0 }
    {
    }

    Win32Window::~Win32Window()
    {
        Win32Window::destroy();
    }

    /**
     * @brief Win32 창 클래스를 등록하고 오버랩 창(WS_OVERLAPPEDWINDOW)을 만듭니다. 띄우는 것은 showWindow() 입니다.
     */
    bool Win32Window::initializeWindow( const utf8* pTitle, uint32 width, uint32 height )
    {
        _width  = width;
        _height = height;
        if ( storeTitle( pTitle ) == false )
            return false; // 오류는 storeTitle 이 남겼다
        const wstring titleW = StringUtil::utf8ToUTF16( _arrTitle );

        HINSTANCE hInstance = GetModuleHandleW( nullptr );

        // CS_OWNDC: DXGI↔OpenGL 핫스왑 때 WGL GetDC/SwapBuffers 가 안정적으로 돌려면 꼭 필요하다
        WNDCLASSEXW wc{};
        wc.cbSize      = sizeof( WNDCLASSEXW );
        wc.style       = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
        wc.lpfnWndProc = wndProc;
        wc.hInstance   = hInstance;
        // 실행 파일(App.exe)의 아이콘 리소스다. hInstance 는 프로세스 exe 라 Engine.dll 안에서도 App.exe 리소스를 찾는다. 없으면 nullptr(기본 아이콘).
        wc.hIcon   = LoadIconW( hInstance, MAKEINTRESOURCEW( constant::window::kAppIconAssetID ) );
        wc.hIconSm = wc.hIcon;
        // IDC_* 는 TCHAR 매크로(A 판 포인터 모양의 정수 자원 id)라 W 판에 맞게 넘긴다.
        wc.hCursor       = LoadCursorW( nullptr, reinterpret_cast<LPCWSTR>( IDC_ARROW ) );
        wc.lpszClassName = L"SWEngineWindowClass_OWNDC";

        RegisterClassExW( &wc );

        const RECT rc = Win32WindowInternal::computeFrameRect( width, height, GetDpiForSystem() ); // 창이 아직 없어 놓일 모니터를 모른다 — 시스템 DPI 로 잰다

        _hWnd = CreateWindowExW(
            0,
            L"SWEngineWindowClass_OWNDC",
            titleW.c_str(),
            WS_OVERLAPPEDWINDOW,
            _restorePosition.has_value() ? _restorePosition->_x : CW_USEDEFAULT,
            _restorePosition.has_value() ? _restorePosition->_y : CW_USEDEFAULT,
            rc.right - rc.left,
            rc.bottom - rc.top,
            nullptr,
            nullptr,
            hInstance,
            this );

        if ( _hWnd == nullptr )
            return false;
        DragAcceptFiles( _hWnd, TRUE ); // 탐색기의 파일 놓기를 받는다(`WM_DROPFILES` — `getFileDropSupport`)
        // 원하는 쪽이 없으면 입력기는 꺼 둔다(X11 · Wayland 와 같다) - 한글 입력기가 켜진 채 게임을 해도 WASD 가 조합으로 가지 않는다.
        applyTextInputWanted( isTextInputWanted() );

        SW_LOG_INFO_ID( "Win32Window.NativeWin32WindowCreated", "Native Win32 Window created successfully! (%#×%#)", width, height );
        return true;
    }

    /**
     * @brief Win32 창 핸들을 파괴하고 리소스를 정리합니다.
     */
    void Win32Window::destroy()
    {
        if ( _hWnd != nullptr )
        {
            DestroyWindow( _hWnd );
            _hWnd = nullptr;
        }
    }

    void Win32Window::applyTitle()
    {
        if ( _hWnd != nullptr )
            SetWindowTextW( _hWnd, StringUtil::utf8ToUTF16( _arrTitle ).c_str() );
    }

    void Win32Window::applyWindowVisibility( bool bShow )
    {
        if ( _hWnd == nullptr )
            return;

        if ( bShow )
        {
            ShowWindow( _hWnd, SW_SHOWNORMAL );
            UpdateWindow( _hWnd );
            SetForegroundWindow( _hWnd );
            SetFocus( _hWnd );
        }
        else
        {
            ShowWindow( _hWnd, SW_HIDE );
        }
    }

    bool Win32Window::isVisible() const
    {
        return ( _hWnd != nullptr ) ? ( IsWindowVisible( _hWnd ) != FALSE ) : false;
    }

    float32 Win32Window::getContentScale() const
    {
        if ( _hWnd == nullptr )
            return 1.0f;
        const UINT dpi = GetDpiForWindow( _hWnd );
        return dpi > 0 ? static_cast<float32>( dpi ) / kReferenceDPI : 1.0f;
    }

    bool Win32Window::tryGetMonitors( vector<WindowMonitor>& outListMonitor ) const
    {
        outListMonitor.clear();
        if ( _hWnd == nullptr )
            return false;
        if ( EnumDisplayMonitors( nullptr, nullptr, &Win32WindowInternal::onEnumMonitor, reinterpret_cast<LPARAM>( &outListMonitor ) ) == FALSE )
            SW_LOG_WARNING_ID( "Win32Window.EnumDisplayMonitorsFailed", "EnumDisplayMonitors failed (error %#) - the monitor list is incomplete", GetLastError() );
        WindowMonitor::orderPrimaryFirst( outListMonitor );
        return true;
    }

    void Win32Window::applyTextInputWanted( bool bWanted )
    {
        if ( _hWnd != nullptr )
            (void)ImmAssociateContextEx( _hWnd, nullptr, bWanted ? IACE_DEFAULT : 0 );
    }

    void Win32Window::applyTextInputArea( const WindowTextInputArea& area )
    {
        if ( _hWnd == nullptr )
            return;
        HIMC hImc = ImmGetContext( _hWnd );
        if ( hImc == nullptr )
            return; // 입력기가 꺼진 동안이다 - 켜진 뒤 다음 자리 변화가 놓는다
        const POINT     position{ area._position._x, area._position._y };
        COMPOSITIONFORM composition{};
        composition.dwStyle      = CFS_FORCE_POSITION;
        composition.ptCurrentPos = position;
        (void)ImmSetCompositionWindow( hImc, &composition );
        CANDIDATEFORM candidate{};
        candidate.dwStyle        = CFS_CANDIDATEPOS;
        candidate.ptCurrentPos.x = area._position._x;
        candidate.ptCurrentPos.y = area._position._y + area._lineHeight;
        (void)ImmSetCandidateWindow( hImc, &candidate );
        ImmReleaseContext( _hWnd, hImc );
    }

    bool Win32Window::setMinimized( bool bMinimized )
    {
        if ( _hWnd == nullptr )
            return false;
        // 상태는 이 호출 안에서 오는 WM_SIZE(SIZE_MINIMIZED · SIZE_RESTORED)가 바꾼다(`trackActivityMessage`).
        ShowWindow( _hWnd, bMinimized ? SW_MINIMIZE : SW_RESTORE );
        return true;
    }

    bool Win32Window::sendFocusEvent( bool bFocused )
    {
        if ( _hWnd == nullptr )
            return false;
        // `hasFocus` 는 전경 창을 물어 정하고(`processMessages`) 메시지로는 바뀌지 않는다 — 통보를 받은 것처럼 여기서 적는다. 전경이 실제로 바뀌기 전에는 이 값이 남는다(`syncPlatformFocus`).
        // 창 포커스 메시지는 입력 관리자 · ImGui 가 받는다(눌린 키 놓기).
        setFocusState( bFocused );
        SendMessageW( _hWnd, bFocused ? WM_SETFOCUS : WM_KILLFOCUS, 0, 0 );
        return true;
    }

    bool Win32Window::setDisplayMode( WindowDisplayMode mode, uint32 width, uint32 height )
    {
        if ( _hWnd == nullptr )
            return false;

        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof( MONITORINFO );
        if ( GetMonitorInfoW( MonitorFromWindow( _hWnd, MONITOR_DEFAULTTONEAREST ), &monitorInfo ) == FALSE )
            return false;

        // 스타일을 바꿔도 보이던 창은 보이게, 숨은 창은 숨은 채로 둔다(기동 중에는 아직 숨어 있다).
        const LONG_PTR visibleStyle = ( IsWindowVisible( _hWnd ) != FALSE ) ? WS_VISIBLE : 0;
        const bool     bWasWindowed = _displayMode == WindowDisplayMode::Windowed;
        _displayMode                = mode;
        if ( mode == WindowDisplayMode::BorderlessFullscreen )
        {
            const RECT& monitorRect = monitorInfo.rcMonitor;
            SetWindowLongPtrW( _hWnd, GWL_STYLE, WS_POPUP | visibleStyle );
            SetWindowPos( _hWnd, HWND_TOP, monitorRect.left, monitorRect.top, monitorRect.right - monitorRect.left, monitorRect.bottom - monitorRect.top,
                          SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_NOACTIVATE );
            SW_LOG_INFO_ID( "Win32Window.DisplayModeBorderlessFullscreen", "Display mode: borderless fullscreen (%#x%#)", monitorRect.right - monitorRect.left, monitorRect.bottom - monitorRect.top );
            return true;
        }

        // 창 모드는 요청한 클라이언트 크기다. 이미 창이었으면 크기만 바꾸고 왼쪽 위를 지킨다(X11 · 언리얼의 창 크기 변경과 같다 - 예전에는 늘 가운데로 옮겨
        // 자동화가 바둑판으로 놓은 백엔드 창이 단계마다 한가운데로 겹쳤다). 전체화면에서 돌아올 때만 그 모니터의 작업 영역 가운데에 놓는다.
        const RECT  frameRect   = Win32WindowInternal::computeFrameRect( width, height, GetDpiForWindow( _hWnd ) );
        const LONG  frameWidth  = frameRect.right - frameRect.left;
        const LONG  frameHeight = frameRect.bottom - frameRect.top;
        const RECT& workRect    = monitorInfo.rcWork;
        RECT        currentRect{};
        const bool  bKeepPosition = bWasWindowed && GetWindowRect( _hWnd, &currentRect ) != FALSE;
        const LONG  frameX        = bKeepPosition ? currentRect.left : workRect.left + ( ( workRect.right - workRect.left ) - frameWidth ) / 2;
        const LONG  frameY        = bKeepPosition ? currentRect.top : workRect.top + ( ( workRect.bottom - workRect.top ) - frameHeight ) / 2;
        SetWindowLongPtrW( _hWnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | visibleStyle );
        SetWindowPos( _hWnd, nullptr, frameX < workRect.left ? workRect.left : frameX, frameY < workRect.top ? workRect.top : frameY, frameWidth, frameHeight,
                      SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE );
        SW_LOG_INFO_ID( "Win32Window.DisplayModeWindowedX", "Display mode: windowed (%#x%#)", width, height );
        return true;
    }

    bool Win32Window::tryGetFrameExtents( WindowFrameExtents& outExtents ) const
    {
        outExtents = WindowFrameExtents{};
        RECT       windowRect{};
        RECT       clientRect{};
        POINT      clientOrigin{ 0, 0 };
        const bool bRead = _hWnd != nullptr && GetWindowRect( _hWnd, &windowRect ) != FALSE && GetClientRect( _hWnd, &clientRect ) != FALSE &&
                           ClientToScreen( _hWnd, &clientOrigin ) != FALSE;
        if ( bRead == false )
        {
            SW_LOG_ERROR_ID( "Win32Window.FrameExtentsUnreadable", "Window frame extents could not be read (no window or GetWindowRect failed, error %#)", GetLastError() );
            return false;
        }
        outExtents._left   = clientOrigin.x - windowRect.left;
        outExtents._top    = clientOrigin.y - windowRect.top;
        outExtents._right  = windowRect.right - ( clientOrigin.x + clientRect.right );
        outExtents._bottom = windowRect.bottom - ( clientOrigin.y + clientRect.bottom );
        return true;
    }

    bool Win32Window::setFramePosition( int32 x, int32 y )
    {
        return _hWnd != nullptr && SetWindowPos( _hWnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE ) != FALSE;
    }

    optional<int2> Win32Window::tryReadFramePosition() const
    {
        RECT windowRect{};
        if ( _hWnd == nullptr || GetWindowRect( _hWnd, &windowRect ) == FALSE )
            return nullopt;
        return int2{ windowRect.left, windowRect.top };
    }

    bool Win32Window::processMessages()
    {
        MSG windowMessage{};
        while ( PeekMessageW( &windowMessage, nullptr, 0, 0, PM_REMOVE ) != 0 )
        {
            if ( windowMessage.message == WM_QUIT )
                return false;

            TranslateMessage( &windowMessage );
            DispatchMessageW( &windowMessage );
        }
        // 포커스는 메시지가 아니라 전경 창으로 정한다(`isForegroundProcess`). 프레임마다 묻는 값이 바뀐 때만 상태가 바뀐다.
        syncPlatformFocus( Win32WindowInternal::isForegroundProcess() );
        return _bShouldClose == SW_FALSE;
    }

    void Win32Window::waitForMessages( uint32 timeoutMilliseconds )
    {
        // 이미 큐에 든 메시지에도 깨도록 QS_ALLINPUT 이다(입력 · 페인트 · 타이머 · 보낸 메시지).
        (void)MsgWaitForMultipleObjects( 0, nullptr, FALSE, timeoutMilliseconds, QS_ALLINPUT );
    }

    void Win32Window::trackActivityMessage( UINT windowMessage, WPARAM wParam )
    {
        const bool bWorkAreaChanged = windowMessage == WM_SETTINGCHANGE && wParam == SPI_SETWORKAREA;
        const bool bMonitorsChanged = windowMessage == WM_DISPLAYCHANGE || windowMessage == WM_DPICHANGED || bWorkAreaChanged;
        if ( windowMessage == WM_SIZE )
        {
            // SIZE_MAXHIDE · SIZE_MAXSHOW 는 다른 창의 소식이라 상태를 바꾸지 않는다.
            if ( wParam == SIZE_MINIMIZED )
                setMinimizedState( true );
            else if ( wParam == SIZE_RESTORED || wParam == SIZE_MAXIMIZED )
                setMinimizedState( false );
        }
        else if ( bMonitorsChanged )
        {
            notifyMonitorsChanged();
        }
        else if ( windowMessage == WM_MOVE )
        {
            // 창이 다른 모니터로 옮겨졌다(최소화한 창은 화면 밖이라 모니터가 없다 — 그때는 그대로 둔다). 화면 출력 능력(HDR)이 모니터마다 다르다.
            const HMONITOR hMonitor = MonitorFromWindow( _hWnd, MONITOR_DEFAULTTONULL );
            if ( hMonitor != nullptr && hMonitor != _hMonitor )
            {
                _hMonitor = hMonitor;
                notifyMonitorsChanged();
            }
        }
    }

    void Win32Window::onSizeMessage( WPARAM wParam, LPARAM lParam )
    {
        // 최소화한 크기를 창 크기로 기억하지 않는다. 최소화는 클라이언트 영역
        // 0x0 짜리 WM_SIZE 로 온다. 그 값을 `_width`/`_height` 에 적어 두면 창이
        // 크기 0 이 됐다는 뜻이 되어 버린다. 그 상태에서 `recreate()`(백엔드 교체가
        // 이 경로로 온다)가 돌면 기억해 둔 0x0 으로 창을 다시 만들고, 복원해도 그 크기가
        // 그대로 남는다. 최소화가 말하는 것은 "안 보인다" 이지 "크기가 0 이다" 가 아니다.
        const uint32 clientWidth   = LOWORD( lParam );
        const uint32 clientHeight  = HIWORD( lParam );
        const bool   bIgnoreResize = wParam == SIZE_MINIMIZED || clientWidth == 0 || clientHeight == 0;
        if ( bIgnoreResize )
            return;

        // 크기만 적는다 — 스왑체인은 프레임 시작에 마지막 크기로 한 번 바꾼다(`applyPendingResize`). 그래서 DPI 변경의 SetWindowPos 처럼
        // 같은 스레드에 재진입한 WM_SIZE 도, 끌기 동안 쏟아지는 WM_SIZE 도 스왑체인을 메시지마다 다시 만들지 않는다(감사 P-2).
        notifyResized( clientWidth, clientHeight );
    }

    bool Win32Window::fillMinimumTrackSize( LPARAM lParam ) const
    {
        // 창 모드에서 사용자가 줄일 수 있는 하한(`setMinimumClientSize`)이다. 클라이언트 크기에 테두리와 제목 줄을 더해 창 크기로 넘긴다
        // (`setDisplayMode` 와 같은 `computeFrameRect`). SetWindowPos 도 DefWindowProcW 의 WM_WINDOWPOSCHANGING 이 이 값으로 자른다.
        const bool bNoMinimumSize = _displayMode != WindowDisplayMode::Windowed || _minClientWidth == 0 || _minClientHeight == 0;
        if ( bNoMinimumSize )
            return false;
        const RECT  frameRect   = Win32WindowInternal::computeFrameRect( _minClientWidth, _minClientHeight, GetDpiForWindow( _hWnd ) );
        MINMAXINFO* pInfo       = reinterpret_cast<MINMAXINFO*>( lParam );
        pInfo->ptMinTrackSize.x = frameRect.right - frameRect.left;
        pInfo->ptMinTrackSize.y = frameRect.bottom - frameRect.top;
        return true;
    }

    void Win32Window::dispatchDroppedFiles( void* pDropHandle )
    {
        const HDROP         hDrop = static_cast<HDROP>( pDropHandle );
        WindowFileDropEvent event{};
        event._phase = WindowFileDropPhase::Drop;
        POINT dropPoint{};
        if ( DragQueryPoint( hDrop, &dropPoint ) != FALSE )
        {
            event._x = static_cast<int32>( dropPoint.x );
            event._y = static_cast<int32>( dropPoint.y );
        }
        const UINT fileCount = DragQueryFileW( hDrop, 0xFFFFFFFFu, nullptr, 0 );
        for ( UINT fileIndex = 0; fileIndex < fileCount; ++fileIndex )
        {
            // 길이(NUL 제외)를 먼저 묻는다 — MAX_PATH 를 넘는 긴 경로도 잘리지 않는다.
            const UINT length = DragQueryFileW( hDrop, fileIndex, nullptr, 0 );
            if ( length == 0 )
                continue;
            wstring wide( static_cast<size_t>( length ) + 1, L'\0' );
            if ( DragQueryFileW( hDrop, fileIndex, wide.data(), length + 1 ) == 0 )
                continue;
            wide.resize( length );
            event._listPath.push_back( StringUtil::utf16ToUTF8( wide.c_str() ) );
        }
        DragFinish( hDrop ); // 셸이 준 핸들은 받는 쪽이 놓는다
        dispatchFileDrop( event );
    }

    LRESULT CALLBACK Win32Window::wndProc( HWND hWnd, UINT windowMessage, WPARAM wParam, LPARAM lParam )
    {
        Win32Window* pThis{ nullptr };
        if ( windowMessage == WM_NCCREATE )
        {
            CREATESTRUCTW* pCreate = reinterpret_cast<CREATESTRUCTW*>( lParam );
            pThis                  = reinterpret_cast<Win32Window*>( pCreate->lpCreateParams );
            SetWindowLongPtrW( hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>( pThis ) );
            pThis->_hWnd = hWnd;
        }
        else
        {
            pThis = reinterpret_cast<Win32Window*>( GetWindowLongPtrW( hWnd, GWLP_USERDATA ) );
        }

        if ( pThis != nullptr )
        {
            pThis->trackActivityMessage( windowMessage, wParam );
            if ( pThis->_customHandler.isBound() )
            {
                NativeWindowEvent event{};
                event.setNativeWindow( NativeSurfaceType::Win32, hWnd );
                event._message = windowMessage;
                event._wParam  = wParam;
                event._lParam  = lParam;
                if ( pThis->_customHandler.get()( event ) )
                    return true;
            }

            switch ( windowMessage )
            {
                case WM_GETOBJECT:
                {
                    // 접근성 클라이언트(내레이터)가 창의 UI Automation 제공자를 청한다. 답이 있으면 그 값을 돌려주고, 없으면 기본 처리(창 자체의 제공자)로 간다.
                    intptr_t result = 0;
                    if ( pThis->_accessibilityQuery.isBound() && pThis->_accessibilityQuery.get()( static_cast<uintptr_t>( wParam ), static_cast<intptr_t>( lParam ), result ) )
                        return static_cast<LRESULT>( result );
                    break;
                }
                case WM_SIZE:
                {
                    pThis->onSizeMessage( wParam, lParam );
                    return 0;
                }

                case WM_ENTERSIZEMOVE:
                {
                    // 끌기 · 크기 조절 동안 DefWindowProc 의 모달 루프가 메인 루프를 막는다 — 그 루프가 꺼내 주는 WM_TIMER 로 프레임을 돌린다(Godot 과 같은 자리).
                    // 간격은 OS 하한이다. 실제 프레임 간격은 메인 루프와 같은 페이서가 정한다.
                    (void)SetTimer( hWnd, Win32WindowInternal::kModalLoopTimerID, USER_TIMER_MINIMUM, nullptr );
                    return 0;
                }

                case WM_EXITSIZEMOVE:
                {
                    (void)KillTimer( hWnd, Win32WindowInternal::kModalLoopTimerID );
                    return 0;
                }

                case WM_TIMER:
                {
                    if ( wParam != Win32WindowInternal::kModalLoopTimerID )
                        break;
                    pThis->updateModalLoop();
                    return 0;
                }

                case WM_DPICHANGED:
                {
                    // 모니터별 DPI 인식(PerMonitorV2)에서는 OS 가 창 크기를 바꿔 주지 않는다. 권장 사각형으로 옮긴다. 그 뒤의 WM_SIZE 가
                    // 스왑체인을 맞춘다. 이 처리가 없으면 배율이 다른 모니터로 옮길 때 창이 실제 크기의 절반이나 두 배가 된다.
                    const RECT* pSuggested = reinterpret_cast<const RECT*>( lParam );
                    if ( pSuggested != nullptr )
                    {
                        SetWindowPos( hWnd, nullptr, pSuggested->left, pSuggested->top, pSuggested->right - pSuggested->left,
                                      pSuggested->bottom - pSuggested->top, SWP_NOZORDER | SWP_NOACTIVATE );
                    }
                    return 0;
                }

                case WM_GETMINMAXINFO:
                {
                    // 이 메시지는 WM_NCCREATE 보다 먼저 오는 첫 메시지다. 그때는 pThis 가 없어 기본 처리로 간다.
                    if ( pThis->fillMinimumTrackSize( lParam ) )
                        return 0;
                    break;
                }

                case WM_SYSCOMMAND:
                {
                    // Alt · F10 만 누르면 OS 가 창 메뉴 모드(SC_KEYMENU)로 들어가 다음 키를 삼킨다(감사 P0-15) — 게임 입력의 Alt(달리기 · 조준)가 다음 키를 잃는다.
                    // 창 메뉴를 쓰지 않으므로 막는다. Alt+Space(창 시스템 메뉴 — 키보드로 창을 옮기는 길)는 남긴다(언리얼 FWindowsApplication 과 같은 자리).
                    constexpr WPARAM kSystemCommandMask = 0xFFF0; // 아래 4 비트는 OS 가 쓴다(SC_* 비교 규칙)
                    if ( ( wParam & kSystemCommandMask ) == SC_KEYMENU && lParam != VK_SPACE )
                        return 0;
                    break;
                }

                case WM_MENUCHAR:
                {
                    // 메뉴 없는 창에서 Alt+글자를 누르면 기본 처리가 경고음을 낸다 — 메뉴를 닫는다고 답한다.
                    return MAKELRESULT( 0, MNC_CLOSE );
                }

                case WM_DROPFILES:
                {
                    pThis->dispatchDroppedFiles( reinterpret_cast<HDROP>( wParam ) );
                    return 0;
                }

                case WM_CLOSE:
                {
                    if ( pThis->_bRecreating == SW_FALSE )
                        (void)pThis->tryBeginClose(); // 거절되면(저장 확인) 창이 그대로다
                    return 0;
                }

                case WM_DESTROY:
                {
                    if ( pThis->_bRecreating == SW_FALSE )
                    {
                        pThis->_bShouldClose = SW_TRUE;
                        pThis->_hWnd         = nullptr;
                    }
                    return 0;
                }

                default:
                {
                    break;
                }
            }
        }

        // 창 클래스와 창을 W 버전으로 만들었으니 기본 처리도 W 버전이다. A 버전은 WM_NCCREATE 와 WM_SETTEXT 의 UTF-16 제목을 ANSI 로 읽어 첫 글자에서 끊는다.
        return DefWindowProcW( hWnd, windowMessage, wParam, lParam );
    }
} // namespace sw

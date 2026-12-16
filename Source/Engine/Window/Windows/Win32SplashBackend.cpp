#include "pch.h"

#include "Engine/Window/Windows/Win32SplashBackend.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Window/Windows/Win32Window.h"

#include <condition_variable>
#include <gdiplus.h>

#pragma comment( lib, "gdiplus.lib" )

namespace sw
{
    /**
     * @brief 스플래시 스레드와 기동 스레드가 함께 드는 상태입니다. 스레드가 값으로 든 몫이 있어 백엔드가 먼저 사라져도 스레드가 끝날 때까지 산다.
     * @details 이미지는 사본이다. 준비 시한을 넘겨 떼어 놓은 스레드가 뒤늦게 그려도 이미 부서진 `SplashWindow` 의 이미지를 읽지 않는다.
     */
    struct Win32SplashBackend::State
    {
        mutex                       _mutex;
        std::condition_variable_any _readyCondition;                    ///< 스플래시 스레드가 창을 만들었거나 실패했다
        string _status              SW_GUARDED_BY( _mutex );            ///< 그릴 상태 글(기동 스레드가 적고 스플래시 스레드가 읽는다)
        float32 _progress           SW_GUARDED_BY( _mutex ){ 0.0f };    ///< 그릴 진행률
        HWND _hWnd                  SW_GUARDED_BY( _mutex ){ nullptr }; ///< 스플래시 스레드가 만든 창(준비를 알린 뒤에는 바뀌지 않는다)
        bool _bWindowReady          SW_GUARDED_BY( _mutex ){ false };   ///< NOLINT(sw-bool-flag): 조건 변수가 잠금 아래 읽는 값이다 — 비트필드는 잠금 계약 주석을 달 수 없다
        bool _bWindowFailed         SW_GUARDED_BY( _mutex ){ false };   ///< NOLINT(sw-bool-flag): 위와 같다. 기동 스레드가 시한을 넘겨 포기했을 때도 선다
        DDSImageData                _image;                             ///< 배경 이미지 사본(BGRA). 없으면 무효다
        uint32                      _width{ 0 };                        ///< 창 크기(`open`)
        uint32                      _height{ 0 };
        HDC                         _hBackgroundDC{ nullptr };             ///< 창 크기로 늘려 둔 배경을 가진 메모리 DC 입니다(스플래시 스레드만)
        HBITMAP                     _hBackgroundBitmap{ nullptr };         ///< `_hBackgroundDC` 에 선택해 둔 비트맵입니다
        HGDIOBJ                     _hBackgroundPreviousBitmap{ nullptr }; ///< 선택하기 전의 비트맵입니다. 해제할 때 되돌립니다
        HFONT                       _hStatusFont{ nullptr };               ///< 상태 줄 폰트입니다(처음 그릴 때 한 번 만듭니다)
        int32                       _backgroundWidth{ 0 };                 ///< 캐시를 만든 창 너비입니다
        int32                       _backgroundHeight{ 0 };                ///< 캐시를 만든 창 높이입니다

        /**
         * @brief `WM_PAINT` 한 번을 그립니다. 창 프로시저가 `BeginPaint` 와 `EndPaint` 사이에서 부릅니다(스플래시 스레드).
         * @details 늘린 배경은 처음 한 번 메모리 DC 에 그려 두고 무효 영역만 복사합니다. 상태 줄이 바뀔 때마다 창 전체를 HALFTONE `StretchDIBits` 로 다시 늘리고
         *          폰트를 새로 만들면 시작 시간 게임 스레드의 13 % 가 그것이 됩니다. @p hWnd 는 창 프로시저가 받은 창이다(첫 `WM_PAINT` 는 `UpdateWindow` 안이라
         *          `_hWnd` 를 아직 적지 않았고, 그 그리기를 건너뛰면 다음 무효화까지 창이 빈다). 이미지가 없으면 바탕색 위에 상태 띠를 그린다.
         */
        void paint( HWND hWnd, HDC hDC, const RECT& rcPaint );
        /** @brief 배경 캐시(메모리 DC, 비트맵)와 상태 폰트를 해제합니다. 창이 부서질 때 스플래시 스레드가 부른다. */
        void releasePaintCache();
    };

    namespace
    {
        struct Win32SplashBackendInternal
        {
            static constexpr const utf16* kSplashClassName = L"SWSplashWindowClass";
            /// @brief 아래 상태 띠(그라디언트, 텍스트, 진행 막대)의 높이입니다. 상태가 바뀌면 이 띠만 다시 그립니다.
            static constexpr int32 kStatusBarHeight = 54;

            /** @brief 0xRRGGBB 를 GDI COLORREF(0x00BBGGRR)로 바꿉니다. */
            static COLORREF toColorRef( const uint32 rgb ) { return RGB( ( rgb >> 16 ) & 0xFFu, ( rgb >> 8 ) & 0xFFu, rgb & 0xFFu ); }

            static LRESULT CALLBACK splashWndProc( HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam )
            {
                switch ( message )
                {
                    case WM_ERASEBKGND:
                    {
                        return 1; // 깜빡임 방지
                    }

                    case WM_PAINT:
                    {
                        PAINTSTRUCT                ps;
                        HDC                        hDC    = BeginPaint( hWnd, &ps );
                        Win32SplashBackend::State* pState = reinterpret_cast<Win32SplashBackend::State*>( GetWindowLongPtrW( hWnd, GWLP_USERDATA ) );
                        if ( pState != nullptr )
                            pState->paint( hWnd, hDC, ps.rcPaint );
                        EndPaint( hWnd, &ps );
                        return 0;
                    }

                    case WM_CLOSE:
                    {
                        DestroyWindow( hWnd ); // 기동 스레드의 `close` 가 보낸다 — 창은 만든 스레드만 부술 수 있다
                        return 0;
                    }

                    case WM_DESTROY:
                    {
                        Win32SplashBackend::State* pState = reinterpret_cast<Win32SplashBackend::State*>( GetWindowLongPtrW( hWnd, GWLP_USERDATA ) );
                        if ( pState != nullptr )
                            pState->releasePaintCache();
                        PostQuitMessage( 0 ); // 스플래시 스레드의 메시지 루프를 끝낸다
                        return 0;
                    }

                    default:
                    {
                        break;
                    }
                }

                return DefWindowProcW( hWnd, message, wParam, lParam );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    Win32SplashBackend::Win32SplashBackend()
        : ISplashBackend{}
        , _pState{ nullptr }
        , _gdiplusToken{ 0 }
        , _bThreadDetached{ SW_FALSE }
        , _thread{}
    {
    }

    Win32SplashBackend::~Win32SplashBackend()
    {
        Win32SplashBackend::close();
    }

    bool Win32SplashBackend::open( const SplashWindow& splash, const utf8* pTitle )
    {
        // 이미지는 부른 쪽이 먼저 읽어 두었다(`SplashWindow::open` → `loadSplashImage`, 모든 플랫폼에 BGRA). 없으면 빈 스플래시다.
        _pState       = make_shared<State>();
        State& state  = *_pState;
        state._image  = splash.getSplashImage();
        state._width  = splash.getWidth();
        state._height = splash.getHeight();
        {
            const ScopedLock<mutex> lock{ state._mutex };
            state._status   = splash.getStatus();
            state._progress = splash.getProgress();
        }

        Gdiplus::GdiplusStartupInput gdiplusStartupInput{};
        Gdiplus::GdiplusStartup( reinterpret_cast<ULONG_PTR*>( &_gdiplusToken ), &gdiplusStartupInput, nullptr );

        const wstring wsTitle = StringUtil::isNullOrEmpty( pTitle ) ? L"SW Engine Splash" : StringUtil::utf8ToUTF16( pTitle );
        _thread               = thread{ EngineThreadAccess::getKey(), &Win32SplashBackend::runMessageLoop, _pState, wsTitle };

        UniqueLock<mutex> lock{ state._mutex };
        const bool        bReported = state._readyCondition.wait_for( lock, std::chrono::nanoseconds( kStartupTimeout.toNanoseconds() ), [&state]() SW_REQUIRES_LOCK( state._mutex )
               { return state._bWindowReady || state._bWindowFailed; } );
        if ( bReported == false )
        {
            state._bWindowFailed = true; // 스레드가 뒤늦게 창을 만들면 이것을 보고 스스로 부수고 끝난다
            lock.unlock();
            // 합류하면 창 시스템 호출에서 멎은 스레드만큼 기동이 멎는다. 스레드는 공유 상태를 제 몫으로 들어 백엔드가 사라져도 된다.
            _thread.detach();
            _bThreadDetached = SW_TRUE;
            SW_LOG_ERROR_ID( "Win32Splash.StartupTimedOut", "Splash: the window was not ready within %# ms - starting without a splash", kStartupTimeout.toMilliseconds() );
            return false;
        }
        return state._bWindowFailed == false; // 실패면 스레드는 창 없이 이미 끝났다 — `close` 가 합류한다
    }

    void Win32SplashBackend::runMessageLoop( shared_ptr<State> pState, wstring title )
    {
        State&    state     = *pState;
        HINSTANCE hInstance = GetModuleHandleW( nullptr );

        WNDCLASSEXW wc{};
        wc.cbSize      = sizeof( WNDCLASSEXW );
        wc.style       = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
        wc.lpfnWndProc = &Win32SplashBackendInternal::splashWndProc;
        wc.hInstance   = hInstance;
        // 실행 파일(App.exe)의 아이콘 리소스다. hInstance 는 프로세스 exe 라 Engine.dll 안에서도 App.exe 리소스를 찾는다. 없으면 nullptr(기본 아이콘).
        wc.hIcon   = LoadIconW( hInstance, MAKEINTRESOURCEW( constant::window::kAppIconAssetID ) );
        wc.hIconSm = wc.hIcon;
        // IDC_* 는 TCHAR 매크로(A 판 포인터 모양의 정수 자원 id)라 W 판에 맞게 넘긴다.
        wc.hCursor       = LoadCursorW( nullptr, reinterpret_cast<LPCWSTR>( IDC_ARROW ) );
        wc.hbrBackground = nullptr;
        wc.lpszClassName = Win32SplashBackendInternal::kSplashClassName;

        RegisterClassExW( &wc );

        const int32 screenW   = GetSystemMetrics( SM_CXSCREEN );
        const int32 screenH   = GetSystemMetrics( SM_CYSCREEN );
        const int32 positionX = ( screenW - static_cast<int32>( state._width ) ) / 2;
        const int32 positionY = ( screenH - static_cast<int32>( state._height ) ) / 2;

        HWND hWnd = CreateWindowExW( WS_EX_TOPMOST | WS_EX_TOOLWINDOW, Win32SplashBackendInternal::kSplashClassName, title.c_str(), WS_POPUP, positionX, positionY,
                                     static_cast<int32>( state._width ), static_cast<int32>( state._height ), nullptr, nullptr, hInstance, nullptr );
        if ( hWnd != nullptr )
        {
            SetWindowLongPtrW( hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>( &state ) );
            ShowWindow( hWnd, SW_SHOWNORMAL );
            UpdateWindow( hWnd );
        }
        bool bAbandoned = false;
        {
            const ScopedLock<mutex> lock{ state._mutex };
            bAbandoned = state._bWindowFailed; // `open` 이 시한을 넘겨 먼저 포기했다
            if ( bAbandoned == false )
            {
                state._hWnd          = hWnd;
                state._bWindowReady  = hWnd != nullptr;
                state._bWindowFailed = hWnd == nullptr;
            }
        }
        state._readyCondition.notify_all();
        if ( bAbandoned && hWnd != nullptr )
            DestroyWindow( hWnd ); // 창은 만든 스레드만 부술 수 있다
        if ( bAbandoned || hWnd == nullptr )
            return;

        // 기동 스레드가 무엇을 하든 이 루프가 답한다 — 상태 띠는 기동 스레드의 `InvalidateRect` 가 낸 `WM_PAINT` 로 다시 그린다.
        MSG message;
        while ( GetMessageW( &message, nullptr, 0, 0 ) > 0 )
        {
            TranslateMessage( &message );
            DispatchMessageW( &message );
        }
    }

    void Win32SplashBackend::redraw( const SplashWindow& splash )
    {
        if ( _pState == nullptr )
            return;
        HWND hWnd = nullptr;
        {
            const ScopedLock<mutex> lock{ _pState->_mutex };
            _pState->_status   = splash.getStatus();
            _pState->_progress = splash.getProgress();
            hWnd               = _pState->_hWnd;
        }
        if ( hWnd != nullptr && IsWindow( hWnd ) )
        {
            // 바뀌는 것은 아래 상태 띠(텍스트와 진행 막대)뿐이다. 그 띠만 무효로 해 배경을 다시 늘리지 않는다. 그리기는 스플래시 스레드가 한다.
            RECT rcClient{};
            GetClientRect( hWnd, &rcClient );
            const RECT rcStatusBar = { 0, rcClient.bottom - Win32SplashBackendInternal::kStatusBarHeight, rcClient.right, rcClient.bottom };
            InvalidateRect( hWnd, &rcStatusBar, FALSE );
        }
    }

    void Win32SplashBackend::State::paint( HWND hWnd, HDC hDC, const RECT& rcPaint )
    {
        const bool bNoImage = _image.isValid() == false;

        RECT rc{};
        GetClientRect( hWnd, &rc );
        const int32 width  = rc.right - rc.left;
        const int32 height = rc.bottom - rc.top;

        // 1) 배경: 창 크기로 늘린 이미지(없으면 바탕색)를 처음 한 번 메모리 DC 에 그려 두고, 무효 영역만 복사한다(HALFTONE 늘리기가 비싸다).
        const bool bBackgroundStale = _hBackgroundDC == nullptr || _backgroundWidth != width || _backgroundHeight != height;
        if ( bBackgroundStale )
        {
            releasePaintCache();
            _hBackgroundDC             = CreateCompatibleDC( hDC );
            _hBackgroundBitmap         = CreateCompatibleBitmap( hDC, width, height );
            _hBackgroundPreviousBitmap = SelectObject( _hBackgroundDC, _hBackgroundBitmap );
            _backgroundWidth           = width;
            _backgroundHeight          = height;

            // 이미지가 없으면 바탕색 위에 상태 띠를 그린다(리눅스 스플래시와 같은 바탕, `SplashWindow::open` 의 경고가 말하는 모습).
            if ( bNoImage )
            {
                const RECT   rcBackground = { 0, 0, width, height };
                const HBRUSH hBackground  = CreateSolidBrush( Win32SplashBackendInternal::toColorRef( kBackgroundColor ) );
                FillRect( _hBackgroundDC, &rcBackground, hBackground );
                DeleteObject( hBackground );
            }
            else
            {
                BITMAPINFO bmi{};
                bmi.bmiHeader.biSize        = sizeof( BITMAPINFOHEADER );
                bmi.bmiHeader.biWidth       = static_cast<LONG>( _image._width );
                bmi.bmiHeader.biHeight      = -static_cast<LONG>( _image._height ); // 위에서 아래로(top-down)
                bmi.bmiHeader.biPlanes      = 1;
                bmi.bmiHeader.biBitCount    = 32;
                bmi.bmiHeader.biCompression = BI_RGB;

                SetStretchBltMode( _hBackgroundDC, HALFTONE );
                SetBrushOrgEx( _hBackgroundDC, 0, 0, nullptr ); // HALFTONE 로 바꾼 뒤에는 브러시 원점을 다시 맞추라는 것이 GDI 의 규칙이다
                StretchDIBits( _hBackgroundDC, 0, 0, width, height, 0, 0, static_cast<int32>( _image._width ), static_cast<int32>( _image._height ), _image.getPixels(), &bmi,
                               DIB_RGB_COLORS, SRCCOPY );
            }
        }
        BitBlt( hDC, rcPaint.left, rcPaint.top, rcPaint.right - rcPaint.left, rcPaint.bottom - rcPaint.top, _hBackgroundDC, rcPaint.left, rcPaint.top, SRCCOPY );

        // 2) 아래 상태 띠 그라디언트 오버레이. 배경을 다시 깐 위에 그리므로 겹쳐 짙어지지 않는다.
        const int32                  statusBarHeight = Win32SplashBackendInternal::kStatusBarHeight;
        Gdiplus::Graphics            graphics( hDC );
        Gdiplus::Rect                gradientRect( 0, rc.bottom - statusBarHeight, rc.right, statusBarHeight );
        Gdiplus::LinearGradientBrush gradientBrush( gradientRect, Gdiplus::Color( 0, 16, 20, 26 ), Gdiplus::Color( 230, 16, 20, 26 ), Gdiplus::LinearGradientModeVertical );
        graphics.FillRectangle( &gradientBrush, gradientRect );

        // 3) 상태 진행 텍스트(Segoe UI). 폰트는 한 번 만들어 둔다.
        if ( _hStatusFont == nullptr )
        {
            _hStatusFont = CreateFontW( -12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI" );
        }
        SetBkMode( hDC, TRANSPARENT );
        HGDIOBJ hPreviousFont = SelectObject( hDC, _hStatusFont );
        SetTextColor( hDC, Win32SplashBackendInternal::toColorRef( kTextColor ) );

        string  status;
        float32 progress = 0.0f;
        {
            const ScopedLock<mutex> lock{ _mutex }; // 기동 스레드가 `redraw` 로 바꾸는 값이다
            status   = _status;
            progress = _progress;
        }
        const wstring wsStatus = StringUtil::utf8ToUTF16( status.c_str() );
        RECT          rcStatus = { 24, rc.bottom - 36, rc.right - 24, rc.bottom - 16 };
        DrawTextW( hDC, wsStatus.c_str(), -1, &rcStatus, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX );

        // 4) 아래쪽 진행 막대 배경(어두운 차콜)
        RECT   rcProgBg     = { 0, rc.bottom - 4, rc.right, rc.bottom };
        HBRUSH hProgBgBrush = CreateSolidBrush( Win32SplashBackendInternal::toColorRef( kBarTrackColor ) );
        FillRect( hDC, &rcProgBg, hProgBgBrush );
        DeleteObject( hProgBgBrush );

        // 5) 실제 진행률만큼 채우는 진행 선
        const float32 clampedProgress = ( progress < 0.0f ) ? 0.0f : ( ( progress > 1.0f ) ? 1.0f : progress );
        const int32   fillWidth       = static_cast<int32>( static_cast<float32>( rc.right ) * clampedProgress );
        if ( fillWidth > 0 )
        {
            RECT   rcProgFill     = { 0, rc.bottom - 4, fillWidth, rc.bottom };
            HBRUSH hProgFillBrush = CreateSolidBrush( Win32SplashBackendInternal::toColorRef( kBarFillColor ) );
            FillRect( hDC, &rcProgFill, hProgFillBrush );
            DeleteObject( hProgFillBrush );
        }

        SelectObject( hDC, hPreviousFont );
    }

    void Win32SplashBackend::State::releasePaintCache()
    {
        if ( _hBackgroundDC != nullptr )
        {
            if ( _hBackgroundPreviousBitmap != nullptr )
                SelectObject( _hBackgroundDC, _hBackgroundPreviousBitmap );
            DeleteDC( _hBackgroundDC );
        }
        if ( _hBackgroundBitmap != nullptr )
            DeleteObject( _hBackgroundBitmap );
        if ( _hStatusFont != nullptr )
            DeleteObject( _hStatusFont );
        _hBackgroundDC             = nullptr;
        _hBackgroundBitmap         = nullptr;
        _hBackgroundPreviousBitmap = nullptr;
        _hStatusFont               = nullptr;
        _backgroundWidth           = 0;
        _backgroundHeight          = 0;
    }

    void Win32SplashBackend::close()
    {
        if ( _pState == nullptr )
            return;

        // 창은 만든 스레드만 부술 수 있다 — 닫기를 보내고(WM_CLOSE → DestroyWindow → WM_QUIT) 그 스레드에 합류한다. 그리기 캐시는 WM_DESTROY 가 놓는다.
        HWND hWnd = nullptr;
        {
            const ScopedLock<mutex> lock{ _pState->_mutex };
            hWnd = _pState->_hWnd;
        }
        if ( hWnd != nullptr )
            (void)PostMessageW( hWnd, WM_CLOSE, 0, 0 );
        if ( _thread.joinable() )
            _thread.join();

        // shortcut: 떼어 놓은 스레드는 뒤늦게 GDI+ 로 그릴 수 있어 GDI+ 를 끄지 않고 프로세스 끝까지 둔다, 스플래시를 GDI 만으로 그리면 올린다.
        if ( _gdiplusToken != 0 && _bThreadDetached == SW_FALSE )
            Gdiplus::GdiplusShutdown( static_cast<ULONG_PTR>( _gdiplusToken ) );
        _gdiplusToken = 0;
        _pState.reset();
    }
} // namespace sw

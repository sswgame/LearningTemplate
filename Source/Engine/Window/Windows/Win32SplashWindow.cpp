#include "pch.h"

#include "Engine/Window/Windows/Win32SplashWindow.h"

#include "Core/Base/StdHeaders.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Window/Windows/Win32Window.h"

#include <gdiplus.h>

#pragma comment( lib, "gdiplus.lib" )

namespace sw
{
    namespace
    {
        struct Win32SplashWindowInternal
        {
            static constexpr const utf16* kSplashClassName = L"SWSplashWindowClass";
            /// @brief 아래 상태 띠(그라디언트, 텍스트, 진행 막대)의 높이입니다. 상태가 바뀌면 이 띠만 다시 그립니다.
            static constexpr int32 kStatusBarHeight = 54;

            /** @brief 0xRRGGBB 를 GDI COLORREF(0x00BBGGRR)로 바꿉니다. */
            static COLORREF toColorRef( const uint32 rgb ) { return RGB( ( rgb >> 16 ) & 0xFFu, ( rgb >> 8 ) & 0xFFu, rgb & 0xFFu ); }

            static LRESULT CALLBACK splashWndProcInternal( HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam )
            {
                switch ( message )
                {
                    case WM_ERASEBKGND:
                    {
                        return 1; // 깜빡임 방지
                    }

                    case WM_PAINT:
                    {
                        PAINTSTRUCT        ps;
                        HDC                hDC     = BeginPaint( hWnd, &ps );
                        Win32SplashWindow* pSplash = reinterpret_cast<Win32SplashWindow*>( GetWindowLongPtrW( hWnd, GWLP_USERDATA ) );
                        if ( pSplash != nullptr )
                            pSplash->paintWindow( hDC, ps.rcPaint );
                        EndPaint( hWnd, &ps );
                        return 0;
                    }

                    case WM_CLOSE:
                    {
                        DestroyWindow( hWnd ); // 기동 스레드의 `dismiss` 가 보낸다 — 창은 만든 스레드만 부술 수 있다
                        return 0;
                    }

                    case WM_DESTROY:
                    {
                        Win32SplashWindow* pSplash = reinterpret_cast<Win32SplashWindow*>( GetWindowLongPtrW( hWnd, GWLP_USERDATA ) );
                        if ( pSplash != nullptr )
                            pSplash->releasePaintCache();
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
    Win32SplashWindow::Win32SplashWindow()
        : SplashWindow{}
        , _hWnd{ nullptr }
        , _gdiplusToken{ 0 }
        , _hBackgroundDC{ nullptr }
        , _hBackgroundBitmap{ nullptr }
        , _hBackgroundPreviousBitmap{ nullptr }
        , _hStatusFont{ nullptr }
        , _backgroundWidth{ 0 }
        , _backgroundHeight{ 0 }
    {
    }

    Win32SplashWindow::~Win32SplashWindow()
    {
        Win32SplashWindow::dismiss();
    }

    LRESULT CALLBACK Win32SplashWindow::splashWndProc( HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam )
    {
        return Win32SplashWindowInternal::splashWndProcInternal( hWnd, message, wParam, lParam );
    }

    bool Win32SplashWindow::initialize( const utf8* pTitle, const utf8* pInitialStatus, uint32 width, uint32 height )
    {
        _status = StringUtil::isNullOrEmpty( pInitialStatus ) ? "Initializing..." : pInitialStatus;
        _width  = width;
        _height = height;

        Gdiplus::GdiplusStartupInput gdiplusStartupInput{};
        Gdiplus::GdiplusStartup( reinterpret_cast<ULONG_PTR*>( &_gdiplusToken ), &gdiplusStartupInput, nullptr );

        // 이미지는 부른 쪽이 먼저 읽어 두었다(`SplashWindow::open` → `loadSplashImage`, 모든 플랫폼에 BGRA). 없으면 빈 스플래시다.

        storePaintState();
        const wstring wsTitle = StringUtil::isNullOrEmpty( pTitle ) ? L"SW Engine Splash" : StringUtil::utf8ToUTF16( pTitle );
        _thread               = thread{ EngineThreadAccess::getKey(), &Win32SplashWindow::runMessageLoop, this, wsTitle };

        UniqueLock<mutex> lock{ _paintMutex };
        const bool        bReported = _readyCondition.wait_for( lock, std::chrono::nanoseconds( kStartupTimeout.toNanoseconds() ), [this]() SW_REQUIRES_LOCK( _paintMutex )
               { return _bWindowReady || _bWindowFailed; } );
        if ( bReported == false )
        {
            _bWindowFailed = true; // 스레드가 뒤늦게 창을 만들면 이것을 보고 스스로 부수고 끝난다
            SW_LOG_ERROR_ID( "Win32Splash.StartupTimedOut", "Splash: the window was not ready within %# ms - starting without a splash", kStartupTimeout.toMilliseconds() );
            return false;
        }
        if ( _bWindowFailed )
            return false; // 스레드는 창 없이 이미 끝났다 — `dismiss` 가 합류한다
        _bOpen = SW_TRUE;
        return true;
    }

    void Win32SplashWindow::runMessageLoop( const wstring& title )
    {
        HINSTANCE hInstance = GetModuleHandleW( nullptr );

        WNDCLASSEXW wc{};
        wc.cbSize      = sizeof( WNDCLASSEXW );
        wc.style       = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
        wc.lpfnWndProc = splashWndProc;
        wc.hInstance   = hInstance;
        // 실행 파일(App.exe)의 아이콘 리소스다. hInstance 는 프로세스 exe 라 Engine.dll 안에서도 App.exe 리소스를 찾는다. 없으면 nullptr(기본 아이콘).
        wc.hIcon   = LoadIconW( hInstance, MAKEINTRESOURCEW( constant::window::kAppIconAssetID ) );
        wc.hIconSm = wc.hIcon;
        // IDC_* 는 TCHAR 매크로(A 판 포인터 모양의 정수 자원 id)라 W 판에 맞게 넘긴다.
        wc.hCursor       = LoadCursorW( nullptr, reinterpret_cast<LPCWSTR>( IDC_ARROW ) );
        wc.hbrBackground = nullptr;
        wc.lpszClassName = Win32SplashWindowInternal::kSplashClassName;

        RegisterClassExW( &wc );

        const int32 screenW   = GetSystemMetrics( SM_CXSCREEN );
        const int32 screenH   = GetSystemMetrics( SM_CYSCREEN );
        const int32 positionX = ( screenW - static_cast<int32>( _width ) ) / 2;
        const int32 positionY = ( screenH - static_cast<int32>( _height ) ) / 2;

        HWND hWnd = CreateWindowExW( WS_EX_TOPMOST | WS_EX_TOOLWINDOW, Win32SplashWindowInternal::kSplashClassName, title.c_str(), WS_POPUP, positionX, positionY, static_cast<int32>( _width ),
                                     static_cast<int32>( _height ), nullptr, nullptr, hInstance, nullptr );
        if ( hWnd != nullptr )
        {
            SetWindowLongPtrW( hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>( this ) );
            ShowWindow( hWnd, SW_SHOWNORMAL );
            UpdateWindow( hWnd );
        }
        bool bAbandoned = false;
        {
            const ScopedLock<mutex> lock{ _paintMutex };
            bAbandoned = _bWindowFailed; // `initialize` 가 시한을 넘겨 먼저 포기했다
            if ( bAbandoned == false )
            {
                _hWnd          = hWnd;
                _bWindowReady  = hWnd != nullptr;
                _bWindowFailed = hWnd == nullptr;
            }
        }
        _readyCondition.notify_all();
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

    void Win32SplashWindow::storePaintState()
    {
        const ScopedLock<mutex> lock{ _paintMutex };
        _paintStatus   = _status;
        _paintProgress = _progress;
    }

    void Win32SplashWindow::updateStatus( const utf8* pStatus, float32 progress )
    {
        if ( _bOpen == SW_FALSE )
            return;

        if ( StringUtil::isNullOrEmpty( pStatus ) == false )
            _status = pStatus;
        if ( progress >= 0.0f )
            _progress = ( progress > 1.0f ) ? 1.0f : progress;

        storePaintState();
        if ( _hWnd != nullptr && IsWindow( _hWnd ) )
        {
            // 바뀌는 것은 아래 상태 띠(텍스트와 진행 막대)뿐이다. 그 띠만 무효로 해 배경을 다시 늘리지 않는다. 그리기는 스플래시 스레드가 한다.
            RECT rcClient{};
            GetClientRect( _hWnd, &rcClient );
            const RECT rcStatusBar = { 0, rcClient.bottom - Win32SplashWindowInternal::kStatusBarHeight, rcClient.right, rcClient.bottom };
            InvalidateRect( _hWnd, &rcStatusBar, FALSE );
        }
    }

    void Win32SplashWindow::setProgress( float32 progress )
    {
        updateStatus( nullptr, progress );
    }

    void Win32SplashWindow::paintWindow( HDC hDC, const RECT& rcPaint )
    {
        const DDSImageData& splashData = getSplashImage();
        if ( splashData.isValid() == false || _hWnd == nullptr )
            return;

        RECT rc{};
        GetClientRect( _hWnd, &rc );
        const int32 width  = rc.right - rc.left;
        const int32 height = rc.bottom - rc.top;

        // 1) 배경: 창 크기로 늘린 이미지를 처음 한 번 메모리 DC 에 그려 두고, 무효 영역만 복사한다(HALFTONE 늘리기가 비싸다).
        const bool bBackgroundStale = _hBackgroundDC == nullptr || _backgroundWidth != width || _backgroundHeight != height;
        if ( bBackgroundStale )
        {
            releasePaintCache();
            _hBackgroundDC             = CreateCompatibleDC( hDC );
            _hBackgroundBitmap         = CreateCompatibleBitmap( hDC, width, height );
            _hBackgroundPreviousBitmap = SelectObject( _hBackgroundDC, _hBackgroundBitmap );
            _backgroundWidth           = width;
            _backgroundHeight          = height;

            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize        = sizeof( BITMAPINFOHEADER );
            bmi.bmiHeader.biWidth       = static_cast<LONG>( splashData._width );
            bmi.bmiHeader.biHeight      = -static_cast<LONG>( splashData._height ); // 위에서 아래로(top-down)
            bmi.bmiHeader.biPlanes      = 1;
            bmi.bmiHeader.biBitCount    = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            SetStretchBltMode( _hBackgroundDC, HALFTONE );
            SetBrushOrgEx( _hBackgroundDC, 0, 0, nullptr ); // HALFTONE 로 바꾼 뒤에는 브러시 원점을 다시 맞추라는 것이 GDI 의 규칙이다
            StretchDIBits( _hBackgroundDC, 0, 0, width, height, 0, 0, static_cast<int32>( splashData._width ),
                           static_cast<int32>( splashData._height ), splashData.getPixels(), &bmi, DIB_RGB_COLORS, SRCCOPY );
        }
        BitBlt( hDC, rcPaint.left, rcPaint.top, rcPaint.right - rcPaint.left, rcPaint.bottom - rcPaint.top, _hBackgroundDC, rcPaint.left,
                rcPaint.top, SRCCOPY );

        // 2) 아래 상태 띠 그라디언트 오버레이. 배경을 다시 깐 위에 그리므로 겹쳐 짙어지지 않는다.
        const int32                  statusBarHeight = Win32SplashWindowInternal::kStatusBarHeight;
        Gdiplus::Graphics            graphics( hDC );
        Gdiplus::Rect                gradientRect( 0, rc.bottom - statusBarHeight, rc.right, statusBarHeight );
        Gdiplus::LinearGradientBrush gradientBrush( gradientRect, Gdiplus::Color( 0, 16, 20, 26 ), Gdiplus::Color( 230, 16, 20, 26 ),
                                                    Gdiplus::LinearGradientModeVertical );
        graphics.FillRectangle( &gradientBrush, gradientRect );

        // 3) 상태 진행 텍스트(Segoe UI). 폰트는 한 번 만들어 둔다.
        if ( _hStatusFont == nullptr )
        {
            _hStatusFont = CreateFontW( -12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI" );
        }
        SetBkMode( hDC, TRANSPARENT );
        HGDIOBJ hPreviousFont = SelectObject( hDC, _hStatusFont );
        SetTextColor( hDC, Win32SplashWindowInternal::toColorRef( kTextColor ) );

        string  status;
        float32 progress = 0.0f;
        {
            const ScopedLock<mutex> lock{ _paintMutex }; // 기동 스레드가 `updateStatus` 로 바꾸는 값이다
            status   = _paintStatus;
            progress = _paintProgress;
        }
        const wstring wsStatus = StringUtil::utf8ToUTF16( status.c_str() );
        RECT          rcStatus = { 24, rc.bottom - 36, rc.right - 24, rc.bottom - 16 };
        DrawTextW( hDC, wsStatus.c_str(), -1, &rcStatus, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX );

        // 4) 아래쪽 진행 막대 배경(어두운 차콜)
        RECT   rcProgBg     = { 0, rc.bottom - 4, rc.right, rc.bottom };
        HBRUSH hProgBgBrush = CreateSolidBrush( Win32SplashWindowInternal::toColorRef( kBarTrackColor ) );
        FillRect( hDC, &rcProgBg, hProgBgBrush );
        DeleteObject( hProgBgBrush );

        // 5) 실제 진행률만큼 채우는 진행 선
        const float32 clampedProgress = ( progress < 0.0f ) ? 0.0f : ( ( progress > 1.0f ) ? 1.0f : progress );
        const int32   fillWidth       = static_cast<int32>( static_cast<float32>( rc.right ) * clampedProgress );
        if ( fillWidth > 0 )
        {
            RECT   rcProgFill     = { 0, rc.bottom - 4, fillWidth, rc.bottom };
            HBRUSH hProgFillBrush = CreateSolidBrush( Win32SplashWindowInternal::toColorRef( kBarFillColor ) );
            FillRect( hDC, &rcProgFill, hProgFillBrush );
            DeleteObject( hProgFillBrush );
        }

        SelectObject( hDC, hPreviousFont );
    }

    void Win32SplashWindow::releasePaintCache()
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

    void Win32SplashWindow::dismiss()
    {
        const bool bAlreadyClosed = _bOpen == SW_FALSE && _hWnd == nullptr && _gdiplusToken == 0 && _thread.joinable() == false;
        if ( bAlreadyClosed )
            return;

        // 창은 만든 스레드만 부술 수 있다 — 닫기를 보내고(WM_CLOSE → DestroyWindow → WM_QUIT) 그 스레드에 합류한다. 그리기 캐시는 WM_DESTROY 가 놓는다.
        if ( _hWnd != nullptr )
            (void)PostMessageW( _hWnd, WM_CLOSE, 0, 0 );
        if ( _thread.joinable() )
            _thread.join();
        _hWnd = nullptr;

        if ( _gdiplusToken != 0 )
        {
            Gdiplus::GdiplusShutdown( static_cast<ULONG_PTR>( _gdiplusToken ) );
            _gdiplusToken = 0;
        }

        _bOpen = SW_FALSE;
    }
} // namespace sw

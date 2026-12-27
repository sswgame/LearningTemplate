#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/GL/Platform/Windows/WGLPlatformContext.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/RHI/GL/OpenGLRHIUtil.h"
#include "Engine/Rendering/Graphics/RHI/RHISwapChainDesc.h"

namespace sw
{
    namespace
    {
        constexpr int32 kWGLColorBits = 32;
        constexpr int32 kWGLDepthBits = 24;

        // WGL_ARB_create_context · WGL_ARB_create_context_profile 의 속성 토큰. Windows SDK 에는 이 확장의 헤더(wglext.h)가 없어 레지스트리 값을 직접 둔다.
        constexpr int32 kWGLContextMajorVersion   = 0x2091; ///< WGL_CONTEXT_MAJOR_VERSION_ARB
        constexpr int32 kWGLContextMinorVersion   = 0x2092; ///< WGL_CONTEXT_MINOR_VERSION_ARB
        constexpr int32 kWGLContextFlags          = 0x2094; ///< WGL_CONTEXT_FLAGS_ARB
        constexpr int32 kWGLContextProfileMask    = 0x9126; ///< WGL_CONTEXT_PROFILE_MASK_ARB
        constexpr int32 kWGLContextCoreProfileBit = 0x0001; ///< WGL_CONTEXT_CORE_PROFILE_BIT_ARB
        constexpr int32 kWGLContextDebugBit       = 0x0001; ///< WGL_CONTEXT_DEBUG_BIT_ARB — KHR_debug 메시지를 드라이버가 만들 의무가 생기는 비트(비-Shipping 전용)
        using PFNWGLCREATECONTEXTATTRIBSARBPROC   = HGLRC( WINAPI* )( HDC hDC, HGLRC hShareContext, const int32* pAttribList );
    } // namespace

    WGLPlatformContext::WGLPlatformContext()
        : _pWindowHandle{ nullptr }
        , _pDeviceContext{ nullptr }
        , _pRenderContext{ nullptr }
    {
    }

    WGLPlatformContext::~WGLPlatformContext()
    {
        destroy();
    }

    // 길이 유지(긴 함수 정리 기준): 픽셀 포맷 · 임시 컨텍스트 · 실제 컨텍스트 생성의 순서가 곧 의미라 나누지 않는다.
    bool WGLPlatformContext::initialize( const RHISwapChainDesc& desc, OpenGLContextHandles& outHandles )
    {
        // WGL 은 Win32 창에만 문맥을 건다 — 핸들이 Win32 표면의 것이 아니면 HWND 로 읽지 않고 오류로 멈춘다.
        void* pWindowHandle{ nullptr };
        if ( desc.tryGetWin32Handle( pWindowHandle ) == false )
        {
            SW_LOG_ERROR_ID( "OpenGL.OpenGLWindowsNeedsWin32", "OpenGL on Windows needs a Win32 window (WGL) - this surface is not Win32" );
            return false;
        }
        HWND hWnd = static_cast<HWND>( pWindowHandle );
        HDC  hDC  = GetDC( hWnd );

        PIXELFORMATDESCRIPTOR pfd = {};
        pfd.nSize                 = sizeof( PIXELFORMATDESCRIPTOR );
        pfd.nVersion              = 1;
        pfd.dwFlags               = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.iPixelType            = PFD_TYPE_RGBA;
        pfd.cColorBits            = kWGLColorBits;
        pfd.cDepthBits            = kWGLDepthBits;
        pfd.cStencilBits          = 8;

        // SetPixelFormat 은 HWND 마다 한 번뿐이다. 이미 설정돼 있으면 PFD_SUPPORT_OPENGL 인지 확인한다.
        int32 pixelFormat = GetPixelFormat( hDC );
        bool  bFormatSet  = false;
        if ( pixelFormat != 0 )
        {
            PIXELFORMATDESCRIPTOR currentPfd{};
            DescribePixelFormat( hDC, pixelFormat, sizeof( currentPfd ), &currentPfd );
            if ( ( currentPfd.dwFlags & PFD_SUPPORT_OPENGL ) != 0 )
                bFormatSet = true;
        }

        if ( bFormatSet == false )
        {
            pixelFormat = ChoosePixelFormat( hDC, &pfd );
            if ( pixelFormat == 0 )
            {
                SW_LOG_ERROR_ID( "OpenGL.ChoosePixelFormatFailedErr", "ChoosePixelFormat failed (err=%#)", static_cast<uint32>( GetLastError() ) );
                ReleaseDC( hWnd, hDC );
                return false;
            }
            if ( SetPixelFormat( hDC, pixelFormat, &pfd ) == FALSE )
            {
                SW_LOG_ERROR_ID( "OpenGL.SetPixelFormatFailedErr", "SetPixelFormat failed (err=%#)", static_cast<uint32>( GetLastError() ) );
                ReleaseDC( hWnd, hDC );
                return false;
            }
        }

        HGLRC dummyContext = wglCreateContext( hDC );
        if ( dummyContext == nullptr || wglMakeCurrent( hDC, dummyContext ) == FALSE )
        {
            SW_LOG_ERROR_ID( "OpenGL.WglCreateContextMakeCurrentFailedErr", "wglCreateContext/MakeCurrent failed (err=%#)", static_cast<uint32>( GetLastError() ) );
            if ( dummyContext )
                wglDeleteContext( dummyContext );
            ReleaseDC( hWnd, hDC );
            return false;
        }

        PFNWGLCREATECONTEXTATTRIBSARBPROC wglCreateContextAttribsARB = reinterpret_cast<PFNWGLCREATECONTEXTATTRIBSARBPROC>( wglGetProcAddress( "wglCreateContextAttribsARB" ) );
        HGLRC                             hRC{ nullptr };
        if ( wglCreateContextAttribsARB )
        {
            for ( const int32( &ver )[2] : kArrContextVersion )
            {
                // 디버그 컨텍스트는 진단을 켜는 구성에서만 켠다(`kDebugContext`). KHR_debug 메시지는 이 비트가 있어야 드라이버가 만들 의무가 있다
                // (`OpenGLRHIDevice::initializeInternal` 이 콜백을 등록한다). Shipping 은 검증 비용을 부담하지 않는다.
                int32 arrAttrib[] = {
                    kWGLContextMajorVersion, ver[0],
                    kWGLContextMinorVersion, ver[1],
                    kWGLContextProfileMask, kWGLContextCoreProfileBit,
                    kWGLContextFlags, kDebugContext ? kWGLContextDebugBit : 0,
                    0 };
                hRC = wglCreateContextAttribsARB( hDC, nullptr, arrAttrib );
                if ( hRC != nullptr )
                {
                    SW_LOG_TRACE_ID( "OpenGL.WGLCoreContextCreated", "WGL core context %#.%# created", ver[0], ver[1] );
                    break;
                }
            }
            wglMakeCurrent( nullptr, nullptr );
            wglDeleteContext( dummyContext );
            if ( hRC != nullptr )
            {
                wglMakeCurrent( hDC, hRC );
                _pRenderContext = hRC;
            }
            else
            {
                SW_LOG_ERROR_ID( "OpenGL.FailedCreateWGLCore", "Failed to create WGL core context" );
                ReleaseDC( hWnd, hDC );
                return false;
            }
        }
        else
        {
            _pRenderContext = dummyContext;
        }

        _pWindowHandle  = hWnd;
        _pDeviceContext = hDC;

        outHandles._pDeviceContext = _pDeviceContext;
        outHandles._pRenderContext = _pRenderContext;
        return true;
    }

    void WGLPlatformContext::destroy()
    {
        if ( _pDeviceContext != nullptr )
            wglMakeCurrent( nullptr, nullptr );
        if ( _pRenderContext != nullptr )
        {
            wglDeleteContext( static_cast<HGLRC>( _pRenderContext ) );
            _pRenderContext = nullptr;
        }
        if ( _pDeviceContext != nullptr && _pWindowHandle != nullptr )
        {
            ReleaseDC( static_cast<HWND>( _pWindowHandle ), static_cast<HDC>( _pDeviceContext ) );
            _pDeviceContext = nullptr;
        }
        _pWindowHandle = nullptr;
    }

    bool WGLPlatformContext::makeCurrent()
    {
        if ( _pDeviceContext == nullptr || _pRenderContext == nullptr )
            return false;

        // 로그를 남기지 않는다. 다른 스레드가 컨텍스트를 가지고 있는 것(ERROR_BUSY)은 정상
        // 경합이고, 기다릴지 포기할지는 부르는 쪽이 정한다. 실패를 알려야 하는 쪽은
        // `OpenGLRHIDevice::bindGraphicsContext` 가, 기다리는 쪽은
        // `acquireGraphicsContextBlocking` 이 각자 로그를 남긴다.
        return wglMakeCurrent( static_cast<HDC>( _pDeviceContext ), static_cast<HGLRC>( _pRenderContext ) ) != FALSE;
    }

    OpenGLProc WGLPlatformContext::findProc( const char* pName ) const
    {
        return reinterpret_cast<OpenGLProc>( wglGetProcAddress( pName ) );
    }

    bool WGLPlatformContext::isCurrent() const
    {
        if ( _pRenderContext == nullptr )
            return false;
        return wglGetCurrentContext() == static_cast<HGLRC>( _pRenderContext );
    }

    void WGLPlatformContext::clearCurrent()
    {
        wglMakeCurrent( nullptr, nullptr );
    }

    void WGLPlatformContext::reacquireForFrame()
    {
        // 프레임을 넘어 다른 스레드가 문맥을 쥐었다 놓을 수 있어 프레임 시작에 한 번 다시 가져온다.
        if ( _pDeviceContext != nullptr && _pRenderContext != nullptr )
            wglMakeCurrent( static_cast<HDC>( _pDeviceContext ), static_cast<HGLRC>( _pRenderContext ) );
    }

    void WGLPlatformContext::present()
    {
        if ( _pDeviceContext == nullptr )
            return;

        // DC 를 바꾸는 길은 `OpenGLRHIDevice::bindSwapChain` 하나이고 부르는 쪽이 스왑 직전에 메인 창을 걸어 두었다 — 여기서 다시 `wglMakeCurrent` 하지 않는다.
        SwapBuffers( static_cast<HDC>( _pDeviceContext ) );
    }

    namespace
    {
        /** @brief 다른 창의 표면입니다. 해제는 만들 때 읽은 창으로 합니다. */
        struct WGLWindowSurface
        {
            HWND _hWnd{ nullptr };
            HDC  _hDC{ nullptr };
        };
    } // namespace

    void* WGLPlatformContext::createWindowSurface( const RHISwapChainDesc& desc )
    {
        void*      pWindowHandle{ nullptr };
        const bool bNoWin32Surface = _pDeviceContext == nullptr || desc.tryGetWin32Handle( pWindowHandle ) == false;
        if ( bNoWin32Surface || pWindowHandle == nullptr )
        {
            SW_LOG_ERROR_ID( "OpenGL.WindowSurfaceNeedsWin32", "A WGL window surface needs a Win32 window" );
            return nullptr;
        }
        // 한 문맥을 여러 DC 에 걸려면 픽셀 포맷이 같아야 한다 — 메인 창의 것을 그대로 건다(SetPixelFormat 은 창마다 한 번뿐이다).
        const HWND            hWnd       = static_cast<HWND>( pWindowHandle );
        const HDC             hMainDC    = static_cast<HDC>( _pDeviceContext );
        const int32           mainFormat = GetPixelFormat( hMainDC );
        PIXELFORMATDESCRIPTOR pfd{};
        const HDC             hDC        = GetDC( hWnd );
        const bool            bFormatSet = hDC != nullptr && mainFormat != 0 && DescribePixelFormat( hMainDC, mainFormat, sizeof( pfd ), &pfd ) != 0 &&
                                           ( GetPixelFormat( hDC ) == mainFormat || SetPixelFormat( hDC, mainFormat, &pfd ) != FALSE );
        if ( bFormatSet == false )
        {
            SW_LOG_ERROR_ID( "OpenGL.WindowPixelFormatFailed", "Could not give a window the main window's pixel format (err=%#)", static_cast<uint32>( GetLastError() ) );
            if ( hDC != nullptr )
                ReleaseDC( hWnd, hDC );
            return nullptr;
        }
        WGLWindowSurface* pSurface = sw::make_unique<WGLWindowSurface>().release(); // `destroyWindowSurface` 가 푼다
        pSurface->_hWnd            = hWnd;
        pSurface->_hDC             = hDC;
        return pSurface;
    }

    void WGLPlatformContext::destroyWindowSurface( void* pSurface )
    {
        WGLWindowSurface* pWindow = static_cast<WGLWindowSurface*>( pSurface );
        if ( pWindow == nullptr )
            return;
        ReleaseDC( pWindow->_hWnd, pWindow->_hDC );
        Memory::destroy( pWindow );
    }

    bool WGLPlatformContext::makeCurrentOnCreatedSurface( void* pSurface )
    {
        const WGLWindowSurface* pWindow = static_cast<const WGLWindowSurface*>( pSurface );
        return _pRenderContext != nullptr && wglMakeCurrent( pWindow->_hDC, static_cast<HGLRC>( _pRenderContext ) ) != FALSE;
    }

    void WGLPlatformContext::presentWindowSurface( void* pSurface )
    {
        if ( pSurface != nullptr )
            SwapBuffers( static_cast<const WGLWindowSurface*>( pSurface )->_hDC );
    }

    void WGLPlatformContext::setSwapInterval( bool bVSync )
    {
        using PFNWGLSWAPINTERVALEXTPROC                             = BOOL( WINAPI* )( int32 );
        static const PFNWGLSWAPINTERVALEXTPROC s_wglSwapIntervalEXT = reinterpret_cast<PFNWGLSWAPINTERVALEXTPROC>( wglGetProcAddress( "wglSwapIntervalEXT" ) );
        if ( s_wglSwapIntervalEXT != nullptr )
            s_wglSwapIntervalEXT( bVSync ? 1 : 0 );
    }
} // namespace sw

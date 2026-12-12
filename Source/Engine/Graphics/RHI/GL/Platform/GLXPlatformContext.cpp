#include "pch.h"

#include "Engine/Graphics/RHI/GL/Platform/GLXPlatformContext.h"

#include "Core/Base/BuildConfig.h"

#include "Engine/Graphics/RHI/RHISwapChainDesc.h"

#if defined( SW_PLATFORM_LINUX )
    #include "Core/Base/X11Headers.h"
    #include "Core/Log/Logger.h"

    #include "Engine/Graphics/RHI/GL/OpenGLRHIUtil.h"

    #define GLX_GLXEXT_LEGACY
    #include <GL/glx.h>
    // GLX 헤더가 더한 X11 매크로를 지운다. 주석 줄이 include 묶음을 끊어 clang-format 이 이 줄을 glx.h 앞으로 옮기지 않는다.
    #include "Core/Base/X11MacroUndef.h"

    #define GLX_CONTEXT_MAJOR_VERSION_ARB    0x2091
    #define GLX_CONTEXT_MINOR_VERSION_ARB    0x2092
    #define GLX_CONTEXT_PROFILE_MASK_ARB     0x9126
    #define GLX_CONTEXT_CORE_PROFILE_BIT_ARB 0x00000001
    #define GLX_CONTEXT_FLAGS_ARB            0x2094
    #define GLX_CONTEXT_DEBUG_BIT_ARB        0x00000001 // KHR_debug 메시지를 드라이버가 만들 의무가 생기는 비트 (비-Shipping 전용)
typedef GLXContext ( *PFNGLXCREATECONTEXTATTRIBSARBPROC )( Display*, GLXFBConfig, GLXContext, int32, const int32* );

namespace sw
{
    namespace
    {
        /** @brief GLX 컨텍스트를 만드는 동안 X 오류를 가로채는 도우미입니다. */
        struct GLXPlatformContextInternal
        {
            static inline thread_local int32 t_glxXError{ 0 };

            static int32 glxXErrorHandler( Display*, XErrorEvent* )
            {
                t_glxXError = 1;
                return 0;
            }

            /** @brief 살아 있는 동안 X 오류 처리기를 교체하고, `failed()` 로 그 사이 오류가 있었는지 묻습니다. */
            struct GLXXErrorScope
            {
                Display*      _pDpy{ nullptr };
                XErrorHandler _previous{ nullptr };

                explicit GLXXErrorScope( Display* pDpy )
                    : _pDpy{ pDpy }
                    , _previous{ XSetErrorHandler( &GLXPlatformContextInternal::glxXErrorHandler ) }
                {
                    GLXPlatformContextInternal::t_glxXError = 0;
                }

                ~GLXXErrorScope()
                {
                    if ( _pDpy != nullptr )
                        XSync( _pDpy, 0 );
                    XSetErrorHandler( _previous );
                }

                bool failed()
                {
                    if ( _pDpy != nullptr )
                        XSync( _pDpy, 0 );
                    const bool bHadError                    = GLXPlatformContextInternal::t_glxXError != 0;
                    GLXPlatformContextInternal::t_glxXError = 0;
                    return bHadError;
                }
            };
        };
    } // namespace

    GLXPlatformContext::GLXPlatformContext()
        : _pDisplay{ nullptr }
        , _windowHandle{ 0 }
        , _pRenderContext{ nullptr }
        , _visualID{ 0 }
    {
    }

    GLXPlatformContext::~GLXPlatformContext()
    {
        destroy();
    }

    // 길이 유지(긴 함수 정리 기준): 디스플레이 · 프레임버퍼 설정 · 컨텍스트 생성의 순서가 곧 의미라 나누지 않는다.
    bool GLXPlatformContext::initialize( const RHISwapChainDesc& desc, OpenGLContextHandles& outHandles )
    {
        // GLX 는 X11 창에만 문맥을 건다. Wayland 표면(wl_surface)은 `EGLPlatformContext` 가 맡는다(`IOpenGLPlatformContext::create` 가 고른다) — X11 핸들로 읽지 않고 멈춘다.
        if ( desc._surfaceKind != NativeSurfaceKind::X11 )
        {
            SW_LOG_ERROR_ID( "OpenGL.OpenGLLinuxNeedsX11", "OpenGL on Linux needs an X11 window (GLX) - this window is not X11" );
            return false;
        }
        Display* pDpy = (Display*)desc._pWindowDisplay;
        Window   win  = (Window)(uintptr_t)desc._pWindowHandle;

        XWindowAttributes windowAttributes{};
        if ( XGetWindowAttributes( pDpy, win, &windowAttributes ) == 0 || windowAttributes.visual == nullptr )
        {
            SW_LOG_ERROR_ID( "OpenGL.XGetWindowAttributesFailed", "XGetWindowAttributes failed" );
            return false;
        }
        const VisualID windowVisualID = XVisualIDFromVisual( windowAttributes.visual );

        int32        fbcount{ 0 };
        GLXFBConfig* pFbcAll = glXGetFBConfigs( pDpy, DefaultScreen( pDpy ), &fbcount );
        if ( pFbcAll == nullptr || fbcount <= 0 )
        {
            SW_LOG_ERROR_ID( "OpenGL.GlXGetFBConfigsFailed", "glXGetFBConfigs failed" );
            return false;
        }

        GLXFBConfig chosen{ nullptr };
        for ( int32 configIndex = 0; configIndex < fbcount; ++configIndex )
        {
            int32 usable{ 0 };
            glXGetFBConfigAttrib( pDpy, pFbcAll[configIndex], GLX_DRAWABLE_TYPE, &usable );
            if ( ( usable & GLX_WINDOW_BIT ) == 0 )
                continue;
            glXGetFBConfigAttrib( pDpy, pFbcAll[configIndex], GLX_RENDER_TYPE, &usable );
            if ( ( usable & GLX_RGBA_BIT ) == 0 )
                continue;
            // 백버퍼(GL_BACK)에 그리고 glXSwapBuffers 로 낸다 — 버퍼가 하나뿐인 설정에는 GL_BACK 이 없다.
            glXGetFBConfigAttrib( pDpy, pFbcAll[configIndex], GLX_DOUBLEBUFFER, &usable );
            if ( usable == 0 )
                continue;
            XVisualInfo* pVi = glXGetVisualFromFBConfig( pDpy, pFbcAll[configIndex] );
            if ( pVi == nullptr )
                continue;
            const bool bMatch = ( pVi->visualid == windowVisualID );
            XFree( pVi );
            if ( bMatch )
            {
                chosen = pFbcAll[configIndex];
                break;
            }
        }
        // 창의 비주얼과 다른 설정으로 만든 문맥을 걸면 BadMatch 이고, 잡지 않은 X 오류는 프로세스를 끝낸다 — 다른 설정으로 대신하지 않고 멈춘다.
        // https://registry.khronos.org/OpenGL-Refpages/gl2.1/xhtml/glXMakeCurrent.xml (BadMatch: drawable 과 ctx 의 비주얼이 다르다)
        if ( chosen == nullptr )
        {
            SW_LOG_ERROR_ID( "OpenGL.GLXNoFBConfigForVisual", "No double-buffered RGBA GLX framebuffer config matches the window's visual (%#)", static_cast<uint64>( windowVisualID ) );
            XFree( pFbcAll );
            return false;
        }

        PFNGLXCREATECONTEXTATTRIBSARBPROC glXCreateContextAttribsARB =
            (PFNGLXCREATECONTEXTATTRIBSARBPROC)glXGetProcAddressARB( (const GLubyte*)"glXCreateContextAttribsARB" );

        GLXContext context{ nullptr };
        {
            GLXPlatformContextInternal::GLXXErrorScope trap( pDpy );
            if ( glXCreateContextAttribsARB )
            {
                // 4.6 을 먼저 시도하고, WSLg 와 Mesa 를 위해 낮은 버전으로 물러난다(흔히 4.1 이하나 3.3).
                static const int32 kArrVersions[][2] = {
                    {4, 6},
                    {4, 5},
                    {4, 3},
                    {4, 2},
                    {4, 1},
                    {4, 0},
                    {3, 3}
                };
                for ( const int32( &ver )[2] : kArrVersions )
                {
                    int32 arrContextAttrib[] = {
                        GLX_CONTEXT_MAJOR_VERSION_ARB, ver[0],
                        GLX_CONTEXT_MINOR_VERSION_ARB, ver[1],
                        GLX_CONTEXT_PROFILE_MASK_ARB, GLX_CONTEXT_CORE_PROFILE_BIT_ARB,
                        // 디버그 컨텍스트는 진단을 켜는 빌드에서만 켠다(WGL 과 같다). KHR_debug 메시지는 이 비트가 있어야
                        // 드라이버가 만들 의무가 있다(OpenGLRHIDeviceInit 이 콜백을 건다).
                        GLX_CONTEXT_FLAGS_ARB, kDebugContext ? GLX_CONTEXT_DEBUG_BIT_ARB : 0,
                        0 };
                    context = glXCreateContextAttribsARB( pDpy, chosen, nullptr, 1, arrContextAttrib );
                    if ( context != nullptr && trap.failed() == false )
                    {
                        SW_LOG_TRACE_ID( "OpenGL.GLXCoreContext", "GLX core context %#.%#", ver[0], ver[1] );
                        break;
                    }
                    if ( context != nullptr )
                    {
                        glXDestroyContext( pDpy, context );
                        context = nullptr;
                    }
                    trap.failed(); // 실패 표시를 비운다
                }
            }
            if ( context == nullptr )
            {
                context = glXCreateNewContext( pDpy, chosen, GLX_RGBA_TYPE, nullptr, 1 );
                if ( context == nullptr || trap.failed() )
                {
                    if ( context != nullptr )
                    {
                        glXDestroyContext( pDpy, context );
                        context = nullptr;
                    }
                }
            }
        }
        XFree( pFbcAll );

        if ( context == nullptr )
        {
            SW_LOG_ERROR_ID( "OpenGL.FailedCreateGLXContext", "Failed to create GLX context (WSLg often lacks GL 4.x — use -vk)" );
            return false;
        }
        // glXMakeCurrent 의 실패는 반환값만이 아니라 X 오류(BadMatch · BadAccess)로도 온다 — 가로채지 않으면 Xlib 기본 처리기가 프로세스를 끝낸다.
        bool bMadeCurrent = false;
        {
            GLXPlatformContextInternal::GLXXErrorScope trap( pDpy );
            bMadeCurrent = glXMakeCurrent( pDpy, win, context ) != 0 && trap.failed() == false;
        }
        if ( bMadeCurrent == false )
        {
            SW_LOG_ERROR_ID( "OpenGL.GlXMakeCurrentFailed", "glXMakeCurrent failed" );
            glXDestroyContext( pDpy, context );
            return false;
        }
        _pDisplay       = pDpy;
        _windowHandle   = static_cast<uint64>( win );
        _pRenderContext = context;
        _visualID       = static_cast<uint64>( windowVisualID );

        outHandles._pDeviceContext = _pDisplay;
        outHandles._pRenderContext = _pRenderContext;
        return true;
    }

    void GLXPlatformContext::destroy()
    {
        if ( _pDisplay != nullptr && _pRenderContext != nullptr )
        {
            glXMakeCurrent( static_cast<Display*>( _pDisplay ), 0, nullptr );
            glXDestroyContext( static_cast<Display*>( _pDisplay ), static_cast<GLXContext>( _pRenderContext ) );
        }
        _pDisplay       = nullptr;
        _windowHandle   = 0;
        _pRenderContext = nullptr;
        _visualID       = 0;
    }

    bool GLXPlatformContext::makeCurrent()
    {
        if ( _pDisplay == nullptr || _pRenderContext == nullptr )
            return false;

        // 로그를 남기지 않는다. 경합은 정상이고 알릴 책임은 부르는 쪽에 있다(WGL 과 같은 규약).
        return glXMakeCurrent( static_cast<Display*>( _pDisplay ),
                               static_cast<Window>( _windowHandle ),
                               static_cast<GLXContext>( _pRenderContext ) ) != 0;
    }

    OpenGLProc GLXPlatformContext::findProc( const char* pName ) const
    {
        return glXGetProcAddressARB( reinterpret_cast<const GLubyte*>( pName ) );
    }

    bool GLXPlatformContext::isCurrent() const
    {
        if ( _pRenderContext == nullptr )
            return false;
        return glXGetCurrentContext() == static_cast<GLXContext>( _pRenderContext );
    }

    void GLXPlatformContext::clearCurrent()
    {
        if ( _pDisplay != nullptr )
            glXMakeCurrent( static_cast<Display*>( _pDisplay ), 0, nullptr );
    }

    void GLXPlatformContext::reacquireForFrame()
    {
        // GLX 는 프레임 시작에 컨텍스트를 다시 바인딩하지 않는다.
        // WGL 만 ImGui 멀티 뷰포트 때문에 되찾아야 한다.
    }

    void* GLXPlatformContext::createWindowSurface( const RHISwapChainDesc& desc )
    {
        // 한 문맥을 다른 창에 걸려면 같은 디스플레이 연결의 X 창이고 주 창과 같은 비주얼이어야 한다(다르면 glXMakeCurrent 가 BadMatch 로 X 오류 처리기까지 간다).
        // 창들은 모두 루트의 기본 비주얼로 만든다(`X11Window` · `ImGuiX11PlatformBackend` 의 XCreateSimpleWindow) — 여기서 그 약속을 검사해 어긋나면 표면을 만들지 않는다.
        // 표면 값은 창 XID 다(XID 0 은 창이 아니다).
        const bool bSameDisplay = desc._surfaceKind == NativeSurfaceKind::X11 && desc._pWindowDisplay == _pDisplay && desc._pWindowHandle != nullptr;
        if ( bSameDisplay == false )
        {
            SW_LOG_ERROR_ID( "OpenGL.WindowSurfaceNeedsX11", "A GLX window surface needs an X11 window on the main window's display connection" );
            return nullptr;
        }
        Display* const    pDpy = static_cast<Display*>( _pDisplay );
        XWindowAttributes windowAttributes{};
        const bool        bNoVisual = XGetWindowAttributes( pDpy, static_cast<Window>( reinterpret_cast<uintptr_t>( desc._pWindowHandle ) ), &windowAttributes ) == 0 || windowAttributes.visual == nullptr;
        if ( bNoVisual || static_cast<uint64>( XVisualIDFromVisual( windowAttributes.visual ) ) != _visualID )
        {
            SW_LOG_ERROR_ID( "OpenGL.WindowSurfaceVisualMismatch", "A GLX window surface needs the main window's visual (%#) - create the window with the default visual", _visualID );
            return nullptr;
        }
        return desc._pWindowHandle;
    }

    bool GLXPlatformContext::makeCurrentOnWindowSurface( void* pSurface )
    {
        if ( pSurface == nullptr )
            return makeCurrent();
        return _pDisplay != nullptr && _pRenderContext != nullptr &&
               glXMakeCurrent( static_cast<Display*>( _pDisplay ), static_cast<Window>( reinterpret_cast<uintptr_t>( pSurface ) ), static_cast<GLXContext>( _pRenderContext ) ) != 0;
    }

    void GLXPlatformContext::presentWindowSurface( void* pSurface )
    {
        if ( _pDisplay != nullptr && pSurface != nullptr )
            glXSwapBuffers( static_cast<Display*>( _pDisplay ), static_cast<Window>( reinterpret_cast<uintptr_t>( pSurface ) ) );
    }

    void GLXPlatformContext::present()
    {
        if ( _pDisplay == nullptr )
            return;
        glXSwapBuffers( static_cast<Display*>( _pDisplay ), static_cast<Window>( _windowHandle ) );
    }

    void GLXPlatformContext::setSwapInterval( bool bVSync )
    {
        using PFNGLXSWAPINTERVALEXTPROC = void ( * )( Display*, GLXDrawable, int32 );
        static const PFNGLXSWAPINTERVALEXTPROC s_glXSwapIntervalEXT =
            reinterpret_cast<PFNGLXSWAPINTERVALEXTPROC>( glXGetProcAddressARB( (const GLubyte*)"glXSwapIntervalEXT" ) );
        if ( s_glXSwapIntervalEXT != nullptr && _pDisplay != nullptr )
        {
            Display* pDpy = static_cast<Display*>( _pDisplay );
            s_glXSwapIntervalEXT( pDpy, glXGetCurrentDrawable(), bVSync ? 1 : 0 );
        }
    }
} // namespace sw
#endif

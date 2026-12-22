/**
 * @file IOpenGLPlatformContext.h
 * @brief OpenGL 컨텍스트의 플랫폼 의존부(생성, 바인딩, 프레젠트, VSync)입니다.
 *
 * @details GL 만 컨텍스트를 OS 가 만들어 줍니다(DX 와 Vulkan 은 API 가 직접 만듭니다). 그래서 WGL / GLX
 *          분기가 필요하고, 그 분기를 `OpenGLRHIDevice` 에 두지 않고 플랫폼마다 구현 파일 하나로 나눕니다.
 *          플랫폼을 하나 더 지원하려면 한 파일을 더하고 팩토리에 한 줄 추가합니다.
 *
 *          `Window/Windows|Linux` 와 `Core/File/Windows|Linux` 가 폴더로 나뉜 것과 같은 구조입니다.
 *
 * @note 디바이스는 핸들을 **불투명 `void*`** 로만 보관합니다(`queryNativeHandles` 의 디바이스 칸이 HDC 인
 *       계약 때문). 그래서 이 인터페이스도 `OpenGLContextHandles` 로 값만 넘깁니다. 플랫폼 타입이
 *       디바이스 헤더로 새지 않습니다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Engine/Platform/Window/IRenderSurface.h"

namespace sw
{
    struct RHISwapChainDesc;

    /** @brief 플랫폼의 함수 찾기가 돌려주는 값입니다. 쓰는 쪽이 실제 함수 형식으로 바꿉니다. */
    using OpenGLProc = void ( * )();

    /** @brief 플랫폼이 만들어 낸 불투명 컨텍스트 핸들 한 쌍입니다. */
    struct OpenGLContextHandles
    {
        /** @brief HDC(Windows), Display*(Linux X11), EGLDisplay(Linux Wayland). */
        void* _pDeviceContext{ nullptr };
        /** @brief HGLRC(Windows), GLXContext(Linux X11), EGLContext(Linux Wayland). */
        void* _pRenderContext{ nullptr };
    };
} // namespace sw

namespace sw
{
    /**
     * @class IOpenGLPlatformContext
     * @brief 플랫폼별 GL 컨텍스트의 수명, 바인딩, 프레젠트를 맡습니다.
     */
    class IOpenGLPlatformContext
    {
    public:
        /**
         * @brief 디버그 컨텍스트(WGL · GLX `CONTEXT_DEBUG_BIT` · EGL `OPENGL_DEBUG`)를 만들고 KHR_debug 출력을 거는 구성이면 true 입니다. 배포 구성은 검증 비용을 부담하지 않는다.
         * @details 드라이버는 디버그 컨텍스트에서만 메시지를 만들 의무가 있어, 컨텍스트 세 구현과 장치의 콜백 등록이 이 값 하나를 함께 본다.
         */
        static constexpr bool kDebugContext = build::kShipping == false;
        /**
         * @brief 코어 프로파일 컨텍스트를 만들 때 앞에서부터 시도하는 판(주, 부)입니다. WGL · GLX · EGL 이 같은 표를 본다.
         * @details 4.6 을 먼저 시도하고 WSLg · Mesa 처럼 높은 판을 주지 않는 드라이버를 위해 3.3 까지 물러난다.
         */
        static constexpr int32 kArrContextVersion[][2] = {
            {4, 6},
            {4, 5},
            {4, 3},
            {4, 2},
            {4, 1},
            {4, 0},
            {3, 3}
        };

        /**
         * @brief 이 플랫폼 · 표면 종류의 구현을 만듭니다. 지원하지 않는 조합이면 이유를 로그로 남기고 nullptr 입니다.
         * @param surfaceKind 창 시스템입니다. 리눅스에서 X11 은 GLX, Wayland 는 EGL 입니다(Windows 는 값을 보지 않는다).
         */
        static unique_ptr<IOpenGLPlatformContext> create( NativeSurfaceKind surfaceKind );

        IOpenGLPlatformContext()          = default;
        virtual ~IOpenGLPlatformContext() = default;

        IOpenGLPlatformContext( const IOpenGLPlatformContext& )            = delete;
        IOpenGLPlatformContext& operator=( const IOpenGLPlatformContext& ) = delete;

        /**
         * @brief 컨텍스트를 만들고 current 로 만듭니다.
         * @param desc 창 핸들과(X11 이면) 디스플레이가 들어 있습니다.
         * @param outHandles 성공하면 불투명 핸들 한 쌍을 채웁니다.
         * @return 실패하면 false 입니다. 실패 시 만든 것은 스스로 되돌립니다.
         */
        [[nodiscard]] virtual bool initialize( const RHISwapChainDesc& desc, OpenGLContextHandles& outHandles ) = 0;

        /** @brief 컨텍스트를 해제합니다. 두 번 불러도 안전합니다. */
        virtual void destroy() = 0;

        /**
         * @brief 이 스레드에 컨텍스트를 바인딩합니다.
         * @note 실패해도 로그를 남기지 않습니다. 다른 스레드가 가지고 있는 것은 정상 경합이고,
         *       기다릴지 포기할지와 알릴지는 부르는 쪽이 정합니다
         *       (`OpenGLRHIDevice::bindGraphicsContext` / `acquireGraphicsContextBlocking`).
         */
        virtual bool makeCurrent() = 0;
        /** @brief 이 스레드의 current 컨텍스트가 내 것이면 true 입니다. 조회 수단이 없으면 false 입니다. */
        virtual bool isCurrent() const = 0;
        /** @brief 이 스레드의 바인딩을 해제합니다. */
        virtual void clearCurrent() = 0;

        /** @brief GL 함수를 이름으로 찾습니다. 확장을 내주는지는 답하지 않으므로 부르는 쪽이 확장 목록을 먼저 봅니다. */
        [[nodiscard]] virtual OpenGLProc findProc( const char* pName ) const = 0;

        /**
         * @brief 프레임 시작에 컨텍스트를 되찾습니다. 기본은 아무것도 하지 않습니다.
         * @details WGL 만 프레임 시작에 되찾는다(`wglMakeCurrent` 는 현재 DC 를 적어 두지 않아 다른 스레드가 쥐었다 놓은 뒤를 이쪽에서 맞춘다). GLX 는 그럴 일이 없고, Wayland 에디터(EGL)는 멀티 뷰포트를 끈다.
         */
        virtual void reacquireForFrame() {}

        /**
         * @brief 창 크기가 바뀌었음을 알립니다. 기본은 아무것도 하지 않습니다.
         * @details WGL · GLX 는 창이 곧 드로어블이라 OS 가 크기를 따르게 한다. EGL 의 Wayland 는 렌더링 표면(`wl_egl_window`)의 크기를 클라이언트가 직접 알려야 한다.
         */
        virtual void resize( uint32 /*width*/, uint32 /*height*/ )
        {
        }

        /** @brief 백버퍼를 화면에 내보냅니다. */
        virtual void present() = 0;

        /**
         * @brief 다른 창(`IRHIDevice::createSwapChain`)의 그리기 표면을 만듭니다. 이 컨텍스트 하나를 그 창에도 건다(`OpenGLRHISwapChain`).
         * @return 불투명 표면(WGL 창 DC 묶음 · GLX 창)입니다. 지원하지 않는 플랫폼(EGL)이거나 실패하면 이유를 남기고 nullptr 입니다.
         */
        [[nodiscard]] virtual void* createWindowSurface( const RHISwapChainDesc& desc );
        /** @brief `createWindowSurface` 가 만든 표면을 놓습니다. 렌더 스레드는 프레임 끝마다 메인 창으로 돌아가 있으므로 그 표면에 걸려 있지 않습니다. */
        virtual void destroyWindowSurface( void* /*pSurface*/ ) {}
        /** @brief 이 스레드에서 컨텍스트를 @p pSurface 에 겁니다. nullptr 이면 메인 창입니다(`makeCurrent`). */
        [[nodiscard]] bool makeCurrentOnWindowSurface( void* pSurface ) { return pSurface == nullptr ? makeCurrent() : makeCurrentOnCreatedSurface( pSurface ); }
        /** @brief @p pSurface 의 백버퍼를 내보냅니다. 컨텍스트가 그 표면에 걸려 있어야 합니다. */
        virtual void presentWindowSurface( void* /*pSurface*/ ) {}

        /** @brief VSync 간격을 바꿉니다. 값이 바뀔 때만 불립니다. */
        virtual void setSwapInterval( bool bVSync ) = 0;

    protected:
        /** @brief `createWindowSurface` 가 만든 표면(nullptr 아님)에 겁니다. 표면을 만들지 않는 플랫폼(EGL)은 false 입니다. */
        [[nodiscard]] virtual bool makeCurrentOnCreatedSurface( void* /*pSurface*/ ) { return false; }
    };
} // namespace sw

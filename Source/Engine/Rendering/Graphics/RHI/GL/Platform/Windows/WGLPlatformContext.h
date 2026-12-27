/**
 * @file WGLPlatformContext.h
 * @brief Windows(WGL) OpenGL 컨텍스트입니다.
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/GL/Platform/IOpenGLPlatformContext.h"

namespace sw
{
    /**
     * @class WGLPlatformContext
     * @brief `wglCreateContextAttribsARB` 로 코어 프로파일 컨텍스트를 만듭니다.
     */
    class WGLPlatformContext final : public IOpenGLPlatformContext
    {
    public:
        WGLPlatformContext();
        ~WGLPlatformContext() override;

        [[nodiscard]] bool initialize( const RHISwapChainDesc& desc, OpenGLContextHandles& outHandles ) override;
        void               destroy() override;

        bool makeCurrent() override;
        bool isCurrent() const override;
        void clearCurrent() override;

        [[nodiscard]] OpenGLProc findProc( const char* pName ) const override;

        void reacquireForFrame() override;
        void present() override;
        void setSwapInterval( bool bVSync ) override;

        [[nodiscard]] void* createWindowSurface( const RHISwapChainDesc& desc ) override;
        void                destroyWindowSurface( void* pSurface ) override;
        void                presentWindowSurface( void* pSurface ) override;

    protected:
        [[nodiscard]] bool makeCurrentOnCreatedSurface( void* pSurface ) override;

    private:
        void* _pWindowHandle;  ///< HWND
        void* _pDeviceContext; ///< HDC
        void* _pRenderContext; ///< HGLRC
    };
} // namespace sw

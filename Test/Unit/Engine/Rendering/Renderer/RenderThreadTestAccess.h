/**
 * @file RenderThreadTestAccess.h
 * @brief 테스트가 `RenderThread` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/Rendering/Renderer/RenderThread.h"

#if defined( SW_SHIPPING )
    #error "RenderThreadTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RenderThreadTestAccess @brief `RenderThread` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RenderThreadTestAccess
    {
        static bool isRunning( const RenderThread& self ) { return self._bRunning.load( std::memory_order_acquire ); }
        static bool isBound( const RenderThread& self ) { return self._pDevice != nullptr; }
        static void executeInline( RenderThread& self, RenderFramePacket& packet ) { self.executeInline( packet ); }
        static bool start( RenderThread& self, IRHIDevice* pDevice, FrameRenderer* pFrameRenderer, OffscreenSceneRenderers* pOffscreenRenderers ) { return self.start( pDevice, pFrameRenderer, pOffscreenRenderers ); }
    };
} // namespace sw

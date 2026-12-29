/**
 * @file RenderThreadTestAccess.h
 * @brief 테스트가 `RenderThread` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/Rendering/Renderer/RenderThread.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "RenderThreadTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RenderThreadTestAccess @brief `RenderThread` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RenderThreadTestAccess
    {
        static constexpr const utf8* kRunningField = "_bRunning";
        static constexpr const utf8* kDeviceField = "_pDevice";
        static constexpr const utf8* kExecuteInline = "executeInline";
        static constexpr const utf8* kStart = "start";

        static bool isRunning( const RenderThread& self ) { return test::ReflectedFieldRead::readReference<atomic<bool>>( self, kRunningField ).load( std::memory_order_acquire ); }
        static bool isBound( const RenderThread& self ) { return test::ReflectedFieldRead::readReference<IRHIDevice*>( self, kDeviceField ) != nullptr; }
        static void executeInline( RenderThread& self, RenderFramePacket& packet ) { test::ReflectedMethod<void( RenderFramePacket& )>::call( self, kExecuteInline, packet ); }
        static bool start( RenderThread& self, IRHIDevice* pDevice, FrameRenderer* pFrameRenderer, OffscreenSceneRenderers* pOffscreenRenderers ) { return test::ReflectedMethod<bool( IRHIDevice*, FrameRenderer*, OffscreenSceneRenderers* )>::call( self, kStart, pDevice, pFrameRenderer, pOffscreenRenderers ); }
    };
} // namespace sw

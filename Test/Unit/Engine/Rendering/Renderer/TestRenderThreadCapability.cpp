/**
 * @file TestRenderThreadCapability.cpp
 * @brief 전용 렌더 스레드는 장치 능력(`RHICapabilities::_bDedicatedRenderThread`)이 받을 때만 뜬다. 플랫폼 이름으로 가르지 않는다(docs/agents/Platform.md).
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/RenderThread.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Renderer/RenderThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestRenderThreadCapability )

using namespace sw;

/**
 * @brief [RenderThreadCapabilityTest] 만든 스레드에서만 쓰는 장치(WebGPU 꼴)에 렌더 스레드를 켜면 오류를 남기고 거절하며, 장치를 붙이지도 스레드를 띄우지도 않는다
 * @details 변이: `start` 가 능력을 보지 않으면 스레드가 떠 `isRunning` 단언이 지고, 오류 없이 물러나면 기대한 로그가 없어 진다.
 */
SW_TEST_CASE( RenderThreadCapabilityTest, StartRejectsDeviceBoundToCreatingThread )
{
    SW_EXPECT_LOG( "RenderThread.DeviceRejectsDedicatedThread" );
    test::FakeRHIDevice device;
    device._bDedicatedRenderThread = SW_FALSE;

    RenderThread renderThread;
    SW_EXPECT_FALSE( RenderThreadTestAccess::start( renderThread, RenderThread::Bindings{ &device, nullptr, nullptr } ) );
    SW_EXPECT_FALSE( RenderThreadTestAccess::isRunning( renderThread ) );
    SW_EXPECT_FALSE( renderThread.isAttached() );
}

SW_TEST_FILE_END()

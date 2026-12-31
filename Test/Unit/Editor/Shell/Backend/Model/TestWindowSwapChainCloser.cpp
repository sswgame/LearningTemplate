/**
 * @file TestWindowSwapChainCloser.cpp
 * @brief 닫은 에디터 보조 창을 기다리지 않고 차례대로 부수는 약속(`WindowSwapChainCloser`) 테스트입니다. 장치는 가짜다.
 */
#include "pch.h"

#include "Editor/Shell/Backend/Model/EditorDrawReleaseQueue.h"
#include "Editor/Shell/Backend/Model/WindowSwapChainCloser.h"

#include "Engine/Rendering/Renderer/RenderThread.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Renderer/RenderThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestWindowSwapChainCloser )
using namespace sw;
using namespace sw::editor;

namespace
{
    RHISwapChainDesc makeDesc()
    {
        RHISwapChainDesc desc{};
        desc._extent = RHILogicalExtent{ 100, 100 };
        return desc;
    }

    /** @brief OS 창을 부술 때 스왑체인이 몇 남았는지 적습니다(부수기 전에는 -1). 창보다 스왑체인이 먼저 사라져야 한다. */
    WindowSwapChainCloser::DestroyWindowDelegate makeDestroyWindow( const test::FakeRHIDevice& device, int32& outSwapChainCount )
    {
        return SW_DELEGATE_LAMBDA( WindowSwapChainCloser::DestroyWindowDelegate, [&device, &outSwapChainCount]()
        { outSwapChainCount = static_cast<int32>( device._listOwnedSwapChain.size() ); } );
    }
} // namespace

/**
 * @brief [WindowSwapChainCloserTest] 닫은 창은 그 스왑체인에 그린 프레임이 GPU 에서 끝난 뒤 렌더 스레드가 스왑체인을 부수고, 그다음에 OS 창이 사라진다
 * @details 변이: 그린 프레임을 기다리지 않으면 앞 두 단언이, 창을 먼저 부수면 마지막 단언이 진다.
 */
SW_TEST_CASE( WindowSwapChainCloserTest, DestroysTheSwapChainAfterItsLastFrameAndThenTheWindow )
{
    test::FakeRHIDevice device;
    device._bSwapChainCreatable = SW_TRUE;
    RenderThread           renderThread;
    EditorDrawReleaseQueue releaseQueue;
    WindowSwapChainCloser  closer;
    SW_REQUIRE_TRUE( RenderThreadTestAccess::start( renderThread, RenderThread::Bindings{ &device, nullptr, nullptr } ) );
    IRHISwapChain* const pSwapChain = device.createSwapChain( makeDesc() );
    SW_REQUIRE_NOT_NULL( pSwapChain );
    releaseQueue.markSnapshotPublished( 1 ); // 이 스냅샷이 창을 그린다

    int32 swapChainCountAtDestroy{ -1 };
    closer.close( device, &renderThread, releaseQueue, *pSwapChain, makeDestroyWindow( device, swapChainCountAtDestroy ) );
    closer.update();
    renderThread.flushCommands();
    SW_EXPECT_EQUAL( size_t( 1 ), device._listOwnedSwapChain.size() ); // 낸 스냅샷이 아직 그려지지 않았다
    SW_EXPECT_EQUAL( size_t( 1 ), closer.getClosingCount() );

    SW_EXPECT_EQUAL( 0u, releaseQueue.handOverToDevice( device, 1 ) ); // 창을 그린 프레임
    SW_EXPECT_EQUAL( 1u, releaseQueue.handOverToDevice( device, 2 ) ); // 창이 빠진 스냅샷의 프레임
    device.completeGPUFrames();
    closer.update(); // 렌더 스레드에 맡긴다 — 여기서 부수지 않는다
    SW_EXPECT_EQUAL( -1, swapChainCountAtDestroy );
    renderThread.flushCommands();
    SW_EXPECT_TRUE( device._listOwnedSwapChain.empty() );
    closer.update();
    SW_EXPECT_EQUAL( 0, swapChainCountAtDestroy );
    SW_EXPECT_EQUAL( size_t( 0 ), closer.getClosingCount() );
}

/**
 * @brief [WindowSwapChainCloserTest] 짓는 중에 닫은 창은 다 지은 뒤에 부순다 — 그 번호로 새 창을 바로 다시 지을 수 있다. 짓지 못한 창은 OS 창만 부순다
 */
SW_TEST_CASE( WindowSwapChainCloserTest, AWindowClosedWhileBuildingIsDestroyedWhenBuilt )
{
    test::FakeRHIDevice device;
    device._bSwapChainCreatable = SW_TRUE;
    RenderThread           renderThread;
    WindowSwapChainBuilder builder;
    WindowSwapChainCloser  closer;
    SW_REQUIRE_TRUE( RenderThreadTestAccess::start( renderThread, RenderThread::Bindings{ &device, nullptr, nullptr } ) );
    builder.request( device, &renderThread, 3u, makeDesc() );
    optional<WindowSwapChainBuild> build = builder.release( 3u );
    SW_REQUIRE_TRUE( build.has_value() );
    SW_EXPECT_FALSE( builder.isPending( 3u ) );

    int32 swapChainCountAtDestroy{ -1 };
    closer.close( device, &renderThread, std::move( *build ), makeDestroyWindow( device, swapChainCountAtDestroy ) );
    closer.update();
    SW_EXPECT_EQUAL( -1, swapChainCountAtDestroy ); // 아직 짓는 중이다
    renderThread.flushCommands();
    closer.update(); // 다 지었다 — 부수기를 맡긴다
    renderThread.flushCommands();
    closer.update();
    SW_EXPECT_EQUAL( 0, swapChainCountAtDestroy );

    SW_EXPECT_LOG( "RHI.SwapChainCreateFailed" );
    device._bSwapChainCreatable = SW_FALSE;
    builder.request( device, &renderThread, 3u, makeDesc() );
    build = builder.release( 3u );
    SW_REQUIRE_TRUE( build.has_value() );
    swapChainCountAtDestroy = -1;
    closer.close( device, &renderThread, std::move( *build ), makeDestroyWindow( device, swapChainCountAtDestroy ) );
    renderThread.flushCommands();
    closer.update();
    SW_EXPECT_EQUAL( 0, swapChainCountAtDestroy );
    SW_EXPECT_EQUAL( size_t( 0 ), closer.getClosingCount() );
}

/**
 * @brief [WindowSwapChainCloserTest] `finish` 는 단계와 상관없이 모두 부순다 — 렌더 스레드가 맡긴 명령을 버리고 멈췄어도 스왑체인이 한 번만 사라지고 창이 남지 않는다
 */
SW_TEST_CASE( WindowSwapChainCloserTest, FinishDestroysEveryWindowEvenWhenTheRenderThreadStopped )
{
    test::FakeRHIDevice device;
    device._bSwapChainCreatable = SW_TRUE;
    RenderThread           renderThread;
    EditorDrawReleaseQueue releaseQueue;
    WindowSwapChainCloser  closer;
    SW_REQUIRE_TRUE( RenderThreadTestAccess::start( renderThread, RenderThread::Bindings{ &device, nullptr, nullptr } ) );
    IRHISwapChain* const pFirst  = device.createSwapChain( makeDesc() );
    IRHISwapChain* const pSecond = device.createSwapChain( makeDesc() );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    int32 firstCount{ -1 };
    int32 secondCount{ -1 };
    closer.close( device, &renderThread, releaseQueue, *pFirst, makeDestroyWindow( device, firstCount ) );
    releaseQueue.flushAll();
    closer.update(); // 첫 창의 부수기를 맡겼다
    closer.close( device, &renderThread, releaseQueue, *pSecond, makeDestroyWindow( device, secondCount ) );
    renderThread.stop(); // 맡긴 명령을 버린다

    closer.finish();
    SW_EXPECT_TRUE( device._listOwnedSwapChain.empty() );
    SW_EXPECT_TRUE( firstCount >= 0 );
    SW_EXPECT_EQUAL( 0, secondCount );
    SW_EXPECT_EQUAL( size_t( 0 ), closer.getClosingCount() );
    releaseQueue.flushAll(); // 늦게 불린 해제 콜백은 사라진 창을 만지지 않는다
}

SW_TEST_FILE_END()

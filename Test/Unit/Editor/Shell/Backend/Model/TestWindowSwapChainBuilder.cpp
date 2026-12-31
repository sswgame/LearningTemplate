/**
 * @file TestWindowSwapChainBuilder.cpp
 * @brief 에디터 보조 창의 스왑체인을 전용 스레드나 렌더 스레드에서 짓고 UI 스레드가 가져가는 약속(`WindowSwapChainBuilder`) 테스트입니다. 장치는 가짜다.
 */
#include "pch.h"

#include "Core/Concurrency/thread.h"

#include "Editor/Shell/Backend/Model/WindowSwapChainBuilder.h"

#include "Engine/Rendering/Renderer/RenderThread.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Renderer/RenderThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestWindowSwapChainBuilder )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 다른 스레드에서 스왑체인을 지을 수 있는 가짜 장치로 맞춥니다. */
    void enableSwapChainCreation( test::FakeRHIDevice& device )
    {
        device._bThreadSafeSwapChainCreation = SW_TRUE;
        device._bSwapChainCreatable          = SW_TRUE;
    }

    RHISwapChainDesc makeDesc( uint32 width )
    {
        RHISwapChainDesc desc{};
        desc._extent = RHILogicalExtent{ width, 100 };
        return desc;
    }
} // namespace

/**
 * @brief [WindowSwapChainBuilderTest] 스왑체인은 부른 스레드가 아닌 곳에서 지어지고, 다 지은 창만 하나씩 꺼내진다
 */
SW_TEST_CASE( WindowSwapChainBuilderTest, BuildsOnAnotherThreadAndHandsOverEachWindowOnce )
{
    test::FakeRHIDevice    device;
    WindowSwapChainBuilder builder;
    enableSwapChainCreation( device );
    builder.request( device, nullptr, 7u, makeDesc( 70 ) );
    builder.request( device, nullptr, 9u, makeDesc( 90 ) );

    uint32 takenCount{ 0 };
    while ( builder.isPending( 7u ) || builder.isPending( 9u ) )
    {
        uint32         windowID{ 0 };
        IRHISwapChain* pSwapChain{ nullptr };
        if ( builder.tryTakeBuilt( windowID, pSwapChain ) == false )
        {
            ThreadUtil::yield();
            continue;
        }
        ++takenCount;
        SW_REQUIRE_NOT_NULL( pSwapChain );
        SW_EXPECT_EQUAL( windowID * 10u, pSwapChain->getLogicalExtent()._width );
    }
    SW_EXPECT_EQUAL( 2u, takenCount );
    SW_EXPECT_EQUAL( size_t( 2 ), device._listOwnedSwapChain.size() );
    SW_EXPECT_TRUE( device._swapChainBuildThreadID != ThreadUtil::getCurrentThreadID() );
}

/**
 * @brief [WindowSwapChainBuilderTest] 짓는 중인 창을 닫으면 다 지은 것을 기다려 거둔다 — 그 창만 거두고 나머지는 그대로다. 멈춘 뒤에도 다시 지을 수 있다
 */
SW_TEST_CASE( WindowSwapChainBuilderTest, FinishWaitsForOneWindowOnly )
{
    test::FakeRHIDevice    device;
    WindowSwapChainBuilder builder;
    enableSwapChainCreation( device );
    builder.request( device, nullptr, 1u, makeDesc( 10 ) );
    builder.request( device, nullptr, 2u, makeDesc( 20 ) );

    IRHISwapChain* const pSecond = builder.finish( 2u );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_EXPECT_EQUAL( 20u, pSecond->getLogicalExtent()._width );
    SW_EXPECT_FALSE( builder.isPending( 2u ) );
    SW_EXPECT_TRUE( builder.isPending( 1u ) );
    SW_EXPECT_TRUE( builder.finish( 1u ) != nullptr );
    SW_EXPECT_TRUE( builder.finish( 1u ) == nullptr ); // 거둔 창은 다시 나오지 않는다

    builder.stop();
    builder.request( device, nullptr, 3u, makeDesc( 30 ) );
    SW_EXPECT_TRUE( builder.finish( 3u ) != nullptr );
}

/**
 * @brief [WindowSwapChainBuilderTest] 짓지 못한 창도 한 번 꺼내지고 스왑체인은 비어 있다 — 짓는 중으로 남지 않는다
 */
SW_TEST_CASE( WindowSwapChainBuilderTest, AFailedBuildIsHandedOverWithoutASwapChain )
{
    SW_EXPECT_LOG( "RHI.SwapChainCreateFailed" );
    test::FakeRHIDevice    device;
    WindowSwapChainBuilder builder;
    device._bThreadSafeSwapChainCreation = SW_TRUE;
    builder.request( device, nullptr, 5u, makeDesc( 50 ) );
    SW_EXPECT_TRUE( builder.finish( 5u ) == nullptr );
    SW_EXPECT_FALSE( builder.isPending( 5u ) );
    SW_EXPECT_TRUE( device._listOwnedSwapChain.empty() );
}

/**
 * @brief [WindowSwapChainBuilderTest] 다른 스레드에서 지을 수 없는 장치(DX11 · GL 꼴)는 렌더 스레드의 명령이 짓는다 — 요청은 기다리지 않고, 지은 것은 이미 장치의 목록에 있다
 */
SW_TEST_CASE( WindowSwapChainBuilderTest, ADeviceBoundToTheRenderThreadBuildsThere )
{
    test::FakeRHIDevice    device;
    RenderThread           renderThread;
    WindowSwapChainBuilder builder;
    device._bSwapChainCreatable = SW_TRUE;
    SW_REQUIRE_TRUE( RenderThreadTestAccess::start( renderThread, RenderThread::Bindings{ &device, nullptr, nullptr } ) );

    builder.request( device, &renderThread, 4u, makeDesc( 40 ) );
    uint32         windowID{ 0 };
    IRHISwapChain* pSwapChain{ nullptr };
    SW_EXPECT_FALSE( builder.tryTakeBuilt( windowID, pSwapChain ) ); // 패킷이 아직 없어 명령이 돌지 않았다
    renderThread.flushCommands();                                    // 다음 패킷의 머리 자리다
    SW_REQUIRE_TRUE( builder.tryTakeBuilt( windowID, pSwapChain ) );
    SW_EXPECT_EQUAL( 4u, windowID );
    SW_REQUIRE_NOT_NULL( pSwapChain );
    SW_EXPECT_EQUAL( 40u, pSwapChain->getLogicalExtent()._width );
    SW_EXPECT_EQUAL( size_t( 1 ), device._listOwnedSwapChain.size() );
    SW_EXPECT_TRUE( device._swapChainBuildThreadID != ThreadUtil::getCurrentThreadID() );

    builder.request( device, &renderThread, 5u, makeDesc( 50 ) );
    SW_EXPECT_TRUE( builder.finish( 5u ) != nullptr ); // 결정적 실행 — 맡긴 명령을 끝내고 꺼낸다
    renderThread.stop();
    builder.request( device, &renderThread, 6u, makeDesc( 60 ) ); // 붙은 렌더 스레드가 없으면 그 자리에서 만든다
    SW_EXPECT_TRUE( builder.tryTakeBuilt( windowID, pSwapChain ) );
    SW_EXPECT_TRUE( device._swapChainBuildThreadID == ThreadUtil::getCurrentThreadID() );
    SW_EXPECT_EQUAL( size_t( 3 ), device._listOwnedSwapChain.size() );
}

/**
 * @brief [WindowSwapChainBuilderTest] 렌더 스레드가 맡긴 짓기를 버리고 멈춰도 `finish` 는 돌아온다 — 이 스레드에서 한 번만 만든다
 */
SW_TEST_CASE( WindowSwapChainBuilderTest, FinishCreatesHereWhenTheRenderThreadDroppedTheCommand )
{
    test::FakeRHIDevice    device;
    RenderThread           renderThread;
    WindowSwapChainBuilder builder;
    device._bSwapChainCreatable = SW_TRUE;
    SW_REQUIRE_TRUE( RenderThreadTestAccess::start( renderThread, RenderThread::Bindings{ &device, nullptr, nullptr } ) );
    builder.request( device, &renderThread, 8u, makeDesc( 80 ) );
    renderThread.stop();
    SW_EXPECT_TRUE( builder.finish( 8u ) != nullptr );
    SW_EXPECT_EQUAL( size_t( 1 ), device._listOwnedSwapChain.size() );
}

SW_TEST_FILE_END()

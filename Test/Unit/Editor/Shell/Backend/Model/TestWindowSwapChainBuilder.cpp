/**
 * @file TestWindowSwapChainBuilder.cpp
 * @brief 에디터 보조 창의 스왑체인을 전용 스레드에서 짓고 UI 스레드가 가져가는 약속(`WindowSwapChainBuilder`) 테스트입니다. 장치는 가짜다.
 */
#include "pch.h"

#include "Core/Concurrency/thread.h"

#include "Editor/Shell/Backend/Model/WindowSwapChainBuilder.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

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
    builder.request( device, 7u, makeDesc( 70 ) );
    builder.request( device, 9u, makeDesc( 90 ) );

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
    builder.request( device, 1u, makeDesc( 10 ) );
    builder.request( device, 2u, makeDesc( 20 ) );

    IRHISwapChain* const pSecond = builder.finish( 2u );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_EXPECT_EQUAL( 20u, pSecond->getLogicalExtent()._width );
    SW_EXPECT_FALSE( builder.isPending( 2u ) );
    SW_EXPECT_TRUE( builder.isPending( 1u ) );
    SW_EXPECT_TRUE( builder.finish( 1u ) != nullptr );
    SW_EXPECT_TRUE( builder.finish( 1u ) == nullptr ); // 거둔 창은 다시 나오지 않는다

    builder.stop();
    builder.request( device, 3u, makeDesc( 30 ) );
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
    builder.request( device, 5u, makeDesc( 50 ) );
    SW_EXPECT_TRUE( builder.finish( 5u ) == nullptr );
    SW_EXPECT_FALSE( builder.isPending( 5u ) );
    SW_EXPECT_TRUE( device._listOwnedSwapChain.empty() );
}

SW_TEST_FILE_END()

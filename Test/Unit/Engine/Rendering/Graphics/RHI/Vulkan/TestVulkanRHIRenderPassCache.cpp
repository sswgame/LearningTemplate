/**
 * @file TestVulkanRHIRenderPassCache.cpp
 * @brief 합성 프레임버퍼 크기(`VulkanRHIRenderPassCache::CompositeExtent`)가 첨부 크기가 어긋난 MRT 를 거절하는지.
 * @details GPU 없이 본다. 프레임버퍼 생성은 Vulkan 시나리오가 본다.
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIRenderPassCache.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestVulkanRHIRenderPassCache )

using namespace sw;

/**
 * @brief [VulkanRHIRenderPassCacheTest] 색 첨부끼리 크기가 다르거나 깊이가 색보다 작으면 거절하고, 색보다 큰 깊이는 받는다
 * @details 변이: 마지막 색 첨부 크기로 덮으면(옛 모양) 둘째 색에서 거절하지 않아 첫 단언이 진다. 깊이를 보지 않으면 셋째 단언이 진다.
 */
SW_TEST_CASE( VulkanRHIRenderPassCacheTest, CompositeAttachmentsMustAgreeInSize )
{
    VulkanRHIRenderPassCache::CompositeExtent mismatch;
    SW_REQUIRE_TRUE( mismatch.addColor( 1280, 720 ) );
    SW_EXPECT_FALSE( mismatch.addColor( 640, 360 ) );

    VulkanRHIRenderPassCache::CompositeExtent largerDepth;
    SW_REQUIRE_TRUE( largerDepth.addColor( 640, 360 ) );
    SW_REQUIRE_TRUE( largerDepth.addColor( 640, 360 ) );
    SW_EXPECT_TRUE( largerDepth.addDepth( 1280, 720 ) );
    SW_EXPECT_EQUAL( 640u, largerDepth._width );
    SW_EXPECT_EQUAL( 360u, largerDepth._height );

    VulkanRHIRenderPassCache::CompositeExtent smallerDepth;
    SW_REQUIRE_TRUE( smallerDepth.addColor( 1280, 720 ) );
    SW_EXPECT_FALSE( smallerDepth.addDepth( 640, 720 ) );

    VulkanRHIRenderPassCache::CompositeExtent depthOnly;
    SW_REQUIRE_TRUE( depthOnly.addDepth( 512, 512 ) );
    SW_EXPECT_EQUAL( 512u, depthOnly._width );
}

SW_TEST_FILE_END()

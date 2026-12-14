/**
 * @file TestVulkanRHICommandContext.cpp
 * @brief Vulkan 간접 드로우가 고르는 길(`VulkanRHICommandContext::selectIndirectDrawPath`).
 * @details GPU 없이 본다. 실제 그리기는 Vulkan 시나리오가 본다.
 */
#include "pch.h"

#include "Engine/Graphics/RHI/Vulkan/VulkanRHICommandContext.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestVulkanRHICommandContext )

using namespace sw;

/**
 * @brief [VulkanRHICommandContextTest] 개수 버퍼를 줬고 장치가 하는데 버퍼가 부서졌으면 드로우를 버린다. 장치가 못 하면 상한만큼 그리는 계약 그대로다
 * @details 변이: 부서진 개수 버퍼를 멀티 드로우로 떨어뜨리면(옛 모양) 첫 단언이 진다. 상한만큼 GPU 가 적지 않은 뒤쪽 인자까지 그렸다.
 */
SW_TEST_CASE( VulkanRHICommandContextTest, BrokenCountBufferDropsTheIndirectDraw )
{
    using Path = VulkanRHICommandContext::IndirectDrawPath;
    SW_EXPECT_TRUE( VulkanRHICommandContext::selectIndirectDrawPath( true, true, false, 8, true ) == Path::Drop );
    SW_EXPECT_TRUE( VulkanRHICommandContext::selectIndirectDrawPath( true, true, true, 8, true ) == Path::CountBuffer );
    SW_EXPECT_TRUE( VulkanRHICommandContext::selectIndirectDrawPath( true, false, false, 8, true ) == Path::MultiDraw );
    SW_EXPECT_TRUE( VulkanRHICommandContext::selectIndirectDrawPath( false, true, false, 8, false ) == Path::EachCommand );
    SW_EXPECT_TRUE( VulkanRHICommandContext::selectIndirectDrawPath( false, false, false, 1, false ) == Path::MultiDraw );
}

SW_TEST_FILE_END()

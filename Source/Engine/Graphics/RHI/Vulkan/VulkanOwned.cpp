#include "pch.h"

#include "Engine/Graphics/RHI/Vulkan/VulkanOwned.h"

#include <vulkan/vulkan.h>

namespace sw
{
    void VulkanHandleRelease::destroy( VkDevice device, VkSemaphore handle ) const
    {
        vkDestroySemaphore( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkFence handle ) const
    {
        vkDestroyFence( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkCommandPool handle ) const
    {
        vkDestroyCommandPool( device, handle, nullptr ); // 풀에서 받은 커맨드 버퍼도 함께 놓인다
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkImageView handle ) const
    {
        vkDestroyImageView( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkFramebuffer handle ) const
    {
        vkDestroyFramebuffer( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkRenderPass handle ) const
    {
        vkDestroyRenderPass( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkDescriptorSetLayout handle ) const
    {
        vkDestroyDescriptorSetLayout( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkDescriptorPool handle ) const
    {
        vkDestroyDescriptorPool( device, handle, nullptr ); // 풀에서 받은 세트도 함께 놓인다
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkQueryPool handle ) const
    {
        vkDestroyQueryPool( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkSampler handle ) const
    {
        vkDestroySampler( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkPipeline handle ) const
    {
        vkDestroyPipeline( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkPipelineLayout handle ) const
    {
        vkDestroyPipelineLayout( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkPipelineCache handle ) const
    {
        vkDestroyPipelineCache( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkShaderModule handle ) const
    {
        vkDestroyShaderModule( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkDevice device, VkSwapchainKHR handle ) const
    {
        vkDestroySwapchainKHR( device, handle, nullptr );
    }

    void VulkanHandleRelease::destroy( VkInstance instance, VkSurfaceKHR handle ) const
    {
        vkDestroySurfaceKHR( instance, handle, nullptr );
    }
} // namespace sw

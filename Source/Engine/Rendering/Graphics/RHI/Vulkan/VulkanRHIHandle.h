/**
 * @file VulkanRHIHandle.h
 * @brief Vulkan C 핸들 타입의 전방 선언 모음입니다.
 * @details Vulkan 백엔드의 헤더는 `<vulkan/vulkan.h>` 를 포함하지 않습니다. 백엔드 헤더를 include 하는 번역 단위(테스트 ·
 *          다른 백엔드 파일)에 Vulkan SDK 헤더 전체가 딸려 들어가지 않게 하기 위해서입니다. 핸들은 모두
 *          불투명 포인터라, 이렇게 이름만 선언해 두면 헤더에서 멤버로 보관할 수 있습니다.
 * @note 실제 Vulkan 함수와 구조체가 필요한 .cpp 는 `VulkanRHIUtil.h` 를 포함합니다.
 */
#pragma once
#include <cstdint>

using VkInstance               = struct VkInstance_T*;
using VkPhysicalDevice         = struct VkPhysicalDevice_T*;
using VkDevice                 = struct VkDevice_T*;
using VkQueue                  = struct VkQueue_T*;
using VkRenderPass             = struct VkRenderPass_T*;
using VkSurfaceKHR             = struct VkSurfaceKHR_T*;
using VkSwapchainKHR           = struct VkSwapchainKHR_T*;
using VkImage                  = struct VkImage_T*;
using VkImageView              = struct VkImageView_T*;
using VkDeviceMemory           = struct VkDeviceMemory_T*;
using VkFramebuffer            = struct VkFramebuffer_T*;
using VkCommandPool            = struct VkCommandPool_T*;
using VkCommandBuffer          = struct VkCommandBuffer_T*;
using VkSemaphore              = struct VkSemaphore_T*;
using VkFence                  = struct VkFence_T*;
using VkPipelineLayout         = struct VkPipelineLayout_T*;
using VkDescriptorSetLayout    = struct VkDescriptorSetLayout_T*;
using VkDescriptorPool         = struct VkDescriptorPool_T*;
using VkDescriptorSet          = struct VkDescriptorSet_T*;
using VkBuffer                 = struct VkBuffer_T*;
using VkPipeline               = struct VkPipeline_T*;
using VkPipelineCache          = struct VkPipelineCache_T*;
using VkShaderModule           = struct VkShaderModule_T*;
using VkDebugUtilsMessengerEXT = struct VkDebugUtilsMessengerEXT_T*;
using VkSampler                = struct VkSampler_T*;
using VkQueryPool              = struct VkQueryPool_T*;
// Vulkan Memory Allocator 의 핸들 — `vk_mem_alloc.h` 의 VK_DEFINE_HANDLE 과 같은 형식이다.
using VmaAllocator  = struct VmaAllocator_T*;
using VmaAllocation = struct VmaAllocation_T*;

// 헤더가 멤버로 드는 플래그 형식 — `vulkan_core.h` 와 같은 typedef 라 둘 다 보이는 TU 에서도 겹치지 않는다.
using VkFlags              = uint32_t;
using VkPipelineStageFlags = VkFlags;

// 헤더가 참조 · 포인터로만 받는 서술(버퍼 · 이미지 생성 · 복사 구간 · 메모리 요구 · 배리어 · 큐 제출) — 정의는 `vulkan_core.h` 의 같은 이름 struct 다.
struct VkImageCreateInfo;
struct VkImageMemoryBarrier;
struct VkSubmitInfo;
struct VkBufferCreateInfo;
struct VkBufferCopy;
struct VkMemoryRequirements;
struct VkSurfaceFormatKHR;

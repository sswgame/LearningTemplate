/**
 * @file VulkanRHIHandle.h
 * @brief Vulkan C 핸들 타입의 전방 선언 모음입니다.
 * @details Vulkan 백엔드의 헤더는 `<vulkan/vulkan.h>` 를 포함하지 않습니다. 모듈을 끄고 정적으로
 *          빌드하면 `RHIBackendRegistrySubsystem.cpp`(Engine) 가 `VulkanRHIDevice.h` 를 포함하는데, 그때
 *          Vulkan SDK 헤더 전체가 Engine 번역 단위로 딸려 들어오기 때문입니다. 핸들은 모두
 *          불투명 포인터라, 이렇게 이름만 선언해 두면 헤더에서 멤버로 보관할 수 있습니다.
 * @note 실제 Vulkan 함수와 구조체가 필요한 .cpp 는 `VulkanRHIUtil.h` 를 포함합니다.
 */
#pragma once
#include <cstdint>

// 인자를 `##` 로 붙이고 선언자 이름으로도 쓴다. 괄호를 씌우면 둘 다 깨진다.
// NOLINTBEGIN(bugprone-macro-parentheses)

#define SW_VK_DEFINE_HANDLE( object ) typedef struct object##_T* object;
// NOLINTEND(bugprone-macro-parentheses)
SW_VK_DEFINE_HANDLE( VkInstance )
SW_VK_DEFINE_HANDLE( VkPhysicalDevice )
SW_VK_DEFINE_HANDLE( VkDevice )
SW_VK_DEFINE_HANDLE( VkQueue )
SW_VK_DEFINE_HANDLE( VkRenderPass )
SW_VK_DEFINE_HANDLE( VkSurfaceKHR )
SW_VK_DEFINE_HANDLE( VkSwapchainKHR )
SW_VK_DEFINE_HANDLE( VkImage )
SW_VK_DEFINE_HANDLE( VkImageView )
SW_VK_DEFINE_HANDLE( VkDeviceMemory )
SW_VK_DEFINE_HANDLE( VkFramebuffer )
SW_VK_DEFINE_HANDLE( VkCommandPool )
SW_VK_DEFINE_HANDLE( VkCommandBuffer )
SW_VK_DEFINE_HANDLE( VkSemaphore )
SW_VK_DEFINE_HANDLE( VkFence )
SW_VK_DEFINE_HANDLE( VkPipelineLayout )
SW_VK_DEFINE_HANDLE( VkDescriptorSetLayout )
SW_VK_DEFINE_HANDLE( VkDescriptorPool )
SW_VK_DEFINE_HANDLE( VkDescriptorSet )
SW_VK_DEFINE_HANDLE( VkBuffer )
SW_VK_DEFINE_HANDLE( VkPipeline )
SW_VK_DEFINE_HANDLE( VkPipelineCache )
SW_VK_DEFINE_HANDLE( VkShaderModule )
SW_VK_DEFINE_HANDLE( VkDebugUtilsMessengerEXT )
SW_VK_DEFINE_HANDLE( VkSampler )
SW_VK_DEFINE_HANDLE( VkQueryPool )
// Vulkan Memory Allocator 의 핸들 — `vk_mem_alloc.h` 의 VK_DEFINE_HANDLE 과 같은 typedef 다.
SW_VK_DEFINE_HANDLE( VmaAllocator )
SW_VK_DEFINE_HANDLE( VmaAllocation )

// 헤더가 멤버로 드는 플래그 형식 — `vulkan_core.h` 와 같은 typedef 라 둘 다 보이는 TU 에서도 겹치지 않는다.
typedef uint32_t VkFlags;
typedef VkFlags  VkPipelineStageFlags;

// 헤더가 참조로만 받는 서술(버퍼 · 이미지 생성 · 메모리 요구 · 배리어 · 큐 제출) — 정의는 `vulkan_core.h` 의 같은 이름 struct 다.
struct VkImageCreateInfo;
struct VkImageMemoryBarrier;
struct VkSubmitInfo;
struct VkBufferCreateInfo;
struct VkMemoryRequirements;
struct VkSurfaceFormatKHR;

/**
 * @file VulkanOwned.h
 * @brief Vulkan 핸들 하나를 소유하는 형식입니다. 소멸 · 이동 대입 · `reset` 이 그 종류의 `vkDestroy*` 를 한 번 부릅니다.
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIHandle.h"

#include <cstddef>
#include <utility>

namespace sw
{
    /**
     * @struct VulkanHandleRelease
     * @brief 핸들 종류마다 놓는 함수와 부모 핸들의 짝입니다. 정의는 `VulkanOwned.cpp` 한 곳입니다(이 헤더는 vulkan.h 를 들이지 않는다).
     * @details 짝은 명세의 `vkDestroy*` 서명 그대로다. 서피스 · 디버그 메신저는 부모가 인스턴스이고, 논리 장치 · 인스턴스는 부모가 없어 `nullptr_t` 를 받으며, 나머지는 논리 장치다
     *          (https://docs.vulkan.org/refpages/latest/refpages/source/vkDestroySurfaceKHR.html). 오버로드가 없는 핸들은 `VulkanOwned` 에 담기지 않는다(컴파일 오류).
     *          버퍼 · 이미지는 여기 없다. 메모리와 함께 `VulkanMemoryAllocator` 가 놓는다(메모리 없는 크기 질의 · 앨리어싱 이미지도 빈 할당으로 같은 길을 탄다).
     *          `VkImage` 오버로드를 두면 VMA 가 만든 이미지가 담겨 메모리 없이 놓일 수 있다. 커맨드 버퍼 · 디스크립터 세트는 풀이 놓는다.
     *          상태는 없다. 정의가 백엔드 바이너리에만 있어, 이 헤더를 포함하는 다른 바이너리(엔진 쪽 단위 테스트)는 이 형식으로 놓는 `VulkanOwned` 를 만들지 못한다 —
     *          백엔드 모듈은 실행 중에 읽으므로 링크할 수 없다. 다른 백엔드 형식의 비인라인 함수와 같은 제약이다.
     */
    struct VulkanHandleRelease
    {
        void destroy( VkDevice device, VkSemaphore handle ) const;
        void destroy( VkDevice device, VkFence handle ) const;
        void destroy( VkDevice device, VkCommandPool handle ) const;
        void destroy( VkDevice device, VkImageView handle ) const;
        void destroy( VkDevice device, VkFramebuffer handle ) const;
        void destroy( VkDevice device, VkRenderPass handle ) const;
        void destroy( VkDevice device, VkDescriptorSetLayout handle ) const;
        void destroy( VkDevice device, VkDescriptorPool handle ) const;
        void destroy( VkDevice device, VkQueryPool handle ) const;
        void destroy( VkDevice device, VkSampler handle ) const;
        void destroy( VkDevice device, VkPipeline handle ) const;
        void destroy( VkDevice device, VkPipelineLayout handle ) const;
        void destroy( VkDevice device, VkPipelineCache handle ) const;
        void destroy( VkDevice device, VkShaderModule handle ) const;
        void destroy( VkDevice device, VkSwapchainKHR handle ) const;
        void destroy( VkInstance instance, VkSurfaceKHR handle ) const;
        void destroy( VkInstance instance, VkDebugUtilsMessengerEXT handle ) const;
        /** @brief 논리 장치를 놓습니다. 그 장치의 자식은 모두 먼저 놓여 있어야 한다(VUID-vkDestroyDevice-device-05137). */
        void destroy( std::nullptr_t, VkDevice handle ) const;
        /** @brief 인스턴스를 놓습니다. 서피스 · 디버그 메신저 · 논리 장치가 먼저 놓여 있어야 한다(VUID-vkDestroyInstance-instance-00629). */
        void destroy( std::nullptr_t, VkInstance handle ) const;

        /**
         * @brief 소유 묶음(`VulkanOwned` 를 멤버로 둔 구조체) @p owner 을 지금 비웁니다. 지역으로 옮겨 소멸시키므로 멤버는 선언의 역순으로 놓이고 @p owner 은 빈 채 남습니다.
         * @details `owner = {}` 로 비우면 이동 대입이 선언 순서로 놓아 소멸 때와 순서가 뒤집힌다 — 순서를 하나로 두려고 비우는 길을 이것으로 모은다.
         */
        template <typename TOwner>
        static void destroyMembers( TOwner& owner )
        {
            const TOwner released{ std::move( owner ) };
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @class VulkanOwned
     * @brief 핸들 하나와 그것을 놓을 부모 핸들을 듭니다. 이동만 되고, 든 핸들은 소멸 · 이동 대입 · `reset` 가운데 먼저 오는 것이 한 번 놓습니다.
     * @details 놓는 때는 이 객체가 사라지는 때다. GPU 가 아직 쓸 수 있는 핸들은 객체째 해제 큐로 옮겨 펜스 뒤에 사라지게 한다(`VulkanRHIDevice::releaseAfterFence`).
     *          묶음(구조체)의 멤버로 두면 묶음이 사라질 때 선언의 역순으로 놓인다 — 먼저 만든 것(부모 쪽)을 위에 적는다. 지금 비울 때는 `VulkanHandleRelease::destroyMembers` 을 쓴다.
     *          부모(논리 장치 · 인스턴스)보다 먼저 사라져야 한다
     *          (VUID-vkDestroyDevice-device-05137, https://docs.vulkan.org/refpages/latest/refpages/source/vkDestroyDevice.html).
     * @tparam TRelease `destroy( TParent, THandle )` 를 가진 형식. 테스트만 바꾼다.
     */
    template <typename THandle, typename TParent = VkDevice, typename TRelease = VulkanHandleRelease>
    class VulkanOwned
    {
    public:
        VulkanOwned() noexcept
            : _parent{ nullptr }
            , _handle{ nullptr }
        {
        }
        ~VulkanOwned() { reset(); }

        VulkanOwned( const VulkanOwned& )            = delete;
        VulkanOwned& operator=( const VulkanOwned& ) = delete;

        VulkanOwned( VulkanOwned&& other ) noexcept
            : _parent{ other._parent }
            , _handle{ other._handle }
        {
            other._parent = nullptr;
            other._handle = nullptr;
        }
        VulkanOwned& operator=( VulkanOwned&& other ) noexcept
        {
            if ( this != &other )
            {
                reset();
                _parent       = other._parent;
                _handle       = other._handle;
                other._parent = nullptr;
                other._handle = nullptr;
            }
            return *this;
        }

        /**
         * @brief 들던 핸들을 놓고, 성공한 `vkCreate*` 가 준 @p handle 의 소유를 받습니다.
         * @details 생성 호출의 출력 자리를 내주지 않는다 — 실패한 호출이 남긴 출력 값은 정해져 있지 않아 그대로 들면 소멸자가 쓰레기 값을 놓는다
         *          (https://docs.vulkan.org/spec/latest/chapters/fundamentals.html#fundamentals-errorcodes). 부르는 쪽이 지역 변수로 받아 성공을 확인한 뒤 넘긴다.
         */
        void attach( TParent parent, THandle handle ) noexcept
        {
            reset();
            _parent = parent;
            _handle = handle;
        }
        /** @brief 든 핸들을 놓고 비웁니다. 빈 객체에는 아무 일도 하지 않습니다. */
        void reset() noexcept
        {
            if ( _handle != nullptr )
                TRelease{}.destroy( _parent, _handle );
            _parent = nullptr;
            _handle = nullptr;
        }

        [[nodiscard]] THandle get() const noexcept { return _handle; }
        [[nodiscard]] bool    isValid() const noexcept { return _handle != nullptr; }

    private:
        TParent _parent;
        THandle _handle;
    };
} // namespace sw

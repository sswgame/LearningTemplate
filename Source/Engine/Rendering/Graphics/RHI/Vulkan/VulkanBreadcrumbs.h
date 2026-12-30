/**
 * @file VulkanBreadcrumbs.h
 * @brief Vulkan 의 GPU 브레드크럼 — 장치를 잃은 뒤 GPU 가 마지막으로 닿은 패스를 읽습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanMemoryAllocator.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIHandle.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @enum VulkanBreadcrumbMode
     * @brief GPU 브레드크럼을 남기는 확장입니다. 장치를 만들 때 확장 목록(능력)이 한 번 정하고 그 뒤로 바뀌지 않는다.
     * @details NV 체크포인트가 있으면 그것을(단계마다 마지막 값을 드라이버가 돌려준다), 없고 `VK_AMD_buffer_marker` 가 있으면 호스트 보임 버퍼 두 칸에 표지를 쓴다
     *          (DX12 `WriteBufferImmediate` 와 같은 모양 — [0] 시작 표지 TOP_OF_PIPE, [1] 끝 표지 BOTTOM_OF_PIPE). 둘 다 없으면 None 이고 CPU 가 마지막으로 기록한 패스만 보고한다.
     *          언리얼 Vulkan RHI 도 같은 순서로 고른다(NV 체크포인트 → AMD 버퍼 마커, 기억에 의존한 비교).
     */
    ENUM()
    enum class VulkanBreadcrumbMode : uint8
    {
        None,
        NVCheckpoints,   ///< VK_NV_device_diagnostic_checkpoints
        AMDBufferMarker, ///< VK_AMD_buffer_marker — AMD · 인텔 Mesa 드라이버가 낸다
    };

    /**
     * @class VulkanBreadcrumbs
     * @brief GPU 브레드크럼입니다. 고른 확장 · 그 함수 · 표지 버퍼를 함께 들고, 패스 id 를 쓰고 장치를 잃은 뒤 읽습니다.
     * @details 함수나 표지 버퍼를 얻지 못하면 None 으로 내린다 — 쓰는 쪽은 켜졌는지만 본다. 장치 · 할당기 · 큐는 인자로 받는다.
     */
    class VulkanBreadcrumbs
    {
    public:
        static constexpr uint32 kComputeSlotBase = 2; ///< 비동기 컴퓨트 리스트의 칸 시작

        VulkanBreadcrumbs();

        VulkanBreadcrumbMode getMode() const { return _mode; }
        bool                 isEnabled() const { return _mode != VulkanBreadcrumbMode::None; }
        /** @brief 장치에 켠 확장을 적습니다(장치를 만들기 전). 함수와 버퍼는 `initialize` 가 준비한다. */
        void selectMode( VulkanBreadcrumbMode mode ) { _mode = mode; }
        /** @brief 장치를 만든 뒤 고른 확장의 함수와 표지 버퍼를 준비합니다. 하나라도 없으면 None 으로 내리고 경고를 남깁니다. */
        void initialize( VkDevice device, VulkanMemoryAllocator& allocator );
        /** @brief 표지 버퍼를 지웁니다. 여러 번 불러도 된다. */
        void destroyBuffer( VulkanMemoryAllocator& allocator );
        /** @brief 패스 표지 하나를 @p cmd 에 기록합니다. @p slotBase 는 그 리스트를 낼 큐의 칸 시작입니다(그래픽스 0 · 컴퓨트 `kComputeSlotBase`). */
        void write( VkCommandBuffer cmd, uint32 slotBase, uint32 markerID ) const;
        /** @brief GPU 가 마지막으로 닿은 표지들을 @p pOutID 에 채우고 그 수를 돌려줍니다(`IRHIDevice::readLastBreadcrumbs`). @p graphicsQueue 는 NV 체크포인트만 쓴다. */
        uint32 readLast( VkQueue graphicsQueue, uint32* pOutID, uint32 capacity ) const;

    private:
        /** @brief 표지 버퍼(uint32 `kSlotCount` 칸, 호스트 일관 메모리)를 만들고 영속 매핑합니다. 실패하면 false — 부르는 쪽이 `destroyBuffer` 로 치운다. */
        [[nodiscard]] bool createBuffer( VulkanMemoryAllocator& allocator );

    private:
        /// @brief 칸 수입니다 — 큐마다 [시작 표지 · 끝 표지] 두 칸(그래픽스 [0,1] · 비동기 컴퓨트 [2,3], DX12 는 큐마다 따로 버퍼라 2). 두 큐가 같은 칸을 쓰면 서로 기다리지 않는 쓰기다.
        static constexpr uint32 kSlotCount = 4;

        VulkanBreadcrumbMode   _mode;
        void*                  _pCmdSetCheckpoint;     ///< `vkCmdSetCheckpointNV` 입니다(확장 함수라 void* 로 쥐고 cpp 가 형식을 정한다). NVCheckpoints 일 때만 읽는다
        void*                  _pGetCheckpointData;    ///< `vkGetQueueCheckpointDataNV` 입니다. 위와 같다
        void*                  _pCmdWriteBufferMarker; ///< `vkCmdWriteBufferMarkerAMD` 입니다. AMDBufferMarker 일 때만 읽는다
        VkBuffer               _buffer;                ///< AMD 표지 버퍼 — 호스트 보임 · 일관 메모리를 영속 매핑해 소실 뒤 CPU 가 읽는다
        VulkanAllocation       _memory;
        const volatile uint32* _pMapped; ///< `_buffer` 의 매핑. GPU 가 쓰므로 volatile 로 읽는다
    };
} // namespace sw

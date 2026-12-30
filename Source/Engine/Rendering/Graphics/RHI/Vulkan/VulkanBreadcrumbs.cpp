#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanBreadcrumbs.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/Diagnostics/GPUBreadcrumbs.h"

#include <vulkan/vulkan.h>

namespace sw
{
    VulkanBreadcrumbs::VulkanBreadcrumbs()
        : _mode{ VulkanBreadcrumbMode::None }
        , _pCmdSetCheckpoint{ nullptr }
        , _pGetCheckpointData{ nullptr }
        , _pCmdWriteBufferMarker{ nullptr }
        , _buffer{ VK_NULL_HANDLE }
        , _memory{}
        , _pMapped{ nullptr }
    {
    }

    void VulkanBreadcrumbs::initialize( VkDevice device, VulkanMemoryAllocator& allocator )
    {
        switch ( _mode )
        {
            case VulkanBreadcrumbMode::None:
            {
                return;
            }
            case VulkanBreadcrumbMode::NVCheckpoints:
            {
                _pCmdSetCheckpoint  = reinterpret_cast<void*>( vkGetDeviceProcAddr( device, "vkCmdSetCheckpointNV" ) );
                _pGetCheckpointData = reinterpret_cast<void*>( vkGetDeviceProcAddr( device, "vkGetQueueCheckpointDataNV" ) );
                if ( _pCmdSetCheckpoint == nullptr || _pGetCheckpointData == nullptr )
                {
                    SW_LOG_WARNING_ID( "Vulkan.VKNVDeviceDiagnostic", "VK_NV_device_diagnostic_checkpoints is enabled but its functions did not load - GPU breadcrumbs are off" );
                    _mode = VulkanBreadcrumbMode::None;
                    return;
                }
                SW_LOG_INFO_ID( "Vulkan.VulkanGPUBreadcrumbsEnabled", "Vulkan GPU breadcrumbs enabled (VK_NV_device_diagnostic_checkpoints)" );
                return;
            }
            case VulkanBreadcrumbMode::AMDBufferMarker:
            {
                _pCmdWriteBufferMarker = reinterpret_cast<void*>( vkGetDeviceProcAddr( device, "vkCmdWriteBufferMarkerAMD" ) );
                if ( _pCmdWriteBufferMarker == nullptr || createBuffer( allocator ) == false )
                {
                    SW_LOG_WARNING_ID( "Vulkan.AMDBufferMarkerUnavailable", "VK_AMD_buffer_marker is enabled but its function or marker buffer is missing - GPU breadcrumbs are off" );
                    destroyBuffer( allocator );
                    _mode = VulkanBreadcrumbMode::None;
                    return;
                }
                SW_LOG_INFO_ID( "Vulkan.VulkanGPUBreadcrumbsAMD", "Vulkan GPU breadcrumbs enabled (VK_AMD_buffer_marker)" );
                return;
            }
        }
    }

    void VulkanBreadcrumbs::destroyBuffer( VulkanMemoryAllocator& allocator )
    {
        _pMapped = nullptr;
        allocator.destroyBuffer( _buffer, _memory );
        _buffer = VK_NULL_HANDLE;
        _memory = VulkanAllocation{};
    }

    void VulkanBreadcrumbs::write( VkCommandBuffer cmd, uint32 slotBase, uint32 markerID ) const
    {
        switch ( _mode )
        {
            case VulkanBreadcrumbMode::None:
            {
                return;
            }
            case VulkanBreadcrumbMode::NVCheckpoints:
            {
                // 체크포인트의 값은 포인터 크기 자리다 - 패스 id 를 그대로 싣는다(소실 뒤 vkGetQueueCheckpointDataNV 가 같은 값을 돌려준다).
                reinterpret_cast<PFN_vkCmdSetCheckpointNV>( _pCmdSetCheckpoint )( cmd, reinterpret_cast<const void*>( static_cast<uintptr_t>( markerID ) ) );
                return;
            }
            case VulkanBreadcrumbMode::AMDBufferMarker:
            {
                // 시작 표지는 [0] 칸에 TOP_OF_PIPE(앞 명령이 파이프라인에 들어간 뒤), 끝 표지는 [1] 칸에 BOTTOM_OF_PIPE(앞 명령이 모두 끝난 뒤) — DX12 MARKER_IN · MARKER_OUT 과 같은 뜻.
                // 렌더 패스 안팎 어디서나 기록할 수 있다(명세의 Render Pass Scope: Both).
                const bool                    bEnd  = GPUBreadcrumbs::isEndMarker( markerID );
                const VkPipelineStageFlagBits stage = bEnd ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
                reinterpret_cast<PFN_vkCmdWriteBufferMarkerAMD>( _pCmdWriteBufferMarker )( cmd, stage, _buffer,
                                                                                           ( slotBase + ( bEnd ? 1u : 0u ) ) * sizeof( uint32 ), markerID );
                return;
            }
        }
    }

    uint32 VulkanBreadcrumbs::readLast( VkQueue graphicsQueue, uint32* pOutID, uint32 capacity ) const
    {
        if ( pOutID == nullptr || capacity == 0 )
            return 0;
        if ( _mode == VulkanBreadcrumbMode::AMDBufferMarker )
        {
            // 큐마다 [시작 · 끝] — 그래픽스 다음 컴퓨트. 푸는 일은 GPUBreadcrumbs::parse.
            return _pMapped != nullptr ? GPUBreadcrumbs::appendFilledMarkers( _pMapped, kSlotCount, pOutID, 0, capacity ) : 0;
        }
        if ( _mode != VulkanBreadcrumbMode::NVCheckpoints || graphicsQueue == VK_NULL_HANDLE )
            return 0;
        uint32                               dataCount            = 0;
        const PFN_vkGetQueueCheckpointDataNV pfnGetCheckpointData = reinterpret_cast<PFN_vkGetQueueCheckpointDataNV>( _pGetCheckpointData );
        pfnGetCheckpointData( graphicsQueue, &dataCount, nullptr );
        if ( dataCount == 0 )
            return 0;
        vector<VkCheckpointDataNV> listData( dataCount );
        for ( VkCheckpointDataNV& data : listData )
        {
            data.sType = VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV;
        }
        pfnGetCheckpointData( graphicsQueue, &dataCount, listData.data() );
        // 파이프라인 단계마다 그 단계가 마지막으로 지난 체크포인트가 온다 - 같은 id 는 한 번만 싣는다.
        uint32 filled = 0;
        for ( uint32 index = 0; index < dataCount && filled < capacity; ++index )
        {
            const uint32 markerID = static_cast<uint32>( reinterpret_cast<uintptr_t>( listData[index].pCheckpointMarker ) );
            bool         bKnown   = markerID == 0;
            for ( uint32 knownIndex = 0; knownIndex < filled; ++knownIndex )
            {
                if ( pOutID[knownIndex] == markerID )
                    bKnown = true;
            }
            if ( bKnown == false )
                pOutID[filled++] = markerID;
        }
        return filled;
    }

    bool VulkanBreadcrumbs::createBuffer( VulkanMemoryAllocator& allocator )
    {
        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size        = kSlotCount * sizeof( uint32 );
        bufferInfo.usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT; // vkCmdWriteBufferMarkerAMD 의 도착지 조건
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        // 소실 뒤에도 CPU 가 매핑으로 읽어야 하므로 호스트 일관 메모리다(flush · invalidate 없이 GPU 의 마지막 쓰기가 보인다).
        if ( allocator.createBuffer( bufferInfo, VulkanBufferMemory::HostCoherent, "Breadcrumbs", _buffer, _memory ) == false )
            return false;
        // 0 은 표지가 아니다 — 아직 쓰지 않은 칸을 소실 보고에 싣지 않는다.
        uint32* const pSlot = reinterpret_cast<uint32*>( _memory._pMapped );
        for ( uint32 slot = 0; slot < kSlotCount; ++slot )
        {
            pSlot[slot] = 0;
        }
        _pMapped = pSlot;
        return true;
    }
} // namespace sw

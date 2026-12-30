#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanStagedUploads.h"

#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIBarrier.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIUtil.h"

#include <vulkan/vulkan.h>

namespace sw
{
    VulkanStagedUploads::VulkanStagedUploads( VulkanMemoryAllocator& allocator, RHIMemoryTracker& memoryTracker )
        : _allocator{ allocator }
        , _memoryTracker{ memoryTracker }
        , _mutex{}
        , _device{ VK_NULL_HANDLE }
        , _pool{}
        , _openCommandBuffer{ VK_NULL_HANDLE }
        , _openBlock{}
        , _listUsedBlock{}
        , _listFreeBlock{}
        , _blockBytes{ 0 }
        , _idleFrames{ 0 }
    {
    }

    void VulkanStagedUploads::configure( uint64 blockBytes, uint32 idleFrames )
    {
        _blockBytes = blockBytes;
        _idleFrames = idleFrames;
    }

    void VulkanStagedUploads::attachPool( VkDevice device, VkCommandPool pool )
    {
        scoped_lock<mutex> lock{ _mutex };
        _device = device;
        _pool.attach( device, pool );
    }

    bool VulkanStagedUploads::record( const void* pData, uint64 sizeBytes, VkBuffer destination, uint64 destinationOffset )
    {
        constexpr uint64        kCopyAlignment = 4;
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        if ( openBuffer() == false )
            return false;
        const uint64 alignedSize = MathUtil::align( sizeBytes, kCopyAlignment );
        Block* const pBlock      = reserveBlock( sizeBytes, alignedSize );
        if ( pBlock == nullptr )
        {
            SW_LOG_ERROR_ID( "Vulkan.UploadStagingFailed", "Failed to get %# bytes of upload staging", sizeBytes );
            return false;
        }
        const uint64 stagingOffset = pBlock->_offset;
        Memory::copy( pBlock->_memory._pMapped + stagingOffset, pData, static_cast<size_t>( sizeBytes ) );
        _allocator.flush( pBlock->_memory, stagingOffset, sizeBytes );
        pBlock->_offset += alignedSize;
        const VkBufferCopy region{ stagingOffset, destinationOffset, sizeBytes };
        recordCopyWithBarriers( _openCommandBuffer, pBlock->_buffer, destination, &region, 1 );
        return true;
    }

    VulkanStagedUploads::Batch VulkanStagedUploads::take()
    {
        Batch                   batch;
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        if ( _openCommandBuffer == VK_NULL_HANDLE )
            return batch;
        // 이 버퍼의 복사가 읽는 블록은 모두 GPU 가 끝날 때까지 산다 — 열린 블록도 함께 넘긴다(남은 자리는 버린다; 다음 버퍼는 새 블록을 연다).
        batch._listBlock.swap( _listUsedBlock );
        if ( _openBlock._buffer != VK_NULL_HANDLE )
            batch._listBlock.push_back( _openBlock );
        _openBlock             = Block{};
        VkCommandBuffer buffer = _openCommandBuffer;
        _openCommandBuffer     = VK_NULL_HANDLE;
        if ( VulkanRHIUtil::isVkSuccess( vkEndCommandBuffer( buffer ), "vkEndCommandBuffer (upload)" ) == false )
        {
            vkFreeCommandBuffers( _device, _pool.get(), 1, &buffer );
            return batch; // 낸 적 없다 — 부르는 쪽의 retire 가 블록을 바로 돌려받는다
        }
        batch._buffer = buffer;
        return batch;
    }

    void VulkanStagedUploads::retire( const Batch& batch, uint64 recordingSerial )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( batch._buffer != VK_NULL_HANDLE && _pool.isValid() )
            vkFreeCommandBuffers( _device, _pool.get(), 1, &batch._buffer );
        for ( Block block : batch._listBlock )
        {
            if ( block._bDedicated != SW_FALSE )
            {
                destroyBlock( block ); // GPU 가 끝났다 — 해제 큐를 다시 거치지 않고 바로 놓는다
                continue;
            }
            block._offset        = 0;
            block._retiredSerial = recordingSerial;
            _listFreeBlock.push_back( block );
        }
    }

    void VulkanStagedUploads::trimIdleBlocks( uint64 recordingSerial )
    {
        scoped_lock<mutex> lock{ _mutex };
        // 재사용은 뒤에서 꺼내므로 앞쪽이 가장 오래 쉰 블록이다. 하나는 남겨 다음 업로드가 새로 만들지 않게 한다.
        size_t trimCount = 0;
        while ( _listFreeBlock.size() - trimCount > 1 && recordingSerial - _listFreeBlock[trimCount]._retiredSerial > _idleFrames )
        {
            destroyBlock( _listFreeBlock[trimCount] );
            ++trimCount;
        }
        if ( trimCount > 0 )
            _listFreeBlock.erase( _listFreeBlock.begin(), _listFreeBlock.begin() + static_cast<std::ptrdiff_t>( trimCount ) );
    }

    void VulkanStagedUploads::shutdown()
    {
        scoped_lock<mutex> lock{ _mutex };
        // 풀을 놓으면 그 커맨드버퍼도 놓인다. GPU 는 쉬고 있으므로 열린 · 쓴 · 자유 블록 모두 지금 놓는다.
        // 풀은 여기서 먼저 놓는다 — 이 뒤에 도는 `retire` 가 빈 풀을 보고 커맨드버퍼를 다시 놓지 않는다.
        _pool.reset();
        _openCommandBuffer = VK_NULL_HANDLE;
        destroyBlock( _openBlock );
        _openBlock = Block{};
        for ( const Block& block : _listUsedBlock )
        {
            destroyBlock( block );
        }
        for ( const Block& block : _listFreeBlock )
        {
            destroyBlock( block );
        }
        _listUsedBlock.clear();
        _listFreeBlock.clear();
    }

    void VulkanStagedUploads::recordCopyWithBarriers( VkCommandBuffer cmd, VkBuffer source, VkBuffer target, const VkBufferCopy* pRegion, uint32 count )
    {
        // 앞 프레임의 읽기가 끝난 뒤 쓰고, 쓴 뒤에 읽는다. 상태를 추적하지 않는 복사라 앞 · 뒤 쓰임은 버퍼가 놓일 수 있는 모든 상태의 합이다(정점 입력 · 셰이더 · 간접 인자 · 풀 복사의 원본).
        constexpr VulkanRHIBarrier::Use        kAnyUse     = VulkanRHIBarrier::makeAnyBufferUse();
        constexpr VulkanRHIBarrier::Transition kBeforeCopy = VulkanRHIBarrier::Transition::make( kAnyUse, VulkanRHIBarrier::kArrBufferUse[RHIBufferState::CopyDestination] );
        constexpr VulkanRHIBarrier::Transition kAfterCopy  = VulkanRHIBarrier::Transition::make( VulkanRHIBarrier::kArrBufferUse[RHIBufferState::CopyDestination], kAnyUse );
        const VkBufferMemoryBarrier            beforeCopy  = VulkanRHIBarrier::makeBufferBarrier( target, kBeforeCopy );
        vkCmdPipelineBarrier( cmd, kBeforeCopy._sourceStages, kBeforeCopy._destinationStages, 0, 0, nullptr, 1, &beforeCopy, 0, nullptr );
        vkCmdCopyBuffer( cmd, source, target, count, pRegion );
        const VkBufferMemoryBarrier afterCopy = VulkanRHIBarrier::makeBufferBarrier( target, kAfterCopy );
        vkCmdPipelineBarrier( cmd, kAfterCopy._sourceStages, kAfterCopy._destinationStages, 0, 0, nullptr, 1, &afterCopy, 0, nullptr );
    }

    bool VulkanStagedUploads::openBuffer()
    {
        if ( _pool.isValid() == false )
            return false; // 종료가 풀을 놓았다
        if ( _openCommandBuffer != VK_NULL_HANDLE )
            return true;
        const VkCommandBufferAllocateInfo allocInfo = VulkanRHIUtil::makePrimaryCommandBufferAllocateInfo( _pool.get() );
        if ( VulkanRHIUtil::isVkSuccess( vkAllocateCommandBuffers( _device, &allocInfo, &_openCommandBuffer ), "vkAllocateCommandBuffers (upload)" ) == false )
        {
            _openCommandBuffer = VK_NULL_HANDLE;
            return false;
        }
        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if ( VulkanRHIUtil::isVkSuccess( vkBeginCommandBuffer( _openCommandBuffer, &beginInfo ), "vkBeginCommandBuffer (upload)" ) )
            return true;
        vkFreeCommandBuffers( _device, _pool.get(), 1, &_openCommandBuffer );
        _openCommandBuffer = VK_NULL_HANDLE;
        return false;
    }

    VulkanStagedUploads::Block* VulkanStagedUploads::reserveBlock( uint64 sizeBytes, uint64 alignedSize )
    {
        if ( alignedSize > _blockBytes )
        {
            // 만들지 못한 블록은 다 쓴 목록에 넣지 않는다(그 목록은 제출 뒤 반납할 실제 버퍼만 든다).
            const Block dedicatedBlock = createBlock( sizeBytes, true );
            if ( dedicatedBlock._buffer == VK_NULL_HANDLE )
                return nullptr;
            _listUsedBlock.push_back( dedicatedBlock );
            return &_listUsedBlock.back();
        }
        // 열린 블록에 자리가 없으면 다 쓴 블록으로 넘기고 새(또는 돌려받은) 블록을 연다.
        if ( _openBlock._buffer != VK_NULL_HANDLE && _openBlock._offset + alignedSize > _openBlock._capacity )
        {
            _listUsedBlock.push_back( _openBlock );
            _openBlock = Block{};
        }
        if ( _openBlock._buffer == VK_NULL_HANDLE && _listFreeBlock.empty() == false )
        {
            _openBlock = _listFreeBlock.back();
            _listFreeBlock.pop_back();
        }
        if ( _openBlock._buffer == VK_NULL_HANDLE )
            _openBlock = createBlock( _blockBytes, false );
        return _openBlock._buffer != VK_NULL_HANDLE ? &_openBlock : nullptr;
    }

    VulkanStagedUploads::Block VulkanStagedUploads::createBlock( uint64 capacity, bool bDedicated )
    {
        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size        = capacity;
        bufferInfo.usage       = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE; // 그래픽스 큐만 읽는다
        Block block{};
        if ( _allocator.createBuffer( bufferInfo, VulkanBufferMemory::HostWrite, "UploadStagingBlock", block._buffer, block._memory ) == false )
            return Block{};
        block._capacity   = capacity;
        block._bDedicated = bDedicated ? SW_TRUE : SW_FALSE;
        _memoryTracker.recordAllocation( RHIMemoryKey::makeDeviceObject( block._memory._allocation ), RHIMemoryType::Staging, block._memory._sizeBytes );
        return block;
    }

    void VulkanStagedUploads::destroyBlock( const Block& block )
    {
        if ( block._buffer == VK_NULL_HANDLE )
            return;
        _memoryTracker.recordFree( RHIMemoryKey::makeDeviceObject( block._memory._allocation ) ); // 할당을 놓으면 같은 주소가 다시 나갈 수 있다 — 추적기에서 먼저 내린다
        _allocator.destroyBuffer( block._buffer, block._memory );
    }
} // namespace sw

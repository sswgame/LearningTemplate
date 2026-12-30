/**
 * @file VulkanStagedUploads.h
 * @brief 다른 스레드 · 프레임 밖 업로드를 담는 커맨드버퍼와 스테이징 블록입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanMemoryAllocator.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanOwned.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIHandle.h"

namespace sw
{
    class RHIMemoryTracker;

    /**
     * @class VulkanStagedUploads
     * @brief 다른 스레드 · 프레임 밖 업로드를 담는 커맨드버퍼 하나와 그 스테이징 블록입니다. 아무 스레드나 `record` 하고, 그래픽스 큐에 내는 쪽이 `take` 로 가져갑니다.
     * @details 가져간 버퍼는 같은 제출 배열 맨 앞에 둔다 — 같은 제출의 어느 세그먼트보다 먼저 실행된다. 낸 뒤 GPU 가 끝나면 `retire` 로 돌려준다.
     *          제출 · 프레임 시리얼은 모른다 — 시리얼은 인자로 받는다.
     */
    class VulkanStagedUploads
    {
    public:
        /** @brief 스테이징 블록입니다 — 호스트 보임 버퍼 하나를 매핑해 두고 앞에서부터 나눠 쓴다(전용이면 그 업로드 하나 몫). */
        struct Block
        {
            VkBuffer         _buffer{ nullptr };
            VulkanAllocation _memory{};
            uint64           _capacity{ 0 };
            uint64           _offset{ 0 };
            uint64           _retiredSerial{ 0 }; ///< 자유 목록에 돌아온 때의 프레임 기록 시리얼(놓을 때를 잰다)
            uint8            _bDedicated{ SW_FALSE };
        };
        /** @brief 닫은 업로드 커맨드버퍼 하나와 그 복사가 읽는 블록들입니다 — 제출한 뒤 GPU 가 끝나면 함께 돌려받는다. */
        struct Batch
        {
            VkCommandBuffer _buffer{ nullptr }; ///< 낼 것이 없으면 비어 있다
            vector<Block>   _listBlock;

            bool isEmpty() const { return _buffer == nullptr && _listBlock.empty(); }
        };

        VulkanStagedUploads( VulkanMemoryAllocator& allocator, RHIMemoryTracker& memoryTracker );

        /** @brief 블록 크기와 자유 블록을 놓기까지의 프레임 수를 정합니다(`RHIDeviceDesc` 의 값 — 둘 다 0 이 아니다). */
        void configure( uint64 blockBytes, uint32 idleFrames );
        /** @brief 업로드 커맨드버퍼의 풀을 받습니다. */
        void attachPool( VkDevice device, VkCommandPool pool );
        /**
         * @brief @p pData 를 스테이징에 쓰고 @p destination 의 @p destinationOffset 으로의 복사를 기록합니다. 도착 구간은 부르는 쪽이 검사했다.
         * @details 다음 그래픽스 제출(프레임 세그먼트 · 프레임 끝 · 즉시 제출 · 장치 대기)이 이 버퍼를 맨 앞에 둔다. 블록보다 크면 그 업로드만 전용 스테이징을 쓴다.
         */
        [[nodiscard]] bool record( const void* pData, uint64 sizeBytes, VkBuffer destination, uint64 destinationOffset );
        /** @brief 열린 커맨드버퍼를 닫아 그 스테이징 블록과 함께 넘깁니다. 받은 쪽은 GPU 가 끝난 뒤 반드시 `retire` 로 돌려준다. */
        [[nodiscard]] Batch take();
        /** @brief 다 쓴 커맨드버퍼와 블록을 지금 돌려받습니다 — GPU 가 끝났다고 아는 쪽만 부른다. */
        void retire( const Batch& batch, uint64 recordingSerial );
        /** @brief 정한 프레임 수 넘게 쓰지 않은 자유 블록을 놓습니다(하나는 남긴다). 렌더 스레드의 프레임 시작이 부른다. */
        void trimIdleBlocks( uint64 recordingSerial );
        /** @brief 커맨드버퍼 · 풀 · 모든 블록을 놓습니다 — 종료가 해제 큐를 비운 뒤 부른다. */
        void shutdown();

        /** @brief 구간 @p count 개의 `vkCmdCopyBuffer` 를 앞뒤 배리어(버퍼가 놓일 수 있는 모든 쓰임 ↔ 전송 쓰기)로 감싸 @p cmd 에 기록합니다. 상태 추적을 건드리지 않는 복사의 한 곳입니다. */
        static void recordCopyWithBarriers( VkCommandBuffer cmd, VkBuffer source, VkBuffer target, const VkBufferCopy* pRegion, uint32 count );

    private:
        /** @brief 커맨드버퍼가 닫혀 있으면 새로 엽니다. */
        [[nodiscard]] bool openBuffer() SW_REQUIRES_LOCK( _mutex );
        /** @brief @p alignedSize 가 들어갈 블록을 고릅니다(열린 블록 → 돌려받은 블록 → 새 블록, 블록보다 크면 @p sizeBytes 전용). 만들지 못하면 nullptr 입니다. */
        Block* reserveBlock( uint64 sizeBytes, uint64 alignedSize ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 블록 하나를 만들어 매핑합니다(@p bDedicated 면 그 크기 그대로). 실패하면 빈 블록입니다. */
        Block createBlock( uint64 capacity, bool bDedicated );
        /** @brief GPU 가 다 쓴 블록을 지금 놓습니다. 빈 블록이면 아무것도 하지 않습니다. */
        void destroyBlock( const Block& block );

    private:
        VulkanMemoryAllocator&             _allocator;
        RHIMemoryTracker&                  _memoryTracker;
        mutex                              _mutex;
        VkDevice _device                   SW_GUARDED_BY( _mutex );
        VulkanOwned<VkCommandPool> _pool   SW_GUARDED_BY( _mutex );
        VkCommandBuffer _openCommandBuffer SW_GUARDED_BY( _mutex );
        Block _openBlock                   SW_GUARDED_BY( _mutex );
        vector<Block> _listUsedBlock       SW_GUARDED_BY( _mutex ); ///< 열린 커맨드버퍼가 다 쓴 블록 · 전용 블록(제출과 함께 넘긴다)
        vector<Block> _listFreeBlock       SW_GUARDED_BY( _mutex ); ///< 펜스가 지나 돌려받은 블록
        uint64                             _blockBytes;             ///< 블록 크기(`RHIDeviceDesc::_uploadStagingBytes`)
        uint32                             _idleFrames;             ///< 자유 블록을 놓기까지의 프레임 수(`RHIDeviceDesc::_uploadStagingIdleFrames`)
    };
} // namespace sw

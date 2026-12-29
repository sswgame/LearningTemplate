/**
 * @file VulkanRHIDevice.h
 * @brief Vulkan 1.2 RHI 백엔드 디바이스입니다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessState.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIConstantBufferMirror.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIDescriptorRingMirror.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIFrameFenceRing.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHILiveCommandListTracker.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIPipelineCacheFile.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHISwapChainManager.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHITimestampRing.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHITrackedState.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHITransientHeapTable.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRecordingBindings.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHITimestampFrame.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/RHISwapChainDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIStagingRing.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanOwned.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIRenderPassCache.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHISwapChain.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/System/Config/RHIBackend.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct RHIBufferSlice;
    struct RHIDeviceDesc;
    struct RHIMemoryBudget;
    struct RHIMemoryHeapStats;
    struct RHIPipelineStateDesc;
    struct RHIReleasedResource;
    struct RHITextureDesc;

    class VulkanRHICommandContext;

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
        void initialize( VkDevice device, VulkanRHIDevice::MemoryAllocator& allocator );
        /** @brief 표지 버퍼를 지웁니다. 여러 번 불러도 된다. */
        void destroyBuffer( VulkanRHIDevice::MemoryAllocator& allocator );
        /** @brief 패스 표지 하나를 @p cmd 에 기록합니다. @p slotBase 는 그 리스트를 낼 큐의 칸 시작입니다(그래픽스 0 · 컴퓨트 `kComputeSlotBase`). */
        void write( VkCommandBuffer cmd, uint32 slotBase, uint32 markerID ) const;
        /** @brief GPU 가 마지막으로 닿은 표지들을 @p pOutID 에 채우고 그 수를 돌려줍니다(`IRHIDevice::readLastBreadcrumbs`). @p graphicsQueue 는 NV 체크포인트만 쓴다. */
        uint32 readLast( VkQueue graphicsQueue, uint32* pOutID, uint32 capacity ) const;

    private:
        /** @brief 표지 버퍼(uint32 `kSlotCount` 칸, 호스트 일관 메모리)를 만들고 영속 매핑합니다. 실패하면 false — 부르는 쪽이 `destroyBuffer` 로 치운다. */
        [[nodiscard]] bool createBuffer( VulkanRHIDevice::MemoryAllocator& allocator );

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

        VulkanStagedUploads( VulkanRHIDevice::MemoryAllocator& allocator, RHIMemoryTracker& memoryTracker );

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
        VulkanRHIDevice::MemoryAllocator&  _allocator;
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

    /**
     * @class VulkanFrameSubmitQueue
     * @brief 한 프레임이 그래픽스 큐에 낼 것을 모읍니다 — 낼 버퍼의 차례, 기다리고 신호할 세마포어, 프레임 스트림의 추가 세그먼트, 비동기 컴퓨트 신호.
     * @details 이진 세마포어는 신호 한 번에 대기 한 번이다. 그 규칙(획득한 이미지는 첫 제출이, 컴퓨트 신호는 조인이나 프레임 끝이 한 번 기다린다)을 여기서 지킨다.
     *          큐 제출 · 잠금 · 장치 소실은 모른다. 렌더 스레드만 쓴다.
     */
    class VulkanFrameSubmitQueue
    {
    public:
        VulkanFrameSubmitQueue();

        /** @brief 새 프레임을 시작합니다. 이 프레임 슬롯의 펜스를 기다린 뒤에 부른다 — 슬롯의 세그먼트와 세마포어를 처음부터 다시 쓴다. */
        void beginFrame();
        /** @brief 이번에 낼 버퍼를 더합니다. 더한 차례가 곧 실행 차례입니다. */
        void addBuffer( VkCommandBuffer buffer ) { _listBuffer.push_back( buffer ); }
        /** @brief 이번에 낼 버퍼들의 맨 앞에 둡니다(다른 스레드 업로드). */
        void addFirstBuffer( VkCommandBuffer buffer ) { _listBuffer.insert( _listBuffer.begin(), buffer ); }
        /** @brief 새로 획득한 스왑체인 이미지의 세마포어입니다. 다음 제출이 색 출력 단계에서 기다린다. */
        void addAcquireWait( VkSemaphore semaphore ) { _listAcquireWait.push_back( semaphore ); }
        /** @brief 비동기 컴퓨트가 신호한 세마포어를 다음 제출이 기다리게 합니다. */
        void addComputeWait( VkSemaphore semaphore ) { _listComputeWait.push_back( semaphore ); }
        /** @brief 다음 제출이 신호할 세마포어입니다. */
        void addSignal( VkSemaphore semaphore ) { _listSignal.push_back( semaphore ); }
        /** @brief 지금까지 모은 것으로 @p outInfo 를 채웁니다. 배열은 이 객체의 것이라 `clearSubmitted` 까지 산다. */
        void fillSubmitInfo( VkSubmitInfo& outInfo );
        /** @brief 낸 버퍼와 기다림 · 신호를 비웁니다(제출 뒤). */
        void clearSubmitted();

        /** @brief 이번 프레임 슬롯의 이진 세마포어를 하나 빌립니다(슬롯의 펜스가 지나면 다시 쓴다). 만들지 못하면 멈춘다. */
        VkSemaphore allocateAsyncSemaphore( VkDevice device, uint32 frameSlot );
        /** @brief 비동기 컴퓨트 제출이 @p semaphore 를 신호했다고 적고 그 번호(순번 + 1)를 돌려줍니다. */
        uint64 addAsyncSignal( VkSemaphore semaphore );
        /** @brief 번호 @p point 의 신호를 기다리겠다고 가져갑니다. 모르는 번호이거나 이미 기다렸으면 null 입니다. */
        VkSemaphore takeAsyncSignal( uint64 point );
        /** @brief 아직 아무도 기다리지 않은 컴퓨트 신호를 모두 다음 제출이 기다리게 합니다(프레임 끝 — 프레임 펜스 하나가 두 큐의 끝을 덮는다). */
        void waitForRemainingAsync();

        /** @brief 프레임 스트림의 다음 세그먼트 버퍼를 얻어(모자라면 @p pool 에서 만들어) 기록을 시작합니다. */
        VkCommandBuffer beginNextSegment( VkDevice device, VkCommandPool pool, uint32 frameSlot );

    private:
        vector<VkCommandBuffer>          _listBuffer;                                                 ///< 이번에 낼 버퍼들
        vector<VkCommandBuffer>          _arrSegment[constant::render::kMaxFrameCountInFlight];       ///< 리스트 제출 지점마다 잘라 쓰는 추가 세그먼트(프레임 슬롯마다 다시 쓴다)
        vector<VkSemaphore>              _listAcquireWait;                                            ///< 이미지마다 한 번뿐이다. 이 프레임의 첫 제출(즉시 모드 비우기 · 프레임 끝)이 모두 기다린다
        vector<VkSemaphore>              _listComputeWait;                                            ///< 조인이 남긴 컴퓨트 신호
        vector<VkSemaphore>              _listWait;                                                   ///< `fillSubmitInfo` 가 모으는 대기 — 제출마다 할당하지 않게 다시 쓴다
        vector<VkPipelineStageFlags>     _listWaitStage;                                              ///< `_listWait` 마다의 단계
        vector<VkSemaphore>              _listSignal;                                                 ///< 이번 제출이 신호할 것
        vector<VkSemaphore>              _listAsyncSignal;                                            ///< 이번 프레임에 비동기 컴퓨트 제출이 신호한 세마포어(번호 = 순번 + 1 이 `RHIQueueSyncPoint`)
        vector<uint8>                    _listAsyncSignalWaited;                                      ///< `_listAsyncSignal` 마다 그래픽스가 이미 기다렸는지
        vector<VulkanOwned<VkSemaphore>> _arrSemaphorePool[constant::render::kMaxFrameCountInFlight]; ///< 프레임 슬롯마다의 이진 세마포어. 종료가 논리 장치보다 먼저 놓는다
        uint32                           _semaphoreCursor;                                            ///< `_arrSemaphorePool` 에서 다음에 빌릴 칸
        uint32                           _segmentCursor;                                              ///< `_arrSegment` 에서 다음에 쓸 칸
    };

    /** @brief Vulkan 버퍼의 메모리 자리입니다. 기본값이 없다 — 만드는 쪽이 CPU 가 무엇을 하는지로 고른다. */
    ENUM()
    enum class VulkanBufferMemory : uint8
    {
        HostWrite,    ///< CPU 가 매핑해 순서대로 쓴다(상수 링 · 업로드 스테이징). 쓴 뒤 `VulkanRHIDevice::MemoryAllocator::flush`
        HostRead,     ///< GPU 가 쓰고 CPU 가 매핑해 읽는다(되읽기). 읽기 전 `VulkanRHIDevice::MemoryAllocator::invalidate`
        HostCoherent, ///< `HostRead` 이되 일관 메모리여야 한다 — 장치를 잃은 뒤에도 매핑만으로 읽는 브레드크럼
        DeviceLocal,  ///< GPU 가 그리며 읽는다(정점 · 인덱스 · 구조 버퍼). 내용은 스테이징 복사로 들어온다
    };

    /**
     * @struct VulkanAllocation
     * @brief VMA 할당 하나입니다. 버퍼 · 이미지를 만든 것과 함께 놓는다(`VulkanRHIDevice::MemoryAllocator::destroyBuffer` · `destroyImage`).
     */
    struct VulkanAllocation
    {
        VmaAllocation _allocation{ nullptr };
        uint8*        _pMapped{ nullptr }; ///< 호스트가 보는 자리면 할당의 시작(할당이 사는 동안 매핑해 둔다), 아니면 nullptr
        uint64        _sizeBytes{ 0 };     ///< 할당 크기(드라이버 요구 크기 이상 — 메모리 추적기가 세는 값)

        bool isValid() const { return _allocation != nullptr; }
    };

    /**
     * @class VulkanRHIDevice
     * @brief Vulkan 1.2 그래픽스와 컴퓨트 디바이스 구현입니다(Descriptor Indexing, bindless).
     */
    class VulkanRHIDevice : public IRHIDevice
    {
        friend class VulkanRHICommandContext;

    public:
        /**
         * @class MemoryAllocator
         * @brief 장치의 VMA 할당기입니다. 블록 나누기 · 전용 할당 · 버퍼와 이미지의 간격(`bufferImageGranularity`) · 예산 · 매핑은 VMA 가 정한다.
         * @details Godot 처럼 VMA 를 그대로 쓴다 — 언리얼 `FVulkanMemoryManager` 는 자체 구현이지만 하는 일(블록 · 전용 · 예산 · 앨리어싱)이 같고, 자체 구현의 까닭(콘솔 · 잔류 제어를 한 코드로)이
         *          이 엔진에는 없다. `vk_mem_alloc.h` 는 이 클래스의 cpp 하나만 본다. VMA 가 스스로 동기화하므로 여러 스레드가 부른다.
         * @note https://gpuopen-librariesandsdks.github.io/MemoryAllocator/html/usage_patterns.html
         */
        class MemoryAllocator final
        {
        public:
            MemoryAllocator()                                    = default;
            MemoryAllocator( const MemoryAllocator& )            = delete;
            MemoryAllocator& operator=( const MemoryAllocator& ) = delete;

            /** @brief 논리 장치 위에 할당기를 만듭니다. @p bMemoryBudget 은 장치에 `VK_EXT_memory_budget` 을 켰는가다. */
            [[nodiscard]] bool initialize( VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device, bool bMemoryBudget );
            /** @brief 할당기를 부숩니다(장치 종료 — 자원 · 해제 큐가 모두 놓은 뒤). 남은 할당은 이름과 함께 오류로 남긴다. */
            void shutdown();
            /** @brief 프레임 시작을 알립니다 — VMA 가 예산을 다시 읽는다. */
            void onFrameBegin( uint64 frameSerial );

            /** @brief 버퍼를 만들어 @p placement 의 메모리에 묶습니다. 호스트 자리면 매핑까지 되어 있다. 실패하면 오류를 남기고 두 출력은 비어 있다. */
            [[nodiscard]] bool createBuffer( const VkBufferCreateInfo& info, VulkanBufferMemory placement, const utf8* pName, VkBuffer& outBuffer, VulkanAllocation& outAllocation );
            /** @brief 이미지를 만들어 기기 로컬 메모리에 묶습니다. 전용 할당은 드라이버의 선호(`VkMemoryDedicatedRequirements`)를 VMA 가 따른다. */
            [[nodiscard]] bool createImage( const VkImageCreateInfo& info, const utf8* pName, VkImage& outImage, VulkanAllocation& outAllocation );
            /** @brief 버퍼와 그 할당을 놓습니다(GPU 가 다 쓴 뒤). 빈 것은 아무것도 하지 않는다. */
            void destroyBuffer( VkBuffer buffer, const VulkanAllocation& allocation );
            /**
             * @brief 이미지와 그 할당을 놓습니다(GPU 가 다 쓴 뒤). 앨리어싱 이미지는 빈 할당을 넘긴다.
             * @details 이미지를 놓는 길은 이것 하나다. 빈 할당이면 `vmaDestroyImage` 가 이미지만 놓는다(vk_mem_alloc.h `vmaDestroyImage` — 핸들마다 null 을 건너뛴다).
             *          VMA 는 할당 콜백 없이 만들고 앨리어싱 · 질의 이미지도 콜백 없이 만든다. VMA 에 콜백을 주게 되면 그 이미지들도 같은 콜백으로 만들어야 한다(VUID-vkDestroyImage-image-01000).
             */
            void destroyImage( VkImage image, const VulkanAllocation& allocation );
            /**
             * @brief @p info 로 만들 이미지의 메모리 요구를 묻습니다(임시 이미지를 만들고 놓는다). 만들지 못하면 @p pWhere 와 함께 오류를 남기고 비어 있다.
             * @details 메모리를 묶지 않은 이미지라 `destroyImage` 에 빈 할당으로 놓는다 — 장치 쪽이 손으로 `vkDestroyImage` 를 부르지 않게 이 자리에 둔다.
             */
            [[nodiscard]] optional<VkMemoryRequirements> queryImageRequirements( const VkImageCreateInfo& info, const utf8* pWhere ) const;

            /** @brief 이미지를 겹쳐 놓을 기기 로컬 메모리를 전용 블록으로 받습니다(트랜지언트 힙). */
            [[nodiscard]] bool allocateHeap( const VkMemoryRequirements& requirements, const utf8* pName, VulkanAllocation& outAllocation );
            /** @brief `allocateHeap` 이 준 메모리를 놓습니다. 빈 할당은 아무것도 하지 않는다. */
            void freeHeap( const VulkanAllocation& allocation );
            /**
             * @brief @p heap 의 @p offsetBytes 에 이미지를 놓습니다. 종류 · 정렬 · 크기가 힙에 맞지 않으면 오류를 남기고 false 입니다.
             * @param outBytes 이미지의 요구 크기입니다.
             */
            [[nodiscard]] bool createAliasingImage( const VulkanAllocation& heap, uint64 offsetBytes, const VkImageCreateInfo& info, VkImage& outImage, uint64& outBytes );

            /** @brief 할당의 진단 이름을 바꿉니다(종료 때 남은 할당의 보고 · VMA 통계가 이 이름을 보인다). */
            void setName( const VulkanAllocation& allocation, const utf8* pName );
            /** @brief CPU 가 쓴 구간을 GPU 에 보이게 합니다(일관 메모리면 VMA 가 아무것도 하지 않는다). 오프셋은 할당의 시작에서 센다. */
            void flush( const VulkanAllocation& allocation, uint64 offsetBytes, uint64 sizeBytes );
            /** @brief GPU 가 쓴 구간을 CPU 가 읽을 수 있게 합니다(일관 메모리면 VMA 가 아무것도 하지 않는다). 오프셋은 할당의 시작에서 센다. */
            void invalidate( const VulkanAllocation& allocation, uint64 offsetBytes, uint64 sizeBytes );

            /**
             * @brief @p allocation 의 자리와 겹치는 산 할당, 그 자리를 앞서 썼던 할당(이름 · 크기 · 만든 프레임 · 놓은 프레임)을 로그로 남깁니다(개발 진단 — 버퍼 내용이 깨졌을 때).
             * @details 깨진 바이트가 앞 주인의 모양이면 놓은 뒤의 GPU 쓰기이고, 산 할당이 겹치면 같은 메모리가 두 번 나간 것이다. 배포본은 아무것도 하지 않는다.
             */
            void reportPlacement( const VulkanAllocation& allocation ) const
            {
                if ( _allocator != nullptr )
                    _placementLog.report( _allocator, allocation );
            }
            /** @brief 이 프로세스의 힙별 사용량과 예산입니다(사용량은 모든 힙, 예산 · 남은 양은 기기 로컬 힙). `VK_EXT_memory_budget` 이 없으면 false 입니다(VMA 의 어림값을 드라이버 값으로 내지 않는다). */
            [[nodiscard]] bool queryBudget( RHIMemoryBudget& outBudget ) const;
            /** @brief 메모리 힙마다의 통계입니다(`vmaCalculateStatistics` 의 memoryHeap · `vmaGetHeapBudgets`). 할당기가 없으면 비어 있다. 느린 질의라 디버그 화면만 부른다. */
            [[nodiscard]] optional<vector<RHIMemoryHeapStats>> queryHeaps() const;
            /** @brief 살아 있는 `VkDeviceMemory` 수입니다(블록 + 전용 할당 — 장치 한도 `maxMemoryAllocationCount` 의 분자이고 한도는 VMA 가 지킨다). */
            uint32 computeBlockCount() const;

        private:
            /**
             * @class PlacementLog
             * @brief 할당마다 차지한 메모리 구간의 기록입니다(개발 진단 — 같은 메모리가 두 번 나가거나 놓은 뒤에 쓰인 자리를 찾는다). 할당기가 하나 든다.
             * @details 구현은 `VulkanMemoryAllocator.cpp` 의 `#if !defined( SW_SHIPPING )` 구역이라 배포 구성은 짓지 않는다. 입구는 인라인 함수라 배포 구성에서는 빈 함수다.
             *          버린 `if constexpr` 갈래가 쓰는 함수는 정의가 없어도 된다(C++17 [basic.def.odr]). 할당마다 부르는 백엔드 내부라 창구 너머 개발 타깃으로 떼지 않는다(언리얼 VulkanRHI 와 같다).
             */
            class PlacementLog final
            {
            public:
                /** @brief 기록하는 구성인가. */
                static constexpr bool kEnabled = build::kShipping == false;

                /** @brief 지금 프레임 번호를 적습니다(만든 · 놓은 프레임에 싣는다). */
                void onFrameBegin( uint64 frameSerial )
                {
                    if constexpr ( kEnabled )
                        onFrameBeginInternal( frameSerial );
                }
                /** @brief 새 할당의 구간을 적고, 산 할당과 겹치면 오류를 남깁니다. */
                void recordPlacement( VmaAllocator allocator, const VulkanAllocation& allocation, const utf8* pName )
                {
                    if constexpr ( kEnabled )
                        recordPlacementInternal( allocator, allocation, pName );
                }
                /** @brief 놓을 할당의 구간을 산 목록에서 놓은 목록으로 옮깁니다(놓기 앞에 부른다). */
                void recordRelease( VmaAllocator allocator, const VulkanAllocation& allocation )
                {
                    if constexpr ( kEnabled )
                        recordReleaseInternal( allocator, allocation );
                }
                /** @brief @p allocation 의 자리와 겹치는 산 할당과 그 자리를 앞서 썼던 할당을 로그로 남깁니다. */
                void report( VmaAllocator allocator, const VulkanAllocation& allocation ) const
                {
                    if constexpr ( kEnabled )
                        reportInternal( allocator, allocation );
                }

            private:
                /** @brief 할당 하나가 차지한 구간입니다. */
                struct Placement
                {
                    VkDeviceMemory _memory{ nullptr };
                    uint64         _offset{ 0 };
                    uint64         _size{ 0 };
                    const utf8*    _pName{ nullptr }; ///< 만드는 쪽의 문자열 리터럴
                    uint64         _createdFrame{ 0 };
                    uint64         _freedFrame{ 0 }; ///< 0 이면 산 할당

                    /** @brief 같은 메모리 블록에서 구간이 겹치면 true 입니다. */
                    bool overlaps( const Placement& other ) const { return _memory == other._memory && _offset < other._offset + other._size && other._offset < _offset + _size; }
                };
                static constexpr size_t kFreedPlacementCount = 4096; ///< 기억하는 놓은 할당 수 — 넘으면 오래된 것부터 잊는다

                void        onFrameBeginInternal( uint64 frameSerial );
                void        recordPlacementInternal( VmaAllocator allocator, const VulkanAllocation& allocation, const utf8* pName );
                void        recordReleaseInternal( VmaAllocator allocator, const VulkanAllocation& allocation );
                void        reportInternal( VmaAllocator allocator, const VulkanAllocation& allocation ) const;
                static void reportOverlap( const Placement& added, const Placement& live );
                static void reportUse( const Placement& own, const Placement& other, uint64 currentFrame );

            private:
                /** @brief 메모리 블록 하나의 산 할당입니다(시작 오프셋 순). 겹침 검사는 이웃 둘만 본다(산 구간은 겹치지 않는 것이 불변식이고, 어긴 첫 할당을 오류로 남긴다). */
                using LiveBlock = map<uint64, Placement>;

                mutable mutex                           _mutex;
                uint64 _currentFrame                    SW_GUARDED_BY( _mutex ){ 0 };
                size_t _freedCursor                     SW_GUARDED_BY( _mutex ){ 0 };
                map<VkDeviceMemory, LiveBlock> _mapLive SW_GUARDED_BY( _mutex ); ///< 산 할당(블록별 — 할당마다 산 목록 전체를 훑지 않는다)
                vector<Placement> _listFreed            SW_GUARDED_BY( _mutex ); ///< 고리(`_freedCursor` 가 다음 자리)
            };

            VmaAllocator _allocator{ nullptr };
            VkDevice     _device{ nullptr };
            uint8        _bMemoryBudget{ SW_FALSE };
            PlacementLog _placementLog; ///< 할당 구간 기록(개발 진단 — 배포 구성은 빈 입구)
        };

        /**
         * @struct DescriptorPoolSet
         * @brief 커맨드 버퍼 하나가 슬롯 세트(set 0)를 할당받는 디스크립터 풀 묶음입니다. 언리얼의 `FVulkanDescriptorPoolSetContainer` 에 해당합니다.
         * @details VkDescriptorPool 은 외부 동기화 대상이라, 여러 리스트가 여러 스레드에서 동시에 기록하려면 **풀도 리스트마다
         *          따로** 있어야 한다(커맨드 풀과 같은 제약). 디바이스 전역 풀을 뮤텍스로 잠그면 바인딩이 바뀌는 드로우마다
         *          락이 걸려 레벨 병렬 기록이 직렬화된다.
         *          그래서 커맨드 버퍼 쌍(CommandListEntry)이 자기 풀 묶음을 가지고 다니고, 그 버퍼가 GPU 펜스를 통과해
         *          재사용 풀로 돌아온 뒤에야 통째로 리셋된다. 락이 없다. 디바이스 프레임 스트림은 링 슬롯마다 하나를 쓴다.
         *          풀 하나가 차면 다음 풀을 만든다(상한 없음 — 한 번의 기록이 쓴 세트 수만큼 자란다. 만들지 못하면 멈춘다).
         */
        struct DescriptorPoolSet
        {
            vector<VulkanOwned<VkDescriptorPool>> _listPool;
            uint32                                _cursor{ 0 }; ///< 지금 할당 중인 풀
        };

        /**
         * @struct CommandListEntry
         * @brief 커맨드 리스트(`VulkanRHICommandContext`)가 빌려 쓰는 커맨드 풀과 커맨드 버퍼 쌍입니다.
         * @details `VkCommandPool` 은 외부 동기화 대상이라 여러 스레드가 동시에 기록하려면 **리스트마다
         *          전용 풀**이 있어야 한다. 다 쓴 쌍은 GPU 펜스를 통과한 뒤에 풀로 돌아간다.
         *          쌍이 풀을 소유해 이동만 된다. 쌍을 버리면 풀이 놓이고 버퍼도 함께 간다(값 복사로 다니면 사본마다 같은 풀을 들어 놓는 쪽을 호출 순서로 정해야 했다).
         */
        struct CommandListEntry
        {
            VulkanOwned<VkCommandPool> _pool;
            VkCommandBuffer            _buffer{ nullptr }; ///< `_pool` 에서 받은 버퍼(풀과 함께 놓인다)
            /// @brief 이 버퍼 전용 슬롯 세트 풀 묶음입니다. 디바이스가 소유하고(_listCmdListDescriptorPoolSet) 쌍과 함께 빌려 줍니다.
            DescriptorPoolSet* _pDescriptorPoolSet{ nullptr };
        };

        /**
         * @struct SlotState
         * @brief 바인드 포인트(그래픽스, 컴퓨트) 하나의 슬롯 세트 상태입니다. 언리얼 Vulkan RHI 의 파이프라인별 디스크립터 상태에 해당합니다.
         * @details 공용 슬롯 표(`RHIShaderSlots`)의 번호를 버퍼 구간으로 푼 것이다. 드로우나 디스패치 직전에 flushBindings 가 바뀐 것을 세트로 확정한다.
         */
        struct SlotState
        {
            /// @brief 슬롯 세트의 원소 하나입니다. 어떤 버퍼의 어느 구간이 바인딩되어 있는지 나타냅니다. 상수 칸(b)의 오프셋은 디스크립터에 쓰지 않고 동적 오프셋으로 겁니다.
            struct Binding
            {
                VkBuffer _buffer{ nullptr };
                uint64   _offset{ 0 };
                uint64   _range{ 0 };
            };

            /// @brief binding(종류별 시프트 + 레지스터)마다 바인딩된 버퍼입니다.
            Binding _arrSlot[shaderslot::vk::kSlotBindingCount]{};
            /// @brief _arrSlot 중 바인딩된 슬롯의 비트입니다(binding 번호가 비트 위치입니다).
            uint64 _slotSetMask{ 0 };
            /// @brief 마지막으로 확정한 세트 이후 디스크립터(버퍼 · 구간 크기)가 바뀌었는지 여부입니다. 참이면 세트를 새로 받아 씁니다.
            uint8 _bDirty{ SW_TRUE };
            /// @brief 상수 칸의 오프셋만 바뀌었는지 여부입니다. 세트는 그대로 두고 동적 오프셋만 바꿔 다시 겁니다.
            uint8 _bOffsetDirty{ SW_FALSE };
            /// @brief 마지막으로 쓴 세트입니다. 오프셋만 바뀐 드로우가 이 세트를 다시 겁니다(상태가 커맨드 버퍼와 함께 비워지므로 풀 리셋 뒤에 남지 않는다).
            VkDescriptorSet _set{ nullptr };
        };

        /**
         * @struct RecordingState
         * @brief "지금 이 커맨드 버퍼에 무엇이 바인딩되어 있나" 를 나타냅니다. 커맨드 버퍼(기록 스트림)마다 있어야 하는 상태입니다.
         * @details 디바이스에 두면 여러 리스트가 동시에 기록할 때 서로의 바인딩 캐시를 덮어쓴다.
         *          DX12 의 `D3D12RHIDevice::RecordingState` 와 같은 역할이며, "기록 상태는 리스트가 소유하고 디바이스는
         *          진짜 전역 자원만 가진다" 는 구조다.
         */
        struct RecordingState
        {
            RHIPipelineStateHandle _boundNativeGraphicsPSO; ///< 이 버퍼에 건 그래픽스 파이프라인(0 이면 없음)
            RHIPipelineStateHandle _boundNativeComputePSO;  ///< 이 버퍼에 건 컴퓨트 파이프라인(0 이면 없음)
            optional<RHIBindPoint> _lastPushPoint;          ///< 푸시 상수를 마지막으로 쓴 바인드 포인트(비면 없음) — 두 바인드 포인트가 같은 자리를 나눠 쓴다
            /// @brief 텍스처 배열 세트(set 1)를 이 버퍼의 두 바인드 포인트에 이미 바인딩했는지 여부입니다.
            uint8                  _bTextureSetBound : 1;
            [[maybe_unused]] uint8 _reserved         : 7;

            /// @brief 바인드 포인트별 슬롯 세트 상태입니다([0] 그래픽스, [1] 컴퓨트). 서로 독립이라 디스패치가 드로우의 바인딩을 지우지 않습니다.
            SlotState _arrSlotState[2];

            /** @brief 아무것도 바인딩되지 않은 상태로 시작합니다. */
            RecordingState()
                : _boundNativeGraphicsPSO{ 0 }
                , _boundNativeComputePSO{ 0 }
                , _lastPushPoint{}
                , _bTextureSetBound{ SW_FALSE }
                , _reserved{ 0 }
                , _arrSlotState{}
            {
            }
        };

        /** @brief 빈 Vulkan 디바이스를 만듭니다. @p deviceGeneration 은 등록표가 붙인 이 장치의 세대입니다(전송 티켓에 싣는다). */
        explicit VulkanRHIDevice( uint32 deviceGeneration );
        /** @brief 인스턴스, 디바이스, 스왑체인을 정리합니다. */
        ~VulkanRHIDevice() override;

        /** @brief Vulkan 인스턴스, 서피스, 디바이스, 스왑체인, 커맨드 풀, 동기화 객체를 만듭니다. */
        [[nodiscard]] bool initializeInternal( const RHIDeviceDesc& deviceDesc ) override;

        /** @brief Vulkan 파이프라인과 자원을 해제합니다. */
        void shutdownInternal() override;

        /** @brief VMA 메모리 힙마다의 통계입니다(`MemoryAllocator::queryHeaps`). */
        [[nodiscard]] optional<vector<RHIMemoryHeapStats>> queryGPUMemoryHeaps() const override;

        bool isFrameStarted() const override { return _bFrameStarted != SW_FALSE; }
        /** @brief 버퍼가 놓인 메모리를 나눠 쓰는 · 앞서 쓴 할당을 로그로 남깁니다(개발 진단 `MeshVertexCheck`가 기반 참조로 부른다). */
        void reportBufferPlacement( RHIBufferHandle buffer ) const override;
        /** @brief VK_EXT_device_fault 로 디바이스 손실의 결함 정보를 읽어 로그로 남깁니다(손실 보고가 처음 한 번 부른다). 확장이 없으면 없다고 한 줄 남깁니다. */
        void reportDeviceFaultInternal() override;
        /**
         * @brief 장치를 잃은 상태로 둡니다(개발 명령 `rhi.removeDevice`). Vulkan 에는 장치를 제거하는 API 가 없어, 큐 호출이 `VK_ERROR_DEVICE_LOST` 를 처음 돌려준
         *        뒤와 같은 상태(`isDeviceLost`)를 만든다. 그 뒤로 제출 · 대기 · 표시를 하지 않고 프레임을 건너뛰며, 종료는 기다리지 않고 끝난다.
         *        손실 뒤에는 펜스 · 큐 · 장치 대기를 부르지 않는다 — 사양은 손실 뒤 대기가 유한 시간에 돌아온다고 하지만 TDR 중의 드라이버 안 대기는 그 보장 밖이다.
         */
        bool   debugRemoveDevice() override { return simulateDeviceLost( _device.isValid() ); }
        uint32 readLastBreadcrumbs( uint32* pOutID, uint32 capacity ) override;

        /** @brief 크기를 기록하고, 스왑체인 재생성은 beginFrame 까지 미룹니다. */
        [[nodiscard]] bool resizeInternal( RHILogicalExtent extent ) override;
        [[nodiscard]] bool setBackBufferColorSpaceInternal( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata ) override;
        [[nodiscard]] bool setDisplayMetadataInternal( const RHIDisplayMetadata& metadata ) override;
        /** @brief present 모드를 새 VSync 값으로 바꾸도록 스왑체인을 다음 `beginFrame` 에서 다시 만들게 표시합니다. */
        void               applyVSyncInternal() override;
        uint32             getTimestampSlotCount() const override;
        [[nodiscard]] bool readGPUClockNanos( int64& outGPUNanos ) override;
        bool               isGPUClockReadCheap() const override { return false; }
        /**
         * @brief 컴퓨트 큐 타임스탬프가 그래픽스 큐와 같은 시계인지입니다. 비동기 컴퓨트 큐가 그래픽스 큐와 같은 큐 가족이라(`createAsyncComputeCommandList`)
         *        `timestampValidBits` · `timestampPeriod` 를 함께 쓰고, 그 가족의 유효 비트는 풀을 만들 때 봤다(`ensureTimestampPool`). 리셋 순서는 `submitAsyncCompute` 주석.
         */
        bool isComputeQueueTimestampComparable() const override;

        /** @brief 타임스탬프 쿼리 풀입니다. 준비되지 않았으면 VK_NULL_HANDLE 입니다. */
        VkQueryPool getTimestampPool() const
        {
            _renderThread.assumeHeldByJoinedTask(); // 커맨드 리스트 기록(병렬 패스 태스크 포함)이 부른다 — 렌더 스레드가 합류를 기다린다
            return _timestampPool.get();
        }
        /** @brief 기록 중인 프레임의 인플라이트 칸(0..kMaxFrameCountInFlight-1)입니다. 어느 스레드에서나 읽는다. */
        uint32 getFrameSlot() const { return _frameFenceRing.getRecordingSlot(); }
        /** @brief 이번 프레임이 쓰는 쿼리 구간의 시작 인덱스입니다. */
        uint32 getTimestampBase() const { return _frameFenceRing.getTimestampBase(); }
        /** @brief 슬롯 하나를 기록했다고 표시합니다. 여러 패스 스레드가 동시에 부를 수 있습니다. */
        void markTimestampWritten( uint32 slotIndex ) { _timestampRing.markWritten( slotIndex ); }
        /** @brief 비동기 컴퓨트 큐 리스트가 슬롯을 적었습니다(그래픽스 큐와 겹치는 슬롯을 가린다). */
        void markComputeQueueTimestampWritten( uint32 slotIndex ) { _timestampRing.markComputeQueueWritten( slotIndex ); }
        /** @brief 프레임 스트림 컨텍스트입니다. 백버퍼 패스와 Present 가 여기에 기록합니다. */
        IRHICommandContext* getFrameStreamContext() override;

        /** @brief 백엔드 타입(Vulkan)을 반환합니다. */
        RHIBackend getBackendType() const override { return RHIBackend::Vulkan; }

        /** @brief 물리 장치의 형식 조회로 샘플링할 수 있는지 답합니다. */
        bool supportsTextureFormat( RHIFormat format ) const override;

        RHICapabilities getCapabilities() const override
        {
            RHICapabilities caps               = RHIAvailability::getStaticCapabilities( RHIBackend::Vulkan );
            caps._displayOutputSupport         = _swapChain.getDisplayOutputSupport();
            caps._bMultiDrawIndirect           = _bMultiDrawIndirect;
            caps._bDrawIndirectCount           = _bDrawIndirectCount;
            caps._bFastIndirectDraw            = _bFastIndirectDraw;
            caps._bTileBasedRenderer           = _bTileBasedRenderer;
            caps._bLazilyAllocatedMemory       = _bLazilyAllocatedMemory;
            caps._bFragmentShadingRate         = _bFragmentShadingRate;
            caps._bRasterOrderAttachmentAccess = _bRasterOrderAttachmentAccess;
            caps._bNativeBindless              = hasTextureSet() ? SW_TRUE : SW_FALSE;
            caps._bWireframeFill               = _bFillModeNonSolid;
            caps._bMaterialTessellation        = _bTessellationShader != 0 ? SW_TRUE : SW_FALSE;
            caps._bGeometryStage               = _bGeometryShader != 0 ? SW_TRUE : SW_FALSE;
            caps._bTessellationStages          = _bTessellationShader != 0 ? SW_TRUE : SW_FALSE;
            caps._bGPUBreadcrumbs              = _breadcrumbs.isEnabled() ? SW_TRUE : SW_FALSE;
            caps._bAsyncCompute                = _asyncComputeQueue != nullptr ? SW_TRUE : SW_FALSE;
            caps._bCopyQueue                   = _copyQueue != nullptr ? SW_TRUE : SW_FALSE;
            caps._bGraphicsShaderWrites        = _bFragmentStores;
            caps._bVertexPipelineShaderWrites  = ( _deviceFeatures & RHIDeviceFeatureTable::makeBit( RHIDeviceFeature::VertexPipelineStores ) ) != 0 ? SW_TRUE : SW_FALSE;
            caps._bWaveOperations              = _bWaveOperations;
            caps._bPlacedTextures              = SW_TRUE; // 메모리 하나에 이미지를 겹쳐 묶고 해제 큐가 힙 참조를 펜스까지 든다(`VulkanHeapMemory`)
            caps._deviceFeatures               = _deviceFeatures;
            caps._bBlitChannelSwizzle          = _bBlitChannelSwizzle;
            caps._limits                       = _deviceLimits;
            return caps;
        }

        /** @brief 스왑체인을 만든 서피스 회전입니다(회전한 Android 화면만 Identity 가 아니다 — `VulkanRHISwapChain::create`). */
        RHISurfaceTransform getSurfaceTransform() const override { return _swapChain.getSurfaceTransform(); }
        RHIPhysicalExtent   getBackBufferImageExtent() const override { return _swapChain.getImageExtent(); }

        /** @brief 깊이 이미지의 aspect 마스크(VkImageAspectFlags)를 반환합니다. */
        uint32 depthAspectMask() const;

        /** @brief 텍스처 배열 세트(set 1, g_SwBindlessTexture2D[])가 준비됐는지 여부입니다. */
        bool supportsNativeBindlessSampling() const override { return hasTextureSet(); }

        /** @brief 텍스처는 배열 원소가 사용 중(해제 대기 아님)이고 배열 안이면, 버퍼는 인덱스 → 버퍼 표에 버퍼가 있으면 true 입니다. */
        bool isBindlessIndexLive( RHIViewableType space, RHIDescriptorIndex index ) const override;

        /** @brief 백엔드 버전 문자열을 반환합니다. */
        const utf8* getBackendName() const override { return "Vulkan 1.2"; }

        /** @brief 독립 커맨드 리스트를 만듭니다. */
        unique_ptr<IRHICommandList> createCommandList() override;

        /** @brief 그래픽스 패밀리의 두 번째 큐에 낼 리스트를 만듭니다(패밀리가 같아 일반 리스트와 같은 풀 · 같은 바인딩이다). 그 큐가 없으면 오류를 남기고 nullptr 입니다. */
        unique_ptr<IRHICommandList> createAsyncComputeCommandList() override;
        /** @brief 그 전 그래픽스 일을 큐에 낸 뒤, 다음 그래픽스 제출이 그 세마포어를 기다리게 합니다. */
        void waitForAsyncCompute( RHIQueueSyncPoint point ) override;

        /** @brief 서피스 제약으로 계약 포맷을 낼 수 없는 경우가 있으므로 실제로 채택한 포맷을 보고합니다. */
        RHIFormat     getBackBufferFormat() const override { return _swapChain.getActualBackBufferFormat(); }
        RHIColorSpace getBackBufferColorSpace() const override { return _swapChain.getColorSpace(); }
        void          refreshDisplayOutputSupport() override;

    private:
        struct VulkanBufferRecord;
        struct VulkanTextureRecord;

        /** @brief 큐 잠금을 쥐고(로그는 잠금 밖으로 미룬다) `waitForQueuesIdle` 을 부르고, 장치가 멀쩡하면 프레임 펜스 링을 모두 끝난 것으로 올립니다(GPU 가 쉰다). 장치를 잃었으면(실패는 소실로 보고된다) 링을 올리지 않고 false 입니다. */
        [[nodiscard]] bool waitForQueuesIdleAndRetireFrames( const utf8* pWhat );

        /** @brief 텍스처 배열 세트(set 1)의 원소 수입니다. DX12 는 힙 하나(kMaxShaderVisibleDescriptors)를 쓰므로 값이 다릅니다. */
        static constexpr uint32 kBindlessTextureCount = shaderslot::bindless::kVkTextureCount;
        /** @brief RW 텍스처 배열(set 1 binding 3)의 원소 수입니다. UAV 인덱스가 이 값 미만이어야 등록됩니다. */
        static constexpr uint32 kBindlessStorageImageCount = shaderslot::bindless::kVkStorageImageCount;
        /**
         * @brief SRV/CB · UAV 버퍼 번호 공간 하나의 크기입니다(기록 경로의 고정 읽기 표 `_arrBufferReadSlot` · `_arrUAVBufferReadSlot`).
         * @details 버퍼는 그리는 순간 슬롯 세트에 쓰므로 디스크립터 배열 크기 상한이 없지만, 표가 늘면 락 없는 읽기가 매달린다. DX12 의 bindless 힙 용량
         *          (`D3D12RHIDevice::kBindlessDescriptorCapacity`)과 같은 값이어야 해 `constant::render` 에서 읽는다. 차면 등록이 실패하고 오류를 남긴다.
         */
        static constexpr uint32 kBindlessBufferCapacity = constant::render::kBindlessIndexCapacity;
        /** @brief 슬롯 세트(set 0) 풀 하나의 세트 수입니다. 바인딩 상태가 바뀔 때마다 하나씩 쓰며(배치, 패스 단위), 차면 풀을 하나 더 만듭니다. */
        static constexpr uint32 kSlotSetsPerPool = 4096;

        /// @brief VkBuffer 와 메모리, 사용 플래그입니다.
        struct VulkanBufferRecord
        {
            VkBuffer                        _buffer{ nullptr };
            VulkanAllocation                _memory{};
            uint64                          _sizeBytes{ 0 };  ///< VkDeviceSize — 만들 때의 요청 크기(`createVulkanBuffer`)
            uint32                          _usage{ 0 };      ///< VkBufferUsageFlags
            uint32                          _cbSlotSize{ 0 }; ///< 링 상수 버퍼(`createBuffer(Constant)`)의 프레임 칸 크기, 아니면 0. 표에 넣기 전에 정하고 바뀌지 않아 기록 경로가 락 없이 읽는다
            RHITrackedState<RHIBufferState> _state;           ///< 기본값은 Common 이다. 병렬 기록 워커가 함께 옮길 수 있어 원자값이다(텍스처의 `_layout` · DX12 버퍼 레코드와 같은 장치)
        };

        /**
         * @brief 트랜지언트 힙(`IRHIDevice::createTransientHeap`)의 메모리입니다. 힙 핸들 표와 그 위의 placed 텍스처 레코드 · 해제 대리자가 `shared_ptr` 로 함께 붙든다.
         * @details 마지막 참조가 사라질 때 메모리를 놓는다(소멸자). placed 텍스처는 해제 큐의 펜스 뒤에 참조를 놓으므로, 힙 핸들을 먼저 놓아도 그 텍스처를 그린 프레임이 끝나기 전에는
         *          메모리가 남는다 — 해제 큐에 넣은 메모리 참조 세기다. DX12 는 placed 리소스가 힙을 COM 참조로 붙든다(`SetPrivateDataInterface`), 언리얼 `FRHITransientHeap` 도 같은 자리다.
         */
        struct VulkanHeapMemory
        {
            MemoryAllocator* _pOwner{ nullptr }; ///< 메모리를 놓을 할당기
            VulkanAllocation _memory{};

            VulkanHeapMemory()                                     = default;
            VulkanHeapMemory( const VulkanHeapMemory& )            = delete;
            VulkanHeapMemory& operator=( const VulkanHeapMemory& ) = delete;
            ~VulkanHeapMemory();
        };

        /**
         * @brief 텍스처 이미지에 딸린 장치 객체입니다. 선언의 역순(프레임버퍼 → 전용 렌더 패스 → 뷰)으로 놓입니다. 이미지는 그 뒤에 할당기가 놓습니다.
         * @details 종료는 `VulkanHandleRelease::destroyMembers` 로 바로 놓고, 실행 중의 파괴는 이 묶음을 해제 대리자로 옮겨 펜스 뒤에 놓는다(`destroyTextureNative`).
         */
        struct VulkanTextureViews
        {
            VulkanOwned<VkImageView> _sampleView; ///< 깊이 텍스처 샘플링용 DEPTH 단일 aspect 뷰입니다. 컬러는 비어 있고 `_imageView` 를 그대로 씁니다.
            VulkanOwned<VkImageView> _imageView;
            /// @brief 면이 여럿이거나 밉이 여럿일 때 (밉, 면) 마다의 2D 뷰입니다(렌더 패스 첨부용 — 밉 하나 · 면 하나). 이때 `_imageView` 는 셰이더가 보는 전체 뷰다.
            vector<VulkanOwned<VkImageView>> _listSliceView;
            VulkanOwned<VkRenderPass>        _ownedRenderPass; ///< 포맷 전용 렌더 패스. 공용 오프스크린 패스를 빌리는 텍스처는 비어 있다
            /// @brief (밉, 면) 마다의 오프스크린 프레임버퍼입니다. 칸은 `mip * _arrayLayers + slice` 이고, 면 · 밉이 하나뿐이면 원소 하나다. 렌더 타깃이 아니면 비어 있다.
            vector<VulkanOwned<VkFramebuffer>> _listFramebuffer;
        };

        /// @brief VkImage 와 뷰, 현재 레이아웃입니다.
        struct VulkanTextureRecord
        {
            VkImage            _image{ nullptr };
            VulkanTextureViews _views;
            VulkanAllocation   _memory{}; ///< 자기 메모리 할당입니다. placed 텍스처는 비어 있고 `_heapMemory` 가 메모리를 붙든다.
            /// @brief placed 텍스처(`RHITextureDesc::_placement`)가 놓인 힙입니다. 파괴의 해제 대리자가 이 참조를 펜스 뒤까지 들고 간다.
            shared_ptr<VulkanHeapMemory> _heapMemory;
            VkRenderPass                 _renderPass{ nullptr }; ///< 오프스크린 프레임버퍼의 렌더 패스(빌린 값 — 공용 패스이거나 `_views._ownedRenderPass`)
            uint32                       _format{ 0 };           ///< VkFormat
            RHITextureInfo               _info{};                ///< 만들 때의 서술(`RHITextureInfo::fromDesc`). `describeTextureNative` 가 그대로 돌려준다
            /// @brief VkImageLayout(UNDEFINED=0)입니다. 서브리소스(밉 × 면) 단위다(DX12 `TextureRecord::_state` 와 같은 형식). 병렬 기록 워커가 함께 바꾼다.
            RHITrackedSubresourceState<uint32> _layout;
            uint32                             _width{ 0 };
            uint32                             _height{ 0 };
            uint32                             _mipLevels{ 1 };
            uint32                             _arrayLayers{ 1 }; ///< 면 수(배열 원소 · 큐브 면)
            RHITextureDimension                _dimension{ RHITextureDimension::Texture2D };
            /// 이 텍스처에 마지막으로 제출한 쓰기 전송(업로드)의 시리얼입니다. 0 이면 전송한 적이 없습니다. bindless 등록이 이 전송이 끝났는지 확인합니다(`RHITransferSerials::isFirstUploadComplete`).
            RHITextureTransferSerials _transferSerials;
            uint64                    _allocationBytes{ 0 }; ///< 할당 크기(정렬 포함 — placed 는 힙에서 차지하는 크기). GPU 메모리 추적기가 읽는다
            uint8                     _bRenderTarget : 1;
            uint8                     _bDepthStencil : 1;
            [[maybe_unused]] uint8    _reserved      : 6;

            VulkanTextureRecord()
                : _bRenderTarget{ SW_FALSE }
                , _bDepthStencil{ SW_FALSE }
                , _reserved{ 0 }
            {
            }

            /** @brief (밉 `mip`, 면 `slice`) 를 렌더 패스 첨부로 쓸 뷰입니다. 없으면 nullptr 입니다. */
            VkImageView findAttachmentView( uint32 slice, uint32 mip ) const
            {
                const optional<size_t> viewSlot = findViewSlot( slice, mip );
                if ( viewSlot.has_value() == false )
                    return nullptr;
                return _views._listSliceView.empty() ? _views._imageView.get() : _views._listSliceView[*viewSlot].get();
            }
            /** @brief (밉 `mip`, 면 `slice`) 하나를 타깃으로 하는 오프스크린 프레임버퍼입니다. 없으면 nullptr 입니다. */
            VkFramebuffer findSliceFramebuffer( uint32 slice, uint32 mip ) const
            {
                // 렌더 타깃이 아닌 텍스처는 뷰가 있어도 프레임버퍼 목록이 비어 있다.
                const optional<size_t> viewSlot = findViewSlot( slice, mip );
                return ( viewSlot.has_value() && *viewSlot < _views._listFramebuffer.size() ) ? _views._listFramebuffer[*viewSlot].get() : nullptr;
            }

        private:
            /** @brief (밉 `mip`, 면 `slice`) 의 뷰 · 프레임버퍼 칸입니다. 면 · 밉이 하나뿐이면 (0, 0) 만 칸 0 이고, 없는 서브리소스는 비어 있습니다. */
            optional<size_t> findViewSlot( uint32 slice, uint32 mip ) const
            {
                if ( _views._listSliceView.empty() )
                {
                    if ( slice == 0 && mip == 0 )
                        return size_t{ 0 };
                    return nullopt;
                }
                const size_t viewIndex = RHISubresourceRange::getViewIndex( mip, slice, _arrayLayers );
                if ( slice < _arrayLayers && viewIndex < _views._listSliceView.size() )
                    return viewIndex;
                return nullopt;
            }
        };

        /// @brief VkPipeline 과 레이아웃입니다.
        struct VulkanPipelineStateRecord
        {
            VulkanOwned<VkPipeline> _pipeline;
            RHIVertexLayout         _vertexLayout; ///< 셰이더가 읽는 정점 버퍼 슬롯과 입력을 지은 메시 정점 형식(드로우가 `RHIGeometryBindings::bindVertexBuffersForDraw` 에 넘긴다)

            /** @brief 드로우 · 디스패치의 `requirePipeline` 이 함께 쓰는 판정입니다(그래픽스 · 컴퓨트가 같은 칸에 파이프라인을 든다). */
            static bool hasPipeline( const VulkanPipelineStateRecord& record ) { return record._pipeline.isValid(); }
        };
        /// @brief 텍스처 하나를 옮길 레이아웃 요청입니다(`transitionTextureLayouts` 의 한 원소).
        struct VulkanLayoutRequest
        {
            VulkanTextureRecord* _pRecord{ nullptr };
            uint32               _targetLayout{ 0 }; ///< VkImageLayout
            uint32               _aspect{ 0 };       ///< VkImageAspectFlags
            RHISubresourceRange  _range{};           ///< 옮길 밉 · 면(기본 전체)
        };
        /// @brief 프레임 밖에서 기록된 리스트가 바꾼 레이아웃의 원래 값입니다.
        struct VulkanPendingLayout
        {
            VkCommandBuffer                    _cmd{ nullptr };
            VkImage                            _image{ nullptr };
            RHITrackedSubresourceState<uint32> _oldLayout; ///< 처음 바꾸기 전의 서브리소스 레이아웃 전체
        };

        /**
         * @struct StructuredUploadSlot
         * @brief updateBufferRegions 가 쓰는 프레임 슬롯별 호스트 가시 스테이징(bump 할당)입니다.
         * @details 목적 버퍼에 vkMapMemory 로 직접 쓰면 GPU 가 직전 프레임을 아직 읽는 중인 메모리를 CPU 가
         *          덮어써 프레임 간 찢어짐이 생긴다. 그래서 스테이징에 쓰고
         *          vkCmdCopyBuffer 를 프레임 커맨드 버퍼에 기록한다. 그러면 복사는 GPU 큐 순서상 앞 프레임의
         *          읽기 뒤, 이번 프레임의 드로우 앞에 놓인다(DX12 와 같은 모델). 슬롯은 beginFrame 이
         *          그 슬롯의 펜스를 기다린 뒤에만 다시 쓰이고, 같은 펜스 구간 안에서는 오프셋을 이어서 쓴다.
         */
        struct StructuredUploadSlot
        {
            VkBuffer         _buffer{ nullptr };
            VulkanAllocation _memory{};
            uint64           _capacity{ 0 };
            uint64           _uploadOffset{ 0 };
            uint64           _resetFence{ UINT64_MAX }; ///< 마지막으로 오프셋을 되감은 프레임 시리얼(`_frameFenceRing.getRecordingSerial()`)
        };

        /**
         * @struct VulkanTransferJob
         * @brief 텍스처 전송 제출 하나의 커맨드 버퍼와 펜스입니다. 제출 뒤에도 살아 있다가 펜스를 지나면 `_transferJobPool` 로 돌아가 다시 쓰인다.
         * @details 버퍼는 `_transferCommandPool` 에서 받는다(`_transferMutex` 가 풀을 지킨다). 펜스는 다시 쓰기 직전에 리셋한다.
         *          복사 큐 작업은 버퍼가 둘이고 펜스가 없다. 복사 버퍼는 `_copyCommandPool`, acquire 버퍼는 `_transferCommandPool` 에서 받고, 끝은 acquire 타임라인이 `_copyValue` 에 이른 것으로 본다.
         *          작업이 펜스를 소유해 이동만 된다 — 펜스 줄 · 빈 목록 · 기록 중인 쪽 가운데 한 곳에만 있고, 빈 목록을 비우면 펜스가 놓인다.
         */
        struct VulkanTransferJob
        {
            VkCommandBuffer      _commandBuffer{ nullptr };
            VulkanOwned<VkFence> _fence;                           ///< 그래픽스 큐 작업만 있다
            VkCommandBuffer      _acquireCommandBuffer{ nullptr }; ///< 복사 큐 작업만 있다 — 그래픽스 큐가 낼 acquire 배리어
            uint64               _copyValue{ 0 };                  ///< 복사 큐 제출이 복사 타임라인에 신호한 값(0 이면 아직 내지 않았다)

            [[nodiscard]] bool isCopyQueue() const { return _acquireCommandBuffer != nullptr; }
        };

        /** @brief 영속 매핑한 호스트 가시 버퍼 하나입니다(링 · 단독 버퍼). 바이트는 `_memory._pMapped` 에 오프셋을 더해 읽고 쓴다(쓴 뒤 flush, 읽기 전 invalidate). */
        struct VulkanStagingBuffer
        {
            VkBuffer         _buffer{ nullptr };
            VulkanAllocation _memory{};

            [[nodiscard]] bool isValid() const { return _buffer != nullptr; }
        };
        /// @brief 업로드 링과 되읽기 링이 하나씩 있다(`RHIStagingRing` — 구간 회수 · 단독 버퍼 규칙).
        using VulkanStagingRing = RHIStagingRing<VulkanStagingBuffer>;

        /** @brief 가져가지 않은 텍스처 읽기 하나입니다. 결과 바이트는 되읽기 링에 그대로 있고 `takeTextureReadback` 이 그때 복사해 간다. */
        struct VulkanPendingReadback
        {
            RHIStagingSpan _span{};
            uint64         _dataOffsetBytes{ 0 };   ///< 복사가 쓴 링 오프셋(구간 시작을 복사 정렬로 올린 값)
            uint32         _sizeBytes{ 0 };         ///< 결과 바이트 수(`RHITextureMipSpan::_sizeBytes`)
            uint32         _depth24TexelCount{ 0 }; ///< D24 깊이를 float32 로 바꿀 텍셀 수. 0 이면 바꾸지 않는다
        };

    protected:
        /**
         * @brief 지금 열려 있는 프레임 세그먼트의 VkCommandBuffer 입니다. 프레임 밖이면 null 입니다. 밖으로는 `withNativeContext` 로만 나갑니다.
         * @details 프레임 세그먼트는 렌더 스레드만 기록하므로 잡을 잠금이 없다(큐 제출은 `_queueMutex` 가 따로 지킨다).
         */
        void* getNativeContext() const override { return currentCommandBuffer(); }

    private:
        /** @brief 쿼리 풀을 한 번만 만듭니다. */
        void ensureTimestampPool();
        /** @brief 방금 펜스를 통과한 링 슬롯의 결과를 마이크로초로 변환합니다. */
        void collectTimestampsForSlot();

    protected:
        // 네이티브 핸들 getter 는 기반처럼 보호 구역이다 — 바깥은 종류 확인이 든 `IRHIDevice::queryNativeHandles` · `tryGetNativeTexturePointer` 로만 읽는다.
        /** @brief 네이티브 VkDevice 핸들을 반환합니다. */
        void* getNativeDevice() const override { return _device.get(); }

        /** @brief 네이티브 VkQueue 핸들을 반환합니다. */
        void* getNativeCommandQueue() const override { return _graphicsQueue; }

        /**
         * @brief 인스턴스, 물리 디바이스, 큐 패밀리, 백버퍼 렌더 패스, 이미지 수까지 채웁니다. 큐 제출 잠금은 넘기지 않는다(`RHINativeHandles` 설명).
         * @details 에디터는 이 클래스를 모른다. `IRHIDevice::queryNativeHandles` 가 버전을 대조한 뒤 이 훅을 부른다.
         */
        [[nodiscard]] bool queryNativeHandlesInternal( RHINativeHandles& outHandles ) const override
        {
            if ( IRHIDevice::queryNativeHandlesInternal( outHandles ) == false )
                return false;
            outHandles._pInstance       = _instance.get();
            outHandles._pPhysicalDevice = _physicalDevice;
            outHandles._pRenderPass     = _swapChain.getRenderPass();
            outHandles._queueFamily     = _graphicsQueueFamilyIndex;
            // 실제 스왑체인 이미지 수를 그대로 알린다. 매직 넘버 2 를 쓰면 백버퍼 개수 계약이 바뀔 때 받는 쪽만 옛 값으로 남는다.
            outHandles._imageCount    = ( _swapChain.getImageCount() == 0 ) ? constant::render::kMaxFrameCountInFlight
                                                                            : _swapChain.getImageCount();
            outHandles._minImageCount = outHandles._imageCount;
            return true;
        }

        /** @brief 네이티브 텍스처 포인터(VkImageView)를 반환합니다. */
        void* getNativeTexturePointer( RHITextureHandle texture ) const override;

    private:
        /**
         * @brief Vulkan 검증 레이어 지원을 확인합니다.
         */
        bool supportsValidationLayer();
        /**
         * @brief VkInstance 를 만듭니다.
         */
        [[nodiscard]] bool createInstance();
        /**
         * @brief 디버그 메신저를 설정합니다.
         */
        void createDebugMessenger();
        /**
         * @brief 물리 디바이스를 고릅니다. @p bSoftwareAdapter 면 CPU 디바이스(lavapipe, SwiftShader)만 후보로 둡니다.
         */
        bool pickPhysicalDevice( bool bSoftwareAdapter, bool bPreferMinimumPower );
        /**
         * @brief 논리 디바이스와 큐를 만듭니다.
         */
        [[nodiscard]] bool createLogicalDevice();
        /**
         * @brief 그래픽스 커맨드 풀을 만듭니다.
         */
        [[nodiscard]] bool createCommandPool();
        /**
         * @brief 프레임별 커맨드 버퍼를 할당합니다.
         */
        [[nodiscard]] bool createCommandBuffers();
        /**
         * @brief 인플라이트 슬롯의 펜스를 만듭니다. 스왑체인 세마포어는 스왑체인이 만듭니다.
         */
        [[nodiscard]] bool createFrameFences();
        /**
         * @brief 인플라이트 펜스를 파괴하고 컨테이너를 비웁니다.
         */
        void destroyFrameFences();
        /**
         * @brief GPU 가 지원하는 깊이와 스텐실 포맷을 고릅니다.
         */
        bool selectDepthFormat();
        /** @brief @p device 가 텍스처 세트(네이티브 bindless 배열 둘)의 기능과 update-after-bind 한도를 갖췄는지 봅니다. 못 미치면 이유를 남기고 false 입니다(장치 고르기가 건너뛴다). */
        [[nodiscard]] static bool isBindlessCapable( VkPhysicalDevice device, const utf8* pDeviceName );

        /** @brief @p device 가 켤 장치 확장(`VK_KHR_swapchain`)을 모두 갖췄는지 봅니다. 없으면 이유를 남기고 false 입니다(장치 고르기가 건너뛴다). */
        [[nodiscard]] static bool hasRequiredDeviceExtensions( VkPhysicalDevice device, const utf8* pDeviceName );
        /**
         * @brief 엔진이 고정으로 쓰는 컬러 첨부 포맷 중 Vulkan 필수 목록에 없는 것(`R16G16_SNORM` — G버퍼 법선)을 이 GPU 가 받는지 확인합니다.
         * @details 없으면 이유를 남기고 false 입니다(장치 고르기가 건너뛴다). 폴백 형식은 없다. 동시 첨부 수는 `VulkanPhysicalDeviceCapabilities::findMissingRequirement` 가 본다.
         */
        [[nodiscard]] static bool hasRequiredColorAttachments( VkPhysicalDevice device, const utf8* pDeviceName );

        /**
         * @brief 스왑체인을 통째로 다시 만듭니다. 창 크기가 바뀌었거나 present 가 OUT_OF_DATE 를 냈을 때 부릅니다.
         * @details 이미지 개수가 달라질 수 있어 세마포어와 이미지별 펜스 테이블까지 함께 갱신한다.
         */
        [[nodiscard]] bool recreateSwapChain();
        /**
         * @brief 렌더 패스가 고른 스왑체인(`RHIRenderPassInfo::_pSwapChain`)을 이 백엔드의 것으로 풉니다. nullptr 은 메인 창입니다.
         * @details 다른 창은 이 프레임에 처음 쓰일 때 이미지를 획득하고(낡았으면 그 자리에서 다시 만든다) 그 신호를 이 프레임의 첫 제출이 기다리게 하며,
         *          `endFrame` 의 신호 · 표시 목록에 오른다. 이번 프레임에 그릴 수 없으면 nullptr 입니다.
         *          획득한 이미지가 처음 쓰이면 @p cmd 에 PRESENT_SRC 전이를 기록한다(`prepareAcquiredImageForPresent`). 획득 뒤 패스가 열리지 않아도 표시할 수 있다.
         */
        VulkanRHISwapChain* useSwapChain( IRHISwapChain* pSwapChain, VkCommandBuffer cmd );
        /**
         * @brief 방금 획득한 @p swapChain 의 이미지가 그 스왑체인에서 처음 쓰이면 @p cmd 에 UNDEFINED → PRESENT_SRC 를 기록합니다.
         * @details 획득한 이미지는 이 프레임 끝에 표시되고, present 는 PRESENT_SRC 를 요구한다(VUID-VkPresentInfoKHR-pImageIndices-01430).
         *          그래서 "쓰지 않는 동안 스왑체인 이미지는 PRESENT_SRC" 를 획득 자리에서 세운다. 메인 창(`beginFrame`)과 다른 창(`useSwapChain`)이 이 한 곳을 지난다.
         */
        void prepareAcquiredImageForPresent( VkCommandBuffer cmd, VulkanRHISwapChain& swapChain );
        /** @brief 다른 창의 스왑체인 · 프레임버퍼 · 세마포어를 새 크기(창 크기, 논리)로 다시 만듭니다. GPU 는 비어 있어야 합니다. */
        [[nodiscard]] bool rebuildWindowSwapChain( VulkanRHISwapChain& swapChain, RHILogicalExtent requestedExtent );
        /** @brief `useSwapChain` 이 낡았다고 본 창들을 한 번의 GPU 대기로 다시 만듭니다(`beginFrame` 첫머리 — 메인 창 재생성과 같은 자리). */
        void rebuildPendingWindowSwapChains();
        /**
         * @brief 서피스를 잃었을 때(VK_ERROR_SURFACE_LOST_KHR) 같은 창 위에 서피스와 스왑체인을 다시 만듭니다. 스왑체인만이 아니라 서피스부터 만들어야 합니다.
         * @return 다시 만들었으면 true 입니다. 창이 사라졌거나 새 서피스를 그래픽스 큐가 프레젠트할 수 없으면 false 이며, 다음 프레임에 다시 시도합니다.
         */
        [[nodiscard]] bool recreateSurfaceAndSwapChain();
        /** @brief 서피스를 잃은 것을 세고 경고로 남깁니다(잃은 횟수와 그때의 프레임). 다음에 관찰했을 때 환경 탓인지 가리는 데 씁니다. */
        void recordSurfaceLost( const utf8* pWhere );
        /** @brief 제출 순서에 들어간 리스트 · 프레임 세그먼트의 마지막 이벤트 마커를 적어 둡니다(디바이스 손실 로그용). 비어 있으면 그대로 둡니다. */
        void recordSubmittedEventMarker( const utf8* pMarker );

        /** @brief 파이프라인 캐시를 초기화합니다. */
        [[nodiscard]] bool initializePipelineCache();
        /** @brief 파이프라인 캐시를 디스크에 저장하고 정리합니다(종료). */
        void savePipelineCache();
        /** @brief 파이프라인 캐시 전체를 바이트로 냅니다(`RHIPipelineCacheFile`). 어느 스레드에서나 부른다 — 캐시는 내부 동기화이고, 주기 저장의 워커가 도는 동안 장치 · 캐시는 바뀌지 않는다. */
        [[nodiscard]] bool serializePipelineCache( vector<uint8>& outBytes );
        /** @brief 주기가 지났으면 캐시 크기를 물어 저장할지 봅니다(`RHIPipelineCacheFile::saveIfDue`). 프레임 시작이 부른다. */
        void savePipelineCacheIfDue();

        /** @brief 불투명 버퍼 핸들로 VulkanBufferRecord 를 찾습니다. */
        VulkanBufferRecord*       resolveAllocatedBuffer( RHIBufferHandle handle );
        const VulkanBufferRecord* resolveAllocatedBuffer( RHIBufferHandle handle ) const;
        /**
         * @brief 링 상수 버퍼의 `slot` 슬롯에 씁니다. 칸 크기는 레코드(`VulkanBufferRecord::_cbSlotSize`)에서 읽는다 — 링 상수 버퍼가 아니면 아무것도 하지 않는다.
         * @details 만들 때 크기를 넘는 쓰기는 자른다. 자르지 않으면 다음 슬롯(다음 프레임의 값)까지 덮어쓴다.
         */
        void writeConstantBufferSlot( RHIBufferHandle buffer, uint32 slot, uint32 offset, const void* pData, uint32 size );
        /** @brief 링이 넘어온 슬롯에 옛 값이 남은 상수 버퍼를 마지막 값으로 채웁니다(`RHIConstantBufferMirror`). 슬롯의 펜스를 지난 뒤 부릅니다. */
        void fillConstantBufferSlot();
        /** @brief 불투명 텍스처 핸들로 VulkanTextureRecord 를 찾습니다. */
        VulkanTextureRecord*       resolveTexture( RHITextureHandle handle );
        const VulkanTextureRecord* resolveTexture( RHITextureHandle handle ) const;

        /** @brief 텍스처 배열 세트(set 1: 무제한 텍스처 배열과 immutable sampler)를 확보합니다. */
        [[nodiscard]] bool ensureTextureSet();
        /** @brief 정적 샘플러, 세트 레이아웃 2개, 파이프라인 레이아웃, 풀(텍스처용 1개와 프레임별 슬롯용), 더미 UBO 를 만듭니다. */
        [[nodiscard]] bool createDescriptorResources();
        /** @brief 파이프라인 레이아웃의 푸시 상수 · 슬롯 세트가 보이는 스테이지입니다. 레이아웃과 `vkCmdPushConstants` 가 같은 값을 써야 합니다. */
        [[nodiscard]] uint32 getAllShaderStages() const;
        /** @brief 텍스처 배열(set 1 binding 0)의 원소 하나를 갱신합니다. */
        void writeBindlessTextureSlot( RHIDescriptorIndex index, VkImageView view, uint32 imageLayout ) SW_REQUIRES_LOCK( _bindless._mutex );
        /** @brief 링 슬롯 @p slot 의 텍스처 세트 원소 @p index 하나에 씁니다(산 번호 다시 쓰기 — 링이 그 슬롯에 들어온 직후에만, `flushBindlessRingSlot`). */
        void writeBindlessTextureSlotAt( uint32 slot, RHIDescriptorIndex index, VkImageView view, uint32 imageLayout );
        /** @brief 텍스처 @p texture 를 샘플할 뷰와 그 시점 레이아웃을 줍니다(깊이는 DEPTH 단일 aspect 뷰와 DEPTH_STENCIL_READ_ONLY). 없으면 false 입니다. */
        [[nodiscard]] bool tryGetBindlessSampleView( RHITextureHandle texture, VkImageView& outView, uint32& outLayout );
        /** @brief 링이 @p slot 에 들어온 직후(펜스 뒤, 기록 전) 그 슬롯 세트에 예약된 다시 쓰기를 씁니다. */
        void flushBindlessRingSlot( uint32 slot );
        /** @brief 이번 기록 슬롯의 텍스처 세트입니다. */
        VkDescriptorSet getTextureSet( uint32 slot ) const { return _arrTextureSet[slot % constant::render::kMaxFrameCountInFlight]; }
        /** @brief 텍스처 세트가 있는지(네이티브 bindless) 입니다. */
        bool hasTextureSet() const { return _arrTextureSet[0] != nullptr; }
        /** @brief RW 텍스처 배열(set 1 binding 3)의 원소 하나를 갱신합니다(GENERAL 레이아웃). */
        void writeBindlessStorageImageSlot( RHIDescriptorIndex index, VkImageView view ) SW_REQUIRES_LOCK( _bindless._mutex );
        /** @brief 링 슬롯 @p slot 의 RW 텍스처 원소 @p index 하나에 씁니다(`writeBindlessTextureSlotAt` 의 스토리지 이미지 짝). */
        void writeBindlessStorageImageSlotAt( uint32 slot, RHIDescriptorIndex index, VkImageView view );
        /**
         * @brief 풀 묶음에서 슬롯 세트(set 0) 하나를 할당합니다. 풀이 차면 다음 풀을 만듭니다(상한 없음). 풀 · 세트를 만들지 못하면(장치 메모리 부족) 멈춥니다 — 앞 세트로 그리지 않습니다.
         * @details 락이 없다. 풀 묶음은 커맨드 버퍼 하나(기록 스레드 하나)의 것이다.
         */
        VkDescriptorSet allocateSlotSet( DescriptorPoolSet& poolSet );
        /** @brief 슬롯 세트 풀 하나를 만듭니다(kSlotSetsPerPool 개의 세트이며, 세트마다 b/t/u 슬롯을 모두 담습니다). */
        VkDescriptorPool createSlotPool();
        /** @brief 풀 묶음의 풀을 모두 비웁니다. 그 버퍼의 GPU 펜스가 지난 뒤에만 부릅니다(프레임 링 슬롯 대기 뒤, 재사용 풀 반환 뒤). */
        void resetDescriptorPoolSet( DescriptorPoolSet& poolSet );
        /** @brief 풀 묶음의 풀을 모두 파괴합니다(shutdown). */
        void destroyDescriptorPoolSet( DescriptorPoolSet& poolSet );
        /** @brief 디바이스 프레임 스트림이 이번 링 슬롯에서 쓰는 풀 묶음입니다. */
        DescriptorPoolSet& getCurrentFrameDescriptorPoolSet() { return _arrFrameDescriptorPoolSet[getFrameSlot() % constant::render::kMaxFrameCountInFlight]; }
        /** @brief SRV/CB 번호의 원본 버퍼와 구간입니다(구간 등록이 아니면 오프셋 · 크기 0 — 버퍼 전체). 락 없이 고정 읽기 표를 본다(`_arrBufferReadSlice`). */
        RHIBufferSlice bindlessSourceSliceAt( RHIDescriptorIndex index ) const;
        /** @brief UAV 번호의 원본 버퍼입니다(없거나 RW 텍스처면 0). 락 없이 고정 읽기 표를 본다(`_arrUAVBufferReadSlot`). */
        RHIBufferHandle uavSourceBufferAt( RHIDescriptorIndex index ) const;
        /** @brief 번호 @p index 의 읽기 표 칸에 @p buffer 를 공개합니다(0 이면 비운다). `_bindless._mutex` 를 배타로 쥔 등록 · 해제가 부른다. */
        void publishBufferReadSlot( RHIDescriptorIndex index, bool bUAV, RHIBufferHandle buffer, uint32 sliceOffset = 0, uint32 sliceSize = 0 );
        /** @brief 지금 열려 있는 프레임 세그먼트 버퍼입니다. 프레임 밖이면 VK_NULL_HANDLE 입니다. */
        VkCommandBuffer currentCommandBuffer() const;
        /** @brief 리스트 전용 (풀, 버퍼) 쌍을 빌립니다. 풀이 비어 있으면 새로 만듭니다. */
        CommandListEntry acquireCommandListEntry();
        /** @brief 빌린 쌍을 GPU 펜스를 통과한 뒤 재사용 풀로 돌려보냅니다. */
        void releaseCommandListEntryDeferred( CommandListEntry&& entry );
        /** @brief 프레임 스트림의 새 세그먼트를 열고 기록 상태 · 뷰포트 · 시저를 다시 깝니다(`executeCommandList` · `submitFrameJobNow` 가 함께 쓴다). 못 열면 프레임을 멈춘다. */
        void openNextFrameSegment();
        /** @brief 지금 프레임 버퍼에 백버퍼 전체 뷰포트 · 시저를 겁니다(`beginFrame` · `openNextFrameSegment`). */
        void setFullBackBufferViewport();
        /**
         * @brief 대기 중인 그래픽스 버퍼(`_frameSubmitQueue`)를 곧바로 그래픽스 큐에 냅니다. 남은 acquire 대기와 비동기 컴퓨트 대기를 이 제출이 기다리고, @p signal 이 있으면 신호합니다.
         * @details 즉시 모드 비우기 · 포크 · 조인이 함께 쓴다. 부르는 쪽이 큐 락을 쥐지 않는다.
         */
        void submitPendingGraphics( VkSemaphore signal );
        /** @brief 지금 세그먼트를 닫아 대기열에 넣고 대기열을 곧바로 큐에 낸 뒤 새 세그먼트를 엽니다. @p signal 은 `submitPendingGraphics` 와 같다. */
        void submitFrameJobNow( VkSemaphore signal );

        /** @brief 이미지 레이아웃을 배리어로 전환합니다. */
        void transitionImageLayout( VkCommandBuffer cmd, VkImage image, uint32 oldLayout, uint32 newLayout, uint32 aspect );
        /** @brief 레이아웃 전이 하나의 이미지 배리어(모든 밉 · 면)와 그 앞뒤 단계를 쓰임 표(`VulkanRHIBarrier::kArrImageUse`)에서 채웁니다. 표에 없는 레이아웃이면 멈춘다. */
        static void fillImageLayoutBarrier( VkImage image, uint32 oldLayoutU32, uint32 newLayoutU32, uint32 aspectU32, VkImageMemoryBarrier& barrier, VkPipelineStageFlags& sourceStage,
                                            VkPipelineStageFlags& destinationStage );
        /** @brief 프레임 밖 기록이면 @p cmd 가 처음 바꾼 @p image 의 옛 레이아웃을 버린 프레임 기록에 적습니다(다음 `beginFrame` 이 되돌린다). 프레임 안이면 아무것도 하지 않는다. */
        void rememberDroppedFrameLayout( VkCommandBuffer cmd, VkImage image, const RHITrackedSubresourceState<uint32>& layoutBefore );
        /**
         * @brief 전송 리스트 @p cmd 에 텍스처를 추적 레이아웃에서 @p detourLayout 으로(@p bLeave) 또는 그 반대로 옮기는 배리어를 기록합니다. 추적 값은 바꾸지 않는다.
         * @details 레이아웃이 서브리소스마다 갈라졌으면 서브리소스마다 낸다. 같은 레이아웃이어도 접근 순서를 위해 배리어를 낸다. 단계 · 접근은 두 레이아웃의 쓰임 표(`VulkanRHIBarrier`)가 정한다.
         */
        void recordTemporaryLayoutTransition( VkCommandBuffer cmd, const VulkanTextureRecord& record, uint32 aspect, uint32 detourLayout, bool bLeave );
        /**
         * @brief 되읽기 버퍼로 가는 복사를 @p cmd 에 기록하고, 그 바이트를 호스트가 읽게 하는 TRANSFER → HOST 장벽까지 잇습니다. 버퍼 · 텍스처 되읽기가 모두 이 함수를 지난다.
         * @details 펜스 신호의 두 번째 접근 범위에는 호스트 읽기가 들지 않아 펜스 대기만으로는 복사 결과가 호스트에 보인다는 보장이 없다. 장벽이 destinationStage HOST · dstAccess HOST_READ 를 준다.
         *          @p recordCopy 가 복사 명령(`vkCmdCopyBuffer` · `vkCmdCopyImageToBuffer`)을 기록한다.
         *          https://registry.khronos.org/vulkan/specs/latest/html/vkspec.html#synchronization-fences-signaling
         */
        template <typename TRecordCopy>
        static void recordReadbackCopy( VkCommandBuffer cmd, VkBuffer readback, uint64 offset, uint64 size, TRecordCopy&& recordCopy )
        {
            recordCopy();
            recordHostReadBarrier( cmd, readback, offset, size );
        }
        /** @brief `recordReadbackCopy` 의 장벽 몸통입니다(TRANSFER_WRITE → HOST_READ). 되읽기 복사는 `recordReadbackCopy` 로만 기록한다. */
        static void recordHostReadBarrier( VkCommandBuffer cmd, VkBuffer readback, uint64 offset, uint64 size );
        /**
         * @brief 텍스처를 `targetLayout` 으로 전이합니다. 확인, 배리어, 기록이 한 덩어리입니다.
         * @details "현재 레이아웃을 읽고, 배리어를 쏘고, 레코드를 갱신" 하는 세 동작을 호출 지점에서 따로 하지 않는다.
         *          병렬 패스 기록에서 그 셋이 갈라지면 두 스레드가 같은
         *          "이전 레이아웃" 을 보고 각자 배리어를 쏘거나, 한쪽이 이미 바꿔 놓은 뒤라 실제
         *          레이아웃과 기록이 어긋난다. `vkQueueSubmit` 이 "이 이미지가 X 레이아웃일 것으로
         *          기대했는데 아니다" 라며 거부한다.
         *          세 동작은 `RHITrackedState::transitionTo` 의 비교 교환 하나다 — 이긴 워커만 배리어를 쏜다(락 없음).
         * @note 이미 그 레이아웃이면 아무것도 하지 않습니다.
         */
        void transitionTextureLayout( VkCommandBuffer cmd, VulkanTextureRecord& record, uint32 targetLayout, uint32 aspect, const RHISubresourceRange& range = RHISubresourceRange{} );
        /**
         * @brief 여러 텍스처를 옮깁니다(`transitionTextureLayout` 의 묶음 — 단일도 이 길이다). 앞 · 뒤 단계 쌍마다 `vkCmdPipelineBarrier` 한 번이다.
         * @details 원소마다 레코드 레이아웃을 비교 교환으로 옮기고, 이긴 것의 이미지 배리어만 모은다. 단계 마스크는 호출 하나의 모든 배리어에 걸리므로(명세 vkCmdPipelineBarrier)
         *          단계가 다른 전이는 따로 낸다(`VulkanRHIBarrier::StagePairBatch`). 이미 그 레이아웃이면 건너뛴다.
         */
        void transitionTextureLayouts( VkCommandBuffer cmd, const VulkanLayoutRequest* pRequest, uint32 count );
        /**
         * @brief 힙에 겹쳐 놓은 @p record 를 이제부터 쓴다고 기록합니다(`IRHICommandList::beginTextureAlias`). 같은 바이트를 쓴 앞 이미지의 일이 끝난 뒤에 이 이미지를 쓰고, 내용은 버린다.
         * @details 앨리어스 사이의 쓰기는 메모리 의존으로 갈라야 하고, 다른 앨리어스가 쓴 이미지는 UNDEFINED 에서 옮겨야 한다(Vulkan 명세 Memory Aliasing —
         *          https://raw.githubusercontent.com/KhronosGroup/Vulkan-Docs/main/chapters/resources.adoc). 추적 레이아웃은 그대로 두고 UNDEFINED → 추적 레이아웃 전이로 내용을 버린다
         *          (추적이 UNDEFINED 면 다음 전이가 이미 UNDEFINED 에서 출발한다). DX12 는 앞 리소스를 특정하지 않는 앨리어싱 배리어다.
         */
        void beginImageAlias( VkCommandBuffer cmd, VulkanTextureRecord& record, uint32 aspect );
        /** @brief 계약 포맷(`constant::render::kOffscreenColorFormat`)의 공용 오프스크린 VkRenderPass 를 확보합니다. */
        [[nodiscard]] bool ensureOffscreenRenderPass();
        /** @brief 오프스크린 텍스처용 프레임버퍼를 만듭니다. */
        [[nodiscard]] bool createOffscreenFramebuffer( VulkanTextureRecord& record );
        /**
         * @brief 소유 묶음 @p owned 를 지금 기록 중인 프레임의 펜스 뒤에 놓습니다. 실행 중인 커맨드 버퍼가 아직 가리킬 수 있는 프레임버퍼 · 뷰 · 파이프라인을 여기로 옮깁니다.
         * @details 해제 대리자가 묶음을 쥐고 있다가 큐가 그 대리자를 버릴 때 묶음이 사라진다(`RHIReleaseQueue::makeKeepAlive`). 대리자는 복사되므로 묶음은 `shared_ptr` 로 든다.
         */
        template <typename TOwned>
        void releaseAfterFence( TOwned&& owned )
        {
            enqueueGPURelease( RHIReleaseQueue::makeKeepAlive( make_shared<std::decay_t<TOwned>>( std::forward<TOwned>( owned ) ) ) );
        }
        /** @brief 파이프라인용 VkRenderPass 를 확보합니다. 컬러 첨부 수 @p colorCount 는 앞단이 정규화한 값(`RHICompiledGraphicsStages::_renderTargetCount`, 첨부 상한으로 자른 것)이다. */
        VkRenderPass ensurePipelineRenderPass( const RHIPipelineStateDesc& desc, uint32 colorCount );
        /** @brief 합성 프레임버퍼를 확보합니다. */
        [[nodiscard]] bool ensureCompositeFramebuffer( const VulkanRHIRenderPassCache::CompositeKey& key, VulkanRHIRenderPassCache::CompositeRecord& outRecord );
        /** @brief 이 텍스처를 쓰는 합성 프레임버퍼를 캐시에서 빼서 GPU 펜스 뒤에 파괴합니다. */
        void destroyCompositeFramebuffersUsing( RHITextureHandle texture );
        /**
         * @brief usageFlags 로 VkBuffer 를 만듭니다. @p cbSlotSize 는 링 상수 버퍼의 프레임 칸 크기(아니면 0)로, 레코드를 표에 넣기 전에 적는다.
         * @param placement 메모리 자리 — CPU 가 매핑하는 버퍼(상수 링 · 스테이징 · 읽기)만 호스트 자리, GPU 가 그리며 읽는 정적 자원은 `DeviceLocal` 이다(호스트 메모리에서 그리면
         *        디스크리트 GPU 가 PCIe 로 읽는다). 내용은 부르는 쪽이 스테이징 복사로 올린다(`VulkanRHIDevice::uploadDeviceLocal`).
         * @param pName 할당의 진단 이름입니다(종료 때 남은 할당 보고가 이 이름을 보인다).
         */
        RHIBufferHandle createVulkanBuffer( uint64 sizeBytes, uint32 usageFlags, uint32 cbSlotSize, VulkanBufferMemory placement, const utf8* pName );
        /** @brief @p pData 를 @p destination 의 구간으로 올리는 복사를 업로드 커맨드버퍼에 기록합니다(`VulkanStagedUploads::record`) — 아무 스레드나 부른다. 도착 구간을 넘으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool recordUploadCopy( const void* pData, uint64 sizeBytes, RHIBufferHandle destination, uint64 destinationOffset );
        /** @brief 쌓인 업로드를 꺼내 그 버퍼를 이번 제출 맨 앞에 두고 돌려받기를 이 제출을 덮는 프레임 펜스 뒤로 겁니다(프레임 안 제출 둘이 쓴다). */
        void prependStagedUploads();
        /** @brief 이 스레드가 지금 프레임 스트림을 기록하는 렌더 스레드면 true 입니다(렌더 스레드가 없으면 부르는 스레드가 그 자리) — 그때만 구조 버퍼 갱신을 프레임 스트림에 바로 기록한다(앞뒤 그리기와 기록 순서 그대로). */
        bool isRecordingFrameOnThisThread() const;
        /** @brief `_listDroppedFrameLayout` 의 기록을 텍스처 레코드에 되돌리고 비웁니다. 새 프레임의 기록이 시작되기 전에만 부릅니다. */
        void restoreDroppedFrameLayouts();

        /**
         * @brief 전송 전용 커맨드 풀과 업로드 · 되읽기 스테이징 링을 만듭니다.
         * @param desc 업로드 링(`_stagingRingBytes`), 되읽기 링(`_readbackRingBytes`), 링보다 큰 한 장의 상한(`_stagingDedicatedMaxBytes`, 두 링에 같이)을 읽습니다.
         *             링 용량이 0 이면 오류를 남기고 false 입니다(기본값으로 바꾸지 않는다).
         */
        [[nodiscard]] bool initializeTransfers( const RHIDeviceDesc& desc );
        /** @brief 남은 전송 작업, 전송을 기다리던 해제, 링, 풀을 놓습니다. GPU 가 쉰 뒤(종료 2단계 뒤)에 부릅니다. */
        void shutdownTransfers();
        /** @brief @p ring 에 @p capacityBytes 의 호스트 가시 버퍼를 만들어 영속 매핑하고 메모리 추적기의 Staging 항목에 올립니다. 단독 상한은 @p dedicatedMaxBytes 입니다. */
        [[nodiscard]] bool createStagingRing( VulkanStagingRing& ring, uint64 capacityBytes, uint64 dedicatedMaxBytes, uint32 usageFlags, const utf8* pName );
        /** @brief 링 버퍼와 단독 버퍼를 놓고 구간 할당기를 비웁니다. 없는 링이면 아무것도 하지 않습니다. */
        void destroyStagingRing( VulkanStagingRing& ring );
        /**
         * @brief @p capacityBytes 의 호스트 가시 버퍼를 만들어 영속 매핑하고 메모리 추적기의 Staging 항목에 올립니다(링과 단독 버퍼가 같이 쓴다).
         * @return 만들었으면 true. 실패하면 이유를 로그로 남기고 만든 것을 놓은 뒤 false 이며 두 출력은 비어 있다.
         */
        [[nodiscard]] bool createMappedStagingBuffer( uint64 capacityBytes, uint32 usageFlags, const utf8* pName, VulkanStagingBuffer& outBuffer );
        /** @brief `createMappedStagingBuffer` 로 만든 버퍼를 놓고 메모리 추적기에서 내립니다. 비어 있으면 아무것도 하지 않습니다. 두 칸을 비웁니다. */
        void destroyMappedStagingBuffer( VulkanStagingBuffer& rBuffer );
        /**
         * @brief @p ring 에서 구간을 잡습니다. 차 있으면 끝난 전송을 한 번 걷은 뒤 다시 봅니다. 기다리지 않습니다.
         * @details 할당 결과를 제출 결과로 옮기고 못 받은 구간을 놓고 이유를 남기는 곳은 `RHIStagingAllocator::completeAllocation` 하나다(잃은 장치면 Full 도 Rejected). 단독 구간이면 그 크기의
         *          일회성 버퍼를 만들어 붙인다(앞선 단독 버퍼가 남아 있으면 먼저 지운다 — 할당기가 새 단독 구간을 내줬다면 앞 구간은 이미 돌아왔다).
         *          Rejected 면 이유를 로그로 남기고 잡은 구간은 놓는다. 어느 스레드에서나, 전송 락 밖에서 부른다.
         */
        [[nodiscard]] RHISubmitResult allocateStagingSpan( VulkanStagingRing& ring, uint64 sizeBytes, uint32 usageFlags, const utf8* pCaller, RHIStagingSpan& outSpan );
        /** @brief 할당기가 단독 구간을 돌려받았으면(`hasLiveDedicated` 거짓) @p ring 의 단독 버퍼를 지웁니다. `retireFinishedTransfers` 가 부릅니다. */
        void destroyIdleDedicatedBuffer( VulkanStagingRing& ring );
        /**
         * @brief 놀고 있는 전송 작업을 꺼내(없으면 만들어) 기록을 시작합니다.
         * @param bCopyQueue 참이면 복사 큐 작업이다(`_copyQueue` 가 있을 때만). 복사 버퍼와 acquire 버퍼를 함께 연다. 종류마다 놀고 있는 목록이 따로다.
         */
        [[nodiscard]] bool beginTransferJob( VulkanTransferJob& outJob, bool bCopyQueue ) SW_REQUIRES_LOCK( _transferMutex );
        /**
         * @brief 기록을 끝내고 큐 락 안에서 제출한 뒤, 같은 락 안에서 시리얼을 매깁니다(계약 5). 완료를 기다리지 않습니다.
         * @details 그래픽스 큐 작업은 작업의 펜스와 함께 `submitToGraphicsQueue` 로 낸다. 복사 큐 작업은 복사 타임라인에 다음 값을 신호하고, acquire 버퍼를 같은 락 안에서
         *          `_listPendingAcquire` 에 넣는다. 그래서 이 뒤의 어느 그래픽스 큐 제출도 acquire 보다 앞서 이 텍스처를 만지지 못한다.
         * @return 시리얼입니다. 제출하지 못했으면 결과를 보고하고 작업을 돌려놓은 뒤 0 입니다. `_transferMutex` 를 쥐고 부릅니다.
         */
        [[nodiscard]] uint64 submitTransferJob( VulkanTransferJob& job, const utf8* pWhere );
        /**
         * @brief 텍스처 전체 업로드를 복사 큐로 낼지 정합니다. 복사 큐가 있고, 모든 서브리소스가 UNDEFINED 이며, 앞선 쓰기 전송이 없을 때만 참입니다(DX12 `shouldUploadOnCopyQueue` 와 같은 범위).
         * @details 처음 쓰는 이미지는 어느 패밀리든 이전 없이 소유할 수 있다(명세: 내용이 필요 없으면 이전을 건너뛴다). 그래서 복사 큐 쪽 release 하나와 그래픽스 큐 쪽 acquire 하나면 된다.
         *          두 번째 쓰기부터는 그래픽스 큐가 읽는 중일 수 있어 그래픽스 큐에 낸다.
         */
        [[nodiscard]] bool shouldUploadOnCopyQueue( const VulkanTextureRecord& record ) const;
        /** @brief 복사 큐의 풀과 두 타임라인 세마포어를 놓고 `_copyQueue` 를 비웁니다(없는 것은 건너뛴다). 만들다 실패했을 때와 `shutdownTransfers` 가 부른다. */
        void destroyCopyQueueObjects() SW_EXCLUDES_LOCK( _transferMutex );
        /**
         * @brief 그래픽스 큐의 모든 `vkQueueSubmit` 이 거치는 곳입니다. 복사 큐 업로드의 acquire 가 쌓였으면 그 배치(`VulkanRHIBarrier::QueueAcquireSubmit`)를 @p pSubmitInfo 앞에 낸다.
         * @details acquire 배치는 복사 타임라인을 ALL_COMMANDS 에서 기다리고 acquire 배리어의 뒤 범위가 새 레이아웃의 쓰임이라, 뒤 배치가 이 텍스처를 만지는 일은 복사 뒤로 밀린다
         *          (DX12 `waitForCopyQueue` 자리). @p pSubmitInfo 가 null 이면 acquire 배치만 낸다(낼 것이 없고 펜스도 없으면 아무것도 하지 않는다). 잃은 장치면 내지 않는다.
         * @return VkResult 입니다(헤더가 Vulkan 헤더를 포함하지 않아 정수로 돌려준다).
         */
        [[nodiscard]] int32 submitToGraphicsQueue( const VkSubmitInfo* pSubmitInfo, VkFence fence ) SW_REQUIRES_LOCK( _queueMutex );
        /** @brief 펜스를 지난 작업을 놀고 있는 작업 목록으로 옮깁니다. @p job 은 빈 채 남는다. */
        void recycleTransferJob( VulkanTransferJob&& job );
        /**
         * @brief 펜스를 지난 전송을 앞에서부터 걷어 워터마크를 올리고, 전송을 기다리던 해제를 프레임 해제 큐로 넘깁니다. 기다리지 않습니다.
         * @details 어느 스레드에서나 부른다(`pollTransfer`, 링이 찬 제출, `beginFrame`). 펜스는 하나씩 확인하므로 앞의 것이 늦게 끝나면 뒤가 끝나도 워터마크는 거기서 멈춘다.
         */
        void retireFinishedTransfers();

    private:
    public:
        [[nodiscard]] AsyncLoadState pollTransfer( RHITransferTicket ticket ) override;
        [[nodiscard]] bool           takeTextureReadback( RHITransferTicket ticket, vector<uint8>& outBytes ) override;
        void                         discardTextureReadback( RHITransferTicket ticket ) override;

        // 아래는 기반(`IRHIDevice`)이 protected 로 둔 백엔드 훅이다 — 기반과 같은 가시성이다. 부르는 쪽은 공통 입구(`beginFrame` · `createBuffer` 등)다.
    protected:
        /** @brief 종료 3단계입니다. 프레임 스트림 컨텍스트를 해제하고 살아 있는 커맨드 리스트를 분리합니다. */
        void detachCommandRecordingInternal() override;
        /** @brief GPU 가 끝날 때까지 기다리고(`waitForQueuesIdle`) 지연 해제 큐를 비웁니다. */
        bool waitIdleInternal() override;
        /**
         * @brief `VK_EXT_memory_budget` 으로 이 프로세스의 힙별 사용량과 예산을 채웁니다. 사용량은 모든 힙의 합이고, 예산은 DEVICE_LOCAL 힙의 합입니다.
         * @details 디바이스가 확장을 지원하지 않으면 false 입니다(드라이버 값은 "모름").
         */
        [[nodiscard]] bool           queryGPUMemoryBudgetInternal( RHIMemoryBudget& outBudget ) override;
        [[nodiscard]] IRHISwapChain* createSwapChainInternal( const RHISwapChainDesc& desc ) override;
        void                         resizeSwapChainInternal( IRHISwapChain& swapChain, RHILogicalExtent extent ) override;
        void                         destroySwapChainInternal( IRHISwapChain& swapChain ) override;
        [[nodiscard]] bool           prepareSwapChainImageInternal( IRHISwapChain& swapChain ) override { return useSwapChain( &swapChain, nullptr ) != nullptr; } // 획득은 기록하지 않는다 — 부르는 쪽이 렌더 패스 안일 수 있다(VUID-vkCmdPipelineBarrier-None-07889)
        /** @brief 프레임을 엽니다(펜스 대기, 스왑체인 이미지 획득, 커맨드 버퍼 기록 시작). */
        void beginFrameInternal() override;
        void collectBindlessOccupancy( RHIBindlessSpaceOccupancy& outValue ) const override;
        /** @brief 프레임을 닫습니다(vkQueueSubmit, bPresent 면 vkQueuePresentKHR). */
        void endFrameInternal( bool bVsync, bool bPresent ) override;
        /** @brief 커맨드 리스트를 프레임 스트림의 제출 순서에 연결합니다. 즉시 모드면 바로 제출합니다. */
        void executeCommandListInternal( IRHICommandList* pCmdList ) override;
        /** @brief 그래픽스 일을 큐에 내며 세마포어를 신호하고, 두 번째 큐가 그것을 기다려 리스트를 실행한 뒤 다른 세마포어를 신호합니다. 그 세마포어의 번호를 돌려준다. */
        RHIQueueSyncPoint submitAsyncComputeInternal( IRHICommandList* pCmdList ) override;
        /** @brief 표면을 잃었다(Android `APP_CMD_TERM_WINDOW`) — GPU 를 쉬게 하고 스왑체인 · 표면을 놓습니다. */
        void releaseSurfaceInternal() override;
        /** @brief 표면이 돌아왔다 — 새 네이티브 창으로 표면을 다시 짓고 다음 프레임에 스왑체인을 다시 만듭니다. */
        [[nodiscard]] bool            restoreSurfaceInternal() override;
        RHIPipelineStateHandle        createPipelineStateNative( const RHIPipelineStateDesc& desc, const RHICompiledGraphicsStages& stages ) override;
        RHIPipelineStateHandle        createComputePipelineStateNative( const RHICompiledShaderStage& computeStage, string_view label ) override;
        [[nodiscard]] bool            destroyPipelineStateNative( RHIPipelineStateHandle pso, RHIReleasedResource& outReleased ) override;
        RHIBufferHandle               createBufferNative( const RHIBufferDesc& desc ) override;
        [[nodiscard]] uint64          findBufferAccessBytesNative( RHIBufferHandle buffer ) const override;
        void                          writeConstantBufferSliceNative( const RHICheckedBufferWrite& write ) override;
        [[nodiscard]] RHISubmitResult updateBufferRegionsNative( const RHICheckedBufferRegions& regions ) override;
        [[nodiscard]] RHISubmitResult fillBufferNative( const RHICheckedBufferFill& write ) override;
        [[nodiscard]] bool            destroyBufferNative( RHIBufferHandle buffer, RHIReleasedResource& outReleased ) override;
        [[nodiscard]] bool            readReadbackBufferNative( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination ) override;
        RHITextureHandle              createTextureNative( const RHITextureDesc& desc ) override;
        RHITextureAllocationInfo      getTextureAllocationInfoNative( const RHITextureDesc& desc ) const override;
        RHITransientHeapHandle        createTransientHeapNative( uint64 sizeBytes ) override;
        [[nodiscard]] bool            destroyTransientHeapNative( RHITransientHeapHandle heap ) override;
        void                          setTextureDebugNameNative( RHITextureHandle texture, const utf8* pName ) override;
        [[nodiscard]] bool            destroyTextureNative( RHITextureHandle texture, RHIReleasedResource& outReleased ) override;
        // 전송(비동기): 업로드 · 되읽기 링에 놓고 전송 작업(커맨드 버퍼 + 펜스)으로 내며 기다리지 않는다. 완료는 pollTransfer 가 펜스 줄의 연속 구간 워터마크로 본다.
        [[nodiscard]] bool              pollTextureTransferReadyNative() override;
        [[nodiscard]] RHITransferSubmit submitTextureUploadNative( const RHICheckedTextureUpload& upload ) override;
        [[nodiscard]] RHITransferSubmit submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& upload ) override;
        [[nodiscard]] RHITransferSubmit submitTextureReadbackNative( const RHICheckedTextureReadback& checked ) override;
        RHITextureSRVIndex              registerBindlessTextureNative( RHITextureHandle texture ) override;
        [[nodiscard]] bool              rebindBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override;
        RHITextureSRVIndex              reserveBindlessTextureIndexNative() override;
        [[nodiscard]] bool              activateReservedBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override;
        [[nodiscard]] uint64            findAllocationBytesNative( RHIBufferHandle buffer ) const override;
        [[nodiscard]] uint64            findAllocationBytesNative( RHITextureHandle texture, const RHITextureDesc& desc ) const override;
        [[nodiscard]] bool              describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const override;
        [[nodiscard]] bool              unregisterBindlessTextureNative( RHITextureSRVIndex index ) override;
        RHIBufferSRVIndex               registerBindlessBufferSRVNative( RHIBufferHandle buffer ) override;
        RHIBufferSRVIndex               registerBindlessBufferSRVNative( const RHIBufferSlice& slice ) override;
        [[nodiscard]] bool              unregisterBindlessResourceNative( RHIBufferSRVIndex index ) override;
        RHIUnorderedAccessIndex         registerBindlessBufferUAVNative( RHIBufferHandle buffer ) override;
        RHIUnorderedAccessIndex         registerBindlessTextureUAVNative( RHITextureHandle texture ) override;
        [[nodiscard]] bool              unregisterBindlessUAVNative( RHIUnorderedAccessIndex index ) override;

    private:
        /** @brief @p desc 의 이미지 생성 서술을 채웁니다. 형태 · 형식 · 깊이 형식이 맞지 않으면 이유를 남기고 false 입니다(`createTexture` 와 할당 크기 묻기가 같은 서술을 쓴다). */
        [[nodiscard]] bool populateImageCreateInfo( const RHITextureDesc& desc, VkImageCreateInfo& outInfo ) const;
        /**
         * @brief 이미지 · 메모리 · 뷰 · 레코드를 만듭니다. @p pHeap 이 있으면 그 힙 메모리의 @p offsetBytes 에 묶고(placed — 레코드가 힙 참조를 든다), 없으면 자기 메모리를 잡는다.
         * @details `createTextureNative` 가 서술의 배치 칸(`RHITextureDesc::_placement`)에서 힙을 찾아 넘긴다(DX12 `createTextureResource` 와 같다).
         */
        RHITextureHandle createTextureResource( const RHITextureDesc& desc, const shared_ptr<VulkanRHIDevice::VulkanHeapMemory>& pHeap, uint64 offsetBytes );
        /** @brief 등록표에서 비운 텍스처 번호를 GPU 펜스 뒤에 더미로 되돌리고 빈 목록에 넣습니다(`_bindless._mutex` 를 쥔 채로 부릅니다). */
        void scheduleTextureBindlessIndexFree( RHIDescriptorIndex index );
        /** @brief 버퍼 인덱스(SRV/CB 또는 UAV)를 GPU 펜스 뒤에 프리리스트로 돌려보냅니다. 부르기 전에 원본 테이블은 비워 둡니다. */
        void deferFreeBufferIndex( RHIDescriptorIndex index, bool bUAV );
        /** @brief 현재 프레임 슬롯의 스테이징에서 sizeBytes 를 bump 할당합니다(부족하면 키우고 이전 버퍼는 펜스 뒤 해제). */
        bool allocateStructuredUploadStaging( uint64 sizeBytes, uint64& outOffset, VkBuffer& outBuffer );
        /** @brief 주 스왑체인이 HDR10 이면 마지막 마스터링 값(`_displayMetadata`)을 `vkSetHdrMetadataEXT` 로 알립니다 — 색 공간을 바꿀 때와 스왑체인을 다시 만들 때마다. */
        void applyHDRMetadata();
        /** @brief 주 창의 SDR 포맷이 바뀌었으면 다른 창의 스왑체인을 그 포맷으로 다시 짓습니다. 주 창을 다시 만든 뒤(GPU 가 쉴 때) 부른다. */
        void syncWindowSwapChainFormats();
        /**
         * @brief 큐 호출(`vkQueueSubmit` · `vkWaitForFences`)의 결과를 봅니다. 성공이면 아무것도 하지 않습니다.
         * @details 실패면 어디서(@p pWhere) · 무슨 `VkResult` 인지와 마지막으로 제출 순서에 넣은 패스(이벤트 마커)를 오류 로그로 남긴다.
         *          `VK_ERROR_DEVICE_LOST` 면 처음 한 번만 VK_EXT_device_fault 의 결함 정보(설명 · 주소 · 공급사 코드)를 덧붙인다(확장이 켜졌을 때).
         *          어느 스레드에서 불러도 된다(일회성 업로드는 로더 스레드에서 온다).
         * @param result `VkResult` 값(이 헤더는 vulkan.h 를 들이지 않아 정수로 받는다)
         */
        void reportQueueResult( int32 result, const utf8* pWhere );
        /**
         * @brief @p fence 가 신호할 때까지 기다립니다. 공통 GPU 대기(`IRHIDevice::waitForGPU`)를 쓴다 — 시한을 넘기거나 장치를 잃으면 장치 소실로 보고하고 false 다.
         * @param pWhat 무엇을 기다리는지(로그 · 장치 소실 원인 글)
         */
        [[nodiscard]] bool waitForFence( VkFence fence, const utf8* pWhat );
        /**
         * @brief 모든 큐(그래픽스 · 비동기 컴퓨트 · 복사)가 앞서 받은 일을 끝낼 때까지 기다립니다. `vkDeviceWaitIdle` 자리이고 시한은 `waitForFence` 와 같다.
         * @details `vkDeviceWaitIdle` 은 시한을 받지 않는다. 큐마다 빈 제출에 펜스를 달면 그 펜스는 제출 순서에서 앞선 모든 명령 뒤에 신호한다(사양 동기화 장 Fences).
         *          빈 제출도 `vkQueueSubmit` 이라 큐를 외부 동기화해야 한다(https://docs.vulkan.org/spec/latest/chapters/fundamentals.html#fundamentals-threadingbehavior).
         */
        [[nodiscard]] bool waitForQueuesIdle( const utf8* pWhat ) SW_REQUIRES_LOCK( _queueMutex );
        /** @brief 기기 로컬 버퍼 @p handle 에 첫 내용 @p pData 를 스테이징 복사로 올립니다(기다리지 않는다 — 렌더 스레드가 그 버퍼를 읽는 리스트보다 앞에 기록한다). 실패하면 버퍼를 놓고 0 입니다. */
        RHIBufferHandle uploadDeviceLocal( RHIBufferHandle handle, const void* pData, uint32 sizeBytes );

    private:
        // 꼭대기 셋은 부모를 위에 적는다. 종료(`shutdownInternal`)가 장치 → 메신저 → 서피스 → 인스턴스 차례로 놓는다. 종료를 거치지 않아도 소멸은 선언의 역순이라 자식이 부모보다 먼저 놓인다.
        VulkanOwned<VkInstance, std::nullptr_t>           _instance;
        VulkanOwned<VkDebugUtilsMessengerEXT, VkInstance> _debugMessenger;
        VkPhysicalDevice                                  _physicalDevice; ///< 인스턴스가 가진다(놓지 않는다)
        VulkanOwned<VkDevice, std::nullptr_t>             _device;
        VkQueue                                           _graphicsQueue;
        uint32                                            _graphicsQueueFamilyIndex;
        /**
         * @brief 그래픽스 큐 패밀리의 두 번째 큐(비동기 컴퓨트)입니다. 패밀리에 큐가 하나뿐이거나 컴퓨트 비트가 없으면 비어 있고 능력이 거짓이다.
         * @details 같은 패밀리라 큐 패밀리 소유권 이전(release/acquire 배리어)이 없다 — 다른 패밀리의 전용 컴퓨트 큐를 쓰려면 버퍼마다 이전이 필요하다(지금 길이 아니다).
         *          제출은 `_queueMutex` 로 그래픽스 큐와 같이 직렬화한다.
         */
        VkQueue _asyncComputeQueue;
        /**
         * @brief 전송 전용 큐 패밀리(TRANSFER 만)의 큐입니다. 처음 올리는 텍스처의 전체 업로드를 낸다(`shouldUploadOnCopyQueue`).
         * @details 그런 패밀리 · 타임라인 세마포어 · `vkGetSemaphoreCounterValue` 가 없으면 비어 있고 능력 `_bCopyQueue` 가 거짓이며 업로드는 그래픽스 큐로 간다.
         *          다른 패밀리라 업로드마다 소유권을 넘긴다(복사 큐 release, 그래픽스 큐 acquire). 제출은 `_queueMutex` 아래다.
         */
        VkQueue _copyQueue{ nullptr };
        uint32  _copyQueueFamilyIndex{ 0 };
        void*   _pGetSemaphoreCounterValue{ nullptr }; ///< PFN_vkGetSemaphoreCounterValue(1.2 코어). Android 로더는 1.1 까지만 내보내므로 장치에서 받는다

        /// @brief 창 하나의 서피스, 스왑체인, 백버퍼입니다. 이미지, 뷰, 프레임버퍼, 세마포어가 모두 여기 있습니다.
        VulkanRHISwapChain _swapChain;

        /**
         * @brief 논리 장치 위에 한 번 만들어 장치가 끝날 때까지 드는 객체입니다. 종료가 `VulkanHandleRelease::destroyMembers( _objects )` 한 줄로 비우고, 선언의 역순으로 놓입니다.
         * @details 장치 수명 핸들은 여기에 멤버로 더한다 — 그러면 종료의 해제 목록에 줄을 더하지 않아도 논리 장치보다 먼저 놓인다. 장치 소멸자에 맡기면 그때는 VkDevice 가 없다.
         *          렌더 스레드 역할이나 잠금으로 지키는 핸들(`_timestampPool` · `_listInFlightFence`, 업로드 · 전송 · GPU 시계의 풀)은 여기서 바깥 클래스의 잠금 이름을 댈 수 없어
         *          (`SW_GUARDED_BY`) 그 잠금 옆의 멤버로 두고 종료가 따로 비운다.
         */
        struct VulkanDeviceObjects
        {
            VulkanOwned<VkPipelineCache>       _pipelineCache;
            VulkanOwned<VkRenderPass>          _offscreenRenderPass;                               ///< 게임 뷰와 RT 드로우용 R8G8B8A8_UNORM 컬러 전용 패스
            VulkanOwned<VkSampler>             _arrStaticSampler[shaderslot::kStaticSamplerCount]; ///< binding_slots.hlsli 4 의 정적 샘플러 세트(set 1 immutable)
            VulkanOwned<VkDescriptorPool>      _descriptorPool;
            VulkanOwned<VkPipelineLayout>      _pipelineLayout;
            VulkanOwned<VkSampler>             _defaultSampler;
            VulkanOwned<VkImageView>           _bindlessDummyView; ///< `_bindlessDummyImage` 의 뷰 — 이미지는 이 묶음을 비운 뒤에 할당기가 놓는다
            VulkanOwned<VkDescriptorSetLayout> _slotSetLayout;     ///< set 0: 슬롯 세트(b 0..15 UBO, t 16..31 SSBO, u 32..47 SSBO)
            VulkanOwned<VkDescriptorSetLayout> _textureSetLayout;  ///< set 1: 텍스처 배열과 immutable sampler
            VulkanOwned<VkCommandPool>         _commandPool;       ///< 프레임 버퍼와 프레임 세그먼트용 풀이다. 렌더 스레드만 쓴다.
            /// @brief 그래픽스 큐의 acquire 배치가 같은 값을 신호하는 타임라인 세마포어입니다. 복사 큐 작업은 이 값이 `_copyValue` 에 이르면 끝났다(acquire 버퍼까지 다 돌았다).
            VulkanOwned<VkSemaphore> _acquireTimeline;
            /// @brief 복사 큐가 제출마다 다음 값을 신호하는 타임라인 세마포어입니다. 그래픽스 큐의 acquire 배치가 기다린다.
            VulkanOwned<VkSemaphore> _copyTimeline;
        };
        VulkanDeviceObjects _objects;

        mutex _oneShotMutex;
        /**
         * @brief 프레임 밖에서 제출하고 기다리는 GPU 시계 읽기(`readGPUClockNanos`) 전용 풀입니다. 텍스처 전송은 `_transferCommandPool` 을 쓴다.
         * @details 커맨드 풀은 외부 동기화 대상이다. 렌더 스레드 밖에서 부를 수 있어 렌더 스레드만 쓰는 `_commandPool` 과 나눈다.
         */
        VulkanOwned<VkCommandPool> _oneShotCommandPool SW_GUARDED_BY( _oneShotMutex );
        VulkanOwned<VkQueryPool> _clockQueryPool       SW_GUARDED_BY( _oneShotMutex ); ///< GPU 시계 읽기용 슬롯 하나다. 처음 읽을 때 만든다.
        VulkanStagedUploads                            _stagedUploads;                 ///< 다른 스레드 · 프레임 밖 업로드. 렌더 스레드가 그래픽스 큐에 낼 때 맨 앞에 둔다(`prependStagedUploads`)
        /**
         * @brief 큐를 쓰는 모든 호출(`vkQueueSubmit`, `vkQueuePresentKHR`, `waitForQueuesIdle` 의 빈 제출)을 보호합니다.
         * @details VkQueue 는 외부 동기화 대상이다. 렌더 스레드의 프레임 제출과 게임 스레드의 일회성 업로드 제출이 겹칠 수 있다.
         */
        mutable mutex _queueMutex;

        /// @brief 버린 프레임의 레이아웃 기록(`_listDroppedFrameLayout`)만 지킵니다. 레이아웃 자체는 레코드의 원자값이라 기록 경로가 잡지 않는다 — 프레임 밖 기록(드물다)만 잡는다.
        mutable mutex _droppedLayoutMutex;
        /**
         * @brief 시작되지 못한 프레임(최소화, 스왑체인 재생성 중)에 기록되다 버려진 리스트가 바꾼 레이아웃의 원래 값입니다.
         * @details 리스트가 제출되지 않으므로 `VulkanTextureRecord::_layout` 만 앞서 나간다. 다음 `beginFrame` 이 되돌린다.
         */
        vector<VulkanPendingLayout> _listDroppedFrameLayout SW_GUARDED_BY( _droppedLayoutMutex );
        /// @brief 리스트에 빌려주는 (풀, 버퍼) 쌍의 재사용 풀입니다. 펜스를 통과한 것만 들어 있습니다.
        mutable mutex                                  _commandListPoolMutex;
        vector<CommandListEntry> _listFreeCmdListEntry SW_GUARDED_BY( _commandListPoolMutex );
        /**
         * @brief 살아 있는 커맨드 리스트입니다(소유하지 않습니다). 종료할 때 연결을 끊어 줍니다.
         * @details 렌더 그래프가 리스트를 프레임을 넘겨 가지고 있으므로 디바이스가 먼저 종료될 수 있다. 끊지 않으면
         *          리스트 소멸자가 종료된 디바이스에 쌍을 반납하려 하고, 쌍의 풀이 누수되어 검증 레이어가 잡는다.
         *          DX12 와 DX11 도 같은 보호를 둔다.
         */
        RHILiveCommandListTracker<VulkanRHICommandContext> _liveCommandLists;
        StructuredUploadSlot                               _arrStructuredUploadSlot[constant::render::kMaxFrameCountInFlight];
        VulkanFrameSubmitQueue                             _frameSubmitQueue; ///< 이 프레임이 그래픽스 큐에 낼 것
        float32                                            _timestampPeriod;  ///< 타임스탬프 한 슬롯의 나노초(아래 `_timestampPool` 의 값)
        /// @brief 지금 기록 중인 프레임 세그먼트입니다. beginFrame 이 첫 세그먼트로 설정합니다.
        VkCommandBuffer _activeFrameBuffer;

        /**
         * @brief GPU 타임스탬프입니다. 링 슬롯마다 `constant::render::kMaxGPUTimestampSlot` 개의 슬롯을 씁니다.
         * @details 읽기는 `vkWaitForFences` 를 통과한 직후에 한다. 그 슬롯의 GPU 작업이 이미
         *          끝났음이 보장된 유일한 지점이라, 측정하려고 파이프라인을 멈춰 세우지 않는다. 계측을 켠 적이 없으면 비어 있다.
         */
        VulkanOwned<VkQueryPool> _timestampPool SW_GUARDED_BY( _renderThread );

        vector<VkCommandBuffer>                         _listCommandBuffer;
        vector<VulkanOwned<VkFence>> _listInFlightFence SW_GUARDED_BY( _renderThread );
        /// @brief 다른 창(`createSwapChain`) · 이 프레임에 이미지를 잡은 창(`useSwapChain`, `endFrame` 이 신호 · 표시한 뒤 비운다) · 다음 프레임에 다시 만들 창.
        RHISwapChainManager<VulkanRHISwapChain> _windowSwapChains;

        void*                _pHWnd;
        void*                _pDisplayHandle;
        NativeSurfaceType    _surfaceType;                     ///< 두 핸들의 창 시스템(리눅스 WSI 를 고른다 — X11 이면 xlib · xcb, Wayland 면 wayland)
        VulkanWsiType        _wsiType;                         ///< 인스턴스를 만들 때 고른 서피스 확장(`createSurface` 가 이 값으로 만든다). 인스턴스 전에는 None
        RHILogicalExtent     _requestedExtent;                 ///< 주 스왑체인에 요청할 창 크기(논리). 이미지 크기는 서피스 회전으로 스왑체인이 정한다
        uint32               _depthFormat;                     ///< VkFormat. createTexture 와 렌더 패스가 함께 쓰는 깊이 포맷
        uint32               _surfaceLostCount;                ///< 이 디바이스가 서피스를 잃은 횟수(진단용)
        RHIDeviceLimits      _deviceLimits{};                  ///< 물리 장치 한도(`VulkanPhysicalDeviceCapabilities::_limits` → `RHICapabilities::_limits`). 장치를 만들기 전에는 하한이다
        RHIDeviceFeatureMask _deviceFeatures{ 0 };             ///< 표(`RHIDeviceFeatureTable`)로 켠 기능의 비트 — PSO 공용 입구가 셰이더가 요구하는 기능과 대조한다(`RHICapabilities::_deviceFeatures`)
        uint8                _bBlitChannelSwizzle{ SW_FALSE }; ///< RGBA8 · BGRA8 UNORM 최적 타일링 모두 BLIT_SRC · BLIT_DST 기능이 있다(`RHICapabilities::_bBlitChannelSwizzle`)
        uint16               _bEnableValidationLayers             : 1;
        uint16               _bMultiDrawIndirect                  : 1;
        uint16               _bDrawIndirectCount                  : 1;
        uint16               _bFastIndirectDraw                   : 1; ///< 간접 그리기가 직접 그리기와 비슷한 값이다(`VulkanPhysicalDeviceCapabilities::isFastIndirectDraw`)
        uint16               _bTileBasedRenderer                  : 1; ///< Android 이거나 지연 할당 메모리 형식이 있다(`VulkanPhysicalDeviceCapabilities::isTileBasedRenderer`)
        uint16               _bLazilyAllocatedMemory              : 1; ///< 메모리 형식 가운데 LAZILY_ALLOCATED 가 있다
        uint16               _bFragmentShadingRate                : 1; ///< VK_KHR_fragment_shading_rate 와 pipelineFragmentShadingRate 를 켰다
        uint16               _bRasterOrderAttachmentAccess        : 1; ///< rasterization_order_attachment_access(EXT · ARM)와 색 첨부 순서 읽기를 켰다
        uint16               _bSamplerAnisotropy                  : 1; ///< 정적 샘플러 ANISO_WRAP 을 실제로 이방성으로 만들 수 있는가
        uint16               _bFillModeNonSolid                   : 1; ///< VK_POLYGON_MODE_LINE 을 쓸 수 있는가(와이어프레임 뷰 모드)
        uint16               _bDepthClamp                         : 1; ///< 깊이 클립을 끌 수 있는가(렌더 상태의 `_bEnableDepthClip`)
        uint16               _bIndependentBlend                   : 1; ///< 렌더 타깃마다 다른 블렌드 상태를 쓸 수 있는가(`RHIDeviceFeature::IndependentBlend` — 없으면 그런 PSO 를 거절한다)
        uint16               _bGeometryShader                     : 1; ///< 지오메트리 스테이지를 쓸 수 있는가
        uint16               _bTessellationShader                 : 1; ///< 헐 · 도메인 스테이지를 쓸 수 있는가
        uint16               _bSwapChainDirty                     : 1; ///< resize 나 present 결과로 예약된 스왑체인 재생성 요청
        uint16               _bDepthHasStencil                    : 1; ///< _depthFormat 에 스텐실 plane 이 있는가
        uint16               _bSwapChainColorSpace                : 1; ///< 인스턴스에 VK_EXT_swapchain_colorspace 를 켰는가(HDR10 · scRGB 표면 색 공간)
        uint16               _bMemoryBudget                       : 1; ///< 디바이스에 VK_EXT_memory_budget 을 켰는가(GPU 메모리 사용량과 예산 질의)
        uint16               _bSurfaceLost                        : 1; ///< 서피스를 잃었고 아직 다시 만들지 못했다(다음 beginFrame 이 다시 시도한다).
        uint16               _bDeviceFault                        : 1; ///< 디바이스에 VK_EXT_device_fault 를 켰는가(디바이스 손실 때 결함 주소 · 공급사 코드 질의)
        uint16               _bFragmentStores                     : 1; ///< 프래그먼트 셰이더가 스토리지 버퍼에 쓸 수 있는가(fragmentStoresAndAtomics — 셰이더 메시지 채널의 픽셀 단계)
        uint16               _bWaveOperations                     : 1; ///< 컴퓨트 서브그룹 BASIC + BALLOT 이 있다(`VulkanPhysicalDeviceCapabilities::hasWaveOperations`)
        uint16               _bGPUAssistedValidationRequested     : 1; ///< 검증 레이어의 GPU 보조 검증을 켠다(`RHIDeviceDesc::_bGPUBasedValidation`)
        uint16               _bSynchronizationValidationRequested : 1; ///< 검증 레이어의 동기화 검증을 켠다(`RHIDeviceDesc::_bSynchronizationValidation`)
        /// @brief 새 번호를 세 링 세트에 바로 쓰는가(장치 생성 때 고정 — `descriptorBindingUpdateUnusedWhilePending` 이 있으면). 없으면 지금 슬롯 세트만 쓰고 나머지는 그 슬롯의 차례에 쓴다.
        uint16 _bWriteAllRingSetsNow : 1;
        // 1바이트 필드는 위 비트필드 뒤에 모은다. 8바이트 필드 사이에 끼면 필드마다 패딩이 생긴다.
        /// @brief 렌더 스레드가 `beginFrame` · `endFrame` 에서 쓰고 기록 워커가 레이아웃 기록(`transitionTextureLayouts`)에서 읽는다. 비트필드에 두면 같은 워드의 다른 깃발 쓰기와 경합한다.
        atomic<uint8>      _bFrameStarted;
        uint8              _bSwapChainRecreateFailing; ///< 재생성 실패를 한 번만 알린다(성공하면 내린다). 실패하면 프레임마다 다시 시도한다.
        VulkanBreadcrumbs  _breadcrumbs;
        void*              _pSetHDRMetadata;     ///< `vkSetHdrMetadataEXT` 입니다(VK_EXT_hdr_metadata 를 켠 장치만). 없으면 HDR10 마스터링 값을 알리지 않는다(표시 엔진의 기본값)
        void*              _pCmdBeginDebugLabel; ///< `vkCmdBeginDebugUtilsLabelEXT` 입니다(검증을 켠 인스턴스만 있다 — `createDebugMessenger` 가 한 번 얻는다). 없으면 nullptr
        void*              _pCmdEndDebugLabel;   ///< `vkCmdEndDebugUtilsLabelEXT` 입니다. 위와 같다
        void*              _pSetDebugObjectName; ///< `vkSetDebugUtilsObjectNameEXT` 입니다. 위와 같다
        RHIDisplayMetadata _displayMetadata{};   ///< 마지막으로 받은 HDR10 마스터링 값 — 스왑체인을 다시 만들 때마다 다시 알린다(`applyHDRMetadata`)
        /// @brief Vulkan 1.2 간접 개수 그리기 함수입니다. 링크하지 않고 장치에서 얻는다 — Android libvulkan 은 1.0 · 1.1 함수만 내보낸다. 얻지 못하면 `_bDrawIndirectCount` 를 끈다.
        void* _pCmdDrawIndirectCount;
        void* _pCmdDrawIndexedIndirectCount;
        // `_timestampRing` 의 빈 칸은 "리셋 + 제출" 을 거치지 않았으니 읽지 않는다.

        SlotHandleTable<VulkanBufferRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHIBufferHandle> _gpuBuffers;
        RHIConstantBufferMirror                                                                          _constantBufferMirror; ///< 한 번 쓴 상수 버퍼를 나머지 링 슬롯에도 채운다.
        /// @brief 프레임 스트림 컨텍스트(백버퍼 패스, Present, 프레임 세그먼트)가 쓰는 기록 상태입니다. 리스트는
        /// 각자 자기 것을 가지므로, 여기 있는 것은 "디바이스가 직접 여는 버퍼" 전용입니다.
        RecordingState _recordingState;
        /**
         * @brief bindless 등록표 셋과 잠금입니다. 커맨드 기록 경로가 번호로 표를 읽는 동안 register/unregister 가 resize 로 재할당하면 기록 스레드가
         *        쓰레기를 읽는다. 비운 번호는 펜스 뒤에 다시 낸다(`RHIBindlessReuse::AfterFence` — 디스크립터는 그리는 순간 슬롯 세트에 쓴다).
         * @details `_texture` 는 set 1 binding 0 배열 원소 → 텍스처(등록마다 새 번호라 다른 쪽의 해제가 내 번호를 놓지 않는다), `_buffer` 는 SRV/CB 번호 → 원본 버퍼,
         *          `_uav` 는 UAV 번호 → 원본이다(버퍼 UAV 면 `_buffer`, RW 텍스처 배열 원소(set 1 binding 3)면 `_texture`, 구간 칸은 0).
         *          UAV 번호 공간은 구간을 나눈다 — RW 텍스처는 배열 칸 수(`kBindlessStorageImageCount`) 미만이라 `_textureUAVIndexAllocator` 가, 버퍼 UAV 는 그 위라
         *          `_uav` 의 발급기가 낸다. 발급기 하나를 나누면 버퍼 UAV 가 1024 개를 넘게 살 때 텍스처 번호가 배열 밖으로 나가 등록이 줄줄이 실패했다.
         */
        RHIBindlessState<RHITextureHandle, RHIBufferHandle, RHIBindlessResourceEntry, RHIBindlessTextureOwnerOf, RHIBindlessBufferOwnerOf, RHIBindlessReuse::AfterFence> _bindless;
        RHIBindlessIndexAllocator _textureUAVIndexAllocator                                                                                                              SW_GUARDED_BY( _bindless._mutex ); ///< RW 텍스처 배열 원소 번호
        /**
         * @brief 기록 경로가 버퍼 번호로 읽는 원본 버퍼 핸들입니다(SRV/CB 와 UAV 각각, 번호마다 한 칸 · 크기 고정).
         * @details 바인딩마다 `_bindless._mutex` 읽기 락과 등록표 · 상수 버퍼 크기 해시 맵을 거치던 것을 걷어 낸 자리다(DX12 `RHIBindlessReadSlot` 과 같은 모양).
         *          쓰기(등록 · 해제)는 배타 락 아래에서 하고 읽기는 락 없이 acquire 로 본다. 해제와 겹친 읽기가 옛 핸들을 받아도 핸들 표의 세대가 지운 버퍼를 가리고,
         *          버퍼 메모리는 GPU 펜스 뒤에 놓인다. 표가 늘지 않으므로 게임 스레드의 등록이 기록과 겹쳐도 읽는 쪽 참조가 매달리지 않는다.
         */
        FixedCountArray<atomic<RHIBufferHandle>, kBindlessBufferCapacity> _arrBufferReadSlot;
        FixedCountArray<atomic<RHIBufferHandle>, kBindlessBufferCapacity> _arrUAVBufferReadSlot;
        FixedCountArray<atomic<uint64>, kBindlessBufferCapacity>          _arrBufferReadSlice; ///< SRV/CB 번호의 페이지 구간(오프셋 << 32 | 크기, 0 이면 버퍼 전체 — 감사 R-4). 버퍼 칸보다 먼저 쓴다

        SlotHandleTable<VulkanTextureRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHITextureHandle> _gpuTextures;
        RHITransientHeapTable<shared_ptr<VulkanHeapMemory>>                                                _transientHeaps; ///< 트랜지언트 힙 핸들 표(DX12 와 같은 형식)
        /// @brief PSO 호환 렌더 패스, 합성 프레임버퍼, desc 렌더 패스 캐시입니다. Vulkan 만 가지고 있습니다(스왑체인 RP 는 스왑체인이 든다 — `VulkanRHISwapChain::getRenderPass`).
        VulkanRHIRenderPassCache _renderPassCache;

        RHIDescriptorRingMirror _bindlessRingMirror SW_GUARDED_BY( _bindless._mutex ); ///< 산 텍스처 번호 다시 쓰기를 링 슬롯마다 그 차례에 쓰도록 예약한다
        RHIDescriptorRingMirror _storageRingMirror  SW_GUARDED_BY( _bindless._mutex ); ///< RW 텍스처 원소를 링 슬롯마다 그 차례에 쓰도록 예약한다(`_bWriteAllRingSetsNow` 가 거짓인 장치만)

        /// @brief set 1(텍스처 배열)을 프레임 링 슬롯마다 한 벌 둔다(감사 R-6). 커맨드 버퍼마다 이번 슬롯의 것을 한 번 바인딩한다(`getTextureSet`).
        VkDescriptorSet _arrTextureSet[constant::render::kMaxFrameCountInFlight];
        /// @brief 디바이스 프레임 스트림의 링 슬롯별 풀 묶음입니다. beginFrame 이 그 슬롯의 펜스를 기다린 뒤 통째로 리셋합니다.
        DescriptorPoolSet _arrFrameDescriptorPoolSet[constant::render::kMaxFrameCountInFlight];
        /// @brief 리스트 쌍(CommandListEntry)이 빌려 쓰는 풀 묶음들의 소유자입니다. 쌍과 수명이 같으며(재사용 풀에 남고 shutdown 에서 파괴됩니다).
        vector<unique_ptr<DescriptorPoolSet>> _listCmdListDescriptorPoolSet SW_GUARDED_BY( _commandListPoolMutex );
        VkImage                                                             _bindlessDummyImage;
        VulkanAllocation                                                    _bindlessDummyMemory;
        VkBuffer                                                            _dummyStorage; ///< 걸지 않은 컴퓨트 쓰기 슬롯(u#)이 가리키는 버퍼 — 세트에 남은 옛 디스크립터(놓은 버퍼의 메모리)에 쓰지 않게 한다
        VulkanAllocation                                                    _dummyStorageMemory;
        VkBuffer                                                            _dummyUBO; ///< 셰이더가 정적으로 참조하지만 바인딩되지 않은 b# 슬롯이 가리키는 0으로 채운 256바이트
        VulkanAllocation                                                    _dummyUBOMemory;

        SlotHandleTable<VulkanPipelineStateRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHIPipelineStateHandle> _pipelineStates;
        RHIPipelineCacheFile                                                                                           _pipelineCacheFile; ///< 파이프라인 캐시의 디스크 파일(DX12 와 같은 규칙)
        Duration                                                                                                       _pipelineCacheSaveInterval{};

        /// @brief 이 장치의 모든 버퍼 · 이미지 메모리를 준다(VMA). 논리 장치 바로 뒤에 서고 논리 장치 바로 앞에 부순다.
        MemoryAllocator _memoryAllocator;

        /// @brief 아직 가져가지 않은 텍스처 읽기입니다(결과는 되읽기 링에 있다).
        RHIPendingReadbackTable<VulkanPendingReadback> _readbackTable;
        /// @brief 제출 순서대로 쌓인 전송 작업입니다. 펜스가 앞에서부터 연속으로 지난 만큼 워터마크를 올린다(`retireFinishedTransfers`).
        RHITransferFenceQueue<VulkanTransferJob> _transferFenceQueue;
        VulkanStagingRing                        _uploadRing;   ///< 업로드 스테이징(`_rhi._stagingRingMegabytes`)
        VulkanStagingRing                        _readbackRing; ///< 되읽기 스테이징(`_rhi._readbackRingMegabytes`)
        /**
         * @brief 텍스처 전송의 기록과 제출을 직렬화합니다. 전송 커맨드 풀, 전송이 바꾸는 레이아웃 기록의 순서를 지킨다.
         * @details 잡는 순서는 `_transferMutex` → `_queueMutex` → `_transferFenceQueue` 이다(레이아웃 기록은 레코드의 원자값이라 락이 없다). 링 할당과 소스 복사는 이 락 밖에서 한다.
         */
        mutex                                           _transferMutex;
        VulkanOwned<VkCommandPool> _copyCommandPool     SW_GUARDED_BY( _transferMutex );  ///< 복사 큐 패밀리의 전송 풀(RESET_COMMAND_BUFFER)
        VulkanOwned<VkCommandPool> _transferCommandPool SW_GUARDED_BY( _transferMutex );  ///< 텍스처 전송 전용 풀(RESET_COMMAND_BUFFER)
        RHITransferJobPool<VulkanTransferJob>           _transferJobPool;                 ///< 놀고 있는 전송 작업(복사 큐 쪽은 복사 버퍼 + acquire 버퍼)
        uint64 _copyTimelineValue                       SW_GUARDED_BY( _queueMutex ) = 0; ///< 복사 큐에 마지막으로 낸 값
        /// @brief 복사 큐에 냈지만 그래픽스 큐에 아직 내지 않은 acquire 버퍼입니다(복사 제출 차례). 다음 `submitToGraphicsQueue` 가 모두 낸다.
        vector<VkCommandBuffer> _listPendingAcquire SW_GUARDED_BY( _queueMutex );

        sw::unique_ptr<VulkanRHICommandContext> _frameStreamContext;

        /// @brief 제출 순서에 마지막으로 들어간 패스 이름입니다(디바이스 손실 로그용). `_submittedMarkerMutex` 가 지킵니다.
        fixed_string<constant::buffer::kMax64> _lastSubmittedEventMarker SW_GUARDED_BY( _submittedMarkerMutex );
        mutable mutex                                                    _submittedMarkerMutex;
    };
} // namespace sw

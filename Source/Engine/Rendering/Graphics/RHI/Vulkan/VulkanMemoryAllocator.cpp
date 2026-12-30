#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanMemoryAllocator.h"

#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIRequiredVersion.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIUtil.h"

#include <vulkan/vulkan.h>

// VMA 의 구현은 이 파일 하나가 짓는다(헤더는 SYSTEM include 라 그 안의 경고는 나지 않는다).
// 함수는 로더에 링크한 것을 그대로 쓴다(엔진의 다른 Vulkan 호출과 같다). 판은 장치가 요구하는 1.2 로 묶는다 — 더 높은 판은 Android libvulkan 이 내보내지 않는 함수를 링크한다.
// https://gpuopen-librariesandsdks.github.io/MemoryAllocator/html/quick_start.html
#define VMA_STATIC_VULKAN_FUNCTIONS  1
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#define VMA_VULKAN_VERSION           1002000
#define VMA_EXTERNAL_MEMORY_WIN32    0 // 다른 API 와 메모리를 나누지 않는다
#define VMA_ASSERT( expr )           SW_ASSERT( expr )
#define VMA_ASSERT_LEAK( expr )      static_cast<void>( 0 ) // 남은 할당은 `shutdown` 이 이름과 함께 오류로 남긴다
#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>

namespace sw
{
    namespace
    {
        /**
         * @brief VMA 와 VMA 가 부르는 드라이버 호출의 CPU 메모리를 엔진 할당기로 돌리는 콜백입니다(`VkAllocationCallbacks`).
         * @details VMA 를 지나지 않는 `vkCreate*` 는 nullptr 그대로다 — 만들기와 없애기가 같은 콜백을 받아야 해 짝을 모두 바꿔야 한다. 이 파일이 직접 만드는 이미지는 VMA 가 없애므로 같은 콜백을 넘긴다.
         *          출처: https://docs.vulkan.org/refpages/latest/refpages/source/PFN_vkReallocationFunction.html
         */
        struct VulkanAllocatorMemory
        {
            static VKAPI_ATTR void* VKAPI_CALL allocate( void* /*pUserData*/, size_t size, size_t alignment, VkSystemAllocationScope /*scope*/ )
            {
                return size > 0 ? Memory::allocateAligned( size, alignment ) : nullptr;
            }

            static VKAPI_ATTR void* VKAPI_CALL reallocate( void* /*pUserData*/, void* pOriginal, size_t size, size_t alignment, VkSystemAllocationScope /*scope*/ )
            {
                void* const pBlock = size > 0 ? Memory::allocateAligned( size, alignment ) : nullptr;
                if ( size > 0 && pBlock == nullptr )
                    return nullptr; // 실패하면 옛 블록은 살아 있어야 한다
                if ( pBlock != nullptr && pOriginal != nullptr )
                    Memory::copy( pBlock, pOriginal, MathUtil::min( Memory::getAllocationSize( pOriginal ), size ) );
                Memory::free( pOriginal );
                return pBlock;
            }

            static VKAPI_ATTR void VKAPI_CALL free( void* /*pUserData*/, void* pBlock ) { Memory::free( pBlock ); }

            /** @brief 넘길 콜백입니다. 배포본은 할당을 세지 않으므로 nullptr 입니다(정렬 블록의 옛 크기도 헤더가 있어야 안다). */
            static const VkAllocationCallbacks* getCallbacks()
            {
                static const VkAllocationCallbacks s_callbacks{ nullptr, &VulkanAllocatorMemory::allocate, &VulkanAllocatorMemory::reallocate, &VulkanAllocatorMemory::free, nullptr, nullptr };
                return kMemoryTagScopesEnabled ? &s_callbacks : nullptr;
            }
        };
    } // namespace

    bool VulkanMemoryAllocator::initialize( VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device, bool bMemoryBudget )
    {
        static_assert( constant::render::kVulkanRequiredMajor == 1u && constant::render::kVulkanRequiredMinor == 2u, "VMA_VULKAN_VERSION must follow the required Vulkan version" );
        VmaAllocatorCreateInfo createInfo{};
        createInfo.flags                = bMemoryBudget ? static_cast<VmaAllocatorCreateFlags>( VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT ) : VmaAllocatorCreateFlags{ 0 };
        createInfo.physicalDevice       = physicalDevice;
        createInfo.device               = device;
        createInfo.instance             = instance;
        createInfo.vulkanApiVersion     = VulkanRHIRequiredVersion::getRequiredAPIVersion();
        createInfo.pAllocationCallbacks = VulkanAllocatorMemory::getCallbacks();
        if ( VulkanRHIUtil::isVkSuccess( vmaCreateAllocator( &createInfo, &_allocator ), "vmaCreateAllocator" ) == false )
        {
            _allocator = nullptr;
            return false;
        }
        _device        = device;
        _bMemoryBudget = bMemoryBudget ? SW_TRUE : SW_FALSE;
        return true;
    }

    void VulkanMemoryAllocator::shutdown()
    {
        if ( _allocator == nullptr )
            return;
        VmaTotalStatistics statistics{};
        vmaCalculateStatistics( _allocator, &statistics );
        if ( statistics.total.statistics.allocationCount != 0 )
        {
            utf8* pStats{ nullptr };
            vmaBuildStatsString( _allocator, &pStats, VK_TRUE );
            RHIMemoryTracker::reportAllocatorLeaks( "Vulkan", statistics.total.statistics.allocationCount, pStats );
            vmaFreeStatsString( _allocator, pStats );
        }
        vmaDestroyAllocator( _allocator );
        _allocator = nullptr;
        _device    = nullptr;
    }

    void VulkanMemoryAllocator::onFrameBegin( uint64 frameSerial )
    {
        if ( _allocator != nullptr )
            vmaSetCurrentFrameIndex( _allocator, static_cast<uint32>( frameSerial ) );
        _placementLog.onFrameBegin( frameSerial );
    }

    bool VulkanMemoryAllocator::createBuffer( const VkBufferCreateInfo& info, VulkanBufferMemory placement, const utf8* pName, VkBuffer& outBuffer, VulkanAllocation& outAllocation )
    {
        outBuffer     = nullptr;
        outAllocation = VulkanAllocation{};
        VmaAllocationCreateInfo allocationInfo{};
        allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
        switch ( placement )
        {
            case VulkanBufferMemory::HostWrite:
            {
                allocationInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
                break;
            }
            case VulkanBufferMemory::HostRead:
            {
                allocationInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
                break;
            }
            case VulkanBufferMemory::HostCoherent:
            {
                allocationInfo.flags         = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
                allocationInfo.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
                break;
            }
            case VulkanBufferMemory::DeviceLocal:
            {
                allocationInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                break;
            }
        }
        VmaAllocationInfo allocated{};
        if ( VulkanRHIUtil::isVkSuccess( vmaCreateBuffer( _allocator, &info, &allocationInfo, &outBuffer, &outAllocation._allocation, &allocated ), "vmaCreateBuffer" ) == false )
        {
            outBuffer     = nullptr;
            outAllocation = VulkanAllocation{};
            return false;
        }
        outAllocation._pMapped   = static_cast<uint8*>( allocated.pMappedData );
        outAllocation._sizeBytes = allocated.size;
        vmaSetAllocationName( _allocator, outAllocation._allocation, pName );
        _placementLog.recordPlacement( _allocator, outAllocation, pName );
        if ( placement != VulkanBufferMemory::DeviceLocal && outAllocation._pMapped == nullptr )
        {
            SW_LOG_ERROR_ID( "Vulkan.BufferNotMapped", "The host visible buffer '%#' (%# bytes) was not mapped", pName, static_cast<uint64>( info.size ) );
            destroyBuffer( outBuffer, outAllocation );
            outBuffer     = nullptr;
            outAllocation = VulkanAllocation{};
            return false;
        }
        return true;
    }

    bool VulkanMemoryAllocator::createImage( const VkImageCreateInfo& info, const utf8* pName, VkImage& outImage, VulkanAllocation& outAllocation )
    {
        outImage      = nullptr;
        outAllocation = VulkanAllocation{};
        VmaAllocationCreateInfo allocationInfo{};
        // 일시 첨부(TRANSIENT_ATTACHMENT)는 지연 할당 메모리에 둔다. 타일 GPU 는 패스 밖으로 내보내지 않는 한 메모리를 잡지 않는다. 그 종류가 없는 장치에서는 실패하므로
        // 부르는 쪽이 능력(`RHICapabilities::_bLazilyAllocatedMemory`)을 보고 만든다(vk_mem_alloc.h `VMA_MEMORY_USAGE_GPU_LAZILY_ALLOCATED`).
        const bool bLazilyAllocated = ( info.usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT ) != 0;
        allocationInfo.usage        = bLazilyAllocated ? VMA_MEMORY_USAGE_GPU_LAZILY_ALLOCATED : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        VmaAllocationInfo allocated{};
        if ( VulkanRHIUtil::isVkSuccess( vmaCreateImage( _allocator, &info, &allocationInfo, &outImage, &outAllocation._allocation, &allocated ), "vmaCreateImage" ) == false )
        {
            outImage      = nullptr;
            outAllocation = VulkanAllocation{};
            return false;
        }
        outAllocation._sizeBytes = allocated.size;
        vmaSetAllocationName( _allocator, outAllocation._allocation, pName );
        _placementLog.recordPlacement( _allocator, outAllocation, pName );
        return true;
    }

    void VulkanMemoryAllocator::destroyBuffer( VkBuffer buffer, const VulkanAllocation& allocation )
    {
        if ( _allocator == nullptr )
            return;
        _placementLog.recordRelease( _allocator, allocation );
        vmaDestroyBuffer( _allocator, buffer, allocation._allocation );
    }

    void VulkanMemoryAllocator::destroyImage( VkImage image, const VulkanAllocation& allocation )
    {
        if ( _allocator == nullptr )
            return;
        _placementLog.recordRelease( _allocator, allocation );
        vmaDestroyImage( _allocator, image, allocation._allocation );
    }

    bool VulkanMemoryAllocator::allocateHeap( const VkMemoryRequirements& requirements, const utf8* pName, VulkanAllocation& outAllocation )
    {
        outAllocation = VulkanAllocation{};
        VmaAllocationCreateInfo allocationInfo{};
        // 이미지 하나에 묶이지 않는 전용 블록이다 — CAN_ALIAS 가 `VkMemoryDedicatedAllocateInfo` 를 붙이지 않게 한다.
        // https://gpuopen-librariesandsdks.github.io/MemoryAllocator/html/resource_aliasing.html
        allocationInfo.flags         = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT | VMA_ALLOCATION_CREATE_CAN_ALIAS_BIT;
        allocationInfo.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        VmaAllocationInfo allocated{};
        if ( VulkanRHIUtil::isVkSuccess( vmaAllocateMemory( _allocator, &requirements, &allocationInfo, &outAllocation._allocation, &allocated ), "vmaAllocateMemory (heap)" ) == false )
        {
            outAllocation = VulkanAllocation{};
            return false;
        }
        outAllocation._sizeBytes = allocated.size;
        vmaSetAllocationName( _allocator, outAllocation._allocation, pName );
        return true;
    }

    void VulkanMemoryAllocator::freeHeap( const VulkanAllocation& allocation )
    {
        if ( _allocator != nullptr && allocation.isValid() )
            vmaFreeMemory( _allocator, allocation._allocation );
    }

    bool VulkanMemoryAllocator::createAliasingImage( const VulkanAllocation& heap, uint64 offsetBytes, const VkImageCreateInfo& info, VkImage& outImage, uint64& outBytes )
    {
        outImage = nullptr;
        outBytes = 0;
        // `vmaCreateAliasingImage2` 는 만들고 곧바로 묶는다 — 힙이 받지 않는 이미지를 검증 레이어 없이도 거절하려면 묶기 전에 요구를 봐야 해서 같은 일을 두 호출로 한다.
        // 종류 · 정렬 · 크기는 vkBindImageMemory 의 유효 사용(VUID-VkBindImageMemoryInfo-memory-01612 · memoryOffset-01613 · memory-01614)이다.
        VkImage image{ VK_NULL_HANDLE };
        if ( VulkanRHIUtil::isVkSuccess( vkCreateImage( _device, &info, VulkanAllocatorMemory::getCallbacks(), &image ), "vkCreateImage (aliasing)" ) == false )
            return false;
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements( _device, image, &requirements );
        VmaAllocationInfo heapInfo{};
        vmaGetAllocationInfo( _allocator, heap._allocation, &heapInfo );
        const bool bTypeAccepted = ( requirements.memoryTypeBits & ( 1u << heapInfo.memoryType ) ) != 0;
        const bool bAligned      = requirements.alignment == 0 || ( heapInfo.offset + offsetBytes ) % requirements.alignment == 0;
        const bool bFits         = offsetBytes <= heapInfo.size && heapInfo.size - offsetBytes >= requirements.size;
        const bool bPlaceable    = bTypeAccepted && bAligned && bFits;
        if ( bPlaceable == false )
        {
            destroyImage( image, VulkanAllocation{} ); // 묶지 않은 이미지 — 메모리 없이 이미지만 놓인다
            SW_LOG_ERROR_ID( "Vulkan.AliasingImageRejected", "A %#x%# image does not fit the heap (type accepted %#, offset %# aligned %#, size %# of %#)", info.extent.width, info.extent.height, bTypeAccepted,
                             offsetBytes, bAligned, static_cast<uint64>( requirements.size ), static_cast<uint64>( heapInfo.size ) );
            return false;
        }
        if ( VulkanRHIUtil::isVkSuccess( vmaBindImageMemory2( _allocator, heap._allocation, offsetBytes, image, nullptr ), "vmaBindImageMemory2" ) == false )
        {
            destroyImage( image, VulkanAllocation{} );
            return false;
        }
        outImage = image;
        outBytes = requirements.size;
        return true;
    }

    optional<VkMemoryRequirements> VulkanMemoryAllocator::queryImageRequirements( const VkImageCreateInfo& info, const utf8* pWhere ) const
    {
        if ( _allocator == nullptr )
            return nullopt;
        // 1.2 에는 서술만으로 요구를 묻는 함수(vkGetDeviceImageMemoryRequirements, 1.3 · maintenance4)가 없다 — 임시 이미지를 만들어 묻고 놓는다.
        VkImage probe{ VK_NULL_HANDLE };
        if ( VulkanRHIUtil::isVkSuccess( vkCreateImage( _device, &info, VulkanAllocatorMemory::getCallbacks(), &probe ), pWhere ) == false )
            return nullopt;
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements( _device, probe, &requirements );
        vkDestroyImage( _device, probe, VulkanAllocatorMemory::getCallbacks() ); // 메모리를 잡지 않은 임시 이미지다
        return requirements;
    }

    void VulkanMemoryAllocator::setName( const VulkanAllocation& allocation, const utf8* pName )
    {
        if ( _allocator != nullptr && allocation.isValid() )
            vmaSetAllocationName( _allocator, allocation._allocation, pName );
    }

    void VulkanMemoryAllocator::flush( const VulkanAllocation& allocation, uint64 offsetBytes, uint64 sizeBytes )
    {
        if ( allocation.isValid() )
            (void)VulkanRHIUtil::isVkSuccess( vmaFlushAllocation( _allocator, allocation._allocation, offsetBytes, sizeBytes ), "vmaFlushAllocation" ); // 실패는 안에서 로그로 남는다
    }

    void VulkanMemoryAllocator::invalidate( const VulkanAllocation& allocation, uint64 offsetBytes, uint64 sizeBytes )
    {
        if ( allocation.isValid() )
            (void)VulkanRHIUtil::isVkSuccess( vmaInvalidateAllocation( _allocator, allocation._allocation, offsetBytes, sizeBytes ), "vmaInvalidateAllocation" ); // 실패는 안에서 로그로 남는다
    }

    bool VulkanMemoryAllocator::queryBudget( RHIMemoryBudget& outBudget ) const
    {
        if ( _allocator == nullptr || _bMemoryBudget == SW_FALSE )
            return false;
        const VkPhysicalDeviceMemoryProperties* pProperties{ nullptr };
        vmaGetMemoryProperties( _allocator, &pProperties );
        VmaBudget arrBudget[VK_MAX_MEMORY_HEAPS]{};
        vmaGetHeapBudgets( _allocator, arrBudget );

        // 사용량은 모든 힙(로컬 + 호스트 가시)의 합이다 — 추적기가 호스트 가시 버퍼도 센다. 예산 · 남은 양은 로컬 힙만 본다.
        uint64 usageBytes{ 0 };
        uint64 localUsageBytes{ 0 };
        uint64 localBudgetBytes{ 0 };
        for ( uint32 heapIndex = 0; heapIndex < pProperties->memoryHeapCount; ++heapIndex )
        {
            usageBytes += arrBudget[heapIndex].usage;
            if ( ( pProperties->memoryHeaps[heapIndex].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT ) == 0 )
                continue;
            localUsageBytes += arrBudget[heapIndex].usage;
            localBudgetBytes += arrBudget[heapIndex].budget;
        }
        outBudget = RHIMemoryBudget::makeKnown( RHIMemoryScope::Process, usageBytes, localUsageBytes, localBudgetBytes );
        return true;
    }

    optional<vector<RHIMemoryHeapStats>> VulkanMemoryAllocator::queryHeaps() const
    {
        if ( _allocator == nullptr )
            return nullopt;
        const VkPhysicalDeviceMemoryProperties* pProperties{ nullptr };
        vmaGetMemoryProperties( _allocator, &pProperties );
        VmaTotalStatistics statistics{};
        vmaCalculateStatistics( _allocator, &statistics );
        VmaBudget arrBudget[VK_MAX_MEMORY_HEAPS]{};
        vmaGetHeapBudgets( _allocator, arrBudget );
        optional<vector<RHIMemoryHeapStats>> listHeap{ std::in_place };
        listHeap->reserve( pProperties->memoryHeapCount );
        for ( uint32 heapIndex = 0; heapIndex < pProperties->memoryHeapCount; ++heapIndex )
        {
            const VmaDetailedStatistics& detail = statistics.memoryHeap[heapIndex];
            RHIMemoryHeapStats           heap{};
            heap._blockBytes            = detail.statistics.blockBytes;
            heap._allocationBytes       = detail.statistics.allocationBytes;
            heap._largestFreeRangeBytes = detail.unusedRangeSizeMax;
            heap._bBudgetKnown          = _bMemoryBudget;
            heap._budgetBytes           = _bMemoryBudget != SW_FALSE ? arrBudget[heapIndex].budget : 0;
            heap._heapIndex             = heapIndex;
            heap._bDeviceLocal          = ( pProperties->memoryHeaps[heapIndex].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT ) != 0 ? SW_TRUE : SW_FALSE;
            listHeap->push_back( heap );
        }
        return listHeap;
    }

    uint32 VulkanMemoryAllocator::computeBlockCount() const
    {
        if ( _allocator == nullptr )
            return 0;
        VmaBudget arrBudget[VK_MAX_MEMORY_HEAPS]{}; // 장치에 없는 힙의 칸은 0 으로 남는다
        vmaGetHeapBudgets( _allocator, arrBudget );
        uint32 blockCount{ 0 };
        for ( const VmaBudget& budget : arrBudget )
        {
            blockCount += budget.statistics.blockCount;
        }
        return blockCount;
    }

    // 할당 구간 기록은 배포 구성에서 짓지 않는다(헤더의 입구가 `if constexpr` 라 배포는 이 정의를 참조하지 않는다).
    // VMA 할당 정보를 읽는 백엔드 내부라 같은 파일에 둔다. 언리얼 VulkanRHI 도 개발 기능을 같은 모듈 안 `#if !UE_BUILD_SHIPPING` 으로 둔다.
#if !defined( SW_SHIPPING )
    void VulkanMemoryAllocator::PlacementLog::onFrameBegin( uint64 frameSerial )
    {
        scoped_lock<mutex> lock{ _mutex };
        _currentFrame = frameSerial;
    }

    void VulkanMemoryAllocator::PlacementLog::recordPlacement( VmaAllocator allocator, const VulkanAllocation& allocation, const utf8* pName )
    {
        VmaAllocationInfo info{};
        vmaGetAllocationInfo( allocator, allocation._allocation, &info );
        Placement added{};
        added._memory = info.deviceMemory;
        added._offset = info.offset;
        added._size   = info.size;
        added._pName  = pName;
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        added._createdFrame = _currentFrame;
        LiveBlock& block    = _mapLive[added._memory];
        // 산 구간이 서로 겹치지 않으면 새 구간과 겹칠 수 있는 것은 오프셋 순의 앞뒤 이웃 둘뿐이다.
        const LiveBlock::const_iterator next = block.lower_bound( added._offset );
        if ( next != block.end() )
            reportOverlap( added, next->second );
        if ( next != block.begin() )
            reportOverlap( added, std::prev( next )->second );
        block.try_emplace( added._offset, added );
    }

    void VulkanMemoryAllocator::PlacementLog::reportOverlap( const Placement& added, const Placement& live )
    {
        if ( live.overlaps( added ) == false )
            return;
        SW_LOG_ERROR_ID( "Vulkan.MemoryOverlap", "The allocation '%#' ([%#, +%#)) overlaps the live allocation '%#' ([%#, +%#), created in frame %#)", added._pName, added._offset, added._size, live._pName,
                         live._offset, live._size, live._createdFrame );
    }

    void VulkanMemoryAllocator::PlacementLog::recordRelease( VmaAllocator allocator, const VulkanAllocation& allocation )
    {
        if ( allocation.isValid() == false )
            return;
        VmaAllocationInfo info{};
        vmaGetAllocationInfo( allocator, allocation._allocation, &info );
        scoped_lock<mutex> lock{ _mutex };
        const auto         blockIt = _mapLive.find( info.deviceMemory );
        if ( blockIt == _mapLive.end() )
            return;
        LiveBlock& block = blockIt->second;
        const auto it    = block.find( info.offset );
        if ( it == block.end() )
            return;
        Placement freed   = it->second;
        freed._freedFrame = _currentFrame;
        block.erase( it );
        if ( block.empty() )
            _mapLive.erase( blockIt );
        if ( _listFreed.size() < kFreedPlacementCount )
            _listFreed.push_back( freed );
        else
            _listFreed[_freedCursor] = freed;
        _freedCursor = ( _freedCursor + 1u ) % kFreedPlacementCount;
    }

    void VulkanMemoryAllocator::PlacementLog::report( VmaAllocator allocator, const VulkanAllocation& allocation ) const
    {
        if ( allocation.isValid() == false )
            return;
        VmaAllocationInfo info{};
        vmaGetAllocationInfo( allocator, allocation._allocation, &info );
        Placement own{};
        own._memory = info.deviceMemory;
        own._offset = info.offset;
        own._size   = info.size;
        const ScopedDeferredLog deferredLog;
        scoped_lock<mutex>      lock{ _mutex };
        const auto              blockIt = _mapLive.find( own._memory ); // 겹침은 같은 메모리 블록 안에서만 일어난다
        if ( blockIt != _mapLive.end() )
        {
            for ( const auto& entry : blockIt->second )
            {
                reportUse( own, entry.second, _currentFrame );
            }
        }
        for ( const Placement& other : _listFreed )
        {
            reportUse( own, other, _currentFrame );
        }
    }

    void VulkanMemoryAllocator::PlacementLog::reportUse( const Placement& own, const Placement& other, uint64 currentFrame )
    {
        if ( other.overlaps( own ) == false )
            return;
        SW_LOG_INFO_ID( "Vulkan.MemoryPlacement", "The memory [%#, +%#) is or was used by '%#' at byte %# (+%# bytes), created in frame %#, freed in frame %# (0 = live), now frame %#", own._offset, own._size,
                        other._pName, static_cast<int64>( other._offset ) - static_cast<int64>( own._offset ), other._size, other._createdFrame, other._freedFrame, currentFrame );
    }
#else
    void VulkanMemoryAllocator::PlacementLog::onFrameBegin( uint64 /*frameSerial*/ )
    {
    }

    void VulkanMemoryAllocator::PlacementLog::recordPlacement( VmaAllocator /*allocator*/, const VulkanAllocation& /*allocation*/, const utf8* /*pName*/ )
    {
    }

    void VulkanMemoryAllocator::PlacementLog::recordRelease( VmaAllocator /*allocator*/, const VulkanAllocation& /*allocation*/ )
    {
    }

    void VulkanMemoryAllocator::PlacementLog::report( VmaAllocator /*allocator*/, const VulkanAllocation& /*allocation*/ ) const
    {
    }
#endif
} // namespace sw

/**
 * @file VulkanMemoryAllocator.h
 * @brief Vulkan Memory Allocator(VMA)로 버퍼 · 이미지와 그 장치 메모리를 만드는 자리입니다(Vulkan · VMA 헤더 없이 읽힌다).
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/map.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIHandle.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct RHIMemoryBudget;
    struct RHIMemoryHeapStats;

    /** @brief Vulkan 버퍼의 메모리 자리입니다. 기본값이 없다 — 만드는 쪽이 CPU 가 무엇을 하는지로 고른다. */
    ENUM()
    enum class VulkanBufferMemory : uint8
    {
        HostWrite,    ///< CPU 가 매핑해 순서대로 쓴다(상수 링 · 업로드 스테이징). 쓴 뒤 `VulkanMemoryAllocator::flush`
        HostRead,     ///< GPU 가 쓰고 CPU 가 매핑해 읽는다(되읽기). 읽기 전 `VulkanMemoryAllocator::invalidate`
        HostCoherent, ///< `HostRead` 이되 일관 메모리여야 한다 — 장치를 잃은 뒤에도 매핑만으로 읽는 브레드크럼
        DeviceLocal   ///< GPU 가 그리며 읽는다(정점 · 인덱스 · 구조 버퍼). 내용은 스테이징 복사로 들어온다
    };
} // namespace sw

namespace sw
{
    /**
     * @struct VulkanAllocation
     * @brief VMA 할당 하나입니다. 버퍼 · 이미지를 만든 것과 함께 놓는다(`VulkanMemoryAllocator::destroyBuffer` · `destroyImage`).
     */
    struct VulkanAllocation
    {
        VmaAllocation _allocation{ nullptr };
        uint8*        _pMapped{ nullptr }; ///< 호스트가 보는 자리면 할당의 시작(할당이 사는 동안 매핑해 둔다), 아니면 nullptr
        uint64        _sizeBytes{ 0 };     ///< 할당 크기(드라이버 요구 크기 이상 — 메모리 추적기가 세는 값)

        bool isValid() const { return _allocation != nullptr; }
    };
} // namespace sw

namespace sw
{
    /**
     * @class VulkanPlacementLog
     * @brief 할당마다 차지한 메모리 구간의 기록입니다(개발 진단 — 같은 메모리가 두 번 나가거나 놓은 뒤에 쓰인 자리를 찾는다). 할당기가 하나 든다.
     * @details 구현은 `VulkanMemoryAllocator.cpp` 의 `#if !defined( SW_SHIPPING )` 구역이라 배포 구성은 짓지 않는다. 입구는 인라인 함수라 배포 구성에서는 빈 함수다.
     *          버린 `if constexpr` 갈래가 쓰는 함수는 정의가 없어도 된다(C++17 [basic.def.odr]). 할당마다 부르는 백엔드 내부라 창구 너머 개발 타깃으로 떼지 않는다(언리얼 VulkanRHI 와 같다).
     */
    class VulkanPlacementLog final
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

    /**
     * @class VulkanMemoryAllocator
     * @brief 장치의 VMA 할당기입니다. 블록 나누기 · 전용 할당 · 버퍼와 이미지의 간격(`bufferImageGranularity`) · 예산 · 매핑은 VMA 가 정한다.
     * @details Godot 처럼 VMA 를 그대로 쓴다 — 언리얼 `FVulkanMemoryManager` 는 자체 구현이지만 하는 일(블록 · 전용 · 예산 · 앨리어싱)이 같고, 자체 구현의 까닭(콘솔 · 잔류 제어를 한 코드로)이
     *          이 엔진에는 없다. `vk_mem_alloc.h` 는 이 클래스의 cpp 하나만 본다. VMA 가 스스로 동기화하므로 여러 스레드가 부른다.
     * @note https://gpuopen-librariesandsdks.github.io/VulkanMemoryAllocator/html/usage_patterns.html
     */
    class VulkanMemoryAllocator final
    {
    public:
        VulkanMemoryAllocator()                                          = default;
        VulkanMemoryAllocator( const VulkanMemoryAllocator& )            = delete;
        VulkanMemoryAllocator& operator=( const VulkanMemoryAllocator& ) = delete;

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
        [[nodiscard]] optional<VkMemoryRequirements> queryImageRequirements( const VkImageCreateInfo& info, const utf8* pWhere );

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
        VmaAllocator       _allocator{ nullptr };
        VkDevice           _device{ nullptr };
        uint8              _bMemoryBudget{ SW_FALSE };
        VulkanPlacementLog _placementLog; ///< 할당 구간 기록(개발 진단 — 배포 구성은 빈 입구)
    };
} // namespace sw

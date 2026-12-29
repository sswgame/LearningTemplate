/**
 * @file RHIMemoryTracker.h
 * @brief 디바이스 하나가 만든 GPU 자원의 크기를 종류별로 세는 추적기와, 드라이버가 알려 주는 사용량과 예산을 정의합니다.
 * @details 백엔드는 자원을 만드는 곳 한 군데에서 `recordAllocation` 을, 실제로 해제하는 곳(지연 해제 콜백) 한 군데에서 `recordFree` 를 부른다.
 *          크기는 추적기가 키별로 기억하므로 해제 쪽은 키만 넘기고, 더한 만큼 정확히 뺀다. 정책(무엇을 보여 줄지)은 Engine 이 정하고
 *          백엔드는 크기와 키만 낸다. 백엔드는 별도 모듈이라 Engine 전역을 볼 수 없어 추적기는 디바이스(`IRHIDevice`)가 소유한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief GPU 메모리 추적기의 항목입니다. 자원이 무엇에 쓰이는지로 나눕니다.
     * @details 보고 · 에디터 패널의 이름은 열거자 이름이다(`EnumNameCache::getEnumName`).
     */
    ENUM()
    enum class RHIMemoryType : uint8
    {
        Texture,       ///< 샘플링 전용 텍스처(에셋, 폰트, 에디터 아이콘)
        RenderTarget,  ///< 렌더 타깃, 깊이 첨부, UAV 텍스처 중 트랜지언트 풀 밖의 것(게임 뷰, TAA 히스토리, 캡처)
        TransientPool, ///< 렌더 그래프의 트랜지언트 첨부 풀(`TransientAttachmentPool`)
        Buffer,        ///< 상수, 구조화, 정점, 인덱스 버퍼
        Staging,       ///< 업로드 스테이징: 디바이스가 가진 업로드 힙 · 링(DX12 · Vulkan · GL), DX11 은 업로드마다 만들어 전송이 끝나면 놓는 STAGING 텍스처
        Descriptor,    ///< 셰이더 가시 디스크립터 힙과 디스크립터 풀
        Count,
    };

    /** @brief `recordAllocation` 에 넘기는 "크기를 모름" 값입니다. 그 자원은 바이트가 아니라 "크기 모름" 항목으로 셉니다. */
    inline constexpr uint64 kRHIMemoryUnknownBytes = 0;

    /**
     * @brief 추적기의 바이트가 무엇을 센 것인지 나타냅니다.
     * @details DX12 와 Vulkan 은 드라이버가 답하는 실제 할당 크기(정렬과 패딩 포함)를 기록한다. DX11 과 GL 은 그것을 물을 API 가 없어
     *          서술(크기, 포맷, 밉, 면)로 계산한 논리 크기를 기록한다. 드라이버의 정렬, 압축, 메타데이터만큼 실제보다 작다.
     */
    ENUM()
    enum class RHIMemorySizeBasis : uint8
    {
        Allocation, ///< 드라이버가 답한 할당 크기
        Logical,    ///< 서술로 계산한 크기(실제 할당보다 작을 수 있다)
    };

    /** @brief 추적기 키의 공간입니다. 버퍼 핸들과 텍스처 핸들은 서로 다른 테이블이라 같은 정수가 둘 다에 있을 수 있습니다. */
    ENUM()
    enum class RHIMemoryKeySpace : uint8
    {
        Buffer,       ///< `RHIBufferHandle`
        Texture,      ///< `RHITextureHandle`
        DeviceObject, ///< 핸들이 없는 디바이스 내부 객체(스테이징 링, 디스크립터 힙, 풀). 네이티브 객체 주소로 구분한다.
        Count,
    };

    /** @brief 추적기의 키입니다. 만들 때 준 키를 해제할 때 그대로 줍니다. */
    struct RHIMemoryKey
    {
        uint64            _id{ 0 };
        RHIMemoryKeySpace _space{ RHIMemoryKeySpace::Buffer };

        /** @brief 버퍼 핸들의 키입니다. */
        static constexpr RHIMemoryKey makeBuffer( RHIBufferHandle handle ) { return RHIMemoryKey{ handle.getPacked(), RHIMemoryKeySpace::Buffer }; }
        /** @brief 텍스처 핸들의 키입니다. */
        static constexpr RHIMemoryKey makeTexture( RHITextureHandle handle ) { return RHIMemoryKey{ handle.getPacked(), RHIMemoryKeySpace::Texture }; }
        /** @brief 핸들이 없는 디바이스 내부 객체의 키입니다. 살아 있는 동안 주소가 겹치지 않는 네이티브 객체를 넘깁니다. */
        static RHIMemoryKey makeDeviceObject( const void* pObject )
        {
            return RHIMemoryKey{ static_cast<uint64>( reinterpret_cast<uintptr_t>( pObject ) ), RHIMemoryKeySpace::DeviceObject };
        }
    };

    /** @brief 추적기 항목 하나의 현재 값입니다. */
    struct RHIMemoryTypeStats
    {
        uint64 _liveBytes{ 0 };        ///< 크기를 아는 살아 있는 자원의 바이트 합
        uint32 _liveCount{ 0 };        ///< 크기를 아는 살아 있는 자원 수
        uint32 _unknownSizeCount{ 0 }; ///< 크기를 모르는 살아 있는 자원 수. 바이트 합에는 들어 있지 않다.
    };

    /** @brief 드라이버 사용량이 누구의 것인지 나타냅니다. */
    ENUM()
    enum class RHIMemoryScope : uint8
    {
        Process, ///< 이 프로세스의 사용량(DXGI `QueryVideoMemoryInfo`, `VK_EXT_memory_budget`)
        Device,  ///< 디바이스 전체의 사용량이며 다른 프로세스 몫을 포함한다(`GL_NVX_gpu_memory_info`).
    };

    /**
     * @brief 드라이버가 알려 주는 GPU 메모리 총량과 예산입니다. 모르는 항목은 플래그가 꺼져 있고 값은 0 이며, 임의로 채우지 않습니다.
     * @details 사용량은 로컬(비디오 메모리)과 비로컬(GPU 가 보는 시스템 메모리, 곧 업로드 힙)을 합한 값이고, 예산은 로컬 예산이다.
     *          엔진 추적기도 업로드 힙 버퍼를 세므로 둘을 비교할 수 있다.
     */
    struct SW_API RHIMemoryBudget
    {
        uint64                 _usageBytes;          ///< 드라이버가 센 사용량(로컬 + 비로컬)
        uint64                 _budgetBytes;         ///< 로컬 메모리 예산(넘으면 OS 가 내쫓기 시작한다)
        uint64                 _availableBytes;      ///< 드라이버가 답한 남은 양
        RHIMemoryScope         _scope;               ///< 사용량이 누구의 것인가
        uint8                  _bUsageKnown     : 1; ///< `_usageBytes` 가 드라이버 값이다.
        uint8                  _bBudgetKnown    : 1; ///< `_budgetBytes` 가 드라이버 값이다.
        uint8                  _bAvailableKnown : 1; ///< `_availableBytes` 가 드라이버 값이다.
        [[maybe_unused]] uint8 _reserved        : 5;

        /** @brief 모든 항목을 "모름" 으로 둡니다. */
        RHIMemoryBudget() noexcept;

        /**
         * @brief 세 항목을 모두 아는 예산입니다. 남은 양은 로컬 예산에서 로컬 사용량을 뺀 값이다. DX11 · DX12 · Vulkan(Process)과 GL NVX(Device)가 쓴다.
         * @param scope 사용량이 누구의 것인가입니다.
         * @param usageBytes 로컬 + 비로컬 사용량입니다.
         * @param localUsageBytes 로컬 사용량입니다. 로컬 예산에서 빼 남은 양을 낸다.
         * @param localBudgetBytes 로컬 예산입니다.
         */
        static RHIMemoryBudget makeKnown( RHIMemoryScope scope, uint64 usageBytes, uint64 localUsageBytes, uint64 localBudgetBytes ) noexcept;
    };

    /**
     * @brief 할당기(VMA · D3D12MA) 힙 하나의 통계입니다. Vulkan 은 메모리 힙마다, DX12 는 메모리 세그먼트 그룹(로컬 · 비로컬)마다 하나다.
     * @details 바이트는 할당기가 센 값이라 드라이버 사용량(`RHIMemoryBudget`)과 다를 수 있다(스왑체인 · 드라이버 내부가 빠진다).
     */
    struct SW_API RHIMemoryHeapStats
    {
        uint64 _blockBytes{ 0 };            ///< 할당기가 드라이버에서 받은 블록 바이트(VmaStatistics::blockBytes · D3D12MA Statistics::BlockBytes)
        uint64 _allocationBytes{ 0 };       ///< 그 블록 안에서 자원이 쓰는 바이트
        uint64 _largestFreeRangeBytes{ 0 }; ///< 블록 안에서 가장 큰 빈 연속 구간(unusedRangeSizeMax · UnusedRangeSizeMax)
        uint64 _budgetBytes{ 0 };           ///< 이 힙의 예산(VmaBudget::budget · D3D12MA Budget::BudgetBytes). `_bBudgetKnown` 이 꺼져 있으면 0
        uint32 _heapIndex{ 0 };             ///< Vulkan 메모리 힙 번호 · DX12 세그먼트 그룹 번호(0 로컬, 1 비로컬)
        uint8  _bDeviceLocal{ SW_FALSE };   ///< 비디오 메모리(VK_MEMORY_HEAP_DEVICE_LOCAL_BIT · DXGI_MEMORY_SEGMENT_GROUP_LOCAL)
        uint8  _bBudgetKnown{ SW_FALSE };   ///< 예산이 드라이버 값이다(Vulkan 은 VK_EXT_memory_budget 이 있을 때만 — VMA 의 어림값은 싣지 않는다)

        /**
         * @brief 빈 바이트 가운데 가장 큰 빈 구간에 들지 못한 몫(0 ~ 1)입니다. 빈 바이트가 없으면 0 이다.
         * @details 1 - 가장 큰 빈 구간 / 빈 바이트 합. 0 이면 빈 곳이 한 덩어리라 그만한 자원이 바로 들어가고, 1 에 가까우면 빈 곳이 잘게 흩어져 있다.
         */
        [[nodiscard]] float32 computeFragmentation() const;
    };

    /**
     * @brief 추적기와 드라이버 값을 맞춰 본 결과입니다. 로그 보고와 에디터 패널이 같은 계산을 씁니다.
     * @details "엔진 밖" 은 드라이버 사용량에서 추적기 합을 뺀 값이다. 스왑체인, 드라이버 내부, 추적기에 오르지 않은 디바이스 자원이 여기에 속한다.
     *          사용량을 모르거나 그것이 디바이스 전체 값이면(다른 프로세스 몫이 섞인다) 계산하지 않는다. 추적기가 논리 크기면 음수가 될 수도 있어
     *          부호 있는 값이다.
     */
    struct RHIMemorySummary
    {
        RHIMemoryBudget    _budget{};                                    ///< 마지막으로 읽은 드라이버 값
        uint64             _trackedBytes{ 0 };                           ///< 추적기의 바이트 합(크기 모름 항목 제외)
        int64              _outsideBytes{ 0 };                           ///< 드라이버 사용량 − 추적기 합
        uint32             _liveCount{ 0 };                              ///< 크기를 아는 살아 있는 자원 수(모든 항목의 합)
        uint32             _unknownSizeCount{ 0 };                       ///< 크기를 모르는 살아 있는 자원 수(모든 항목의 합)
        RHIMemorySizeBasis _sizeBasis{ RHIMemorySizeBasis::Allocation }; ///< 추적기 바이트의 기준
        uint8              _bOutsideKnown{ SW_FALSE };                   ///< `_outsideBytes` 를 계산했는가
    };

    /**
     * @class RHIMemoryTracker
     * @brief 디바이스 하나의 GPU 자원 크기를 키별로 기억하고 종류별로 합합니다. 여러 스레드(게임, 렌더, 로더)에서 불러도 됩니다.
     */
    REFLECT( DevReflect )
    class SW_API RHIMemoryTracker
    {
    public:
        /**
         * @brief 살아 있는 GPU 자원 한 줄입니다(`RHIMemoryTracker::collectResources` 가 잠금 아래에서 복사한 값).
         * @details 메모리 스냅숏의 GPU 자원 표 · 렌더링 디버그의 RT 목록이 같은 줄을 읽는다(언리얼 `rhi.DumpResourceMemory` · `ListTextures` 의 줄).
         *          바이트는 추적기의 기준(`RHIMemorySizeBasis` — DX12 · Vulkan 은 할당 크기, DX11 · GL 은 서술로 계산한 크기)이다.
         */
        struct ResourceEntry
        {
            RHIMemoryKey   _key{};
            RHIMemoryType  _type{ RHIMemoryType::Texture };
            uint64         _bytes{ 0 }; ///< `kRHIMemoryUnknownBytes` 면 크기를 모른다
            RHITextureInfo _shape{};    ///< 텍스처의 서술 값(`RHITextureInfo::fromDesc`). 버퍼 · 디바이스 객체는 비어 있다(크기 0 · 포맷 Unknown)
            string         _label{};    ///< 디버그 이름(`IRHIDevice::setTextureDebugName`). 붙이지 않았으면 비어 있다
        };

        REFLECT_BODY( DevReflect );
        /**
         * @brief 서술로 텍스처의 논리 바이트를 계산합니다(밉 전부 × 면 수). 할당 크기를 물을 수 없는 백엔드(DX11, GL)가 씁니다.
         * @return 포맷의 크기를 모르면 `kRHIMemoryUnknownBytes` 입니다.
         */
        static uint64 computeTextureLogicalBytes( const RHITextureDesc& desc );
        /**
         * @brief 장치 종료 때 할당기(VMA · D3D12MA)에 남은 할당 @p liveCount 개를 오류로 남깁니다. 이름은 할당기 통계 JSON @p pStatsJSON 에서 모은다.
         * @details 두 라이브러리의 자세한 통계 JSON(`vmaBuildStatsString` · `D3D12MA::Allocator::BuildStatsString`)은 할당마다 `"Name": "..."` 을 같은 모양으로 적는다.
         */
        static void reportAllocatorLeaks( const utf8* pBackendName, uint32 liveCount, const utf8* pStatsJSON );
        /** @brief 빈 추적기를 만듭니다. 기준은 Allocation 이고 드라이버 값은 "모름" 입니다. */
        RHIMemoryTracker();
        /** @brief 복사를 금지합니다. */
        RHIMemoryTracker( const RHIMemoryTracker& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        RHIMemoryTracker& operator=( const RHIMemoryTracker& ) = delete;

        /**
         * @brief 자원 하나를 추적기에 올립니다. 백엔드가 자원을 만드는 곳 한 군데에서 부릅니다.
         * @param bytes 할당 바이트입니다. `kRHIMemoryUnknownBytes` 면 "크기 모름" 항목으로 셉니다.
         * @details 이미 올라 있는 키면 옛 값을 먼저 빼고 새 값으로 바꾼다(합이 어긋나지 않게). 그것은 해제를 빠뜨린 것이라 경고를 남긴다.
         */
        void recordAllocation( const RHIMemoryKey& key, RHIMemoryType type, uint64 bytes );
        /**
         * @brief 텍스처 하나를 서술 @p desc 의 항목(`classifyTexture`) · 모양과 함께 올립니다. 다섯 백엔드가 텍스처를 만드는 곳에서 이것 하나를 부른다.
         * @details 모양은 자원 목록(`collectResources`)이 그대로 내준다 — 백엔드마다 서술을 다시 읽어 맞추지 않게 공통 면을 여기 하나로 둔다.
         */
        void recordTexture( RHITextureHandle textureHandle, const RHITextureDesc& desc, uint64 bytes );
        /** @brief 올라 있는 자원 @p key 에 디버그 이름 @p label 을 붙입니다(백엔드의 `setTextureDebugName`). 올라 있지 않은 키는 무시한다. */
        void setLabel( const RHIMemoryKey& key, string_view label );
        /** @brief 살아 있는 자원 전부를 @p outListEntry 에 복사합니다(비운 뒤 채운다). 잠금은 복사하는 동안만 잡는다 — 렌더 · 로더 스레드를 오래 막지 않는다. */
        void collectResources( vector<ResourceEntry>& outListEntry ) const;
        /**
         * @brief 자원 하나를 추적기에서 내립니다. 백엔드가 자원을 실제로 해제하는 곳(GPU 지연 해제 콜백) 한 군데에서 부릅니다.
         * @details 올린 때의 종류와 바이트를 그대로 뺀다. 올라 있지 않은 키는 무시한다(추적기를 켜기 전에 만든 자원).
         */
        void recordFree( const RHIMemoryKey& key );

        /** @brief 항목 하나의 현재 값입니다. */
        RHIMemoryTypeStats getStats( RHIMemoryType type ) const;
        /** @brief 모든 항목의 바이트 합입니다(크기 모름 항목 제외). */
        uint64 getTrackedBytes() const;
        /** @brief 항목을 바이트가 큰 순서로 늘어놓습니다(같으면 enum 순서). 보고와 에디터 패널이 같은 순서를 씁니다. */
        array<RHIMemoryType, kEnumCount<RHIMemoryType>> makeTypeOrderByLiveBytes() const;

        /** @brief 이 추적기의 바이트 기준입니다. */
        RHIMemorySizeBasis getSizeBasis() const { return _sizeBasis; }
        /** @brief 백엔드가 자기 기준을 기록합니다(초기화 때 한 번). */
        void setSizeBasis( RHIMemorySizeBasis basis ) { _sizeBasis = basis; }

        /** @brief 드라이버 값을 기록합니다(`IRHIDevice::refreshGPUMemoryBudget`). */
        void setDriverBudget( const RHIMemoryBudget& budget );

        /** @brief 드라이버 값과 추적기를 맞춰 보고 "엔진 밖" 까지 계산합니다. */
        RHIMemorySummary makeSummary() const;

        /**
         * @brief `-gv_profileFrames` 보고의 GPU 테이블을 Info 로그로 남깁니다. CPU 의 "memory by tag" 테이블과 같은 형태입니다.
         * @details 항목별(바이트가 큰 순서)로 살아 있는 바이트, 비율, 개수, 크기 모름 수와 드라이버 사용량, 예산, 남은 양, 엔진 밖을 적는다.
         *          모르는 값은 "모름" 으로 찍는다. Info 로그가 빠지는 구성(Shipping)에서는 아무것도 하지 않는다.
         * @param pBackendName 테이블 머리에 적을 백엔드 이름입니다.
         */
        void report( const utf8* pBackendName ) const;

    private:
        /** @brief 키 하나가 올라 있는 동안 기억하는 값입니다. 해제는 이 값을 그대로 뺍니다. */
        struct LiveEntry
        {
            uint64         _bytes{ 0 };
            RHIMemoryType  _type{ RHIMemoryType::Texture };
            RHITextureInfo _shape{};
            string         _label{};
        };

        /** @brief 항목 하나를 한 번의 잠금으로 올립니다(`recordAllocation` · `recordTexture` 의 몸통). 모양 @p shape 는 텍스처만 채운다. */
        void recordEntry( const RHIMemoryKey& key, RHIMemoryType type, uint64 bytes, const RHITextureInfo& shape );
        /** @brief 추적기에서 항목 하나를 뺍니다. `_mutex` 를 잡고 부릅니다. */
        void subtractLocked( const LiveEntry& entry ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 텍스처 서술이 어느 항목에 속하는지 정합니다. 다섯 백엔드가 이 판정 하나를 씁니다.
         * @details 트랜지언트 풀이 만든 것(`_bIsTransient`)이 먼저이고, 렌더 타깃, 깊이, UAV 면 RenderTarget, 나머지는 Texture 다.
         */
        FUNCTION( TestCallable )
        static RHIMemoryType classifyTexture( const RHITextureDesc& desc );
        /** @brief 할당기 통계 JSON @p pStatsJSON(nullptr 이면 빈 것)의 할당 이름을 나온 차례로 모읍니다(이름 없는 할당은 들지 않는다). */
        FUNCTION( TestCallable )
        static vector<string> collectAllocatorStatsNames( const utf8* pStatsJSON );

    private:
        PROPERTY( NoSave )
        mutable mutex                    _mutex;
        unordered_map<uint64, LiveEntry> _arrMapIDToEntry[kEnumCount<RHIMemoryKeySpace>] SW_GUARDED_BY( _mutex );
        RHIMemoryTypeStats               _arrStat[kEnumCount<RHIMemoryType>] SW_GUARDED_BY( _mutex );
        PROPERTY( NoSave )
        RHIMemoryBudget _driverBudget SW_GUARDED_BY( _mutex );
        RHIMemorySizeBasis            _sizeBasis;
    };
} // namespace sw

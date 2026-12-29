/**
 * @file RHIStructuredBuffer.h
 * @brief 구조 버퍼 하나와 그 뷰(SRV/UAV), 용량을 함께 보관합니다(언리얼 `FRWBufferStructured` 자리).
 */
#pragma once
#include "Core/Container/vector.h"

#include "Engine/Base/RHIDescriptorIndex.h"
#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferDesc.h"

namespace sw
{
    class IRHIDevice;
    class RHIUploadPhase;

    /**
     * @struct RHIStructuredBuffer
     * @brief 매 프레임 크기가 변할 수 있는 구조 버퍼의 수명과 뷰 등록을 한 곳에 모읍니다.
     * @details GPU 드리븐 경로는 같은 패턴을 계속 반복합니다: "용량이 모자라면 이전 뷰를 등록 해제하고
     *          버퍼를 다시 만들고 새 뷰를 등록한다". GPUScene 만 해도 인스턴스, 가시 목록, 배치 구간,
     *          간접 인자, 머티리얼 데이터로 다섯 번이고, 그중 하나에서 UAV 등록을 빠뜨려도 컴파일은
     *          통과합니다. 여기 모아 두면 그럴 여지가 없습니다.
     *
     *          뷰를 먼저 등록 해제하고 버퍼를 지우는 순서가 중요합니다. 반대로 하면 bindless
     *          레지스트리에 죽은 핸들을 가리키는 항목이 남습니다.
     *
     *          옮기기만 된다 — 사본이 있으면 같은 버퍼를 두 번 놓거나 다시 만든 뒤의 옛 번호를 쓴다.
     *
     * @note 이 타입은 RHI ABI 가 아니라 그 위의 편의 계층입니다. 백엔드 모듈이 아니라 엔진이 씁니다.
     */
    struct SW_API RHIStructuredBuffer
    {
        RHIBufferHandle         _buffer{ 0 };
        RHIBufferSRVIndex       _srv = kInvalidDescriptorIndex;
        RHIUnorderedAccessIndex _uav = kInvalidDescriptorIndex;
        /// @brief 지금 버퍼가 담을 수 있는 원소 수입니다. 요청이 이보다 크면 다시 만듭니다.
        uint32 _capacityElements{ 0 };
        uint32 _elementSize{ 0 };
        /**
         * @brief 이 버퍼를 만든 때의 세대 번호입니다 — 프로세스 전체에서 만들 때마다 오르는 값이라 어떤 두 생성도 같지 않다(0 은 아직 안 만듦).
         *        "지난번에 올린 버퍼와 같은가" 는 핸들이 아니라 이 값으로 견준다 — 다시 만든 버퍼가 옛 핸들 번호를 받아도, 이 구조체를 다시 세워도(장치 교체 · 재초기화)
         *        새 버퍼는 옛 기록과 같을 수 없다. 칸마다 0 부터 세던 생성 횟수는 다시 세운 칸이 옛 값(1)과 겹쳐 새 버퍼를 올린 것으로 보고 비워 두었다.
         */
        uint64 _generation{ 0 };

        RHIStructuredBuffer() = default;
        RHIStructuredBuffer( RHIStructuredBuffer&& other ) noexcept { swap( other ); }
        RHIStructuredBuffer& operator=( RHIStructuredBuffer&& other ) noexcept
        {
            swap( other );
            return *this;
        }
        RHIStructuredBuffer( const RHIStructuredBuffer& )            = delete;
        RHIStructuredBuffer& operator=( const RHIStructuredBuffer& ) = delete;

        /** @brief 두 칸의 내용을 맞바꿉니다. 옮기기가 쓴다 — 대입한 쪽의 옛 내용은 @p other 에 남는다(임시면 잊는다). */
        void swap( RHIStructuredBuffer& other ) noexcept;
        /** @brief 버퍼가 만들어져 있는지 확인합니다. */
        bool isValid() const { return _buffer != nullptr; }

        /**
         * @brief 같은 인자로 `ensureCapacity` 를 부르면 다시 만들지 않고 돌려주는지입니다. 새로 만들 때만 읽는 시작 내용(`pInitialData`)을 매번 짓지 않으려고 부르는 쪽이 묻는다.
         * @details `ensureCapacity` 의 "충분하다" 판정이 곧 이 함수다(둘이 어긋나지 않게 한 곳에 적는다).
         */
        [[nodiscard]] bool hasCapacity( uint32 elementSize, uint32 elementCount, bool bNeedsSRV, bool bNeedsUAV ) const;

        /**
         * @brief 용량을 확보합니다. 모자라면 다시 만들고, 충분하면 그대로 둡니다. 같은 원소의 버퍼를 키울 때는 1.5 배 이상으로 키웁니다(처음은 요청 그대로).
         * @details 요청한 usage 그대로 한 번만 만듭니다. 못 만들면 크기와 usage 를 오류로 남기고 false 이며, UAV 를 뺀 버퍼나 다른 생성 함수로
         *          대신 만들지 않습니다 — 컴퓨트(UAV)를 쓸 수 없는 백엔드는 부르는 쪽이 `RHICapabilities::_bCompute` 로 가려 UAV 를 요청하지 않습니다.
         * @param elementCount 0 이면 버퍼를 해제합니다.
         * @param pInitialData 만들 때 넣을 내용입니다(@p elementCount 개, 없으면 nullptr). 만든 뒤에 어차피 올리는 쪽은 nullptr 를 넘긴다 — 같은 내용을 두 번 올린다.
         * @return 요청한 용량을 확보했으면 true 입니다.
         */
        [[nodiscard]] bool ensureCapacity( IRHIDevice* pDevice, uint32 elementSize, uint32 elementCount, RHIBufferUsage usage,
                                           bool bNeedsSRV, bool bNeedsUAV, const void* pInitialData );

        /**
         * @brief `byteOffset` 부터 byteSize 만큼 업로드합니다(`IRHIDevice::updateBufferRange`).
         * @details 업로드 구간 토큰(`RHIUploadPhase`)을 받는다. 토큰은 그래프 앞의 준비 단계만 만들 수 있어, 패스 몸통에서 부르는 코드는 컴파일되지 않는다.
         * @return 갱신 결과입니다. 버퍼 · 내용이 없으면 할 일이 없어 `Accepted` 다. 지난 내용과 견주어 바뀐 것만 올리는 쪽은 `Accepted` 가 아니면 다음 프레임에 통째로 다시 낸다.
         */
        [[nodiscard]] RHISubmitResult upload( const RHIUploadPhase& phase, const void* pData, uint32 byteSize, uint32 byteOffset = 0 ) const;
        /** @brief 버퍼 앞 @p byteSize 바이트를 @p fillBytes 가 채운 내용으로 올립니다(`IRHIDevice::fillBuffer` — 되면 업로드 메모리에 바로 쓴다). 버퍼가 없으면 `Accepted` 이고 본문을 부르지 않는다. */
        [[nodiscard]] RHISubmitResult fill( const RHIUploadPhase& phase, uint32 byteSize, const RHIBufferFillDelegate& fillBytes ) const;
        /// @brief 두 조각 사이가 이만큼(바이트) 이하면 사이까지 한 조각으로 올립니다 — 조각마다 복사 명령이 하나 더 나간다. 인스턴스 원소 여럿을 덮는 크기다.
        static constexpr uint32 kDirtyMergeGapBytes = 1024;
        /// @brief 합친 조각이 건너뛰는 바이트가 전체의 이 몫(1/4) 이하면 전체를 한 조각으로 올립니다(아끼는 복사보다 조각이 많은 비용이 크다).
        static constexpr uint32 kFullUploadFraction = 4;
        /// @brief 한 번의 갱신이 내는 조각 수의 목표 상한입니다. 넘으면 붙이는 간격을 두 배씩 넓힌다(원본 · 목적 오프셋이 다른 조각은 붙지 않아 넘을 수 있다).
        static constexpr uint32 kMaxUploadRegionCount = 256;

        /** @brief 바뀐 바이트 @p dirtyBytes 가 전체 @p byteSize 에서 그 1/`kFullUploadFraction` 을 뺀 것 이상이면 조각을 만들지 않고 전체를 올립니다. */
        static bool shouldUploadWhole( uint64 dirtyBytes, uint64 byteSize ) { return dirtyBytes >= byteSize - byteSize / kFullUploadFraction; }
        /** @brief 원본 · 목적 오프셋이 같은 두 조각 사이가 @p gapBytes 이하면 @p inoutLast 를 @p region 끝까지 늘리고 true 입니다. @p region 은 @p inoutLast 보다 앞서 시작하지 않는다. */
        static bool mergeDirtyRegion( RHIBufferCopyRegion& inoutLast, const RHIBufferCopyRegion& region, uint64 gapBytes );
        /** @brief 목적 오름차순으로 조각을 모을 때, 마지막 조각과 `kDirtyMergeGapBytes` 이하로 가까우면 붙입니다. 흩어진 대량 변경이 긴 목록이 되어 정렬되지 않게 만들 때 붙인다. */
        static void appendDirtyRegion( vector<RHIBufferCopyRegion>& inoutListRegion, const RHIBufferCopyRegion& region );

        /**
         * @brief 바뀐 조각을 올립니다. 가까운 조각 합침 · 전체 올림은 여기서 고른다(`coalesceDirtyRegions`). 결과는 `upload` 와 같다.
         * @param pMirror 버퍼 앞 @p byteSize 바이트의 최신 사본입니다. 사이 칸을 함께 올리므로 낡은 칸이 있으면 안 되고, 그 칸을 GPU 가 쓴다면 업로드 뒤 매 프레임 CPU 값과 무관하게 다시 써야 합니다.
         * @param inoutListRegion 바뀐 조각입니다. 실제로 올린 조각으로 바뀝니다(업로드 계측).
         */
        [[nodiscard]] RHISubmitResult uploadDirtyRegions( const RHIUploadPhase& phase, const void* pMirror, uint32 byteSize, vector<RHIBufferCopyRegion>& inoutListRegion ) const;
        /**
         * @brief 올릴 조각을 정리합니다. 목적 순으로 늘어놓고, 원본 · 목적 오프셋이 같은(사본을 그대로 올리는) 조각끼리만 `kDirtyMergeGapBytes` 이하 사이를 붙인다.
         * @details 모두 오프셋이 같고 붙인 바이트가 @p byteSize 에서 그 1/`kFullUploadFraction` 을 뺀 것 이상이면 `[0, byteSize)` 한 조각입니다.
         */
        static void coalesceDirtyRegions( vector<RHIBufferCopyRegion>& inoutListRegion, uint32 byteSize );

        /**
         * @brief 지난번에 올린 원소 배열과 이번 배열을 원소 단위로 견주어 바뀐 구간만 조각으로 냅니다(인스턴스 버퍼의 바뀐 구간 업로드와 같은 일을 라이트 · 프로브도 한다).
         * @details 두 배열은 같은 원소 크기 @p stride 이고 같은 자리가 같은 버퍼 칸이다. 이번이 더 길면 늘어난 꼬리는 모두 바뀐 것이다. 원본과 목적 오프셋은 같다(이번 배열이 원본 블롭이다).
         * @param outListRegion 앞 내용은 지운다. 바뀐 것이 없으면 빈다.
         */
        static void collectChangedRegions( const void* pPrevious, uint32 previousCount, const void* pCurrent, uint32 currentCount, uint32 stride, vector<RHIBufferCopyRegion>& outListRegion );
        /**
         * @brief 지난번에 올린 배열과 이번 배열을 버퍼 원소 크기 단위로 견주어 바뀐 구간만 올립니다(`collectChangedRegions` 뒤 `uploadDirtyRegions`). 결과는 `uploadDirtyRegions` 와 같다.
         * @param pAlwaysRegion 두 배열이 같아도 올릴 조각입니다(GPU 가 덮어써 견줄 수 없는 칸). 없거나 0 바이트면 더하지 않는다.
         * @param listScratchListRegion 조각을 모으는 임시 목록입니다(앞 내용은 지운다).
         * @param outUploadedBytes 올린 조각의 바이트 합입니다(업로드 계측).
         */
        [[nodiscard]] RHISubmitResult uploadChangedRegions( const RHIUploadPhase& phase, const void* pPrevious, uint32 previousCount, const void* pCurrent, uint32 currentCount,
                                                            const RHIBufferCopyRegion* pAlwaysRegion, vector<RHIBufferCopyRegion>& listScratchListRegion, uint32& outUploadedBytes ) const;

        /** @brief 뷰를 등록 해제하고 버퍼를 지웁니다. 여러 번 불러도 안전합니다. */
        void release( IRHIDevice* pDevice );
    };
} // namespace sw

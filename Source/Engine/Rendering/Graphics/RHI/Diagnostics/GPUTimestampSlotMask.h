/**
 * @file GPUTimestampSlotMask.h
 * @brief GPU 타임스탬프 슬롯마다 한 비트(기록됨 · 준비됨)의 집합입니다. 다섯 백엔드와 공통 해석(`RHITimestampFrame`)이 같은 형식을 쓴다.
 * @details 비트 연산은 이 형식(`RHISlotMask`)의 함수로만 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"

#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/RHISlotMask.h"

namespace sw
{
    /** @brief 타임스탬프 슬롯 비트 집합입니다. */
    using GPUTimestampSlotMask = RHISlotMask<constant::render::kMaxGPUTimestampSlot>;

    /**
     * @struct GPUTimestampSlotAtomicMask
     * @brief 여러 기록 스레드가 함께 세우는 슬롯 비트 집합입니다(DX11 Deferred Context · DX12 병렬 리스트). 단어마다 원자 연산이다.
     * @details 슬롯 하나는 단어 하나에만 있어 `set` 은 단어 하나의 fetch_or 다. `load` 는 단어별로 읽는다 — 프레임 끝에 기록이 모두 끝난 뒤 부르므로 단어 사이의 순서가 필요 없다.
     */
    struct GPUTimestampSlotAtomicMask
    {
        atomic<uint64> _arrWord[GPUTimestampSlotMask::kWordCount]{};

        void set( uint32 slotIndex )
        {
            if ( slotIndex < constant::render::kMaxGPUTimestampSlot )
                _arrWord[slotIndex / GPUTimestampSlotMask::kBitsPerWord].fetch_or( uint64{ 1 } << ( slotIndex % GPUTimestampSlotMask::kBitsPerWord ), std::memory_order_relaxed );
        }
        [[nodiscard]] GPUTimestampSlotMask load() const
        {
            GPUTimestampSlotMask mask;
            for ( uint32 wordIndex = 0; wordIndex < GPUTimestampSlotMask::kWordCount; ++wordIndex )
            {
                mask._arrWord[wordIndex] = _arrWord[wordIndex].load( std::memory_order_relaxed );
            }
            return mask;
        }
        void clear()
        {
            for ( atomic<uint64>& word : _arrWord )
            {
                word.store( 0, std::memory_order_relaxed );
            }
        }
    };
} // namespace sw

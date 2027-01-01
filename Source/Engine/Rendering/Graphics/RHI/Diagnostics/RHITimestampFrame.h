/**
 * @file RHITimestampFrame.h
 * @brief GPU 타임스탬프 슬롯을 마이크로초 목록으로 해석하는 규칙과 그 규칙이 받는 슬롯 비트 집합입니다. 다섯 백엔드의 공통부입니다.
 * @details 백엔드마다 다른 것은 틱을 읽는 방법(쿼리 객체, 리드백 버퍼, 가용 비트)과 틱의 단위뿐입니다. 기준점을 고르고
 *          (가장 이른 시각이지 번호가 낮은 슬롯이 아닙니다) 기록되지 않은 슬롯을 음수로 표시하는 규칙은 다섯 백엔드가 같으므로 여기 한 벌만 둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/RHISlotMask.h"

namespace sw
{
    /** @brief GPU 타임스탬프 슬롯마다 한 비트(기록됨 · 준비됨)의 집합입니다. 다섯 백엔드와 공통 해석이 같은 형식을 쓰고, 비트 연산은 이 형식의 함수로만 한다. */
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

    /**
     * @struct RHITimestampFrame
     * @brief 이미 끝난 한 프레임의 타임스탬프입니다(`IRHIDevice::readTimestamps`).
     * @details 슬롯 값은 기준점(그 프레임에서 가장 이른 슬롯) 뒤 마이크로초이고, 기준점 자체는 GPU 시계의 나노초입니다. 엔진 테이블(`GPU.<패스>`)은
     *          차이만 쓰고, 외부 프로파일러(Tracy GPU 타임라인)는 기준점으로 절대 시각을 만들어 CPU 시계와 맞춥니다
     *          (`IRHIDevice::readGPUClockNanos` 와 같은 시계 영역).
     */
    struct SW_API RHITimestampFrame
    {
        /**
         * @struct QueueClockSample
         * @brief 두 큐의 GPU 시계를 CPU 시계와 함께 이어서 찍은 표본 하나입니다(DX12 `GetClockCalibration` — 주파수와 시계는 큐마다 묻는다).
         */
        struct QueueClockSample
        {
            uint64 _graphicsGPUTick{ 0 }; ///< 그래픽스 큐 GPU 틱
            uint64 _graphicsCPUTick{ 0 }; ///< 그 순간의 CPU 틱
            uint64 _computeGPUTick{ 0 };  ///< 컴퓨트 큐 GPU 틱
            uint64 _computeCPUTick{ 0 };  ///< 그 순간의 CPU 틱
        };

        vector<float32>      _listMicro;          ///< 슬롯마다 기준점 뒤 마이크로초. 기록되지 않은 슬롯은 음수, 읽을 것이 없으면 비어 있다
        int64                _originNanos{ 0 };   ///< 기준점(가장 이른 슬롯)의 GPU 시계 나노초
        GPUTimestampSlotMask _computeQueueMask{}; ///< 비동기 컴퓨트 큐 리스트가 적은 슬롯. 그래픽스 큐와 시간이 겹치므로 한 트리(형제 순서)로 내지 않는다

        /**
         * @brief 준비된 슬롯의 틱을 기준점(가장 이른 틱) 기준 마이크로초로 풀고, 기준점을 나노초로 둡니다.
         * @details 디바이스가 없어도 돌아 `RHITimestampTest` 가 검증한다. 기준점은 가장 이른 시각이지 번호가 낮은 슬롯이 아닙니다. 프레임 시작 표식은 번호가 큰 슬롯에 적히므로(패스 슬롯과
         *          겹치지 않게 뒤쪽을 씁니다), 낮은 번호를 기준으로 삼으면 그 값이 음수가 되어 0 으로 잘립니다. 어느 슬롯을 기준으로 삼든
         *          구간 차이는 같습니다.
         * @param pTick 슬롯마다의 틱, `constant::render::kMaxGPUTimestampSlot` 개. 준비되지 않은 슬롯의 값은 읽지 않습니다.
         * @param readyMask 이번에 읽힌 슬롯의 비트.
         * @param computeQueueMask 비동기 컴퓨트 큐 리스트가 적은 슬롯(`RHITimestampRing::getComputeQueueMask`). 틱은 이미 그래픽스 큐 시계여야 합니다.
         * @param nanosPerTick 틱 하나가 몇 나노초인가 (DX: 1e9 / 주파수, GL: 1, Vulkan: timestampPeriod). `readGPUClockNanos` 와 같은 환산이어야 합니다.
         * @param outFrame 슬롯 수만큼 채웁니다. 기록되지 않은 슬롯은 -1 이고, 부르는 쪽이 그 쌍을 통째로 버리는 약속입니다. readyMask 가 비었으면 비웁니다.
         * @return 하나라도 풀었으면 true 입니다.
         */
        static bool tryResolve( const uint64* pTick, const GPUTimestampSlotMask& readyMask, const GPUTimestampSlotMask& computeQueueMask, float64 nanosPerTick,
                                RHITimestampFrame& outFrame );

        /** @brief 틱을 GPU 시계 나노초로 바꿉니다(`resolve` 의 기준점과 `readGPUClockNanos` 가 같은 환산을 쓰게 한 곳에 둡니다). */
        static int64 convertTickToNanos( uint64 tick, float64 nanosPerTick );

        /** @brief 두 큐 시계를 잴 때의 표본 수입니다(중앙값 — 한 표본이 두 호출 사이에 선점돼도 남는다). */
        static constexpr uint32 kQueueClockSampleCount = 5;

        /**
         * @brief 컴퓨트 큐 틱에 더하면 그래픽스 큐 시계의 틱이 되는 값입니다(두 큐의 GPU 주파수가 같을 때).
         * @details 두 GPU 시계를 각자의 CPU 표본으로 잇는다. 표본 하나는 두 시계를 읽는 사이에 선점되면 수백 µs 어긋나므로 표본들의 중앙값을 쓴다.
         *          중앙값이 @p sameClockTolerance 안이면 같은 카운터로 보고 0 을 준다(표본 잡음을 패스 시간에 섞지 않는다).
         *          프레임 중에 다시 재므로 표본은 고정 배열이다(할당 없음).
         */
        static int64 computeComputeQueueTickOffset( const QueueClockSample ( &arrSample )[kQueueClockSampleCount], uint64 gpuFrequency, uint64 cpuFrequency,
                                                    Duration sameClockTolerance );
    };
} // namespace sw

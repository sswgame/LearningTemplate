/**
 * @file SpanAllocator.h
 * @brief 한 버퍼 안의 연속 구간(시작, 개수)을 내주고 돌려받는 구간 할당기입니다. 언리얼 `FSpanAllocator`(GPUScene 의 인스턴스 · 프리미티브 구간)에 해당합니다.
 *
 * [무엇을 푸는가]
 * 정점 풀처럼 "여러 메시의 데이터를 GPU 버퍼 하나에 이어 붙이는" 자료는 집합이 조금만 바뀌어도 전부를 다시 이어 붙이면 버퍼 전체를
 * 다시 올려야 한다(셀 하나를 스트리밍해 들이면 월드 전체가 올라간다). 구간을 따로 내주고 돌려받으면 바뀐 메시의 구간만 올리면 된다.
 *
 * [어떻게]
 * 빈 구간 목록을 시작 오름차순으로 들고 있다. 할당은 가장 잘 맞는 빈 구간(크기가 같거나 가장 작게 남는 것)에서 앞쪽을 잘라 주고,
 * 반납은 그 위치에 끼워 넣으며 앞뒤 빈 구간과 합친다. 그래서 빈 구간끼리 붙어 있는 일이 없다.
 *
 * [미뤄 돌려받기]
 * CPU 가 GPU 버퍼에 직접 쓰는 곳(업로드 힙 정점 버퍼)은 반납한 구간을 곧바로 다시 주면 아직 끝나지 않은 앞 프레임이 읽는 중인 구간을
 * 덮어쓴다. `freeDeferred` 는 구간을 번호(프레임)와 함께 대기열에 두고, `retireDeferred( 번호 )` 가 그 번호 이하를 빈 목록으로 옮긴다.
 * 번호는 부르는 쪽이 정한다(렌더러 풀은 GPU 펜스 값 — 이 헤더의 `RHIFence`).
 *
 * [펜스]
 * `RHIFence` 는 그 번호를 내는 쪽이다. 펜스를 쓰는 곳은 구간 풀(`GPUSpanPool`)뿐이라 같은 헤더에 둔다(헤더를 따로 두면 `FrameRecorder.h` 가 끌어오는 헤더가 하나 늘어 린트 `header-include-limits` 에 걸린다).
 *
 * @note 잠금은 없다 — 한 스레드(정점 풀은 렌더 스레드)가 소유한다. 같은 구간을 두 번 반납하거나 범위 밖을 반납하는 것은 부르는 쪽의
 *       결함이라 단언으로 알리고 무시한다. 미뤄 돌려받기 없이 쓰는 곳(`PrimitiveRegistry` 의 인스턴스 항목 구간)도 있지만, 펜스와 한 헤더라 RHI 에 둔다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Graphics/RHI/Backend/RHIRetireList.h"

namespace sw
{
    class IRHIDevice;

    /**
     * @class SpanAllocator
     * @brief 용량 안에서 연속 구간을 내주고 돌려받습니다. 단위(정점, 원소, 바이트)는 부르는 쪽이 정합니다.
     */
    class SW_API SpanAllocator final
    {
    public:
        /** @brief 할당할 수 없을 때 `allocate` 가 돌려주는 값입니다. */
        static constexpr uint32 kInvalidOffset = constant::invalid_index::kUint32;

        /** @brief 빈 구간 하나입니다. */
        struct Span
        {
            uint32 _offset{ 0 };
            uint32 _count{ 0 };
        };

        /** @brief 용량 0 으로 시작합니다. `reset` 이나 `grow` 로 용량을 줍니다. */
        SpanAllocator();
        /** @brief 용량 전체가 비어 있는 할당기를 만듭니다. */
        explicit SpanAllocator( uint32 capacity );

        /** @brief 내준 구간과 대기 중인 반납을 모두 버리고 용량 전체를 빈 구간 하나로 둡니다. */
        void reset( uint32 capacity );
        /** @brief 용량을 늘려 꼬리에 빈 구간을 더합니다. 줄이지 않습니다(작거나 같으면 아무것도 하지 않습니다). */
        void grow( uint32 newCapacity );

        /**
         * @brief `count` 개짜리 연속 구간을 내줍니다.
         * @return 구간 시작입니다. 맞는 빈 구간이 없으면 `kInvalidOffset` 이며, 그때는 용량을 늘리거나(`grow`) 다시 채워야(`reset`) 합니다.
         */
        [[nodiscard]] uint32 allocate( uint32 count );
        /** @brief 구간을 곧바로 돌려받습니다. 앞뒤 빈 구간과 합칩니다. */
        void free( uint32 offset, uint32 count );
        /** @brief 구간을 `fenceValue` 번호와 함께 대기열에 둡니다. `retireDeferred( fenceValue 이상 )` 이 불릴 때까지 다시 내주지 않습니다. */
        void freeDeferred( uint32 offset, uint32 count, uint64 fenceValue );
        /** @brief 번호가 `fenceValue` 이하인 대기 구간을 모두 빈 목록으로 옮깁니다. */
        void retireDeferred( uint64 fenceValue );

        /** @brief 용량(단위 수)을 반환합니다. */
        uint32 getCapacity() const { return _capacity; }
        /** @brief 내준 단위 수의 합을 반환합니다. 대기 중인 반납도 아직 내준 것으로 셉니다. */
        uint32 getAllocatedCount() const { return _allocatedCount; }
        /** @brief 대기 중인 반납 구간 수를 반환합니다. */
        uint32 getDeferredSpanCount() const { return static_cast<uint32>( _listDeferredSpan.size() ); }
        /** @brief 빈 구간 수를 반환합니다. 조각난 정도를 봅니다. */
        uint32 getFreeSpanCount() const { return static_cast<uint32>( _listFreeSpan.size() ); }
        /** @brief 가장 큰 빈 구간의 크기를 반환합니다. 이보다 큰 할당은 실패합니다. */
        uint32 getLargestFreeCount() const;
        /** @brief 내준 구간(대기 중 포함)이 닿는 끝, 곧 마지막 내준 단위 다음 위치를 반환합니다. 비어 있으면 0 입니다. */
        uint32 getUsedEnd() const;

    private:
        /** @brief 빈 목록에 구간을 끼워 넣고 이웃과 합칩니다. 겹치면 단언하고 거절합니다. */
        [[nodiscard]] bool insertFreeSpan( uint32 offset, uint32 count );

    private:
        /// @brief 빈 구간들입니다. 시작 오름차순이고 서로 겹치거나 맞닿지 않습니다.
        vector<Span> _listFreeSpan;
        /// @brief 대기 중인 반납입니다. 키는 펜스 값이고, 넣은 순서대로 돌려받습니다(번호가 늘어나는 순서라고 가정하지 않습니다).
        RHIRetireList<Span> _listDeferredSpan;
        /// @brief `retireDeferred` 가 꺼낸 구간을 담는 임시 목록입니다. 프레임마다 부르므로 용량을 남겨 할당을 되풀이하지 않습니다.
        vector<Span> _listReadySpan;
        uint32       _capacity;
        uint32       _allocatedCount;
    };

    /**
     * @class RHIFence
     * @brief "이 자원은 펜스 값 N 이 끝나면 다시 쓴다" 를 형식으로 적는 렌더러 쪽 펜스입니다. `IRHIDevice::notifyFrameCompletion`(GPU 완료 통지) 위에 섭니다.
     * @details 펜스 값(1 부터)을 내고 GPU 가 끝낸 값을 원자적으로 기억한다. 구간 풀(`GPUSpanPool`)은 돌려받은 구간을 GPU 가 그 구간을 읽던 프레임을 끝낸 뒤에만
     *          다시 내준다. `signal` 이 낸 값을 키로 두고(`SpanAllocator::freeDeferred`), 디바이스가 그 프레임의 GPU 작업을 끝냈다고 알려 준 값(`getCompletedValue`)까지만
     *          돌려받는다(`retireDeferred`). 프레임 수로 짐작하지 않는다(호출이 프레임마다 정확히 한 번이고 앞서가기 상한이 상수와 같아야만 맞는다).
     *          언리얼 RHI 의 지연 삭제(펜스가 지난 뒤 `FRHIResource` 를 놓는 줄)와 D3D12 의 펜스 값 링(`Signal` 값 ≤ `GetCompletedValue` 인 칸만 재사용)과
     *          같은 모양이다(기억에 의존한 비교). 백엔드의 프레임 시리얼을 바깥에 드러내지 않고 계약 함수 하나만 쓴다(다섯 백엔드가 같은 약속을 이미 테스트로 건다).
     *          완료 값은 공유 칸에 둔다. 디바이스 해제 큐에 맡긴 콜백이 풀보다 오래 살 수 있고(종료 · 장치 교체) 풀이 이동해도 콜백이 같은 칸을 가리킨다.
     *          `signal` 은 `notifyFrameCompletion` 과 같이 렌더 스레드(프레임을 기록하는 스레드)에서만 부른다. 완료 값은 어느 스레드에서 읽어도 된다.
     * @code
     *     const uint64 fenceValue = _fence.signal( *pDevice ); // 렌더 스레드, 프레임 기록 중
     *     _allocator.retireDeferred( _fence.getCompletedValue() );
     *     _allocator.freeDeferred( offset, count, fenceValue );
     * @endcode
     */
    class SW_API RHIFence
    {
    public:
        RHIFence();
        ~RHIFence() = default;
        // 복사하면 두 펜스가 완료 칸 하나를 나누면서 낸 값은 따로 세어, 한쪽의 완료가 다른 쪽의 값을 끝냈다고 잘못 알린다 — 이동만 둔다(풀이 이동한다).
        RHIFence( const RHIFence& )                = delete;
        RHIFence& operator=( const RHIFence& )     = delete;
        RHIFence( RHIFence&& ) noexcept            = default;
        RHIFence& operator=( RHIFence&& ) noexcept = default;

        /**
         * @brief 새 펜스 값을 내고, 지금 기록 중인(프레임 밖이면 다음에 낼) 프레임의 GPU 작업이 끝나면 완료 값을 그 값으로 올리게 디바이스에 맡깁니다.
         * @return 낸 펜스 값입니다. 이 호출 앞에 GPU 에 낸 작업이 읽던 자원은 이 값이 끝나면 다시 써도 된다.
         */
        [[nodiscard]] uint64 signal( IRHIDevice& device );
        /** @brief GPU 가 끝낸 가장 큰 펜스 값입니다(아직 없으면 0). 뒤로 가지 않습니다. */
        uint64 getCompletedValue() const { return _pCompletedValue->load( std::memory_order_acquire ); }
        /** @brief 마지막으로 낸 펜스 값입니다(아직 없으면 0). */
        uint64 getLastSignalValue() const { return _lastSignalValue; }

    private:
        shared_ptr<atomic<uint64>> _pCompletedValue; ///< 완료 통지(`Completed`)가 올린다(fetch_max) — 콜백은 백엔드가 완료를 확인하는 스레드에서 불린다
        uint64                     _lastSignalValue{ 0 };
    };
} // namespace sw

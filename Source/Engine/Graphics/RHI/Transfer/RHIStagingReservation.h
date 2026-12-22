/**
 * @file RHIStagingReservation.h
 * @brief 예산 · 링 전체를 잡아야 하는 스테이징 요청이 굶지 않게 하는 예약 시계입니다. 구간 할당기(`RHIStagingAllocator`)와 바이트 예산(`RHIStagingBudget`)이 같이 쓴다.
 * @details 못 받은 큰 요청이 예약을 남기면 그 시간 동안 작은 요청은 자리가 있어도 받지 않아 복사 중인 것이 비게 한다. 큰 요청이 다시 올 때마다 예약이 연장되고,
 *          다시 오지 않으면(호출자가 포기) 끝나 작은 요청을 다시 받는다. 원자 값 하나라 잠금 없이 부를 수 있다(할당기는 자기 잠금 아래에서 부른다).
 *          시계는 호출자가 넘긴다 — 시간 규칙을 GPU 없이 결정적으로 시험하려는 것이다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    /**
     * @class RHIStagingReservation
     * @brief 큰 요청의 예약 하나입니다(끝나는 시각). 어느 스레드에서나 부릅니다.
     */
    class RHIStagingReservation
    {
    public:
        /// @brief 예약 시간의 기본값입니다. 측정값이 아니라 추정이다: 프레임마다 다시 내는 호출자(10 fps 이상)가 끊김 없이 예약을 이어 가고, 포기한 요청이 작은 요청을 막는 시간은 짧게 둔다.
        static constexpr Duration kDefaultDuration = Duration::fromMilliseconds( 250 );

        RHIStagingReservation()
            : _untilNanoseconds{ 0 }
            , _duration{}
        {
        }

        RHIStagingReservation( const RHIStagingReservation& )            = delete;
        RHIStagingReservation& operator=( const RHIStagingReservation& ) = delete;

        /** @brief 예약 시간을 정하고 예약을 지웁니다. 0 이면 예약하지 않습니다. 다른 스레드가 쓰기 전에 부릅니다. */
        void initialize( Duration duration )
        {
            SW_ASSERT( duration >= Duration::zero() );
            _duration = duration;
            clear();
        }

        /** @brief 예약을 지웁니다(큰 요청이 들어왔거나 장치를 내릴 때). */
        void clear() { _untilNanoseconds.store( 0, std::memory_order_release ); }

        /** @brief 큰 요청이 못 받은 뒤 예약을 남기거나 연장합니다(시간이 0 이면 아무것도 하지 않는다). */
        void arm( MonotonicNanoseconds now )
        {
            if ( _duration > Duration::zero() )
                _untilNanoseconds.store( ( now + _duration ).count(), std::memory_order_release );
        }

        /** @brief 예약이 살아 있어 작은 요청을 받지 말아야 하면 true 입니다. 끝난 예약(큰 요청이 다시 오지 않았다)은 시각이 지났으므로 그대로 둔다. */
        [[nodiscard]] bool isBlocking( MonotonicNanoseconds now ) const { return now.count() < _untilNanoseconds.load( std::memory_order_acquire ); }

    private:
        atomic<int64> _untilNanoseconds; ///< 이 시각(`MonotonicNanoseconds::count`) 전까지 작은 요청은 못 받는다. 0 이면 예약이 없다. 원자 하나라 정수로 든다
        Duration      _duration;         ///< `initialize` 가 정한다. 그 뒤로 읽기만 한다
    };
} // namespace sw

/**
 * @file StepCount.h
 * @brief 올라가는 정수 걸음 시계 `StepCount<TTag>` 입니다. 고정 걸음 시뮬레이션이 "지금 몇 번째 걸음인가" 를 uint64 로 셉니다.
 * @details 판 시간을 맨 float 초에 `+= dt` 로 쌓으면 몇 시간 뒤에는 한 걸음(1/60 초)이 float 해상도의 몇 배밖에 안 돼 반올림 오차가 쌓이고,
 *          "N 걸음 전" 을 같음으로 견줄 수 없으며, "아직 없음" 을 `-1e9` 같은 마법값으로 적게 된다. 걸음 수는 정수라 되감기 · 재시뮬레이션이 같은 값을 내고,
 *          초는 필요한 자리에서 `getElapsed( step )` 로 한 번 곱해 낸다. "아직 없음" 은 `optional<StepCount<TTag>>` 다.
 *          언리얼 `GFrameCounter`(uint64) · Godot `Engine.get_physics_frames()` · 유니티 `Time.frameCount` 자리이고, 꼬리표로 시계마다 형식을 가른다(`TimePoint` 와 같은 틀).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

#include <limits>

namespace sw
{
    namespace StepCountInternal
    {
        /** @brief constexpr 가 아니라 상수 평가 중에 닿으면 컴파일 오류가 되고, 런타임에 닿으면 멈춘다. */
        [[noreturn]] inline void reportOutOfRange( const utf8* pWhat ) noexcept
        {
            SW_LOW_LEVEL_FATAL( "StepCount: %s", pWhat );
        }
    } // namespace StepCountInternal

    /**
     * @class StepCount
     * @brief 꼬리표 @p TTag 의 걸음 수입니다. 0 에서 시작해 `advance` 로 하나씩 오릅니다. 꼬리표가 다르면 서로 견주거나 바뀌지 않습니다.
     */
    template <typename TTag>
    class StepCount
    {
    public:
        constexpr StepCount() noexcept = default;
        constexpr explicit StepCount( uint64 ticks ) noexcept
            : _ticks{ ticks }
        {
        }

        /** @brief 한 걸음 오릅니다. uint64 끝에서는 멈춥니다(0 으로 돌면 앞선 걸음과 뒤 걸음의 순서가 뒤집힌다). */
        constexpr void advance()
        {
            if ( _ticks == std::numeric_limits<uint64>::max() )
                StepCountInternal::reportOutOfRange( "advance past the last uint64 step" );
            ++_ticks;
        }

        constexpr uint64 getTicks() const noexcept { return _ticks; }

        /** @brief 한 걸음이 @p step 일 때 지난 게임 시간입니다. 곱은 float64 로 해 큰 걸음 수에서도 한 번만 반올림한다. */
        constexpr GameSeconds getElapsed( StepSeconds step ) const noexcept
        {
            return GameSeconds{ static_cast<float32>( static_cast<float64>( _ticks ) * static_cast<float64>( step.count() ) ) };
        }

        /** @brief @p earlier 부터 지난 걸음 수입니다. @p earlier 가 이 걸음보다 뒤면 멈춥니다(부호 없는 빼기가 돌아 아주 큰 수가 된다). */
        constexpr uint64 getStepsSince( StepCount earlier ) const
        {
            if ( earlier._ticks > _ticks )
                StepCountInternal::reportOutOfRange( "getStepsSince with a later step" );
            return _ticks - earlier._ticks;
        }

        /** @brief @p earlier 부터 지난 게임 시간입니다(한 걸음이 @p step). 쿨다운 · 만료처럼 정의의 초 길이와 견주는 쪽이 씁니다. */
        constexpr GameSeconds getElapsedSince( StepCount earlier, StepSeconds step ) const
        {
            return StepCount{ getStepsSince( earlier ) }.getElapsed( step );
        }

        /**
         * @brief 상태 코덱입니다. 걸음 수 uint64 한 칸을 놓습니다.
         * @details Core 는 StateIO 아래 층이라 형식 인자로 받는다(`IDAllocator::serializeState` 와 같은 길, `StateIO::findStateValue` 가 찾는다).
         */
        template <typename TStateIO>
        void serializeState( TStateIO& io )
        {
            io.value( _ticks );
        }

        friend constexpr bool operator==( StepCount left, StepCount right ) noexcept { return left._ticks == right._ticks; }
        friend constexpr bool operator!=( StepCount left, StepCount right ) noexcept { return left._ticks != right._ticks; }
        friend constexpr bool operator<( StepCount left, StepCount right ) noexcept { return left._ticks < right._ticks; }
        friend constexpr bool operator<=( StepCount left, StepCount right ) noexcept { return left._ticks <= right._ticks; }
        friend constexpr bool operator>( StepCount left, StepCount right ) noexcept { return left._ticks > right._ticks; }
        friend constexpr bool operator>=( StepCount left, StepCount right ) noexcept { return left._ticks >= right._ticks; }

    private:
        uint64 _ticks{ 0 };
    };
} // namespace sw

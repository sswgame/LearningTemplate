/**
 * @file FixedStepTimer.h
 * @brief 고정 스텝 누적기(`FixedStepTimer`)와 올라가는 정수 걸음 시계(`StepCount`)입니다. 들쭉날쭉한 프레임 시간을 같은 크기의 시뮬레이션 스텝으로 바꾸고, 남은 시간으로 보간 비를 냅니다.
 * @details 게임 시뮬레이션(열차 물리 · 경영 시뮬레이션 · 판 진행)과 씬 물리가 같은 이 타입을 씁니다(Gaffer "Fix Your Timestep").
 *          엔진 프레임 루프의 시간 정책(가변 델타 상한 · 시간 배율)은 `FrameClock` 입니다.
 *          칸은 `Duration` 이 아니라 게임 시간 float 초다(`TimeSeconds` 와 같은 까닭: 배율이 곱해지고 상태 바이트가 값을 그대로 적는다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/TimeSeconds.h"

#include <limits>

namespace sw
{
    /**
     * @class StepCount
     * @brief 꼬리표 @p TTag 의 걸음 수입니다. 0 에서 시작해 `advance` 로 하나씩 오릅니다. 꼬리표가 다르면 서로 견주거나 바뀌지 않습니다.
     * @details 판 시간을 맨 float 초에 `+= dt` 로 쌓으면 몇 시간 뒤에는 한 걸음(1/60 초)이 float 해상도의 몇 배밖에 안 돼 반올림 오차가 쌓이고,
     *          "N 걸음 전" 을 같음으로 견줄 수 없으며, "아직 없음" 을 `-1e9` 같은 마법값으로 적게 된다. 걸음 수는 정수라 되감기 · 재시뮬레이션이 같은 값을 내고,
     *          초는 필요한 자리에서 `getElapsed( step )` 로 한 번 곱해 낸다. "아직 없음" 은 `optional<StepCount<TTag>>` 다.
     *          언리얼 `GFrameCounter`(uint64) · Godot `Engine.get_physics_frames()` · 유니티 `Time.frameCount` 자리이고, 꼬리표로 시계마다 형식을 가른다(`TimePoint` 와 같은 틀).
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
                internal::TimeCheckUtil::reportOutOfRange( "StepCount", "advance past the last uint64 step" );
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
                internal::TimeCheckUtil::reportOutOfRange( "StepCount", "getStepsSince with a later step" );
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

    /**
     * @struct FixedStepTimer
     * @brief 프레임 시간을 쌓아 한 스텝이 찰 때마다 한 스텝을 냅니다. 한 프레임에 받는 시간은 한 프레임 상한에서 잘라, 디버거 정지 · 로딩 히치가 수천
     *        스텝이 되거나 따라잡느라 다음 프레임이 더 길어지는 악순환을 막습니다(그 순간은 느리게 흐른다).
     * @details 화면은 마지막 두 스텝 사이를 `getAlpha()` 로 보간해 그립니다(유니티 Rigidbody interpolation). 상태 바이트는 쌓인 시간(`getAccumulator`)을 그대로 적습니다.
     *          칸은 비공개다. 스텝 · 상한은 생성자와 `configure` 만 바꾸고, 0 이하 · NaN 이면 멈춘다(0 스텝은 `getAlpha` 의 0 나눔이고, 폴백 값은 설정 오류를 숨긴다).
     * @code
     *     for ( const StepSeconds stepTime : _timer.consume( deltaTime ) ) // deltaTime 은 GameSeconds
     *         integrate( stepTime );
     * @endcode
     */
    struct FixedStepTimer
    {
        static constexpr float32 kStepToleranceRatio = 1.0e-5f; ///< 누적 오차로 한 걸음이 밀리지 않게 보는 여유(걸음 길이 대비)

        /**
         * @class StepRange
         * @brief 이번 프레임에 낼 스텝들입니다(`consume`). 범위 `for` 가 스텝마다 길이를 주고, 수만 쓰면 `getCount()` 입니다.
         */
        class StepRange
        {
        public:
            class Iterator
            {
            public:
                constexpr Iterator( StepSeconds step, int32 index )
                    : _step{ step }
                    , _index{ index }
                {
                }

                constexpr StepSeconds operator*() const { return _step; }
                constexpr Iterator&   operator++()
                {
                    ++_index;
                    return *this;
                }
                constexpr bool operator!=( const Iterator& other ) const { return _index != other._index; }

            private:
                StepSeconds _step;
                int32       _index;
            };

            constexpr StepRange( StepSeconds step, int32 count )
                : _step{ step }
                , _count{ count }
            {
            }

            constexpr Iterator begin() const { return Iterator( _step, 0 ); }
            constexpr Iterator end() const { return Iterator( _step, _count ); }
            constexpr int32    getCount() const { return _count; }

        private:
            StepSeconds _step;
            int32       _count;
        };

        constexpr FixedStepTimer() = default;
        constexpr FixedStepTimer( float32 step, float32 maxFrameTime )
            : _step{ step }
            , _maxFrameTime{ maxFrameTime }
            , _accumulator{ 0.0f }
        {
            requireValidPolicy( step, maxFrameTime );
        }

        /** @brief 쌓인 시간은 두고 스텝과 한 프레임 상한만 바꿉니다(설정을 늦게 읽는 씬 물리). 0 이하 · NaN 이면 멈춥니다. */
        constexpr void configure( float32 step, float32 maxFrameTime )
        {
            requireValidPolicy( step, maxFrameTime );
            _step         = step;
            _maxFrameTime = maxFrameTime;
        }

        /**
         * @brief 프레임의 게임 시간 @p deltaTime 을 쌓고 이번에 낼 스텝들을 돌려줍니다(남은 시간은 다음 프레임으로). 0 이하는 쌓지 않습니다.
         * @details 스텝의 10 만분의 1 은 봐 줍니다 — 1/60 초 프레임을 1/180 초 스텝 셋으로 나눌 때 float 반올림으로 한 스텝이 다음 프레임으로 밀려
         *          2 · 4 스텝이 번갈아 나오지 않게 합니다. 걸음 수는 한 프레임 상한 ÷ 스텝으로 묶인다(쌓인 시간은 되돌릴 때도 그 상한까지만 받는다).
         */
        constexpr StepRange consume( GameSeconds deltaTime ) { return accumulate( deltaTime.count(), 1.0f, std::numeric_limits<int32>::max() ); }

        /**
         * @brief 배속 @p timeScale 을 걸음 수로 냅니다. 한 프레임 상한은 실제 프레임 시간에 걸고 배속은 그 뒤에 곱한다. 한 번에 내는 걸음은 @p maxStepCount 까지다.
         * @details 배속을 곱한 델타를 `consume` 에 넘기면 상한이 곱한 값을 잘라 8 배속이 30 fps 에서 7.5 배가 된다(감사 K-6). 유니티 `Time.maximumDeltaTime` 도
         *          배율을 곱하기 전의 실제 시간에 건다. 0 이하 · NaN 배속은 쌓지 않는다(일시정지).
         *          배속에는 위 끝이 없어 걸음 상한을 따로 받는다. 상한에 닿으면 남은 밀림은 버려 멈춘 프레임 뒤에 쏟아지지 않는다(`Countdown::updateRepeatCount` 와 같은 규칙,
         *          언리얼 물리 서브스텝의 `MaxSubsteps` 자리).
         */
        constexpr StepRange consumeScaled( GameSeconds frameTime, float32 timeScale, int32 maxStepCount ) { return accumulate( frameTime.count(), timeScale, maxStepCount ); }

        constexpr void reset() { _accumulator = 0.0f; }
        /** @brief 한 스텝의 길이입니다 — 스텝 안에서 흘리는 시간은 이 형식이라 프레임 시간(`GameSeconds`)과 섞이지 않습니다. */
        constexpr StepSeconds getStep() const { return StepSeconds{ _step }; }
        /** @brief 다음 스텝까지 찬 비율(0..1)입니다. 마지막 스텝과 다음 스텝 사이 어디를 그릴지 정합니다. */
        constexpr float32 getAlpha() const
        {
            const float32 alpha = _accumulator / _step;
            return MathUtil::min( alpha, 1.0f );
        }

        /** @brief 쌓인 시간(s)입니다. 상태 바이트 · 세이브가 그대로 적습니다. */
        constexpr float32 getAccumulator() const { return _accumulator; }
        /**
         * @brief 저장해 둔 쌓인 시간으로 되돌립니다. 0 이상이고 한 스텝 · 한 프레임 상한 가운데 큰 것까지만 받습니다. 아니면(NaN 포함) false 이고 값을 그대로 둡니다.
         * @details 터무니없는 값은 `consume` 의 빼기가 float 정밀도에 먹혀 끝나지 않는다(1e30 - 걸음 == 1e30). 걸음을 줄인 핫 리로드는 그대로 읽힌다.
         */
        [[nodiscard]] constexpr bool restoreAccumulator( float32 accumulator )
        {
            const float32 maxAccumulator = _step > _maxFrameTime ? _step : _maxFrameTime;
            if ( ( 0.0f <= accumulator && accumulator <= maxAccumulator ) == false ) // NaN 은 비교가 모두 거짓이라 여기서 걸린다
                return false;
            _accumulator = accumulator;
            return true;
        }

    private:
        /** @brief constexpr 가 아니라 상수 평가 중에 닿으면 컴파일 오류가 되고, 런타임에 닿으면 멈춘다. */
        [[noreturn]] static void reportInvalidPolicy( float32 step, float32 maxFrameTime ) noexcept
        {
            SW_LOW_LEVEL_FATAL( "FixedStepTimer needs a positive step and frame limit (step %f, frame limit %f)", static_cast<float64>( step ), static_cast<float64>( maxFrameTime ) );
        }

        static constexpr void requireValidPolicy( float32 step, float32 maxFrameTime )
        {
            if ( ( step > 0.0f && maxFrameTime > 0.0f ) == false )
                FixedStepTimer::reportInvalidPolicy( step, maxFrameTime );
        }

        constexpr StepRange accumulate( float32 deltaTime, float32 timeScale, int32 maxStepCount )
        {
            const bool bPositive = deltaTime > 0.0f && timeScale > 0.0f; // NaN 배속은 비교가 모두 거짓이라 여기서 걸러진다
            if ( bPositive == false )
                return StepRange( getStep(), 0 );
            _accumulator += MathUtil::min( deltaTime, _maxFrameTime ) * timeScale;
            const float32 tolerance = _step * kStepToleranceRatio;
            int32         stepCount = 0;
            while ( stepCount < maxStepCount && _accumulator + tolerance >= _step )
            {
                _accumulator -= _step;
                ++stepCount;
            }
            if ( _accumulator < 0.0f || _accumulator + tolerance >= _step )
                _accumulator = 0.0f; // 걸음 상한에 닿아 남은 밀림은 버린다
            return StepRange( getStep(), stepCount );
        }

    private:
        float32 _step{ constant::time::kDefaultFixedStepSeconds };
        float32 _maxFrameTime{ constant::time::kDefaultMaxFrameSeconds };
        float32 _accumulator{ 0.0f };
    };
} // namespace sw

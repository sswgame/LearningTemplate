/**
 * @file RateAccumulator.h
 * @brief 초당 비율을 정수 발생으로 바꾸는 누적기입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    /**
     * @struct RateAccumulator
     * @brief 초당(또는 스텝당) 분수 비율을 쌓아 정수 발생으로 바꿉니다.
     * @details 손님 도착이나 분당 운영비처럼 한 스텝에 1 보다 작은 양이 쌓이는 곳에 쓴다. 거리 · 시간을 단위 길이로 나눠 쌓으면 걸음 수 · 생산 주기 수도 센다
     *          (`add( walked / stepLength )` — 단위 길이로 빼는 손 고리는 큰 세이브 값에서 끝나지 않는다).
     *          남은 분수는 다음 스텝으로 넘어가므로, 긴 시간 동안의 합은 프레임률과 스텝 크기에 상관없이 비율 × 시간과 같다.
     *          상태 코덱(`StateIO::value`)은 0 이상 1 미만이 아닌 값(NaN 포함)을 거절한다.
     * @code
     *     _arrival.add( arrivalPerSecond * deltaTime );
     *     while ( _arrival.takeOne() )
     *         admitGuest();
     * @endcode
     */
    struct RateAccumulator
    {
        /** @brief 쌓인 몫의 절댓값 상한(2^24)입니다. 이보다 크면 float32 에서 1 을 빼도 값이 바뀌지 않아 `while ( takeOne() )` 이 끝나지 않는다. */
        static constexpr float32 kMaxFraction = 16777216.0f;

        float32 _fraction{ 0.0f }; /**< 아직 정수가 되지 않은 몫 */

        constexpr RateAccumulator() = default;

        /**
         * @brief @p amount(비율 × 시간)를 쌓습니다. NaN · 무한이거나 합이 ±`kMaxFraction` 을 넘으면 멈춥니다.
         * @details NaN 은 쌓인 몫을 영영 NaN 으로 만들고, 상한 밖은 `takeOne` 이 값을 못 줄이며 유한한 두 값의 합이 무한이 될 수도 있다(`StepCount::advance` 와 같은 규칙).
         */
        constexpr void add( float32 amount )
        {
            if ( MathUtil::isFinite( amount ) == false )
                RateAccumulator::reportInvalidAdd( "needs a finite amount" );
            const float32 sum = _fraction + amount;
            if ( ( -kMaxFraction <= sum && sum <= kMaxFraction ) == false )
                RateAccumulator::reportInvalidAdd( "went past 2^24 - takeOne could no longer subtract one" );
            _fraction = sum;
        }

        /** @brief 쌓인 양이 1 이상이면 하나를 빼고 true 를 반환합니다. */
        constexpr bool takeOne()
        {
            if ( _fraction < 1.0f )
                return false;
            _fraction -= 1.0f;
            return true;
        }

        /** @brief 쌓인 양의 정수 부분을 모두 빼서 반환합니다. 음수는 0 쪽으로 자릅니다. */
        constexpr int32 takeWhole()
        {
            // 0 쪽 자르기가 계약이라 반올림하는 `roundToIntClamped` 를 쓰지 않는다. `add` 가 몫을 ±2^24 안에 두어 int32 변환이 정의된다.
            const int32 whole = static_cast<int32>( _fraction );
            _fraction -= static_cast<float32>( whole );
            return whole;
        }

        constexpr void reset() { _fraction = 0.0f; }

    private:
        /** @brief constexpr 가 아니라 상수 평가 중에 닿으면 컴파일 오류가 되고, 런타임에 닿으면 멈춘다. */
        [[noreturn]] static void reportInvalidAdd( const utf8* pReason ) noexcept
        {
            SW_LOW_LEVEL_FATAL( "RateAccumulator: add %s", pReason );
        }
    };
} // namespace sw

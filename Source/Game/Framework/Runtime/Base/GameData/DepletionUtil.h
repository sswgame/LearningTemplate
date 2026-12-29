/**
 * @file DepletionUtil.h
 * @brief 깎여서 0 에 닿는 수치(체력 · 내구도 · 정신력)를 깎고 채우는 한 곳입니다. 칸은 그대로 `int32` · `float32` 입니다.
 * @details 칸을 감싸는 형식으로 두지 않습니다 — `_hp` 는 리플렉션 칸 · 상태 바이트 · 상수 비교에 그대로 쓰여, 형식을 바꾸면 세이브와 스키마가 흔들립니다. 깎고 채우는 규칙만 한 벌로 둡니다.
 *          언리얼 GAS 어트리뷰트의 고정(clamp) 자리이지만 수정자 층은 없습니다(기억에 의존). 실드 · 재생 · 기절까지 필요하면 `HealthStateMachine` 을 씁니다(그것도 안에서 이 규칙으로 깎고 채운다).
 *          체력 정본은 이 둘이다. 턴제 · 단순 피해와 회복은 키트 칸 + `take` · `restore`, 실시간 생존(실드 · 기절 · 부활)은 `HealthStateMachine` — Lyra `ULyraHealthComponent` 가 GAS 어트리뷰트 위에 서는 층 나눔과 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

#include <type_traits>

namespace sw
{
    /** @brief 수치를 깎고 채우는 규칙입니다. 음수 양 · NaN 양은 아무것도 바꾸지 않고, 깎은 값은 0 아래로 · 채운 값은 최대 위로 가지 않습니다. */
    struct DepletionUtil
    {
        /** @brief `DepletionUtil::take` 한 번의 결과입니다. */
        template <typename T>
        struct Result
        {
            T     _taken;     ///< 실제로 깎인 양(0 이상, 깎기 전 값 이하)
            uint8 _bDepleted; ///< 깎은 뒤 값이 0 이하입니다
        };

        /** @param amount 양의 형식은 @p inoutValue 를 따릅니다(추론에서 빼 `take( _hp, 1.5f )` 같은 섞임을 그 자리의 변환 경고로 드러냅니다). */
        template <typename T>
        static Result<T> take( T& inoutValue, const std::common_type_t<T> amount )
        {
            static_assert( std::is_arithmetic_v<T>, "DepletionUtil takes from an integer or floating-point field" );
            // 0 을 뒤에 둬야 NaN 양이 0 이 된다(`MathUtil::max` 는 NaN 이면 뒤 인자). `min( NaN, 값 )` 은 값이라 NaN 양(0 으로 나눈 피해 식)이 값을 통째로 깎았다.
            const T wanted = MathUtil::max( amount, T{ 0 } );
            const T taken  = MathUtil::max( T{ 0 }, MathUtil::min( wanted, inoutValue ) );
            inoutValue -= taken;
            return Result<T>{ taken, static_cast<uint8>( inoutValue <= T{ 0 } ? SW_TRUE : SW_FALSE ) };
        }

        /** @brief @p maxValue 까지만 채우고 실제로 채운 양을 돌려줍니다. 이미 최대 이상인 값은 내리지 않습니다. */
        template <typename T>
        static T restore( T& inoutValue, const std::common_type_t<T> amount, const std::common_type_t<T> maxValue )
        {
            static_assert( std::is_arithmetic_v<T>, "DepletionUtil::restore fills an integer or floating-point field" );
            const T before = inoutValue;
            // 남은 칸(`max - 값`)을 더하지 않는다 — 부동소수는 `값 + ( 최대 - 값 )` 이 최대와 다를 수 있어 가득 찼는지 비교가 어긋난다.
            if ( inoutValue < maxValue )
                inoutValue = MathUtil::min( static_cast<T>( inoutValue + MathUtil::max( amount, T{ 0 } ) ), maxValue );
            return static_cast<T>( inoutValue - before );
        }

        /** @brief 최대치를 바꾸고 지금 값을 맞춥니다. 오른 만큼은 함께 채우고, 내리면 새 최대로 자릅니다. */
        template <typename T>
        static void setMaximum( T& inoutValue, T& inoutMaxValue, const std::common_type_t<T> newMaxValue )
        {
            static_assert( std::is_arithmetic_v<T>, "DepletionUtil::setMaximum changes an integer or floating-point field" );
            if ( newMaxValue > inoutMaxValue )
                inoutValue += newMaxValue - inoutMaxValue;
            inoutMaxValue = newMaxValue;
            inoutValue    = MathUtil::min( inoutValue, newMaxValue );
        }

        /** @brief 채운 비율 0..1 입니다(HUD 막대). 최대가 0 이하면 0 입니다(카탈로그가 묶이기 전 값으로 나누지 않는다). */
        template <typename T>
        static float32 ratio( const T value, const std::common_type_t<T> maxValue )
        {
            static_assert( std::is_arithmetic_v<T>, "DepletionUtil::ratio reads an integer or floating-point field" );
            return maxValue > T{ 0 } ? MathUtil::saturate( static_cast<float32>( value ) / static_cast<float32>( maxValue ) ) : 0.0f;
        }
    };
} // namespace sw

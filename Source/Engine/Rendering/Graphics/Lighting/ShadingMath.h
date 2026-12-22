/**
 * @file ShadingMath.h
 * @brief 셰이딩 모델 스칼라 식(`shading_math.hlsli`)을 C++ 에서 그대로 부르게 하는 다리입니다.
 * @details 셰이더 파일 하나를 두 언어가 읽는다 — 테스트가 셰이더가 아닌 사본을 재지 않게(`vfx_simulate.hlsli` 가 숫자 계약을 나누는 것과 같은 길, 이쪽은 함수까지).
 *          셰이더 파일이 쓰는 HLSL 내장 함수를 같은 이름으로 `sw::shadermath` 에 두고 include 한다. 내장 함수를 더 쓰려면 여기에 한 줄을 더한다
 *          (빠뜨리면 C++ 컴파일이 멈추므로 조용히 갈라지지 않는다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

namespace sw::shadermath
{
    [[nodiscard]] inline float32 saturate( float32 value )
    {
        return MathUtil::saturate( value );
    }
    [[nodiscard]] inline float32 lerp( float32 from, float32 to, float32 t )
    {
        return MathUtil::lerpDelta( from, to, t );
    }
    [[nodiscard]] inline float32 max( float32 a, float32 b )
    {
        return MathUtil::max( a, b );
    }
    [[nodiscard]] inline float32 min( float32 a, float32 b )
    {
        return MathUtil::min( a, b );
    }
    [[nodiscard]] inline float32 clamp( float32 value, float32 low, float32 high )
    {
        return min( max( value, low ), high );
    }
    [[nodiscard]] inline float32 frac( float32 value )
    {
        return value - std::floor( value );
    }
    // HLSL min · max 는 uint 도 받는다. float 판만 두면 uint 인자가 float 로 바뀌어 2^24 위에서 값이 틀어진다.
    [[nodiscard]] inline uint32 max( uint32 a, uint32 b )
    {
        return MathUtil::max( a, b );
    }
    [[nodiscard]] inline uint32 min( uint32 a, uint32 b )
    {
        return MathUtil::min( a, b );
    }
    // sin · cos · tan 은 MathUtil 의 결정적 판이다. 부력처럼 시뮬레이션이 부르는 공유 식(gerstner.hlsli)이 구성마다 같은 비트를 내야 한다(MathUtil.h 삼각함수 주석).
    [[nodiscard]] inline float32 sin( float32 radian )
    {
        return MathUtil::sin( radian );
    }
    [[nodiscard]] inline float32 cos( float32 radian )
    {
        return MathUtil::cos( radian );
    }
    [[nodiscard]] inline float32 tan( float32 radian )
    {
        return MathUtil::tan( radian );
    }
    using std::abs;
    using std::acos;
    using std::asin;
    using std::exp;
    using std::exp2;
    using std::floor;
    using std::log2;
    using std::pow;
    using std::sqrt;
} // namespace sw::shadermath

#include "shading_math.hlsli"

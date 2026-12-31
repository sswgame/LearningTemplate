/**
 * @file ShaderInterop.h
 * @brief 셰이더와 C++ 가 함께 컴파일하는 헤더(Content/engine/resource/shaders/shared)가 C++ 에서 쓰는 형식 · HLSL 내장 함수입니다.
 * @details 셰이더 파일 하나를 두 언어가 읽는다 — 테스트가 셰이더가 아닌 사본을 재지 않게. shared 의 바닥 파일(shader_shared.hlsli)만 이 헤더를 include 하므로
 *          C++ 는 필요한 shared .hlsli 를 바로 include 한다. 내장 함수를 더 쓰려면 여기에 한 줄을 더한다(빠뜨리면 C++ 컴파일이 멈추므로 조용히 갈라지지 않는다).
 * @note 이 헤더는 .hlsli 를 include 하지 않는다(바닥 파일이 거꾸로 이 헤더를 include 한다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

namespace sw::shadermath
{
    using uint  = uint32;    // HLSL 의 32 비트 부호 없는 정수. 곱의 넘침을 버리는 것도 두 언어가 같다
    using uint2 = uint32[2]; // C++ 에 uint2 · uint4 형식이 없어 같은 배치의 배열로 받는다
    using uint4 = uint32[4];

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
        return value - MathUtil::floor( value );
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
    // sin · cos · tan 은 MathUtil 의 결정적 판이다. 부력처럼 시뮬레이션이 부르는 공유 식(gerstner_math.hlsli)이 구성마다 같은 비트를 내야 한다(MathUtil.h 삼각함수 주석).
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
    using std::atan2;
    using std::exp;
    using std::exp2;
    using std::floor;
    using std::log2;
    using std::pow;
    using std::sqrt;
} // namespace sw::shadermath

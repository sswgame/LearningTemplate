/**
 * gerstner_math.hlsli: 거스트너 파도 한 항(방향 · 파수 · 가파름 Q · 위상 · 진폭)의 식. 셰이더 gerstner.hlsli 와 C++ WaterWaveMath(부력 · 수면 질의)가 **같은 파일**을 컴파일한다.
 *
 * 파도 하나 = (방향(라디안, +x 에서 +z 쪽), 파장, 진폭, 가파름 0..1). 진폭이나 파장이 0 이하면 빈 칸이다.
 * 파수 k = 2π / 파장, 각진동수 ω = √(g k)(깊은 물 분산), Q = 가파름 / (k × 진폭 × 파도 수) — 가파름 1 에서도 물마루가 고리를 만들지 않는다.
 * 두 언어가 함께 받는 모양만 쓴다(sky_atmosphere_math.hlsli 와 같은 길): 스칼라 인자 · 결과 구조체, 내장 함수는 C++ 다리 `sw::shadermath`(ShadingMath.h)에 있는 것만.
 * 변위 · 접선을 벡터로 모으는 부분은 두 쪽에 남는다(셰이더는 칸 넷을 이름으로, C++ 는 배열로 돈다 — gerstner.hlsli `GerstnerWaves` 머리말).
 */

#ifndef SW_ENGINE_GERSTNERMATH_HLSLI
#define SW_ENGINE_GERSTNERMATH_HLSLI

#include "shader_shared.hlsli"

#if defined( __cplusplus )
    #include "Engine/Graphics/Lighting/ShadingMath.h"
#endif

SW_SHADER_SHARED_BEGIN

// common.hlsli 의 kTwoPi 와 같은 값. C++ 가 읽는 이 파일은 셰이더 공용 헤더를 include 할 수 없다.
static const float kGerstnerTwoPi = 6.28318530717958647692f;
// 빈 칸의 0 나누기를 막는 아래 한계(켠 칸의 값은 max 가 그대로 둔다).
static const float kGerstnerMinDivisor = 1e-6f;

/** @brief 파도 하나의 항입니다. 빈 칸이면 파수 · 진폭 · Q · 위상이 0 이라 더하는 몫이 0 이다. */
struct GerstnerWaveTerm
{
    float _directionX;
    float _directionZ;
    float _waveNumber;
    float _sharpness;
    float _phase;
    float _amplitude;
};

struct GerstnerMath
{
    /// 진폭 · 파장이 0 보다 크면 1, 빈 칸은 0.
    static uint countWave( float wavelength, float amplitude );
    /// 파도 하나(@p directionRadians, @p wavelength, @p amplitude, @p steepness)가 원점 (@p originX, @p originZ) · 시간 @p time 에 내는 항.
    static GerstnerWaveTerm computeTerm( float directionRadians, float wavelength, float amplitude, float steepness, uint activeCount, float originX, float originZ, float time, float gravity );
};

SW_SHADER_SHARED_DEFINITION uint GerstnerMath::countWave( float wavelength, float amplitude )
{
    return ( amplitude > 0.0f && wavelength > 0.0f ) ? 1u : 0u;
}

/**
 * 분기 · 조기 반환 · 0 나누기를 두지 않는다. 빈 칸(진폭 0 · 파장 1)에서 Q = 가파름 / (k × 0 × n) 가 0/0 이 되는 식을 분기로 가리면 NVIDIA OpenGL(ARB_gl_spirv)
 * 이 두 갈래를 섞어 NaN 을 냈다(수면 정점이 사라지고 노멀이 NaN — DX12 · Vulkan 은 같은 소스로 바르게 그렸다). 나누는 수를 늘 양수로 두고 빈 칸은 0 을 곱해 끈다.
 */
SW_SHADER_SHARED_DEFINITION GerstnerWaveTerm GerstnerMath::computeTerm( float directionRadians, float wavelength, float amplitude, float steepness, uint activeCount, float originX, float originZ,
                                                                        float time, float gravity )
{
    const float      active     = ( amplitude > 0.0f && wavelength > 0.0f && activeCount != 0u ) ? 1.0f : 0.0f;
    const float      waveNumber = kGerstnerTwoPi / max( wavelength, kGerstnerMinDivisor );
    GerstnerWaveTerm term;
    term._directionX = cos( directionRadians );
    term._directionZ = sin( directionRadians );
    term._waveNumber = active * waveNumber;
    term._amplitude  = active * amplitude;
    term._sharpness  = active * steepness / ( waveNumber * max( amplitude, kGerstnerMinDivisor ) * max( (float)activeCount, 1.0f ) );
    term._phase      = active * ( waveNumber * ( term._directionX * originX + term._directionZ * originZ ) - sqrt( max( gravity * waveNumber, 0.0f ) ) * time );
    return term;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_GERSTNERMATH_HLSLI

/**
 * gerstner_math.hlsli — 거스트너 파도 하나의 항 · 변위 몫 · 접선 몫(`GerstnerMath`). 셰이더(gerstner.hlsli)와 C++ `WaterWaveMath`(Source/Engine/World/Environment/Water)가
 * **같은 파일**을 컴파일한다(shader_shared.hlsli) — 부력 · 수면 질의가 CPU 에서 이 값을 다시 계산하므로 두 벌이면 배가 수면에서 떠오르거나 가라앉는다.
 * 파수 k = 2π / 파장, 각진동수 ω = √(g k)(깊은 물 분산 — g 는 설정된 물리 중력을 머티리얼 · 루트 상수로 받는다, 숫자를 두지 않는다), Q = 가파름 / (k × 진폭 × 파도 수) — 가파름 1 에서도 물마루가 고리를 만들지 않는다.
 */

#ifndef SW_ENGINE_GERSTNERMATH_HLSLI
#define SW_ENGINE_GERSTNERMATH_HLSLI

#include "shared/binding/binding_slots.hlsli"
#include "shared/common/shader_shared.hlsli"
// 2π 는 shader_shared.hlsli 의 kPi 를, sin · cos · sqrt · max 는 C++ 에서 ShaderInterop.h 의 같은 이름(sin · cos 는 결정적 MathUtil 판)을 쓴다.

SW_SHADER_SHARED_BEGIN

/** @brief 파도 하나의 항 — 방향(xz) · 파수 · Q · 위상 · 진폭. 빈 칸이면 파수 · 진폭 · Q · 위상이 0 이다. */
struct GerstnerTerm
{
    float _directionX SW_SHADER_SHARED_VALUE_INIT;
    float _directionZ SW_SHADER_SHARED_VALUE_INIT;
    float _waveNumber SW_SHADER_SHARED_VALUE_INIT;
    float _sharpness  SW_SHADER_SHARED_VALUE_INIT;
    float _phase      SW_SHADER_SHARED_VALUE_INIT;
    float _amplitude  SW_SHADER_SHARED_VALUE_INIT;
};

/** @brief 파도 하나가 더하는 변위(x, y, z). */
struct GerstnerOffset
{
    float _x SW_SHADER_SHARED_VALUE_INIT;
    float _y SW_SHADER_SHARED_VALUE_INIT;
    float _z SW_SHADER_SHARED_VALUE_INIT;
};

/** @brief 파도 하나가 두 접선(원점 x · z 편미분)에 더하는 몫. 접선 x += (−crestXX, riseX, −crestXZ), 접선 z += (−crestXZ, riseZ, −crestZZ). */
struct GerstnerSlope
{
    float _crestXX SW_SHADER_SHARED_VALUE_INIT;
    float _crestXZ SW_SHADER_SHARED_VALUE_INIT;
    float _crestZZ SW_SHADER_SHARED_VALUE_INIT;
    float _riseX   SW_SHADER_SHARED_VALUE_INIT;
    float _riseZ   SW_SHADER_SHARED_VALUE_INIT;
};

struct GerstnerMath
{
    static uint           countWave( float wavelength, float amplitude ); ///< 진폭 · 파장이 0 보다 크면 1 — 빈 칸은 0
    static GerstnerTerm   computeTerm( float angle, float wavelength, float amplitude, float steepness, uint activeCount, float originX, float originZ, float time, float gravity );
    static GerstnerOffset computeOffset( GerstnerTerm term );
    static GerstnerSlope  computeSlope( GerstnerTerm term );
};

SW_SHADER_SHARED_DEFINITION uint GerstnerMath::countWave( float wavelength, float amplitude )
{
    return ( amplitude > 0.0f && wavelength > 0.0f ) ? 1u : 0u;
}

/**
 * @brief 파도 하나의 항. 빈 칸이면 진폭 · 파수 · Q 가 0 이라 항이 0 이다.
 * @details 분기 · 조기 반환 · 0 나누기를 두지 않는다. 빈 칸(진폭 0 · 파장 1)에서 Q = 가파름 / (k × 0 × n) 가 0/0 이 되는 식을 분기로 가리면 NVIDIA OpenGL(ARB_gl_spirv)
 *          이 두 갈래를 섞어 NaN 을 냈다(수면 정점이 사라지고 노멀이 NaN — DX12 · Vulkan 은 같은 소스로 바르게 그렸다). 나누는 수를 늘 양수로 두고 빈 칸은 0 을 곱해 끈다 —
 *          켠 칸의 값은 max 가 그대로 두고, 빈 칸이 더하는 +0 은 합을 바꾸지 않는다.
 */
SW_SHADER_SHARED_DEFINITION GerstnerTerm GerstnerMath::computeTerm( float angle, float wavelength, float amplitude, float steepness, uint activeCount, float originX, float originZ,
                                                                    float time, float gravity )
{
    const float  active     = ( amplitude > 0.0f && wavelength > 0.0f && activeCount != 0u ) ? 1.0f : 0.0f;
    const float  waveNumber = 2.0f * kPi / max( wavelength, 1e-6f );
    GerstnerTerm term;
    term._directionX = cos( angle );
    term._directionZ = sin( angle );
    term._waveNumber = active * waveNumber;
    term._amplitude  = active * amplitude;
    term._sharpness  = active * steepness / ( waveNumber * max( amplitude, 1e-6f ) * (float)max( activeCount, 1u ) );
    term._phase      = active * ( waveNumber * ( term._directionX * originX + term._directionZ * originZ ) - sqrt( max( gravity * waveNumber, 0.0f ) ) * time );
    return term;
}

SW_SHADER_SHARED_DEFINITION GerstnerOffset GerstnerMath::computeOffset( GerstnerTerm term )
{
    const float    cosine = cos( term._phase );
    GerstnerOffset offset;
    offset._x = term._sharpness * term._amplitude * term._directionX * cosine;
    offset._y = term._amplitude * sin( term._phase );
    offset._z = term._sharpness * term._amplitude * term._directionZ * cosine;
    return offset;
}

SW_SHADER_SHARED_DEFINITION GerstnerSlope GerstnerMath::computeSlope( GerstnerTerm term )
{
    const float   rise   = term._waveNumber * term._amplitude;
    const float   crest  = term._sharpness * rise * sin( term._phase );
    const float   cosine = cos( term._phase );
    GerstnerSlope slope;
    slope._crestXX = crest * term._directionX * term._directionX;
    slope._crestXZ = crest * term._directionX * term._directionZ;
    slope._crestZZ = crest * term._directionZ * term._directionZ;
    slope._riseX   = rise * term._directionX * cosine;
    slope._riseZ   = rise * term._directionZ * cosine;
    return slope;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_GERSTNERMATH_HLSLI

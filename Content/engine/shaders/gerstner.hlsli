/**
 * gerstner.hlsli — 거스트너 파도 변위 · 노멀. 파도 하나의 항 · 변위 몫 · 접선 몫(`GerstnerMath`)은 C++ `WaterWaveMath`(Source/Engine/World/Environment/Water)가
 * **같은 파일**을 컴파일한다(shader_shared.hlsli) — 부력 · 수면 질의가 CPU 에서 이 값을 다시 계산하므로 두 벌이면 배가 수면에서 떠오르거나 가라앉는다.
 * 파도를 더하는 차례(0..3)도 두 쪽이 같다. 컴퓨트(common/shaders/water_wave_probe.hlsl)로 이 함수를 돌려 CPU 값과 대조하던 GPU 테스트
 * (옛 RenderPassGPUTest.WaterWaveShaderMatchesCPU)는 3f70e665f3 에서 지워져 지금은 없다.
 *
 * 파도 하나 = float4( 방향(라디안, +x 에서 +z 쪽), 파장, 진폭, 가파름 0..1 ). 진폭이나 파장이 0 이하면 빈 칸이다.
 * 파수 k = 2π / 파장, 각진동수 ω = √(g k)(깊은 물 분산 — g 는 설정된 물리 중력을 머티리얼 · 루트 상수로 받는다, 숫자를 두지 않는다), Q = 가파름 / (k × 진폭 × 파도 수) — 가파름 1 에서도 물마루가 고리를 만들지 않는다.
 */

#ifndef SW_ENGINE_GERSTNER_HLSLI
#define SW_ENGINE_GERSTNER_HLSLI

#include "binding/binding_slots.hlsli"
#include "shader_shared.hlsli"
// 2π 는 shader_shared.hlsli 의 kPi 를 두 언어가 함께 쓴다. C++ 는 다리(HLSL 내장 함수 sin · cos · sqrt · max 의 C++ 판, sin · cos 는 결정적 MathUtil 판)가 shading_math.hlsli 를 읽는다.
#if defined( __cplusplus )
    #include "Engine/Rendering/Graphics/Lighting/ShadingMath.h"
#else
    #include "common.hlsli"
    #include "shading_math.hlsli"
    #if SW_GERSTNER_WAVE_COUNT != 4
        #error "GerstnerWaves holds four named waves - update the struct and the four calls in Gerstner when SW_GERSTNER_WAVE_COUNT changes"
    #endif
#endif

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

#if !defined( __cplusplus )
/**
 * @brief 파도 넷. 배열(`float4 [4]`)이 아니라 이름 있는 칸 넷이다 — 배열을 함수 인자로 값 복사하면 NVIDIA OpenGL(ARB_gl_spirv) 이 칸 1..3 을 NaN 으로 읽어
 *        정점이 사라졌다(DX12 · Vulkan 은 같은 소스로 바르게 그렸다). 같은 모양을 쓰지 못하게 API 에서 배열을 뺀다.
 */
struct GerstnerWaves
{
    float4 _wave0;
    float4 _wave1;
    float4 _wave2;
    float4 _wave3;
};

struct Gerstner
{
    static uint   countWave( float4 wave );
    static uint   countWaves( GerstnerWaves waves );
    static float3 computeDisplacementTerm( float4 wave, uint activeCount, float2 origin, float time, float gravity );
    static void   addNormalTerm( float4 wave, uint activeCount, float2 origin, float time, float gravity, inout float3 ioTangentX, inout float3 ioTangentZ );
    static float3 computeDisplacement( float2 origin, float time, float gravity, GerstnerWaves waves );
    static void   computeTangents( float2 origin, float time, float gravity, GerstnerWaves waves, out float3 outTangentX, out float3 outTangentZ );
    static float3 computeNormalFromTangents( float3 tangentX, float3 tangentZ );
    static float  computeFolding( float3 tangentX, float3 tangentZ );
    static float3 computeNormal( float2 origin, float time, float gravity, GerstnerWaves waves );
};

/** @brief 진폭 · 파장이 0 보다 크면 1 — 빈 칸은 0. */
static uint Gerstner::countWave( float4 wave )
{
    return GerstnerMath::countWave( wave.y, wave.z );
}

/** @brief 진폭 · 파장이 0 보다 큰 파도 수 — Q 를 나누는 수다. */
static uint Gerstner::countWaves( GerstnerWaves waves )
{
    return Gerstner::countWave( waves._wave0 ) + Gerstner::countWave( waves._wave1 ) + Gerstner::countWave( waves._wave2 ) + Gerstner::countWave( waves._wave3 );
}

/** @brief 파도 하나가 더하는 변위(x, y, z). 빈 칸이면 0. */
static float3 Gerstner::computeDisplacementTerm( float4 wave, uint activeCount, float2 origin, float time, float gravity )
{
    const GerstnerOffset offset = GerstnerMath::computeOffset( GerstnerMath::computeTerm( wave.x, wave.y, wave.z, wave.w, activeCount, origin.x, origin.y, time, gravity ) );
    return float3( offset._x, offset._y, offset._z );
}

/** @brief 수평 원점 (x, z) 의 점이 시간 @p time 에 옮겨 간 변위(x, y, z). 파도 0..3 순서로 더한다(CPU `WaterWaveMath` 와 같은 순서). */
static float3 Gerstner::computeDisplacement( float2 origin, float time, float gravity, GerstnerWaves waves )
{
    const uint activeCount  = Gerstner::countWaves( waves );
    float3     displacement = Gerstner::computeDisplacementTerm( waves._wave0, activeCount, origin, time, gravity );
    displacement += Gerstner::computeDisplacementTerm( waves._wave1, activeCount, origin, time, gravity );
    displacement += Gerstner::computeDisplacementTerm( waves._wave2, activeCount, origin, time, gravity );
    displacement += Gerstner::computeDisplacementTerm( waves._wave3, activeCount, origin, time, gravity );
    return displacement;
}

/** @brief 파도 하나가 두 접선(원점 x · z 편미분)에 더하는 몫. 빈 칸이면 0 을 더한다. */
static void Gerstner::addNormalTerm( float4 wave, uint activeCount, float2 origin, float time, float gravity, inout float3 ioTangentX, inout float3 ioTangentZ )
{
    const GerstnerSlope slope = GerstnerMath::computeSlope( GerstnerMath::computeTerm( wave.x, wave.y, wave.z, wave.w, activeCount, origin.x, origin.y, time, gravity ) );
    ioTangentX += float3( -slope._crestXX, slope._riseX, -slope._crestXZ );
    ioTangentZ += float3( -slope._crestXZ, slope._riseZ, -slope._crestZZ );
}

/** @brief 수평 원점 (x, z) 의 옮겨 간 면의 두 접선(원점 x · z 편미분). 노멀과 접힘(computeFolding)이 같은 접선에서 나온다. */
static void Gerstner::computeTangents( float2 origin, float time, float gravity, GerstnerWaves waves, out float3 outTangentX, out float3 outTangentZ )
{
    const uint activeCount = Gerstner::countWaves( waves );
    outTangentX            = float3( 1.0f, 0.0f, 0.0f );
    outTangentZ            = float3( 0.0f, 0.0f, 1.0f );
    Gerstner::addNormalTerm( waves._wave0, activeCount, origin, time, gravity, outTangentX, outTangentZ );
    Gerstner::addNormalTerm( waves._wave1, activeCount, origin, time, gravity, outTangentX, outTangentZ );
    Gerstner::addNormalTerm( waves._wave2, activeCount, origin, time, gravity, outTangentX, outTangentZ );
    Gerstner::addNormalTerm( waves._wave3, activeCount, origin, time, gravity, outTangentX, outTangentZ );
}

/** @brief 두 접선으로 낸 수면 노멀(정규화). 옮겨 간 면의 두 접선의 외적이다. */
static float3 Gerstner::computeNormalFromTangents( float3 tangentX, float3 tangentZ )
{
    return normalize( cross( tangentZ, tangentX ) );
}

/**
 * @brief 수평 변위의 야코비안 행렬식 J = (1 + ∂Dx/∂x)(1 + ∂Dz/∂z) - (∂Dx/∂z)(∂Dz/∂x). 잔잔하면 1 이고, 물마루에서 면이 모여 작아지며 0 이하면 면이 접힌다.
 * @details 두 접선의 x · z 성분이 곧 수평 변위의 편미분이라 따로 계산하지 않는다. 물마루 거품의 마스크로 쓴다(Tessendorf 2001 의 접힘 거품, 언리얼 Water 바다 · 유니티 HDRP 물 거품과 같은 값).
 */
static float Gerstner::computeFolding( float3 tangentX, float3 tangentZ )
{
    return tangentX.x * tangentZ.z - tangentX.z * tangentZ.x;
}

/** @brief 수평 원점 (x, z) 의 옮겨 간 점의 수면 노멀(정규화). */
static float3 Gerstner::computeNormal( float2 origin, float time, float gravity, GerstnerWaves waves )
{
    float3 tangentX;
    float3 tangentZ;
    Gerstner::computeTangents( origin, time, gravity, waves, tangentX, tangentZ );
    return Gerstner::computeNormalFromTangents( tangentX, tangentZ );
}
#endif

#endif // SW_ENGINE_GERSTNER_HLSLI

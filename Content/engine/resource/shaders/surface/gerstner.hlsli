/**
 * gerstner.hlsli — 거스트너 파도 변위 · 노멀. 파도 하나의 식 `GerstnerMath` 는 shared/surface/gerstner_math.hlsli(C++ 와 함께 컴파일)에 있다.
 * 파도를 더하는 차례(0..3)는 C++ `WaterWaveMath` 와 같다. 컴퓨트(common/shaders/surface/water_wave_probe.hlsl)로 이 함수를 돌려 CPU 값과 대조하던 GPU 테스트
 * (옛 RenderPassGPUTest.WaterWaveShaderMatchesCPU)는 3f70e665f3 에서 지워져 지금은 없다.
 *
 * 파도 하나 = float4( 방향(라디안, +x 에서 +z 쪽), 파장, 진폭, 가파름 0..1 ). 진폭이나 파장이 0 이하면 빈 칸이다.
 */

#ifndef SW_ENGINE_GERSTNER_HLSLI
#define SW_ENGINE_GERSTNER_HLSLI

#include "common/common.hlsli"
#include "shared/binding/binding_slots.hlsli"
#include "shared/surface/gerstner_math.hlsli"
#include "shared/surface/shading_math.hlsli"

#if SW_GERSTNER_WAVE_COUNT != 4
    #error "GerstnerWaves holds four named waves - update the struct and the four calls in Gerstner when SW_GERSTNER_WAVE_COUNT changes"
#endif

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

#endif // SW_ENGINE_GERSTNER_HLSLI

/**
 * hash.hlsli: 셰이더 정수 해시 한 벌. lowbias32 섞기(C++ `RandomMix::mix32` 와 같은 식)와 해시를 [0, 1) 로 펴는 두 갈래, 정수 격자 해시(하늘 · 볼륨 구름 · 식생 · 외형 무늬)를 둔다.
 *
 * 셰이더는 해시를 이 파일에서만 부른다. 파일마다 섞기를 다시 적으면 상수 한 자리가 어긋난 사본이 다른 무늬를 내도 아무도 모른다.
 * vfx_module_math.hlsli 가 C++ 와 함께 컴파일하므로 이 파일도 두 언어가 읽는다(shader_shared.hlsli 의 길). uint4 · int3 판은 HLSL 에만 있다.
 * C++ 짝: `mix32` 는 `RandomMix::mix32`, `toUnitLow` 는 `RandomMix::toUnitFloatExclusive`, `toUnit` 은 `MaterialProjection` 의 상위 24 비트 식이다. 식을 바꾸면 짝과 그 단위 테스트를 함께 바꾼다.
 * 비교(기억에 의존): 언리얼 Random.ush 의 정수 해시 묶음, Godot 셰이더의 hash 도우미와 같은 자리다.
 */

#ifndef SW_ENGINE_HASH_HLSLI
#define SW_ENGINE_HASH_HLSLI

#include "shader_shared.hlsli"

SW_SHADER_SHARED_BEGIN

// lowbias32 의 두 곱수(Wellons 의 hash-prospector 결과, C++ RandomMix::kLowBiasMultiplier0/1 과 같은 값).
static const uint kHashMixMultiplier0 = 0x7feb352du;
static const uint kHashMixMultiplier1 = 0x846ca68bu;
// 24 비트(float32 가수에 손실 없이 드는 비트 수)를 [0, 1) 로 펴는 배율.
static const float kHashToUnit = 1.0f / 16777216.0f;
// 축마다 다른 값 노이즈 셋(메시 변형 NOISE · CRUMPLE)의 y · z 성분이 표본 점을 옮기는 거리. C++ 짝은 `ValueNoise::kVectorOffsetY` · `kVectorOffsetZ` 이고 NoiseModifier.cpp 의 static_assert 가 견준다.
SW_SHADER_SHARED_CONSTANT float kValueNoiseVectorOffsetY = 31.416f;
SW_SHADER_SHARED_CONSTANT float kValueNoiseVectorOffsetZ = 67.123f;

struct HashMix
{
    /// 32 비트 섞기(lowbias32). 이어진 입력(1, 2, 3 …)도 고르게 흩는다.
    static uint mix32( uint value );
    /// 해시의 상위 24 비트를 [0, 1) 로.
    static float toUnit( uint hash );
    /// 해시의 하위 24 비트를 [0, 1) 로. C++ `RandomMix::toUnitFloatExclusive` 와 값을 맞춰야 하는 곳(메시 변형의 정점 위상 · 1 차원 값 노이즈)만 쓴다.
    static float toUnitLow( uint hash );
#if !defined( __cplusplus )
    static uint4  mix32( uint4 value );
    static float4 toUnit( uint4 hash );
    /// 정수 격자점의 해시. 축마다 다른 홀수를 곱해 접은 뒤 섞는다(하늘 평면 구름은 z = 0 으로 부른다).
    static uint lattice( int3 cell );
#endif
};

SW_SHADER_SHARED_DEFINITION uint HashMix::mix32( uint value )
{
    value = ( value ^ ( value >> 16u ) ) * kHashMixMultiplier0;
    value = ( value ^ ( value >> 15u ) ) * kHashMixMultiplier1;
    return value ^ ( value >> 16u );
}

SW_SHADER_SHARED_DEFINITION float HashMix::toUnit( uint hash )
{
    return (float)( hash >> 8u ) * kHashToUnit;
}

SW_SHADER_SHARED_DEFINITION float HashMix::toUnitLow( uint hash )
{
    return (float)( hash & 0x00ffffffu ) * kHashToUnit;
}

#if !defined( __cplusplus )
static uint4 HashMix::mix32( uint4 value )
{
    value = ( value ^ ( value >> 16u ) ) * kHashMixMultiplier0;
    value = ( value ^ ( value >> 15u ) ) * kHashMixMultiplier1;
    return value ^ ( value >> 16u );
}

static float4 HashMix::toUnit( uint4 hash )
{
    return (float4)( hash >> 8u ) * kHashToUnit;
}

static uint HashMix::lattice( int3 cell )
{
    return HashMix::mix32( asuint( cell.x ) * 1597334673u ^ asuint( cell.y ) * 3812015801u ^ asuint( cell.z ) * 2798796415u );
}
#endif

SW_SHADER_SHARED_END

#endif // SW_ENGINE_HASH_HLSLI

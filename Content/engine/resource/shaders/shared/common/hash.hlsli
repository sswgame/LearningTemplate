/**
 * hash.hlsli: 셰이더 정수 해시 한 벌. lowbias32 섞기(C++ `RandomMix::mix32` 와 같은 식)와 해시를 [0, 1) 로 펴는 두 갈래, 정수 격자 해시(하늘 · 볼륨 구름 · 식생 · 외형 무늬),
 * 머티리얼 타일 반복 깨기의 타일 해시 · 타일 변형(C++ `MaterialProjection` 도 이 함수를 부른다)을 둔다.
 *
 * 셰이더는 해시를 이 파일에서만 부른다. 파일마다 섞기를 다시 적으면 상수 한 자리가 어긋난 사본이 다른 무늬를 내도 아무도 모른다.
 * vfx_module_math.hlsli 가 C++ 와 함께 컴파일하므로 이 파일도 두 언어가 읽는다(shader_shared.hlsli 의 길). uint4 · int3 판은 HLSL 에만 있다.
 * C++ 짝: `mix32` 는 `RandomMix::mix32`, `toUnitLow` 는 `RandomMix::toUnitFloatExclusive`, `toUnit` · `hashTile` · `computeTileVariation` 은 C++ 도 이 글을 그대로 컴파일한다. 식을 바꾸면 짝과 그 단위 테스트(`MaterialProjectionTest`)를 함께 바꾼다.
 * 비교(기억에 의존): 언리얼 Random.ush 의 정수 해시 묶음, Godot 셰이더의 hash 도우미와 같은 자리다.
 */

#ifndef SW_ENGINE_HASH_HLSLI
#define SW_ENGINE_HASH_HLSLI

#include "shared/common/shader_shared.hlsli"

SW_SHADER_SHARED_BEGIN

// lowbias32 의 두 곱수(Wellons 의 hash-prospector 결과, C++ RandomMix::kLowBiasMultiplier0/1 과 같은 값).
static const uint kHashMixMultiplier0 = 0x7feb352du;
static const uint kHashMixMultiplier1 = 0x846ca68bu;
// 24 비트(float32 가수에 손실 없이 드는 비트 수)를 [0, 1) 로 펴는 배율.
static const float kHashToUnit = 1.0f / 16777216.0f;
// 축마다 다른 값 노이즈 셋(메시 변형 NOISE · CRUMPLE)의 y · z 성분이 표본 점을 옮기는 거리. C++ 짝은 `Noise::kVectorOffsetY` · `kVectorOffsetZ` 이고 NoiseModifier.cpp 의 static_assert 가 견준다.
SW_SHADER_SHARED_CONSTANT float kValueNoiseVectorOffsetY = 31.416f;
SW_SHADER_SHARED_CONSTANT float kValueNoiseVectorOffsetZ = 67.123f;
// 타일 · 격자 해시의 축 곱수(서로 다른 홀수라 (x, y) 와 (y, x) 가 다른 값이다)와 소금(mix32( 0 ) == 0 이라 타일 (0, 0) · 씨앗 0 이 0 이 되지 않게 한다).
static const uint kTileHashX    = 0x8DA6B343u;
static const uint kTileHashY    = 0xD8163841u;
static const uint kTileHashZ    = 0xCB1AB31Fu;
static const uint kTileHashSalt = 0x68E31DA4u;

/// 타일 하나의 변형. 셰이더 반복 깨기(material_functions.hlsli `sampleNoTile`)와 CPU 쪽(`MaterialProjection`)이 이 한 벌을 쓴다.
struct HashTileVariation
{
    float _offsetU    SW_SHADER_SHARED_VALUE_INIT;      ///< UV 오프셋 u(0..1)
    float _offsetV    SW_SHADER_SHARED_VALUE_INIT;      ///< UV 오프셋 v(0..1)
    uint _rotation    SW_SHADER_SHARED_VALUE_INIT;      ///< 90 도 회전 횟수(0..3)
    float _brightness SW_SHADER_SHARED_DEFAULT( 0.5f ); ///< 밝기 흔들림(0..1, 0.5 가 중립)
};

struct HashMix
{
    /// 32 비트 섞기(lowbias32). 이어진 입력(1, 2, 3 …)도 고르게 흩는다.
    static uint mix32( uint value );
    /// 해시의 상위 24 비트를 [0, 1) 로.
    static float toUnit( uint hash );
    /// 해시의 하위 24 비트를 [0, 1) 로. C++ `RandomMix::toUnitFloatExclusive` 와 값을 맞춰야 하는 곳(메시 변형의 정점 위상 · 1 차원 값 노이즈)만 쓴다.
    static float toUnitLow( uint hash );
    /// 타일 (tileX, tileY) 과 씨앗의 해시. 음수 좌표는 비트 그대로 uint 로 접는다.
    static uint hashTile( int tileX, int tileY, uint seed );
    /// 타일의 변형. 타일 해시를 두 번 더 섞어 오프셋 u · v, 회전, 밝기를 서로 다른 해시에서 뽑는다. 같은 타일 · 씨앗은 프레임 · 백엔드와 무관하게 같은 값이다.
    static HashTileVariation computeTileVariation( int tileX, int tileY, uint seed );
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

SW_SHADER_SHARED_DEFINITION uint HashMix::hashTile( int tileX, int tileY, uint seed )
{
    return HashMix::mix32( ( (uint)tileX * kTileHashX ) ^ HashMix::mix32( ( (uint)tileY * kTileHashY ) ^ ( seed + kTileHashSalt ) ) );
}

SW_SHADER_SHARED_DEFINITION HashTileVariation HashMix::computeTileVariation( int tileX, int tileY, uint seed )
{
    const uint        hash0 = HashMix::hashTile( tileX, tileY, seed );
    const uint        hash1 = HashMix::mix32( hash0 ^ kTileHashX );
    const uint        hash2 = HashMix::mix32( hash1 ^ kTileHashY );
    HashTileVariation result;
    result._offsetU    = HashMix::toUnit( hash0 );
    result._offsetV    = HashMix::toUnit( hash1 );
    result._rotation   = hash2 & 3u;
    result._brightness = HashMix::toUnit( hash2 );
    return result;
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

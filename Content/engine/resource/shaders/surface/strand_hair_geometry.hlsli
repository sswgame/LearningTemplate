/**
 * @file strand_hair_geometry.hlsli
 * @brief 가닥 머리카락의 정점 자리. 색 패스(strand_hair.hlsl)와 깊이 패스(strand_hair_depth.hlsl)가 같은 식을 쓴다 — 프리패스 깊이가 색 패스와 비트까지 같아야 LessEqual 이 통과한다.
 */
#ifndef SW_ENGINE_STRAND_HAIR_GEOMETRY_HLSLI
#define SW_ENGINE_STRAND_HAIR_GEOMETRY_HLSLI

#include "binding/binding.hlsli"
#include "shared/scene/scene_compute_params.hlsli" // SW_STRAND_HAIR_HEADER_COUNT

SW_DECLARE_STRUCTURED_BUFFER( float4, g_StrandHairState, SW_SLOT_PASS_SRV );

// 마디의 모서리 여섯 — x 마디의 어느 끝(0 뿌리 쪽, 1 끝 쪽), y 옆 방향 부호.
static const float2 kCornerTable[6] = { float2( 0.0f, -1.0f ), float2( 0.0f, 1.0f ), float2( 1.0f, -1.0f ), float2( 1.0f, -1.0f ), float2( 0.0f, 1.0f ), float2( 1.0f, 1.0f ) };
// 끝에서 굵기가 뿌리에 견줘 줄어드는 비율.
static const float kTipTaper = 0.8f;

/** @brief 정점 하나가 붙는 가닥의 점입니다. */
struct StrandHairPoint
{
    float3 _position;
    float3 _previous;
    float3 _tangent;
    float4 _colorRoughness;
    float  _halfWidth;
    float  _side; // 옆 방향 부호(-1 · 1)

    static StrandHairPoint load( uint vertexID, uint strandIndex );
    /** @brief @p facing(보는 쪽)에 수직인 옆으로 반폭 @p halfWidth 만큼 옮긴 거리입니다. */
    float3 computeOffset( float3 facing, float halfWidth );
};

static StrandHairPoint StrandHairPoint::load( uint vertexID, uint strandIndex )
{
    const float4 header       = g_StrandHairState[1];
    const uint   pointCount   = uint( header.y );
    const uint   strandCount  = uint( header.z );
    const float2 corner       = kCornerTable[vertexID % 6u];
    const uint   pointIndex   = vertexID / 6u + uint( corner.x );
    const uint   currentStart = SW_STRAND_HAIR_HEADER_COUNT + strandIndex * pointCount;
    const float4 current      = g_StrandHairState[currentStart + pointIndex];
    // 점의 접선은 앞뒤 점의 차(끝 점은 한쪽 차).
    const float3 before = g_StrandHairState[currentStart + ( pointIndex > 0u ? pointIndex - 1u : 0u )].xyz;
    const float3 after  = g_StrandHairState[currentStart + min( pointIndex + 1u, pointCount - 1u )].xyz;

    StrandHairPoint result;
    result._position       = current.xyz;
    result._previous       = g_StrandHairState[currentStart + strandCount * pointCount + pointIndex].xyz;
    result._tangent        = normalize( after - before + float3( 0.0f, 1e-6f, 0.0f ) );
    result._colorRoughness = g_StrandHairState[0];
    result._halfWidth      = 0.5f * header.x * ( 1.0f - kTipTaper * current.w );
    result._side           = corner.y;
    return result;
}

float3 StrandHairPoint::computeOffset( float3 facing, float halfWidth )
{
    const float3 side = normalize( cross( _tangent, facing ) + float3( 1e-6f, 0.0f, 0.0f ) );
    return side * ( _side * halfWidth );
}

#endif // SW_ENGINE_STRAND_HAIR_GEOMETRY_HLSLI

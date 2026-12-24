/**
 * @file strand_hair_simulate.hlsl
 * @brief 가닥 머리카락 시뮬레이션(컴퓨트). 스레드 하나가 가닥 하나를 뿌리부터 끝까지 푼다.
 * @details Verlet 적분 뒤에 쉬는 모양으로 당기고, 부모 점을 기준으로 길이를 맞추고(follow-the-leader, Müller 2012 "Fast Simulation of Inextensible Hair and Fur"),
 *          머리 구 밖으로 밀어낸다. 길이 제약은 한 번에 정확해 반복이 없다. 가닥끼리 · 몸과의 충돌은 없다.
 *          shortcut: 가닥 사이 마찰 · 뭉침이 없다. 긴 머리 콘텐츠가 생기면 밀도 격자를 더한다(언리얼 Groom 의 volume).
 *          원소 배치는 GPUStrandHairParams(scene_compute_params.hlsli)에 있다.
 */
#include "common.hlsli"
#include "scene/scene_compute_params.hlsli"

SW_DECLARE_CBUFFER( StrandHairParams, SW_SLOT_COMPUTE_CB )
{
    GPUStrandHairParams g_Hair;
};

SW_DECLARE_STRUCTURED_BUFFER( float4, g_StrandHairRest, 0 ); // 로컬 쉬는 점(가닥 × 점), w 뿌리 0 → 끝 1
SW_DECLARE_RW_STRUCTURED_BUFFER( float4, g_StrandHairState, 0 );

// 복원 · 감쇠 값의 기준 걸음 수(초당).
static const float kReferenceStepRate = 60.0f;

/** @brief 가닥 @p strandIndex 의 점을 한 걸음 옮긴다. */
void stepStrand( uint strandIndex )
{
    const uint  pointCount    = g_Hair._strandHairPointCount;
    const uint  currentStart  = SW_STRAND_HAIR_HEADER_COUNT + strandIndex * pointCount;
    const uint  previousStart = currentStart + g_Hair._strandHairStrandCount * pointCount;
    const float delta         = g_Hair._strandHairAccelerationDelta.w;
    const bool  bReset        = g_Hair._strandHairReset != 0u;
    // 복원 · 감쇠는 60 Hz 한 걸음 값이라 걸음 길이만큼 거듭제곱한다(멈춘 프레임은 0 · 1 이라 점이 움직이지 않는다).
    const float steps      = delta * kReferenceStepRate;
    const float restore    = 1.0f - pow( max( 1.0f - g_Hair._strandHairControl.x, 1e-4f ), steps );
    const float keep       = pow( max( 1.0f - g_Hair._strandHairControl.y, 1e-4f ), steps );
    const float carry      = keep * g_Hair._strandHairControl.z;
    float3      parent     = float3( 0.0f, 0.0f, 0.0f );
    float3      restParent = float3( 0.0f, 0.0f, 0.0f );
    for ( uint pointIndex = 0u; pointIndex < pointCount; ++pointIndex )
    {
        const float4 rest      = g_StrandHairRest[strandIndex * pointCount + pointIndex];
        const float3 restWorld = mul( float4( rest.xyz, 1.0f ), g_Hair._strandHairWorld ).xyz;
        const float3 current   = g_StrandHairState[currentStart + pointIndex].xyz;
        const float3 previous  = g_StrandHairState[previousStart + pointIndex].xyz;
        float3       position  = restWorld;
        float3       last      = restWorld;
        if ( !bReset )
        {
            last = current;
            if ( pointIndex > 0u )
            {
                position = current + ( current - previous ) * carry + g_Hair._strandHairAccelerationDelta.xyz * delta * delta;
                position = lerp( position, restWorld, restore );

                const float  segmentLength = length( restWorld - restParent );
                const float3 toPoint       = position - parent;
                position                   = parent + toPoint * ( segmentLength / max( length( toPoint ), 1e-6f ) );

                const float3 fromHead     = position - g_Hair._strandHairHead.xyz;
                const float  headDistance = length( fromHead );
                if ( headDistance < g_Hair._strandHairHead.w )
                    position = g_Hair._strandHairHead.xyz + fromHead * ( g_Hair._strandHairHead.w / max( headDistance, 1e-6f ) );
            }
        }
        g_StrandHairState[currentStart + pointIndex]  = float4( position, rest.w );
        g_StrandHairState[previousStart + pointIndex] = float4( last, rest.w );
        parent                                        = position;
        restParent                                    = restWorld;
    }
}

SW_NUMTHREADS( 64, 1, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID )
{
    const uint strandIndex = dispatchThreadID.x;
    if ( strandIndex == 0u )
    {
        g_StrandHairState[0] = g_Hair._strandHairColorRoughness;
        g_StrandHairState[1] = float4( g_Hair._strandHairControl.w, float( g_Hair._strandHairPointCount ), float( g_Hair._strandHairStrandCount ), 0.0f );
    }
    if ( strandIndex < g_Hair._strandHairStrandCount )
        stepStrand( strandIndex );
}

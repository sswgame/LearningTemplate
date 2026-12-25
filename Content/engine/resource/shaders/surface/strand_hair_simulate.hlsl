/**
 * @file strand_hair_simulate.hlsl
 * @brief 가닥 머리카락 시뮬레이션(컴퓨트). 한 걸음은 g_Hair._strandHairMode 가 다른 디스패치 셋이다: 밀도 격자 비우기, 점 뿌리기, 가닥 풀기.
 * @details 가닥 풀기는 스레드 하나가 가닥 하나를 뿌리부터 끝까지 푼다. Verlet 적분 뒤에 쉬는 모양으로 당기고, 밀도 격자의 기울기 반대로 밀고(가닥끼리),
 *          부모 점을 기준으로 길이를 맞추고(follow-the-leader, Müller 2012 "Fast Simulation of Inextensible Hair and Fur"), 머리 구와 몸 캡슐 밖으로 밀어낸다.
 *          길이 제약은 한 번에 정확해 반복이 없다. 밀도 격자는 가닥 사이 마찰 · 부피를 근사한다(Petrovic 2005, 언리얼 Groom 의 volume).
 *          shortcut: 점을 가장 가까운 칸에 세고 속도 마찰이 없다. 뭉침이 눈에 띄면 삼선형 뿌리기와 격자 속도 평균을 더한다.
 *          원소 배치는 GPUStrandHairParams(scene_compute_params.hlsli)에 있다.
 */
#include "common/common.hlsli"
#include "shared/scene/scene_compute_params.hlsli"

SW_DECLARE_CBUFFER( StrandHairParams, SW_SLOT_COMPUTE_CB )
{
    GPUStrandHairParams g_Hair;
};

SW_DECLARE_STRUCTURED_BUFFER( float4, g_StrandHairRest, 0 ); // 로컬 쉬는 점(가닥 × 점), w 뿌리 0 → 끝 1
SW_DECLARE_RW_STRUCTURED_BUFFER( float4, g_StrandHairState, 0 );
SW_DECLARE_RW_STRUCTURED_BUFFER( uint, g_StrandHairDensity, 1 ); // 칸마다 점 수(SW_STRAND_HAIR_GRID_SIZE 의 세제곱)

// 복원 · 감쇠 값의 기준 걸음 수(초당).
static const float kReferenceStepRate = 60.0f;

/** @brief 격자 칸 @p cell 의 원소 자리입니다. 격자 밖 칸은 가장자리 칸이다. */
uint computeCellIndex( int3 cell )
{
    const int3 clamped = clamp( cell, int3( 0, 0, 0 ), int3( SW_STRAND_HAIR_GRID_SIZE - 1, SW_STRAND_HAIR_GRID_SIZE - 1, SW_STRAND_HAIR_GRID_SIZE - 1 ) );
    return uint( clamped.x + SW_STRAND_HAIR_GRID_SIZE * ( clamped.y + SW_STRAND_HAIR_GRID_SIZE * clamped.z ) );
}

int3 computeCell( float3 position )
{
    return int3( floor( ( position - g_Hair._strandHairGrid.xyz ) / g_Hair._strandHairGrid.w ) );
}

float loadDensity( int3 cell )
{
    uint count;
    InterlockedAdd( g_StrandHairDensity[computeCellIndex( cell )], 0u, count );
    return float( count );
}

/** @brief 붐비는 쪽에서 빈 쪽으로 옮긴 자리입니다. */
float3 pushOutOfCrowd( float3 position, float steps )
{
    const int3   cell     = computeCell( position );
    const float  center   = loadDensity( cell );
    const float3 gradient = float3( loadDensity( cell + int3( 1, 0, 0 ) ) - loadDensity( cell - int3( 1, 0, 0 ) ),
                                    loadDensity( cell + int3( 0, 1, 0 ) ) - loadDensity( cell - int3( 0, 1, 0 ) ),
                                    loadDensity( cell + int3( 0, 0, 1 ) ) - loadDensity( cell - int3( 0, 0, 1 ) ) );
    // 기울기를 칸의 점 수로 나눠 가닥 수와 무관한 비율로 만들고, 걸음마다 칸 한 변의 _strandHairRepulsion 배까지 옮긴다.
    const float3 ratio = clamp( gradient / max( center, 1.0f ), float3( -1.0f, -1.0f, -1.0f ), float3( 1.0f, 1.0f, 1.0f ) );
    return position - ratio * ( g_Hair._strandHairGrid.w * g_Hair._strandHairRepulsion * min( steps, 1.0f ) );
}

/** @brief 선분 @p start - @p end 에서 @p radius 안이면 겉으로 밀어낸 자리입니다(길이 0 이면 구). */
float3 pushOutOfCapsule( float3 position, float3 start, float3 end, float radius )
{
    const float3 axis     = end - start;
    const float  along    = saturate( dot( position - start, axis ) / max( dot( axis, axis ), 1e-8f ) );
    const float3 closest  = start + axis * along;
    const float3 fromAxis = position - closest;
    const float  distance = length( fromAxis );
    float3       result   = position;
    if ( distance < radius )
        result = closest + fromAxis * ( radius / max( distance, 1e-6f ) );
    return result;
}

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
        // fxc 는 원자 연산이 든 분기를 펴지 못해(flattened side effect) 밀도를 읽는 길의 분기마다 [branch] 를 단다.
        [branch] if ( !bReset )
        {
            last = current;
            [branch] if ( pointIndex > 0u )
            {
                position = current + ( current - previous ) * carry + g_Hair._strandHairAccelerationDelta.xyz * delta * delta;
                position = lerp( position, restWorld, restore );
                [branch] if ( g_Hair._strandHairRepulsion > 0.0f )
                    position = pushOutOfCrowd( position, steps );

                const float  segmentLength = length( restWorld - restParent );
                const float3 toPoint       = position - parent;
                position                   = parent + toPoint * ( segmentLength / max( length( toPoint ), 1e-6f ) );

                position = pushOutOfCapsule( position, g_Hair._strandHairHead.xyz, g_Hair._strandHairHead.xyz, g_Hair._strandHairHead.w );
                for ( uint capsuleIndex = 0u; capsuleIndex < g_Hair._strandHairCapsuleCount; ++capsuleIndex )
                {
                    const float4 start = g_Hair._arrStrandHairCapsuleStart[capsuleIndex];
                    position           = pushOutOfCapsule( position, start.xyz, g_Hair._arrStrandHairCapsuleEnd[capsuleIndex].xyz, start.w );
                }
            }
        }
        g_StrandHairState[currentStart + pointIndex]  = float4( position, rest.w );
        g_StrandHairState[previousStart + pointIndex] = float4( last, rest.w );
        parent                                        = position;
        restParent                                    = restWorld;
    }
}

/** @brief 가닥 @p strandIndex 의 지난 걸음 점(뿌리 제외)을 밀도 격자에 셉니다. */
void splatStrand( uint strandIndex )
{
    const uint pointCount   = g_Hair._strandHairPointCount;
    const uint currentStart = SW_STRAND_HAIR_HEADER_COUNT + strandIndex * pointCount;
    for ( uint pointIndex = 1u; pointIndex < pointCount; ++pointIndex )
    {
        InterlockedAdd( g_StrandHairDensity[computeCellIndex( computeCell( g_StrandHairState[currentStart + pointIndex].xyz ) )], 1u );
    }
}

SW_NUMTHREADS( 64, 1, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID )
{
    const uint threadIndex = dispatchThreadID.x;
    if ( g_Hair._strandHairMode == SW_STRAND_HAIR_MODE_CLEAR )
    {
        if ( threadIndex < SW_STRAND_HAIR_GRID_SIZE * SW_STRAND_HAIR_GRID_SIZE * SW_STRAND_HAIR_GRID_SIZE )
        {
            uint previousCount;
            InterlockedExchange( g_StrandHairDensity[threadIndex], 0u, previousCount );
        }
    }
    else if ( g_Hair._strandHairMode == SW_STRAND_HAIR_MODE_SPLAT )
    {
        // 상태를 쓰기 전(쉬는 모양에서 다시 시작하는 걸음)의 버퍼는 세지 않는다.
        if ( threadIndex < g_Hair._strandHairStrandCount && g_Hair._strandHairReset == 0u )
            splatStrand( threadIndex );
    }
    else
    {
        if ( threadIndex == 0u )
        {
            g_StrandHairState[0] = g_Hair._strandHairColorRoughness;
            g_StrandHairState[1] = float4( g_Hair._strandHairControl.w, float( g_Hair._strandHairPointCount ), float( g_Hair._strandHairStrandCount ), 0.0f );
        }
        [branch] if ( threadIndex < g_Hair._strandHairStrandCount )
            stepStrand( threadIndex );
    }
}

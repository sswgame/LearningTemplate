#include "common/common.hlsli"

/**
 * meshlet_cull.hlsl — 메시렛 컬링 + 간접 그리기 인자 생성(언리얼 Nanite 클러스터 컬링 · 유니티 GPU Resident Drawer 의 클러스터 판정 자리를 컴퓨트로).
 *
 * 인스턴스 컬링(gpu_cull.hlsl) 뒤에 컬링 슬롯(주 시점 · 태양 캐스케이드)마다, 배치마다 돈다. 단위는 (그리는 칸, 메시렛) 쌍이다. 그 메시렛의 경계 구를
 * 절두체에, 법선 원뿔을 눈(직교 투영은 시선 방향)에 견주고, 주 시점은 HZB 로 가림도 본다(hzb_occlusion.hlsli). 살아남은 쌍만 인자 앞쪽에 (칸, 메시렛)
 * 차례를 지켜 모은다 — 그리는 차례가 인스턴스 · 삼각형 차례와 같아 깊이가 같은 화소의 승자가 보통 그리기와 같고, 그림은 메시렛 컬링을 끈 것과 같다.
 * 그리기는 개수 버퍼 간접 그리기다 — 개수 원소의 첫 칸이 모은 그리기 수다(C++ GPUMeshletCulling).
 *
 * 차례를 지켜 모으려고 단계(루트 상수 _step)를 넷 돈다. 사이마다 UAV 배리어가 있다.
 *   RESET   낱말(쌍 32 개)마다 보임 마스크를 비운다.
 *   CULL    쌍마다 스레드 하나가 판정하고 보이면 자기 비트를 세운다.
 *   OFFSETS 스레드 하나가 낱말 차례로 비트 수를 더해 낱말마다의 시작 자리를 쓰고, 합을 개수 원소에 쓴다.
 *   COMPACT 낱말마다 스레드 하나가 선 비트 차례로 인자를 써 모은다.
 * 마스크 · 시작 자리는 인자 구간 뒤의 스크래치에 둔다(마스크 낱말들, 그 뒤에 시작 자리들).
 *
 * shortcut: 메시 셰이더 · 가시 인덱스 압축을 쓰지 않는다. 컬링 입도는 메시렛(64 삼각형)이다.
 *
 * 바인딩: CB b0, 루트 상수(배치 하나), 인스턴스 t0, 메시렛 t1, HZB t2, 간접 인자 u0, 가시 ID u1(읽기만 — 압축 뒤의 그리는 칸).
 */

#include "scene/scene_draw_args.hlsli"
#include "shared/common/root_constant_blocks.hlsli"
#include "shared/instance/instance_data.hlsli"
#include "shared/scene/scene_compute_params.hlsli"

SW_DECLARE_CBUFFER( MeshletCullParams, SW_SLOT_COMPUTE_CB )
{
    GPUMeshletCullParams g_MeshletCull;
};

SW_ROOT_CONSTANTS_BEGIN
{
    MeshletCullRootConstants g_Root;
};
SW_ROOT_CONSTANTS_END

SW_DECLARE_STRUCTURED_BUFFER( InstanceData, g_Instances, 0 );
SW_DECLARE_STRUCTURED_BUFFER( GPUMeshlet, g_Meshlets, 1 );
SW_DECLARE_STRUCTURED_BUFFER( float2, g_HZB, 2 );       // 주 시점 HZB 피라미드(가림을 보지 않는 슬롯은 자리표)
SW_DECLARE_RW_BYTE_ADDRESS_BUFFER( g_IndirectArgs, 0 ); // SceneDrawArgs 원소의 원시 버퍼(scene_draw_args.hlsli)
SW_DECLARE_RW_STRUCTURED_BUFFER( uint, g_VisibleInstanceIDs, 1 );
#include "post/hzb_occlusion.hlsli" // g_HZB 뒤에 둔다

#define SW_MESHLET_THREAD_COUNT 64

/// 축 길이 · 직교가 이 비율 안이면 균등 배율로 본다(원뿔 각이 지켜진다). 밖이면 원뿔 판정을 하지 않는다.
static const float kConeScaleTolerance = 1.0e-3f;

/** @brief 월드 구가 절두체 안에 걸치면 true 입니다. */
bool overlapsFrustum( float3 center, float radius )
{
    SW_UNROLL for ( uint planeIndex = 0u; planeIndex < 6u; ++planeIndex )
    {
        const float4 plane = g_MeshletCull._frustumPlanes[planeIndex];
        if ( dot( plane.xyz, center ) + plane.w < -radius )
            return false;
    }
    return true;
}

/**
 * @brief 메시렛의 모든 삼각형이 눈을 등지면 true 입니다(meshopt 의 경계 구 원뿔 식 — 원근은 눈에서 본 식, 직교는 시선 방향 식). 비균등 배율 · 거울 배율(앞뒤가 뒤집힌다)은
 *        판정하지 않는다.
 * @param worldCenter 메시렛 구의 월드 중심, @p worldRadius 그 반지름
 */
bool isBackfacing( InstanceData instance, GPUMeshlet meshlet, float3 worldCenter, float worldRadius )
{
    const float viewType = g_MeshletCull._coneView.w;
    if ( viewType == 0.0f )
        return false;
    const float3 axisX      = instance._world[0].xyz;
    const float3 axisY      = instance._world[1].xyz;
    const float3 axisZ      = instance._world[2].xyz;
    const float  lengthX    = dot( axisX, axisX );
    const float  tolerance  = lengthX * kConeScaleTolerance;
    const bool   bUniform   = abs( dot( axisY, axisY ) - lengthX ) <= tolerance && abs( dot( axisZ, axisZ ) - lengthX ) <= tolerance;
    const bool   bOrtho     = abs( dot( axisX, axisY ) ) <= tolerance && abs( dot( axisY, axisZ ) ) <= tolerance && abs( dot( axisZ, axisX ) ) <= tolerance;
    const bool   bKeepsCone = bUniform && bOrtho && dot( cross( axisX, axisY ), axisZ ) > 0.0f;
    if ( bKeepsCone == false )
        return false;
    const float3 worldAxis = mul( float4( meshlet._coneAxis, 0.0f ), instance._world ).xyz / sqrt( lengthX );
    if ( viewType == 2.0f )
        return dot( g_MeshletCull._coneView.xyz, worldAxis ) >= meshlet._coneCutoff;
    const float3 toCenter = worldCenter - g_MeshletCull._coneView.xyz;
    return dot( toCenter, worldAxis ) >= meshlet._coneCutoff * length( toCenter ) + worldRadius;
}

/** @brief 메시렛의 월드 구를 절두체 · 원뿔 · HZB 에 견줘 보이면 true 입니다. */
bool isMeshletVisible( InstanceData instance, GPUMeshlet meshlet )
{
    const float  maxScale    = sqrt( max( dot( instance._world[0].xyz, instance._world[0].xyz ),
                                          max( dot( instance._world[1].xyz, instance._world[1].xyz ), dot( instance._world[2].xyz, instance._world[2].xyz ) ) ) );
    const float3 worldCenter = mul( float4( meshlet._center, 1.0f ), instance._world ).xyz;
    const float  worldRadius = meshlet._radius * maxScale;
    if ( overlapsFrustum( worldCenter, worldRadius ) == false )
        return false;
    if ( isBackfacing( instance, meshlet, worldCenter, worldRadius ) )
        return false;
    return isBoxHiddenByHZB( g_MeshletCull._hzbViewProj, g_MeshletCull._hzbControl, g_MeshletCull._hzbDepthBias, worldCenter, worldRadius.xxx ) == false;
}

/** @brief 이 배치의 보임 마스크 낱말 수입니다(그리는 칸 상한 기준 — C++ GPUMeshletDrawJob::getMaskWordCount). */
uint getMaskWordCount()
{
    return ( SW_ROOT( g_Root )._capacity * SW_ROOT( g_Root )._meshletCount + SW_MESHLET_MASK_BITS - 1u ) / SW_MESHLET_MASK_BITS;
}

/** @brief 마스크 낱말 @p word 의 바이트 주소입니다(인자 구간 뒤의 스크래치). 시작 자리 낱말은 낱말 수만큼 뒤다. */
uint maskAddress( uint word )
{
    const uint scratchElement = SW_ROOT( g_Root )._argsElement + 1u + SW_ROOT( g_Root )._capacity * SW_ROOT( g_Root )._meshletCount;
    return SceneDrawArgs::address( scratchElement, 0u ) + word * 4u;
}

/** @brief 이번에 살아 있는 쌍의 수입니다(보이는 인스턴스 × 메시렛). 배치 인자의 instanceCount 는 배치 컬링이 쓴 값이다. */
uint getPairCount( uint4 batchHead )
{
    return min( batchHead.y, SW_ROOT( g_Root )._capacity ) * SW_ROOT( g_Root )._meshletCount;
}

SW_NUMTHREADS( SW_MESHLET_THREAD_COUNT, 1, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID )
{
    const uint  threadIndex   = dispatchThreadID.x;
    const uint  step          = SW_ROOT( g_Root )._step;
    const uint  batchAddress  = SceneDrawArgs::address( g_MeshletCull._argsBase + SW_ROOT( g_Root )._batch, 0u );
    const uint4 batchHead     = g_IndirectArgs.Load4( batchAddress ); // indexCount, instanceCount, startIndex, baseVertex
    const uint  startInstance = g_IndirectArgs.Load( batchAddress + 16u );
    const uint  meshletCount  = SW_ROOT( g_Root )._meshletCount;
    const uint  wordCount     = getMaskWordCount();

    if ( step == SW_MESHLET_STEP_RESET )
    {
        if ( threadIndex < wordCount )
            g_IndirectArgs.Store( maskAddress( threadIndex ), 0u );
        return;
    }
    if ( step == SW_MESHLET_STEP_OFFSETS )
    {
        if ( threadIndex != 0u )
            return;
        uint total = 0u;
        for ( uint word = 0u; word < wordCount; ++word )
        {
            g_IndirectArgs.Store( maskAddress( wordCount + word ), total );
            total += countbits( g_IndirectArgs.Load( maskAddress( word ) ) );
        }
        g_IndirectArgs.Store( SceneDrawArgs::address( SW_ROOT( g_Root )._argsElement, kSceneDrawArgsIndexCountOffset ), total );
        return;
    }
    if ( step == SW_MESHLET_STEP_CULL )
    {
        if ( threadIndex >= getPairCount( batchHead ) )
            return;
        const uint         instanceID = g_VisibleInstanceIDs[startInstance + threadIndex / meshletCount] & kVisibleEntryIDMask;
        const InstanceData instance   = g_Instances[instanceID];
        const GPUMeshlet   meshlet    = g_Meshlets[SW_ROOT( g_Root )._meshletBase + threadIndex % meshletCount];
        if ( isMeshletVisible( instance, meshlet ) )
            g_IndirectArgs.InterlockedOr( maskAddress( threadIndex / SW_MESHLET_MASK_BITS ), 1u << ( threadIndex % SW_MESHLET_MASK_BITS ) );
        else if ( g_MeshletCull._bCountCulled != 0u )
            g_IndirectArgs.InterlockedAdd( SceneDrawArgs::address( g_MeshletCull._statsElement, kSceneDrawArgsStartIndexOffset ), 1u );
        return;
    }
    // COMPACT: 낱말마다 스레드 하나가 선 비트 차례로 인자를 쓴다.
    if ( threadIndex >= wordCount )
        return;
    uint mask = g_IndirectArgs.Load( maskAddress( threadIndex ) );
    uint slot = g_IndirectArgs.Load( maskAddress( wordCount + threadIndex ) );
    while ( mask != 0u )
    {
        const uint       bit      = firstbitlow( mask );
        const uint       pair     = threadIndex * SW_MESHLET_MASK_BITS + bit;
        const GPUMeshlet meshlet  = g_Meshlets[SW_ROOT( g_Root )._meshletBase + pair % meshletCount];
        const uint       drawBase = SceneDrawArgs::address( SW_ROOT( g_Root )._argsElement + 1u + slot, 0u );
        g_IndirectArgs.Store4( drawBase, uint4( meshlet._indexCount, 1u, batchHead.z + ( meshlet._firstIndex - SW_ROOT( g_Root )._sectionFirstIndex ), batchHead.w ) );
        g_IndirectArgs.Store( drawBase + 16u, startInstance + pair / meshletCount );
        mask &= mask - 1u;
        ++slot;
    }
}

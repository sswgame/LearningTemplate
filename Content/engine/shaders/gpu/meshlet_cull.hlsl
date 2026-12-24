#include "common.hlsli"

/**
 * meshlet_cull.hlsl — 메시렛 컬링 + 간접 그리기 인자 생성(언리얼 Nanite 클러스터 컬링 · 유니티 GPU Resident Drawer 의 클러스터 판정 자리를 컴퓨트로).
 *
 * 인스턴스 컬링(gpu_cull.hlsl) 뒤에 배치마다 디스패치 하나를 돈다. 스레드 하나가 (그리는 칸, 메시렛) 쌍 하나를 맡아 그 메시렛의 경계 구를 절두체에,
 * 법선 원뿔을 눈에 견주고, 인자 한 줄(메시렛의 인덱스 구간 · instanceCount 1 또는 0 · startInstance = 배치 시작 + 칸)을 쓴다. 인자의 자리는 (칸, 메시렛)
 * 차례라 그리는 차례가 인스턴스 · 삼각형 차례와 같다(깊이가 같은 화소의 승자가 보통 그리기와 같다). 그래서 그림은 메시렛 컬링을 끈 것과 같다.
 * 그리기는 개수 버퍼 간접 그리기다 — 개수 원소의 첫 칸이 살아 있는 칸 수 × 메시렛 수다(C++ GPUMeshletCulling).
 *
 * shortcut: 빠진 메시렛도 instanceCount 0 으로 남는다(압축하지 않는다). GPU 앞단이 빈 인자를 훑는 시간이 보이면 gpu_cull 의 인자 압축을 잇는다.
 * shortcut: 메시렛 단위 HZB 가림은 없다. 가림은 인스턴스 컬링이 본다.
 *
 * 바인딩: CB b0, 루트 상수(배치 하나), 인스턴스 t0, 메시렛 t1, 간접 인자 u0, 가시 ID u1(읽기만 — 압축 뒤의 그리는 칸).
 */

#include "instance/instance_data.hlsli"
#include "root_constant_blocks.hlsli"
#include "scene/scene_compute_params.hlsli"
#include "scene/scene_draw_args.hlsli"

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
SW_DECLARE_RW_BYTE_ADDRESS_BUFFER( g_IndirectArgs, 0 ); // SceneDrawArgs 원소의 원시 버퍼(scene_draw_args.hlsli)
SW_DECLARE_RW_STRUCTURED_BUFFER( uint, g_VisibleInstanceIDs, 1 );

#define SW_MESHLET_THREAD_COUNT 64

/// 축 길이 · 직교가 이 비율 안이면 균등 배율로 본다(원뿔 각이 지켜진다). 밖이면 원뿔 판정을 하지 않는다.
static const float kConeScaleTolerance = 1.0e-3f;

/** @brief 월드 구가 절두체 안에 걸치면 true 입니다. */
bool isSphereInFrustum( float3 center, float radius )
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
 * @brief 메시렛의 모든 삼각형이 눈을 등지면 true 입니다(meshopt 의 경계 구 원뿔 식). 직교 투영 · 비균등 배율 · 거울 배율(앞뒤가 뒤집힌다)은 판정하지 않는다.
 * @param worldCenter 메시렛 구의 월드 중심, @p worldRadius 그 반지름
 */
bool isBackfacing( InstanceData instance, GPUMeshlet meshlet, float3 worldCenter, float worldRadius )
{
    if ( g_MeshletCull._eyePosition.w == 0.0f )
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
    const float3 toCenter  = worldCenter - g_MeshletCull._eyePosition.xyz;
    return dot( toCenter, worldAxis ) >= meshlet._coneCutoff * length( toCenter ) + worldRadius;
}

SW_NUMTHREADS( SW_MESHLET_THREAD_COUNT, 1, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID )
{
    const uint  threadIndex   = dispatchThreadID.x;
    const uint  batchAddress  = SceneDrawArgs::address( g_MeshletCull._control.z + SW_ROOT( g_Root )._batch, 0u );
    const uint4 batchHead     = g_IndirectArgs.Load4( batchAddress ); // indexCount, instanceCount, startIndex, baseVertex
    const uint  startInstance = g_IndirectArgs.Load( batchAddress + 16u );
    const uint  meshletCount  = SW_ROOT( g_Root )._meshletCount;
    const uint  drawCount     = min( batchHead.y, SW_ROOT( g_Root )._capacity ) * meshletCount;
    if ( threadIndex == 0u )
        g_IndirectArgs.Store( SceneDrawArgs::address( SW_ROOT( g_Root )._argsElement, kSceneDrawArgsIndexCountOffset ), drawCount );
    if ( threadIndex >= drawCount )
        return;

    const uint         cell       = threadIndex / meshletCount;
    const uint         instanceID = g_VisibleInstanceIDs[startInstance + cell] & kVisibleEntryIDMask;
    const InstanceData instance   = g_Instances[instanceID];
    const GPUMeshlet   meshlet    = g_Meshlets[SW_ROOT( g_Root )._meshletBase + threadIndex % meshletCount];

    const float  maxScale    = sqrt( max( dot( instance._world[0].xyz, instance._world[0].xyz ),
                                          max( dot( instance._world[1].xyz, instance._world[1].xyz ), dot( instance._world[2].xyz, instance._world[2].xyz ) ) ) );
    const float3 worldCenter = mul( float4( meshlet._center, 1.0f ), instance._world ).xyz;
    const float  worldRadius = meshlet._radius * maxScale;
    const bool   bVisible    = isSphereInFrustum( worldCenter, worldRadius ) && isBackfacing( instance, meshlet, worldCenter, worldRadius ) == false;

    const uint  drawAddress = SceneDrawArgs::address( SW_ROOT( g_Root )._argsElement + 1u + threadIndex, 0u );
    const uint4 drawHead    = uint4( meshlet._indexCount, bVisible ? 1u : 0u, batchHead.z + ( meshlet._firstIndex - SW_ROOT( g_Root )._sectionFirstIndex ), batchHead.w );
    g_IndirectArgs.Store4( drawAddress, drawHead );
    g_IndirectArgs.Store( drawAddress + 16u, startInstance + cell );

    if ( bVisible == false && g_MeshletCull._control.x != 0u )
        g_IndirectArgs.InterlockedAdd( SceneDrawArgs::address( g_MeshletCull._control.y, kSceneDrawArgsStartIndexOffset ), 1u );
}

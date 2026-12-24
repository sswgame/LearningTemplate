#include "batch_data.hlsli"
#include "common.hlsli"
#include "gpu/gpu_message.hlsli"

/**
 * gpu_cull.hlsl — GPU 컬링 + **드로우 커맨드 생성** (언리얼 FInstanceCullingContext 와 같은 자리).
 *
 * 스레드 하나가 인스턴스 하나를 맡는다. 절두체를 통과하면 자기 배치의 **성긴 칸**(머리 배치 안 번호 자리)에 항목을 적고 그 칸이 든 64 칸 블록의 개수를 하나 올린다.
 * 같은 파일의 커널 둘이 이어서 차례를 지키며 압축한다(언리얼 FInstanceCullingContext 의 차례 보존 압축):
 *   1) 블록 시작(`SW_CULL_BLOCK_OFFSETS`) — 배치마다 블록 개수를 차례로 더해 블록마다 그리는 칸의 시작 자리를 쓰고, 합을 그 배치의 `instanceCount` 로 쓴다.
 *   2) 흩뿌리기(`SW_CULL_COMPACT_INSTANCES`) — 블록마다 칸의 접두 합으로 성긴 칸의 항목을 그리는 칸에 옮긴다.
 * 그래서 그리는 칸의 차례는 그리는 차례(차례 목록 번호)와 같다. 자리를 원자 연산으로 받으면 웨이브 완료 순서가 그리는 순서가 되어, 깊이가 비트까지 같은 화소
 * (LessEqual · 프리패스 뒤 Equal — 맞닿은 같은 메시 인스턴스)가 실행마다 갈렸다. 웨이브 연산을 쓰지 않아 모든 백엔드가 같은 커널을 쓴다.
 * 정점 셰이더는 입력 어셈블러가 주는 인스턴스 슬롯(`SW_INSTANCESLOT` — 간접 인자의 startInstanceLocation + 서수)으로 `g_SwVisibleInstanceIDs[slot]` 을 읽어
 * 자기 인스턴스를 찾는다(`InstanceData::resolveID`).
 * 추가 비용은 성긴 칸 비우기 · 읽기 한 번씩과 보이는 항목 쓰기 한 번(그리는 칸으로 옮기기), 블록 칸(칸 수의 1/64), 디스패치 둘이다.
 *
 * 주의: 보이는 **개수만** 세어 `instanceCount` 에 넣으면 드로우는 늘 배치 앞쪽 N 개를 그린다 — 앞이 안 보이고 뒤가
 * 보이는 상황에서 **보이는 쪽이 사라지고 안 보이는 쪽이 그려진다**. 개수만으로는 무엇을 그릴지 고를 수 없어 압축 목록을 만든다.
 *
 * 성긴 칸은 비어 있고 블록 개수는 0 이어야 한다 — 같은 파일의 되돌리기 커널(`SW_CULL_RESET_ARGS`, C++ RenderPassKind::IndirectArgsReset)이 컬링 바로 앞에서
 * 비운다(배치마다 개수 0 도 쓴다). CPU 는 배치 표가 바뀔 때만 인자 전체를 올린다.
 *
 * 가시 목록의 슬롯 구간(C++ GPUCullLayout::computeVisiblePerSlot — 가시 칸 수 V, 블록 칸 수 W = V / 64 + 배치 수):
 *   [0, V) 그리는 칸(정점 셰이더가 읽는다), [V, 2V) 성긴 칸(빈 칸은 kInvalidIndex), [2V, 2V + W) 블록 개수, [2V + W, 2V + 2W) 블록 시작 자리.
 *   배치 b 의 블록 k 는 블록 칸 (b 의 가시 구간 시작 / 64) + b + k 다. 배치를 64 칸에 맞춰 늘이지 않고도 겹치지 않는다(C++ GPUCullLayout::computeBlockStart · 단위 테스트).
 *
 * 바인딩 계약(binding_slots.hlsli): CB b0, 인스턴스 읽기 t0, 배치 구간 읽기 t1, HZB 피라미드 읽기 t2, 차례 → 칸 읽기 t3, 간접 인자 쓰기 u0,
 * 가시 ID 쓰기 u1, LOD 전환 상태 u2, 가려진 차례 표시 u3(2 단계 가림).
 *
 * 인스턴스 버퍼는 **칸 순**이다(원소 번호 = GPUScene 칸, 구멍은 배치 번호가 무효 — C++ GPUSceneSlotBuffer). 스레드 하나가 **그리는 차례** 하나를 맡아
 * t3(g_InstanceOrder)에서 그 차례의 칸을 읽는다. 가시 목록에는 칸을 적는다 — 정점 셰이더는 그 칸으로 인스턴스를 읽는다. 투명 정렬 배치(sortMode 1 · 2)만
 * 차례를 적고 instance_sort.hlsl 이 정렬한 뒤 칸으로 바꾼다(정렬 기준이 차례다).
 *
 * 가림 판정(행의 _hzbControl.w = 판정 발자국 > 0, C++ HZBOcclusion::fillCullParams): 절두체를 통과한 인스턴스의 경계 상자를 HZB 의 깊이를 그린 뷰-투영(_hzbViewProj)으로
 * 옮겨 화면 사각형과 가장 가까운 깊이를 구하고, 사각형이 한 축 발자국 텍셀 안에 드는 가장 고운 밉(hzb.hlsli HZB::selectMip)에서 덮는 텍셀의 최대 깊이보다 멀면
 * 그리지 않는다 — 큰 물체는 굵은 밉에서 판정한다(언리얼 HZB 가림과 같다). 모서리 하나라도 카메라 뒤 · 가까운 평면 앞이면, 사각형이 화면 밖이면 판정하지 않는다(보인다).
 * 상자 → 사각형 · 밉 고르기는 C++ HZBScreenRect::projectBox · HZBLayout::selectMip 과 같은 식이다(단위 테스트 HZBPyramidTest).
 *
 * 2 단계 가림(행의 _cullPhase.x, C++ FramePassRecorder::recordLateOcclusion — Adria · VQEngine · Niagara 의 two-phase occlusion):
 *   1 앞 단계 — 프레임 그래프에서 지난 프레임 HZB 로 판정하고, 가려져 빠진 불투명(sortMode 0) 차례를 u3 의 목록에 모은다. 머리(binding_slots.hlsli SW_OCCLUDED_ORDERS_*)는
 *     목록 길이와 뒤 단계 그룹 수다(되돌리기 커널이 앞 단계 행이면 비운다).
 *   2 뒤 단계 — 깊이 프리패스 뒤 그 깊이로 다시 지은 HZB 로 목록의 차례만 다시 판정해 이제 보이는 것을 앞 단계가 남긴 성긴 칸 · 블록 개수에 더한다(되돌리지 않는다).
 *     압축 커널 둘이 합집합을 다시 차례대로 모아 같은 간접 인자가 둘을 함께 그린다. 목록 길이만큼만 돌도록 머리의 그룹 수로 간접 디스패치한다
 *     (언리얼 FInstanceCullingContext 의 occluded instance 목록 자리).
 *   투명 정렬 배치(sortMode 1 · 2)는 앞 단계 판정만 본다. 뒤 단계 압축도 그 배치를 건너뛴다 — 정렬(instance_sort.hlsl)이 차례를 칸으로 바꿔 둔 목록이다.
 *   0 은 한 단계(2 단계를 끈 설정 · 그림자 · 추가 뷰)다.
 */

// 인스턴스 원소(InstanceData)는 그래픽스와 같은 정의 하나를 쓴다(베낀 구조체는 계약 검사가 보지 않는다).
#include "instance/instance_data.hlsli"

// 간접 인자 원소(SceneDrawArgs)의 바이트 배치도 같은 정의 하나다 — C++ RHIDrawIndexedIndirectCommand 와 같다. 버퍼는 원시 버퍼다(그 파일 머리말).
#include "scene/scene_draw_args.hlsli"

// HZB 피라미드 배치 식(밉 크기 · 시작 원소 · 밉 고르기)은 짓는 쪽과 같은 정의 하나다.
#include "hzb.hlsli"

/**
 * 배치의 인스턴스 구간. 컬링은 이 버퍼로 배치마다의 시작점을 안다. GPU 장면은 간접 인자의 startInstanceLocation 에 배치 시작을 적고
 * 인스턴스 슬롯 스트림이 그 값으로 칸을 찾는다(장치 기능 `RHIDeviceFeature::IndirectFirstInstance` 가 필수인 까닭, GPUScene.cpp).
 * 언리얼이 드로우 커맨드마다 인스턴스 구간을 들고 있는 것과 같다.
 */
// 배치 표 원소는 binding.hlsli 와 같은 BatchData(batch_data.hlsli) 다.

// 디스패치 상수와 뷰 표의 행(GPUCullView)은 C++ 가 함께 컴파일하는 선언 하나다. 디스패치 한 번이 여러 컬링 슬롯을 거른다(스레드 그룹의 y 가 행,
// 언리얼 FInstanceCullingManager 가 뷰들을 한 번에 거르는 자리). 슬롯의 산출물은 모든 슬롯이 나눠 쓰는 버퍼의 구간이고(C++ GPUCullLayout) _segment 가 그 시작이다.
#include "scene/scene_compute_params.hlsli"

SW_DECLARE_CBUFFER( CullParams, SW_SLOT_COMPUTE_CB )
{
    GPUCullParams g_Cull;
};

// 행 번호(viewIndex)는 커널이 그룹의 y 로 정해 도우미마다 인자로 넘기고, 도우미는 그 번호로 상수 버퍼에서 필요한 칸만 읽는다.
// 행 구조체를 변수에 통째로 복사하지 않는다. 정적 전역에 복사했을 때 DX12 의 되돌리기 커널이 둘째 행부터 첫 행의 구간을 읽어
// 그 행의 개수가 0 으로 돌아가지 않았다(gpu_messages 의 가시 목록 넘침, vk · dx11 · gl 은 맞게 돌았다).

/** @brief 행 번호가 표 안이면 true 입니다. 그룹 수를 행 수보다 크게 낸 디스패치의 남는 그룹은 false 다. */
bool isViewInRange( uint viewIndex )
{
    return viewIndex < g_Cull._viewCount.x && viewIndex < SW_MAX_CULL_VIEWS;
}

/** @brief 행 @p viewIndex 슬롯 구간의 간접 인자 원소 @p element 의 바이트 주소입니다. */
uint slotArgsAddress( uint viewIndex, uint element, uint offset )
{
    return SceneDrawArgs::address( g_Cull._views[viewIndex]._segment.x + element, offset );
}

SW_DECLARE_STRUCTURED_BUFFER( InstanceData, g_Instances, 0 );
SW_DECLARE_STRUCTURED_BUFFER( BatchData, g_BatchInfo, 1 );
SW_DECLARE_STRUCTURED_BUFFER( float2, g_HZB, 2 );         // HZB 피라미드(x 최소 · y 최대 깊이 — 판정은 최대만 읽는다)
SW_DECLARE_STRUCTURED_BUFFER( uint, g_InstanceOrder, 3 ); // 그리는 차례 → GPUScene 칸(C++ GPUSceneSnapshot::_pListInstanceSlot)
SW_DECLARE_RW_BYTE_ADDRESS_BUFFER( g_IndirectArgs, 0 );   // SceneDrawArgs 원소의 원시 버퍼(scene_draw_args.hlsli)
SW_DECLARE_RW_STRUCTURED_BUFFER( uint, g_VisibleInstanceIDs, 1 );
SW_DECLARE_RW_STRUCTURED_BUFFER( uint, g_LODState, 2 );
SW_DECLARE_RW_STRUCTURED_BUFFER( uint, g_OccludedOrders, 3 ); // 앞 단계가 가려 빠뜨린 차례 목록(머리 + 차례, 2 단계 가림의 앞 · 뒤 단계만 읽고 쓴다)

/// 커널들의 그룹 크기다. 앞 단계가 목록에 64 개를 더할 때마다 뒤 단계 그룹 수를 하나 올린다. 흩뿌리기 커널은 그룹 하나가 블록 하나라 블록 칸 수(1 << SW_CULL_COMPACT_BLOCK_SHIFT)와 같아야 한다.
#define SW_CULL_THREAD_COUNT 64

/// 컬링 단계(행의 _cullPhase.x) — 머리말 참고. 한 단계(0)는 목록 버퍼를 건드리지 않는다.
static const uint kCullPhaseEarly    = SW_CULL_PHASE_EARLY;
static const uint kCullPhaseLate     = SW_CULL_PHASE_LATE;
static const uint kOccludedCountWord = SW_OCCLUDED_ORDERS_COUNT_WORD;
static const uint kOccludedListBase  = SW_OCCLUDED_ORDERS_HEADER_UINTS;
/// 차례 보존 압축의 블록 칸 수(머리말의 슬롯 구간).
static const uint kCompactBlockShift = SW_CULL_COMPACT_BLOCK_SHIFT;
static const uint kCompactBlockCells = 1u << SW_CULL_COMPACT_BLOCK_SHIFT;
/// 이보다 작은 클립 w 는 카메라 뒤로 본다(화면 크기를 눈까지의 거리로 잰다 — 눈이 경계 구 안이면 1 이다).
static const float kMinOcclusionClipW = SW_OCCLUSION_MIN_CLIP_W;
/// 이보다 작은 클립 w 는 카메라 뒤 · 눈 가까이로 본다(눈까지의 거리로 잰다. CPU `LODView::computeAllowedError` 의 `kEpsilon` 자리).
static const float kMinLODClipW = 1.0e-5f;
/// 크로스페이드 코드(가시 항목의 위쪽 5비트, instance_data.hlsli) = (직전 단계면 kLODFadeOutgoing) | 진행 L(1 ~ 15).
static const uint kLODFadeOutgoing = 16u;
/// LOD 전환 상태의 위쪽 8비트에 적어 두는 칸 차례(InstanceData::_slotSerial 의 아래 8비트)의 자리 — 다르면 칸을 다른 물체가 받은 것이라 전환을 처음부터 한다.
static const uint kLODStateSerialShift = 24u;
static const uint kLODStateSerialMask  = 0xFFu;

/** @brief 블록 칸 수 W 입니다(머리말의 슬롯 구간). */
uint computeBlockWords()
{
    return ( g_Cull._visibleSlotCount >> kCompactBlockShift ) + g_Cull._batchCount;
}

/** @brief 행 @p viewIndex 의 성긴 칸 @p cell(가시 구간 번호)의 원소 번호입니다. @p cell 이 V 이상이면 바로 뒤의 블록 개수 칸이다(되돌리기 커널이 둘을 한 번에 비운다). */
uint sparseIndex( uint viewIndex, uint cell )
{
    return g_Cull._views[viewIndex]._segment.y + g_Cull._visibleSlotCount + cell;
}

/** @brief 행 @p viewIndex 의 블록 칸 @p block 의 개수 원소 번호입니다. */
uint blockCountIndex( uint viewIndex, uint block )
{
    return g_Cull._views[viewIndex]._segment.y + 2u * g_Cull._visibleSlotCount + block;
}

/** @brief 행 @p viewIndex 의 블록 칸 @p block 의 시작 자리 원소 번호입니다. */
uint blockOffsetIndex( uint viewIndex, uint block )
{
    return blockCountIndex( viewIndex, block ) + computeBlockWords();
}

/** @brief 배치 @p batchIndex 의 첫 블록 칸입니다(C++ GPUCullLayout::computeBlockStart 와 같은 식). 배치 번호에 따라 늘어난다. */
uint computeBlockStart( uint batchIndex )
{
    return ( g_BatchInfo[batchIndex]._visibleBase >> kCompactBlockShift ) + batchIndex;
}

/** @brief 배치 @p batchIndex 의 가시 구간 칸 수입니다. 가시 구간은 빈틈없이 이어지고 마지막 배치가 V 에서 끝난다(C++ GPUSceneSnapshot::appendBatch). */
uint computeBatchCapacity( uint batchIndex )
{
    const uint end = ( batchIndex + 1u < g_Cull._batchCount ) ? g_BatchInfo[batchIndex + 1u]._visibleBase : g_Cull._visibleSlotCount;
    return end - g_BatchInfo[batchIndex]._visibleBase;
}

/** @brief 배치 @p batchIndex 의 블록 수입니다. */
uint computeBatchBlockCount( uint batchIndex )
{
    return ( computeBatchCapacity( batchIndex ) + kCompactBlockCells - 1u ) >> kCompactBlockShift;
}

/**
 * @brief 빠진 인스턴스 하나를 셉니다(행의 _cullStats.x 가 1 일 때만). 통계 원소의 `_indexCountPerInstance` 는 절두체 밖, `_instanceCount` 는 가림이다.
 * @details 절두체 밖은 앞 · 한 단계만 센다(뒤 단계는 앞 단계가 절두체를 지난 차례만 본다). 가림은 마지막 판정만 센다 — 앞 단계가 뒤 단계로 넘긴 불투명 차례는 세지 않는다.
 */
void countCulled( uint viewIndex, bool bFrustum )
{
    if ( g_Cull._views[viewIndex]._cullStats.x == 0u )
        return;
    if ( bFrustum )
        g_IndirectArgs.InterlockedAdd( slotArgsAddress( viewIndex, g_Cull._views[viewIndex]._cullStats.y, kSceneDrawArgsIndexCountOffset ), 1u );
    else
        g_IndirectArgs.InterlockedAdd( slotArgsAddress( viewIndex, g_Cull._views[viewIndex]._cullStats.y, kSceneDrawArgsInstanceCountOffset ), 1u );
}

bool isVisible( uint viewIndex, float3 center, float radius )
{
    SW_UNROLL for ( uint planeIndex = 0; planeIndex < 6; ++planeIndex )
    {
        float planeDistance = dot( g_Cull._views[viewIndex]._frustumPlanes[planeIndex].xyz, center ) + g_Cull._views[viewIndex]._frustumPlanes[planeIndex].w;
        if ( planeDistance < -radius )
            return false;
    }
    return true;
}

/** @brief 월드 상자(중심 @p center, 반 크기 @p extent)가 절두체 안에 걸치면 true 입니다(평면마다 상자의 가장 앞 꼭짓점 — 법선 절댓값 · 반 크기). */
bool isBoxVisible( uint viewIndex, float3 center, float3 extent )
{
    SW_UNROLL for ( uint planeIndex = 0; planeIndex < 6; ++planeIndex )
    {
        const float4 plane = g_Cull._views[viewIndex]._frustumPlanes[planeIndex];
        if ( dot( plane.xyz, center ) + plane.w < -dot( abs( plane.xyz ), extent ) )
            return false;
    }
    return true;
}

/// @brief 인스턴스 월드 행렬의 최대 축 스케일입니다(행 벡터 규약이라 행 i 가 축 i).
float computeMaxAxisScale( InstanceData instance )
{
    const float3 axisX = instance._world[0].xyz;
    const float3 axisY = instance._world[1].xyz;
    const float3 axisZ = instance._world[2].xyz;
    return sqrt( max( dot( axisX, axisX ), max( dot( axisY, axisY ), dot( axisZ, axisZ ) ) ) );
}

/**
 * @brief 인스턴스의 월드 상자입니다 — 배치 메시의 메시 공간 상자를 월드 행렬로 옮긴다(Arvo — 행 벡터 규약이라 행 i 가 축 i 의 월드 방향).
 *        컴포넌트 여유(스킨드 · VAT 처럼 메시보다 큰 구)는 인스턴스 구 반지름 ÷ (메시 구 반지름 × 최대 축 스케일)을 1 이상으로 곱한다. 배치에 상자가 없으면 false 다(구로만 판정).
 */
bool computeWorldBox( InstanceData instance, BatchData batch, out float3 outCenter, out float3 outExtent )
{
    const float3 axisX    = instance._world[0].xyz;
    const float3 axisY    = instance._world[1].xyz;
    const float3 axisZ    = instance._world[2].xyz;
    const float  maxScale = computeMaxAxisScale( instance );
    const float  meshR    = batch._localBoundsRadius * maxScale;
    const float  margin   = meshR > 0.0f ? max( 1.0f, instance._boundsRadius / meshR ) : 1.0f;
    const float3 local    = batch._localBoundsExtent;
    outCenter             = mul( float4( batch._localBoundsCenter, 1.0f ), instance._world ).xyz;
    outExtent             = ( abs( axisX ) * local.x + abs( axisY ) * local.y + abs( axisZ ) * local.z ) * margin;
    return batch._localBoundsRadius > 0.0f;
}

/**
 * @brief 행 @p viewIndex 카메라에서 @p center 까지의 깊이(클립 w)입니다. 카메라 뒤(클립 w 가 뜻이 없다)는 눈까지의 거리(@p distanceSquared 의 제곱근)로 잰다 —
 *        0 으로 치면 화면 밖에서 그림자만 드리우는 물체가 모두 가장 고운 단계로 그려진다.
 */
float computeViewDepth( uint viewIndex, float3 center, float distanceSquared )
{
    const float clipW = dot( center, g_Cull._views[viewIndex]._lodDepthRow.xyz ) + g_Cull._views[viewIndex]._lodDepthRow.w;
    return clipW > kMinLODClipW ? clipW : sqrt( distanceSquared );
}

/**
 * @brief 경계 구(@p center · @p radius, 월드)의 메시가 허용 픽셀 안에 드는 가장 큰 단계 오차(메시 공간 단위)입니다. 눈이 구 안이면 0(가장 고운 단계)이다.
 * @details CPU `LODView::computeAllowedError` ÷ 월드 최대 축 스케일(`MeshLODSubsystem::computeAllowedError`)과 같은 식이다(절두체 밖 판정만 빼고. 여기는 이미 통과한 인스턴스다).
 *          언리얼 Nanite · HLOD 의 화면 오차 판정과 같은 자리다.
 */
float computeLODAllowedError( uint viewIndex, float3 center, float radius, float maxScale )
{
    const float3 toEye           = center - g_Cull._views[viewIndex]._lodView.xyz;
    const float  distanceSquared = dot( toEye, toEye );
    if ( distanceSquared <= radius * radius )
        return 0.0f;
    return computeViewDepth( viewIndex, center, distanceSquared ) / max( g_Cull._views[viewIndex]._lodView.w * maxScale, 1.0e-20f );
}

/**
 * @brief 경계 구(@p center · @p radius, 월드)가 화면 크기 문턱보다 작으면 true 입니다(C++ FramePassRecorder::computeSizeCullFactor). 눈이 구 안이면 false 다.
 * @details 화면 반지름은 NDC 세로 반지름(반지름 × 투영 y 배율 ÷ 거리)이다 — 언리얼 r.Shadow.RadiusThreshold 의 경계 구 화면 반지름 자리.
 *          원근은 눈까지의 거리로 잰다. 클립 w 는 카메라를 돌리기만 해도 바뀌어 화면 밖 캐스터의 그림자가 켜졌다 꺼진다. 직교 투영은 클립 w(1)라 거리에 기대지 않는다.
 */
bool isTooSmallOnScreen( uint viewIndex, float3 center, float radius )
{
    const float factor = g_Cull._views[viewIndex]._sizeCull.x;
    if ( factor <= 0.0f )
        return false;
    const float3 toEye           = center - g_Cull._views[viewIndex]._lodView.xyz;
    const float  distanceSquared = dot( toEye, toEye );
    const float4 depthRow        = g_Cull._views[viewIndex]._lodDepthRow;
    const float  depth           = dot( depthRow.xyz, depthRow.xyz ) > 0.0f ? sqrt( distanceSquared ) : depthRow.w; // 직교 투영은 xyz 가 0 이다
    return distanceSquared > radius * radius && radius < factor * depth;
}

/**
 * @brief LOD 그룹(머리 배치 @p headBatch)에서 허용 오차 @p allowedError 안의 가장 거친 단계(0 이 가장 고운 쪽)를 고릅니다. C++ `Mesh::selectLOD` 와 같은 규칙이다.
 *        단계 k 배치 행(머리 + k)이 그 단계의 오차를 들고, 오차는 단계가 낮아질수록 작아지지 않는다.
 */
uint selectLODLevel( uint headBatch, uint levelCount, float allowedError )
{
    uint level = 0u;
    for ( uint nextLevel = 1u; nextLevel < levelCount; ++nextLevel )
    {
        if ( g_BatchInfo[headBatch + nextLevel]._lodError > allowedError )
            break;
        level = nextLevel;
    }
    return level;
}

/** @brief 월드 상자(중심 @p center, 반 크기 @p extent — 구면 반지름을 세 축에 넣는다)가 HZB 깊이 뒤에 숨었으면 true 입니다. 머리말의 가림 판정 참고. */
bool isOccluded( uint viewIndex, float3 center, float3 extent )
{
    const uint footprint = g_Cull._views[viewIndex]._hzbControl.w;
    if ( footprint == 0u )
        return false;
    float2 minUv    = float2( 1.0f, 1.0f );
    float2 maxUv    = float2( 0.0f, 0.0f );
    float  minDepth = 1.0f;
    SW_UNROLL for ( uint corner = 0u; corner < 8u; ++corner )
    {
        const float3 offset = float3( ( corner & 1u ) != 0u ? extent.x : -extent.x, ( corner & 2u ) != 0u ? extent.y : -extent.y, ( corner & 4u ) != 0u ? extent.z : -extent.z );
        const float4 clip   = mul( float4( center + offset, 1.0f ), g_Cull._views[viewIndex]._hzbViewProj );
        if ( clip.w <= kMinOcclusionClipW )
            return false;
        const float3 ndc = clip.xyz / clip.w;
        const float2 uv  = ndc.xy * float2( 0.5f, -0.5f ) + 0.5f;
        minUv            = min( minUv, uv );
        maxUv            = max( maxUv, uv );
        minDepth         = min( minDepth, ndc.z );
    }
    // 가까운 평면을 걸치거나 HZB 화면 밖이면 그 깊이가 자리를 모른다.
    const bool bOutsideHZB = minDepth <= 0.0f || maxUv.x <= 0.0f || maxUv.y <= 0.0f || minUv.x >= 1.0f || minUv.y >= 1.0f;
    if ( bOutsideHZB )
        return false;
    // 사각형이 한 축 발자국 텍셀 안에 드는 가장 고운 밉에서 덮는 텍셀의 최대 깊이를 모은다(발자국 상한이 넷이라 최대 4 x 4 번 읽는다).
    const uint2 depthSize  = g_Cull._views[viewIndex]._hzbControl.xy;
    const uint  mipCount   = g_Cull._views[viewIndex]._hzbControl.z;
    const uint2 firstPixel = HZB::toPixel( minUv, depthSize );
    const uint2 lastPixel  = HZB::toPixel( maxUv, depthSize );
    const uint  mip        = HZB::selectMip( firstPixel, lastPixel, footprint, mipCount );
    if ( mip >= mipCount )
        return false;
    const uint  shift      = mip + 1u;
    const uint2 size       = HZB::computeMipSize( depthSize, mip );
    const uint  offset     = HZB::computeMipOffset( depthSize, mip );
    const uint2 firstTexel = min( firstPixel >> shift, size - uint2( 1u, 1u ) );
    const uint2 lastTexel  = min( lastPixel >> shift, size - uint2( 1u, 1u ) );
    float       maxDepth   = 0.0f;
    for ( uint texelY = firstTexel.y; texelY <= lastTexel.y; ++texelY )
    {
        for ( uint texelX = firstTexel.x; texelX <= lastTexel.x; ++texelX )
        {
            maxDepth = max( maxDepth, g_HZB[offset + texelY * size.x + texelX].y );
        }
    }
    return minDepth > maxDepth + g_Cull._views[viewIndex]._hzbParams.x;
}

// 컬링 커널만 쓰는 도우미다. 간접 인자 되돌리기 · 압축 커널은 메시지 대상 패스가 아니라 메시지 문맥이 없다(gpu_message.hlsli).
#if defined( SW_GPU_MESSAGE_TARGET )
/**
 * @brief 배치 @p batchIndex 의 성긴 칸 @p cellInBatch(머리 배치 안 번호)에 @p entry(인스턴스 번호 + 크로스페이드 코드)를 적고 그 칸의 블록 개수를 하나 올립니다.
 * @details 그리는 자리는 압축 커널 둘이 칸 차례대로 정한다(머리말). 블록 개수의 원자 연산은 보이는 항목마다 한 번이고 같은 주소를 두고 다투는 스레드는 64 이하다.
 */
void appendVisible( GPUMessageContext message, uint viewIndex, uint batchIndex, uint cellInBatch, uint entry )
{
    // 배치 번호가 표 밖이면 아래 g_BatchInfo 가 범위 밖을 읽는다 — 여기서 알린다(막지는 않는다, 백엔드가 범위 밖을 다르게 다룬다).
    SW_GPU_ASSERT( message, batchIndex < g_Cull._batchCount, SW_GPU_ASSERT_ID_CULL_BATCH_RANGE, batchIndex );
    const uint cell = g_BatchInfo[batchIndex]._visibleBase + cellInBatch; // 가시 구간 번호
    // 머리 배치 안 번호는 배치의 가시 구간 안이어야 한다 — 넘으면 항목을 버린 것이다(그 인스턴스가 이번 프레임에 안 그려진다). 다른 배치의 칸을 덮지 않게 막는다.
    const bool bInRange = cellInBatch < computeBatchCapacity( batchIndex );
    SW_GPU_ASSERT( message, bInRange, SW_GPU_ASSERT_ID_CULL_VISIBLE_RANGE, cell );
    if ( bInRange == false )
        return;
    g_VisibleInstanceIDs[sparseIndex( viewIndex, cell )] = entry;
    InterlockedAdd( g_VisibleInstanceIDs[blockCountIndex( viewIndex, computeBlockStart( batchIndex ) + ( cellInBatch >> kCompactBlockShift ) )], 1u );
}
#endif // SW_GPU_MESSAGE_TARGET

/**
 * @brief 앞 단계에서 가려진 차례 @p orderIndex 를 뒤 단계 목록 끝에 더합니다. 목록 길이가 그룹 크기의 배수를 넘는 자리마다 뒤 단계 그룹 수를 하나 올린다.
 * @details 차례 하나는 앞 단계에서 한 번만 오므로 목록은 차례 수(g_Cull._instanceCount)를 넘지 않는다. C++ 가 머리 + 차례 수만큼 잡는다.
 *          목록의 차례는 실행마다 다르지만 그림에 닿지 않는다. 뒤 단계도 성긴 칸(차례 자리)에 적고 압축이 칸 차례로 다시 모은다 — 그래서 웨이브당 원자 연산 한 번을 그대로 쓴다.
 */
void appendOccluded( uint orderIndex )
{
    uint listIndex = 0u;
#if defined( SW_NO_WAVE_OPS )
    InterlockedAdd( g_OccludedOrders[kOccludedCountWord], 1u, listIndex );
#else
    // 웨이브당 원자 연산 한 번이다. 주소가 하나라 스레드마다 하면 경합이 가려진 차례 수만큼 쌓인다.
    // 웨이브 인트린식이 없는 형식(DX11 SM5.0 · WebGPU)과 웨이브 능력을 알리지 않는 장치는 SW_NO_WAVE_OPS 변형이다(RenderPassKindInfo::appendWaveOperationDefine).
    const uint laneCount = WaveActiveCountBits( true );
    const uint laneRank  = WavePrefixCountBits( true );
    uint       waveBase  = 0u;
    if ( WaveIsFirstLane() )
        InterlockedAdd( g_OccludedOrders[kOccludedCountWord], laneCount, waveBase );
    listIndex = WaveReadLaneFirst( waveBase ) + laneRank;
#endif
    if ( listIndex >= g_Cull._instanceCount )
        return;
    if ( ( listIndex % SW_CULL_THREAD_COUNT ) == 0u )
        InterlockedAdd( g_OccludedOrders[0], 1u );
    g_OccludedOrders[kOccludedListBase + listIndex] = orderIndex;
}

/**
 * @brief LOD 그룹 인스턴스의 단계 전환 상태를 한 프레임 진행하고 이번 프레임에 그릴 것을 정합니다.
 * @details 상태(`g_LODState[슬롯 구간 + 칸]`)는 슬롯마다 하나이고 칸에 묶인다(칸이 고정이라 배치를 다시 만들어도 이어진다 — C++ 은 구간을 새로 만든 프레임 · 뷰 컷에만 `_lodControl.y` 로 비운다).
 *          비트: 0..7 지금 단계, 8..15 직전 단계, 16..23 전환 진행(0..255, 255 = 끝), 24..31 칸 차례(`@p slotSerial` 의 아래 8비트).
 *          칸 차례가 다르면 그 칸을 다른 물체가 받은 것이다(지우고 다시 등록) — 지난 물체의 단계 · 크로스페이드를 이어받지 않고 처음 보는 인스턴스처럼 바로 그 단계다.
 *
 *          전환은 상보 디더 크로스페이드다 — 새 단계는 진행 비율만큼의 픽셀(문턱 <= L / 16), 직전 단계는 나머지 픽셀(문턱 >= L / 16)을 그려 둘이 겹치지도 비지도 않는다
 *          (binding.hlsli `Appearance::clipDither` 가 음수 등장 비율을 상보 패턴으로 읽는다). 진행 도중 단계가 또 바뀌면 지금의 새 단계가 직전 단계가 되어 새로 시작한다.
 *          고운 쪽으로 돌아가는 것은 CPU 선택과 같이 허용 오차가 여유(`_lodControl.w`)만큼 더 줄어야 한다. 등장 디더 중인 인스턴스(`_appearance < 1`)는 같은 디더를 쓰므로 전환을 건너뛰고 바로 바꾼다.
 *
 * @param outLevel      그릴 새(현재) 단계
 * @param outPrevious   직전 단계(전환 중일 때만 쓴다)
 * @param outFadeLevel  0 ~ 16. 16 = 전환 없음(새 단계만, 코드 없음), 0 = 직전 단계만, 1 ~ 15 = 둘 다(새 단계는 L, 직전 단계는 상보)
 */
void advanceLODFade( uint viewIndex, uint instanceId, uint slotSerial, uint headBatch, uint levelCount, float allowedError, float appearance, out uint outLevel, out uint outPrevious, out uint outFadeLevel )
{
    const bool bStateful   = g_Cull._views[viewIndex]._lodControl.z != 0u;
    const uint stateIndex  = g_Cull._views[viewIndex]._segment.z + instanceId;
    const uint state       = bStateful ? g_LODState[stateIndex] : 0u;
    const uint serialBits  = slotSerial & kLODStateSerialMask;
    const bool bSameSerial = ( ( state >> kLODStateSerialShift ) & kLODStateSerialMask ) == serialBits;
    uint       current     = state & 0xFFu;
    uint       previous    = ( state >> 8u ) & 0xFFu;
    uint       progress    = ( state >> 16u ) & 0xFFu;
    uint       target      = selectLODLevel( headBatch, levelCount, allowedError );
    const bool bReset      = g_Cull._views[viewIndex]._lodControl.y != 0u || bStateful == false || bSameSerial == false || current >= levelCount || previous >= levelCount;
    if ( bReset == false && target < current )
        target = min( selectLODLevel( headBatch, levelCount, allowedError * ( 1.0f + asfloat( g_Cull._views[viewIndex]._lodControl.w ) ) ), current );

    const bool bFadeOn = bStateful && appearance >= 1.0f;
    if ( bReset || bFadeOn == false )
    {
        // 처음 보는 인스턴스 · 비운 뒤 · 전환을 쓰지 않는 인스턴스는 바로 그 단계다.
        current  = target;
        previous = target;
        progress = 255u;
    }
    else if ( target != current )
    {
        previous = current;
        current  = target;
        progress = 0u;
    }
    else if ( progress < 255u )
    {
        progress = min( 255u, progress + g_Cull._views[viewIndex]._lodControl.z );
    }
    if ( bStateful )
        g_LODState[stateIndex] = current | ( previous << 8u ) | ( progress << 16u ) | ( serialBits << kLODStateSerialShift );

    outLevel     = current;
    outPrevious  = previous;
    outFadeLevel = ( progress == 255u ) ? 16u : ( progress >> 4u );
}

#if defined( SW_CULL_RESET_ARGS )
// 되돌리기 커널 — 행마다 V + W 스레드(그룹의 y 가 행, C++ GPUCullLayout::computeResetThreadCount — W 가 배치 수를 품는다). 칸 번호 스레드는 성긴 칸을 비우고(kInvalidIndex)
// 블록 개수를 0 으로, 배치 번호 스레드는 개수를 0 으로 쓴다. 컬링이 이 위에서 성긴 칸에 적고 블록 개수를 센다. 블록 시작 칸은 블록 시작 커널이 모두 새로 쓴다.
// 뒤 단계 행(C++ recordLateOcclusion 이 스레드 하나로 돌린다)은 아무것도 비우지 않고(앞 단계가 남긴 칸 위에 더한다), 앞 단계 목록 머리의 그룹 수를 u0 에 건 간접 디스패치 인자로 옮긴다.
SW_NUMTHREADS( SW_CULL_THREAD_COUNT, 1, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID, uint3 groupID : SV_GroupID )
{
    const uint threadIndex = dispatchThreadID.x;
    const uint viewIndex   = groupID.y;
    if ( isViewInRange( viewIndex ) == false )
        return;
    if ( g_Cull._views[viewIndex]._cullPhase.x == kCullPhaseLate )
    {
        if ( threadIndex == 0u )
            g_IndirectArgs.Store3( 0u, uint3( g_OccludedOrders[0], g_OccludedOrders[1], g_OccludedOrders[2] ) );
        return;
    }
    if ( threadIndex < g_Cull._visibleSlotCount + computeBlockWords() )
        g_VisibleInstanceIDs[sparseIndex( viewIndex, threadIndex )] = ( threadIndex < g_Cull._visibleSlotCount ) ? kInvalidIndex : 0u;
    const uint batchIndex = threadIndex;
    if ( batchIndex >= g_Cull._batchCount )
        return;
    g_IndirectArgs.Store( slotArgsAddress( viewIndex, batchIndex, kSceneDrawArgsInstanceCountOffset ), 0u );
    // 앞 단계 행이면 가려진 차례 목록을 비운다(그룹 수 0 · 1 · 1, 길이 0). 목록 버퍼는 하나라 앞 단계 행은 묶음에 하나뿐이다.
    if ( batchIndex == 0u && g_Cull._views[viewIndex]._cullPhase.x == kCullPhaseEarly )
    {
        g_OccludedOrders[0]                  = 0u;
        g_OccludedOrders[1]                  = 1u;
        g_OccludedOrders[2]                  = 1u;
        g_OccludedOrders[kOccludedCountWord] = 0u;
    }
    if ( batchIndex == 0u && g_Cull._views[viewIndex]._cullStats.x != 0u )
    {
        g_IndirectArgs.Store( slotArgsAddress( viewIndex, g_Cull._views[viewIndex]._cullStats.y, kSceneDrawArgsIndexCountOffset ), 0u );
        g_IndirectArgs.Store( slotArgsAddress( viewIndex, g_Cull._views[viewIndex]._cullStats.y, kSceneDrawArgsInstanceCountOffset ), 0u );
        g_IndirectArgs.Store( slotArgsAddress( viewIndex, g_Cull._views[viewIndex]._cullStats.y, kSceneDrawArgsStartIndexOffset ), 0u ); // 빠진 메시렛(meshlet_cull.hlsl)
    }
}
#elif defined( SW_CULL_BLOCK_OFFSETS )
/**
 * 블록 시작 커널 — 배치 × 행마다 그룹 하나(그룹의 x 가 배치, y 가 행). 배치의 블록 개수를 차례로 더해 블록마다 그리는 칸의 시작 자리를 쓰고 합을 instanceCount 로 쓴다.
 * 스레드마다 이어진 블록 몇 개를 맡고 그 합을 그룹 공유로 모은다. 배리어는 데이터에 걸린 반복 밖에 둔다(FXC X4026 — instance_sort.hlsl 과 같은 까닭).
 * 블록 개수는 고치지 않는다 — 2 단계 가림의 뒤 단계가 그 위에 더하고 이 커널이 다시 돈다. 뒤 단계 행은 투명 정렬 배치를 건너뛴다(머리말).
 */
groupshared uint s_arrChunkCount[SW_CULL_THREAD_COUNT];

SW_NUMTHREADS( SW_CULL_THREAD_COUNT, 1, 1 )
void CSMain( uint3 groupID : SV_GroupID, uint3 groupThreadID : SV_GroupThreadID )
{
    const uint batchIndex = groupID.x;
    const uint viewIndex  = groupID.y;
    if ( batchIndex >= g_Cull._batchCount || isViewInRange( viewIndex ) == false )
        return;
    if ( g_Cull._views[viewIndex]._cullPhase.x == kCullPhaseLate && g_BatchInfo[batchIndex]._sortMode != 0u )
        return;
    const uint blockStart = computeBlockStart( batchIndex );
    const uint blockCount = computeBatchBlockCount( batchIndex );
    const uint chunkSize  = ( blockCount + SW_CULL_THREAD_COUNT - 1u ) / SW_CULL_THREAD_COUNT;
    const uint firstBlock = min( groupThreadID.x * chunkSize, blockCount );
    const uint endBlock   = min( firstBlock + chunkSize, blockCount );
    uint       chunkCount = 0u;
    SW_LOOP for ( uint countBlock = firstBlock; countBlock < endBlock; ++countBlock )
    {
        chunkCount += g_VisibleInstanceIDs[blockCountIndex( viewIndex, blockStart + countBlock )];
    }
    s_arrChunkCount[groupThreadID.x] = chunkCount;
    GroupMemoryBarrierWithGroupSync();

    uint offset = 0u;
    for ( uint lane = 0u; lane < groupThreadID.x; ++lane )
    {
        offset += s_arrChunkCount[lane];
    }
    if ( groupThreadID.x == SW_CULL_THREAD_COUNT - 1u )
        g_IndirectArgs.Store( slotArgsAddress( viewIndex, batchIndex, kSceneDrawArgsInstanceCountOffset ), offset + chunkCount );
    SW_LOOP for ( uint writeBlock = firstBlock; writeBlock < endBlock; ++writeBlock )
    {
        const uint block                                           = blockStart + writeBlock;
        g_VisibleInstanceIDs[blockOffsetIndex( viewIndex, block )] = offset;
        offset += g_VisibleInstanceIDs[blockCountIndex( viewIndex, block )];
    }
}
#elif defined( SW_CULL_COMPACT_INSTANCES )
/**
 * 흩뿌리기 커널 — 블록 칸 × 행마다 그룹 하나(그룹의 x 가 블록 칸, y 가 행)이고 스레드 하나가 성긴 칸 하나다. 블록 안에서 자기 앞의 보이는 칸 수를 그룹 공유 접두 합으로 세어
 * 블록 시작 자리에 더한 그리는 칸으로 항목을 옮긴다. 블록 칸에는 빈자리가 있다(배치마다 배치 번호만큼 밀린다) — 그 그룹은 일이 없다.
 */
groupshared uint s_arrRank[SW_CULL_THREAD_COUNT];

/** @brief 블록 칸 @p block 이 든 배치입니다 — 첫 블록 칸(computeBlockStart)이 @p block 이하인 가장 뒤 배치를 이분 탐색한다. 배치가 하나 이상이어야 한다. */
uint findBlockBatch( uint block )
{
    uint low  = 0u; // computeBlockStart( 0 ) = 0 <= block
    uint high = g_Cull._batchCount;
    SW_LOOP while ( high - low > 1u )
    {
        const uint middle = ( low + high ) >> 1u;
        if ( computeBlockStart( middle ) <= block )
            low = middle;
        else
            high = middle;
    }
    return low;
}

SW_NUMTHREADS( SW_CULL_THREAD_COUNT, 1, 1 )
void CSMain( uint3 groupID : SV_GroupID, uint3 groupThreadID : SV_GroupThreadID )
{
    const uint viewIndex = groupID.y;
    if ( g_Cull._batchCount == 0u || isViewInRange( viewIndex ) == false )
        return;
    const uint block        = groupID.x;
    const uint batchIndex   = findBlockBatch( block );
    const uint blockInBatch = block - computeBlockStart( batchIndex );
    const bool bLateSorted  = g_Cull._views[viewIndex]._cullPhase.x == kCullPhaseLate && g_BatchInfo[batchIndex]._sortMode != 0u;
    if ( blockInBatch >= computeBatchBlockCount( batchIndex ) || bLateSorted )
        return;
    const uint visibleBase     = g_BatchInfo[batchIndex]._visibleBase;
    const uint cellInBatch     = ( blockInBatch << kCompactBlockShift ) + groupThreadID.x;
    const uint entry           = ( cellInBatch < computeBatchCapacity( batchIndex ) ) ? g_VisibleInstanceIDs[sparseIndex( viewIndex, visibleBase + cellInBatch )] : kInvalidIndex;
    const bool bVisible        = entry != kInvalidIndex;
    s_arrRank[groupThreadID.x] = bVisible ? 1u : 0u;
    GroupMemoryBarrierWithGroupSync();
    // 포함 접두 합(Hillis-Steele) — 읽기와 쓰기 사이에 배리어를 둔다.
    SW_UNROLL for ( uint distance = 1u; distance < SW_CULL_THREAD_COUNT; distance <<= 1u )
    {
        const uint addend = ( groupThreadID.x >= distance ) ? s_arrRank[groupThreadID.x - distance] : 0u;
        GroupMemoryBarrierWithGroupSync();
        s_arrRank[groupThreadID.x] += addend;
        GroupMemoryBarrierWithGroupSync();
    }
    if ( bVisible )
    {
        const uint rank                                                                = g_VisibleInstanceIDs[blockOffsetIndex( viewIndex, block )] + s_arrRank[groupThreadID.x] - 1u; // 배치 안 그리는 자리
        g_VisibleInstanceIDs[g_Cull._views[viewIndex]._segment.y + visibleBase + rank] = entry;
    }
}
#elif defined( SW_CULL_COMPACT_ARGS )
/**
 * 인자 압축 커널 — 배치마다 스레드 하나. 이어 그리는 배치 묶음(구간, C++ GPUScene::uploadBatchTable)마다 살아남은(인스턴스가 있는) 인자를 **차례를 지켜** 앞으로 모으고 그 수를 적는다.
 * 그리기는 개수 버퍼 간접 그리기(ExecuteIndirect · vkCmdDrawIndexedIndirectCount · glMultiDrawElementsIndirectCount)라 빈 배치를 GPU 앞단이 훑지 않는다.
 * 한 버퍼가 세 구간이다(배치 수 N): [0, N) 컬링이 쓴 인자, [N, 2N) 모은 인자(구간 머리의 자리부터), [2N, 3N) 구간 머리의 자리에 개수(첫 칸). 상태 · 배리어가 하나로 끝난다.
 * 남는 자리는 빈 인자로 채운다 — 개수 버퍼를 못 쓰는 드라이버가 상한만큼 그려도 그림이 같다. 구간은 짧다(C++ kMaxCompactSegment)라 스레드가 구간을 다 훑는다.
 */
SW_NUMTHREADS( SW_CULL_THREAD_COUNT, 1, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID, uint3 groupID : SV_GroupID )
{
    const uint batchIndex = dispatchThreadID.x;
    const uint viewIndex  = groupID.y;
    if ( batchIndex >= g_Cull._batchCount || isViewInRange( viewIndex ) == false )
        return;
    const uint head = g_BatchInfo[batchIndex]._compactHead;
    if ( head == kInvalidIndex )
        return;
    const uint segmentCount = g_BatchInfo[head]._compactCount;
    uint       rank         = 0u;
    uint       total        = 0u;
    SW_LOOP for ( uint segmentIndex = 0u; segmentIndex < segmentCount; ++segmentIndex )
    {
        if ( g_IndirectArgs.Load( slotArgsAddress( viewIndex, head + segmentIndex, kSceneDrawArgsInstanceCountOffset ) ) != 0u )
        {
            ++total;
            rank += ( head + segmentIndex < batchIndex ) ? 1u : 0u;
        }
    }
    const uint compactBase = g_Cull._batchCount + head;
    const uint position    = batchIndex - head;
    // 원소는 20 바이트라 네 칸(16 바이트)과 마지막 한 칸으로 옮긴다.
    const uint  ownAddress = slotArgsAddress( viewIndex, batchIndex, 0u );
    const uint4 ownHead    = g_IndirectArgs.Load4( ownAddress );
    if ( ownHead.y != 0u ) // instanceCount
    {
        const uint compactAddress = slotArgsAddress( viewIndex, compactBase + rank, 0u );
        g_IndirectArgs.Store4( compactAddress, ownHead );
        g_IndirectArgs.Store( compactAddress + 16u, g_IndirectArgs.Load( ownAddress + 16u ) );
    }
    if ( position >= total )
    {
        const uint emptyAddress = slotArgsAddress( viewIndex, compactBase + position, 0u );
        g_IndirectArgs.Store4( emptyAddress, uint4( 0u, 0u, 0u, 0u ) );
        g_IndirectArgs.Store( emptyAddress + 16u, 0u );
    }
    if ( position == 0u )
        g_IndirectArgs.Store( slotArgsAddress( viewIndex, 2u * g_Cull._batchCount + head, kSceneDrawArgsIndexCountOffset ), total );
}
#else
SW_NUMTHREADS( SW_CULL_THREAD_COUNT, 1, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID, uint3 groupID : SV_GroupID )
{
    SW_GPU_MESSAGE_THREAD( message, dispatchThreadID.x );
    const uint viewIndex = groupID.y;
    if ( isViewInRange( viewIndex ) == false )
        return;
    // 스레드 하나가 한 행(슬롯)의 그리는 차례 하나다. 인스턴스(칸)는 차례 → 칸 목록에서 읽는다 — 칸 순 버퍼라 차례와 칸이 다르다.
    // 2 단계 가림의 뒤 단계는 스레드 하나가 앞 단계 목록의 항목 하나다. 목록의 차례는 불투명이라 아래 투명 길에 닿지 않고, LOD 전환도 앞 단계에서
    // 진행하지 않았다(가림 판정이 LOD 앞이다). 목록 버퍼는 하나라 앞 · 뒤 단계 행은 한 디스패치에 하나뿐이다(C++ 가 주 시점만 준다).
    const uint phase      = g_Cull._views[viewIndex]._cullPhase.x;
    uint       orderIndex = dispatchThreadID.x;
    if ( phase == kCullPhaseLate )
    {
        // 그룹 수는 64 단위로 올림한 값이라 마지막 그룹의 남는 스레드는 목록 밖이다. 길이는 목록 용량(차례 수)을 넘지 않게 자른다(appendOccluded 가 넘는 것을 버렸다).
        if ( orderIndex >= min( g_OccludedOrders[kOccludedCountWord], g_Cull._instanceCount ) )
            return;
        orderIndex = g_OccludedOrders[kOccludedListBase + orderIndex];
    }
    if ( orderIndex >= g_Cull._instanceCount )
        return;
    const uint instanceId = g_InstanceOrder[orderIndex];
    if ( instanceId >= g_Cull._instanceSlotCount )
        return;
    SW_GPU_ASSERT( message, instanceId <= kVisibleEntryIDMask, SW_GPU_ASSERT_ID_CULL_INSTANCE_ID, instanceId );

    const InstanceData instance  = g_Instances[instanceId];
    const uint         headBatch = instance._meshBatchIndex;
    if ( headBatch >= g_Cull._batchCount )
        return;

    const BatchData headInfo = g_BatchInfo[headBatch];
    // 빈 칸(GPU 메시 입자의 죽은 칸 — vfx_mesh_instance.hlsl)은 세지 않는다. 그래서 간접 인자의 인스턴스 수가 살아 있는 수이고 CPU 는 그 수를 모른다(Niagara · VFX Graph 와 같다).
    if ( ( instance._instanceFlags & kInstanceFlagEmpty ) != 0u )
        return;
    // 이 행의 패스(그림자 끈 인스턴스는 그림자 행에서) · 레이어(카메라가 보지 않는 레이어)가 아니면 세지 않는다. 절두체 판정 앞이라 빠진 인스턴스는 일이 없다.
    // 같은 판정의 CPU 쪽은 C++ GPUInstance::isVisibleInView 다(단위 테스트가 본다).
    if ( ( instance._instanceFlags & g_Cull._views[viewIndex]._visibility.x ) == 0u || ( instance._instanceFlags & g_Cull._views[viewIndex]._visibility.y ) == 0u )
        return;
    // 투명 정렬 배치(sortMode 1 · 2)는 차례를 적는다 — instance_sort.hlsl 이 차례로 정렬한 뒤 칸으로 바꾼다. 나머지는 칸을 바로 적는다.
    const uint visibleId = ( headInfo._sortMode != 0u ) ? orderIndex : instanceId;
    // 성긴 칸은 머리 배치 안 번호다 — 배치의 차례가 이어져 있어 칸 차례가 곧 그리는 차례다. LOD 단계 배치도 머리와 같은 칸 수를 가진다.
    const uint cellInBatch = orderIndex - headInfo._instanceBase;

    // 바운드 중심은 이미 월드 공간이다 (GPUScene 이 월드 행렬의 이동 성분으로 채우고, instance_animation 도
    // 회전 뒤에 다시 맞춘다). 여기서 또 world 를 곱하면 이동이 두 번 들어간다.
    if ( isVisible( viewIndex, instance._boundsCenter, instance._boundsRadius ) == false )
    {
        if ( phase != kCullPhaseLate )
            countCulled( viewIndex, true );
        return;
    }
    // 구 다음 상자(배치 메시의 경계) — 둘 다 보수적이라 둘 중 하나라도 밖이면 밖이다. 가림도 상자로 판정한다(가늘고 긴 물체는 구가 몇 배 넓다).
    // 스킨 인스턴스는 상자를 쓰지 않는다 — 상자는 바인드 포즈라 포즈가 정점을 축 사이로 옮기면(IK 로 앞으로 뻗은 T 포즈 팔) 덮지 못한다. 구는 포즈 여유를 넣은
    // 반지름이다(`MeshLODSettings::_skinnedBoundsScale`). 언리얼은 스켈레탈 경계를 포즈에서(피직스 에셋) 다시 구한다 — 포즈 상자가 생기면 그것으로 바꾼다.
    float3     boxCenter = instance._boundsCenter;
    float3     boxExtent = instance._boundsRadius.xxx;
    const bool bHasBox   = instance._skinSlot == kInvalidIndex && computeWorldBox( instance, headInfo, boxCenter, boxExtent );
    if ( bHasBox && isBoxVisible( viewIndex, boxCenter, boxExtent ) == false )
    {
        if ( phase != kCullPhaseLate )
            countCulled( viewIndex, true );
        return;
    }

    // 화면에서 너무 작은 인스턴스는 그리지 않는다(빠진 수에 세지 않는다 — 절두체 · 가림이 아니다). 앞 단계에서 빠지면 뒤 단계 목록에도 없다.
    if ( isTooSmallOnScreen( viewIndex, instance._boundsCenter, instance._boundsRadius ) )
        return;

    // HZB 깊이 뒤에 숨은 인스턴스는 그리지 않는다. 앞 단계는 빠진 불투명 차례를 뒤 단계에 넘긴다.
    if ( bHasBox ? isOccluded( viewIndex, boxCenter, boxExtent ) : isOccluded( viewIndex, instance._boundsCenter, instance._boundsRadius.xxx ) )
    {
        if ( phase == kCullPhaseEarly && headInfo._sortMode == 0u )
            appendOccluded( orderIndex );
        else
            countCulled( viewIndex, false );
        return;
    }

    // LOD 그룹이 아니면 머리 배치에 한 번 쓴다.
    if ( g_Cull._views[viewIndex]._lodControl.x == 0u || headInfo._lodLevelCount <= 1u )
    {
        appendVisible( message, viewIndex, headBatch, cellInBatch, visibleId );
        return;
    }

    // LOD 그룹: 화면 오차로 단계를 골라 그 단계 배치(머리 + 단계)의 가시 구간에 쓴다. 단계 배치는 머리와 같은 머티리얼 · 메시이고 정점 구간만 다르며, 인스턴스는 머리에 한 번만 있다.
    // 그룹은 정적 불투명뿐이라 투명 정렬과 만나지 않는다. 전환 중이면 두 단계에 모두 쓴다(항목의 위쪽 비트가 상보 디더 코드).
    // 구 반지름은 메시 경계 × 스케일이다(CPU 와 같다. 인스턴스 구는 컬링 여유를 품는다). 배치에 경계가 없으면 인스턴스 구를 쓴다.
    const float maxScale  = computeMaxAxisScale( instance );
    const float lodRadius = headInfo._localBoundsRadius > 0.0f ? headInfo._localBoundsRadius * maxScale : instance._boundsRadius;
    uint        level     = 0u;
    uint        previous  = 0u;
    uint        fadeLevel = 16u;
    advanceLODFade( viewIndex, instanceId, instance._slotSerial, headBatch, headInfo._lodLevelCount, computeLODAllowedError( viewIndex, instance._boundsCenter, lodRadius, maxScale ),
                    instance._appearance, level, previous, fadeLevel );
    // LOD 단계 번호 — 그룹의 단계 수 안이어야 하고(배치 표의 머리 + 단계 행), 가시 항목의 3 비트 칸 · 크로스페이드 4 비트 칸에 들어가야 한다.
    SW_GPU_ASSERT( message, level < headInfo._lodLevelCount, SW_GPU_ASSERT_ID_CULL_LOD_LEVEL, level );
    SW_GPU_ASSERT( message, previous < headInfo._lodLevelCount, SW_GPU_ASSERT_ID_CULL_LOD_PREVIOUS, previous );
    SW_GPU_ASSERT( message, level <= kVisibleEntryLevelMask && previous <= kVisibleEntryLevelMask, SW_GPU_ASSERT_ID_CULL_LOD_LEVEL_BITS, max( level, previous ) );
    SW_GPU_ASSERT( message, fadeLevel <= 16u, SW_GPU_ASSERT_ID_CULL_FADE_LEVEL, fadeLevel );
    // 두 단계가 같으면 한 배치의 같은 성긴 칸에 둘을 적어 블록 개수만 둘이 된다 — 전환 없이 한 번만 적는다(전환 중에는 늘 다르다, advanceLODFade).
    if ( fadeLevel >= 16u || previous == level )
    {
        appendVisible( message, viewIndex, headBatch + level, cellInBatch, instanceId | ( level << kVisibleEntryLevelShift ) );
    }
    else if ( fadeLevel == 0u )
    {
        appendVisible( message, viewIndex, headBatch + previous, cellInBatch, instanceId | ( previous << kVisibleEntryLevelShift ) ); // 전환이 막 시작했다 — 직전 단계가 아직 다 보인다
    }
    else
    {
        appendVisible( message, viewIndex, headBatch + level, cellInBatch, instanceId | ( level << kVisibleEntryLevelShift ) | ( fadeLevel << kVisibleEntryFadeShift ) );
        appendVisible( message, viewIndex, headBatch + previous, cellInBatch,
                       instanceId | ( previous << kVisibleEntryLevelShift ) | ( ( kLODFadeOutgoing | fadeLevel ) << kVisibleEntryFadeShift ) );
    }
}
#endif // SW_CULL_RESET_ARGS

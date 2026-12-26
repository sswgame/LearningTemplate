#include "common/common.hlsli"
#include "gpu/gpu_message.hlsli"
#include "shared/instance/instance_data.hlsli"
#include "shared/sprite/canvas_quad.hlsli"

/**
 * canvas_marker.hlsl — 화면 마커(이름표 · HP 바 · 목표 표시)의 투영 컴퓨트(RenderPassKind::CanvasMarker, docs/plans UI 후보 MarkerComputeProjection 의 구현).
 * 언리얼 위젯 컴포넌트의 일괄 월드 UI, 유니티 UI Toolkit 월드 스페이스와 같은 선이다 — 월드 점을 화면에 놓는 일은 GPU 가 하고 위젯은 앵커 원점 기준으로 한 번만 배치 · 칠한다.
 *
 * 스레드 하나가 마커 하나다. 앵커 번호(= 마커 기록 번호 = 구조 버퍼의 앞 원소 번호)가 마커와 GPU 인스턴스의 대응이다. 월드 점 · 앵커 → 화면 좌표 · 가시 판정은
 * C++ `WidgetComponent::computeMarkerPlacement` 도 부르는 `CanvasMarkerMath`(canvas_quad.hlsli)이고, 캔버스 사각형 버퍼의 앵커 원소 `_rect` 에 (x, y, 배율, 0) 을 쓴다.
 * 보이지 않는 마커(카메라 뒤 · 최대 거리 밖 · 화면 밖이고 가장자리에 붙이지 않음)는 배율 0 을 쓴다 — 사각형이 한 점으로 접혀 그려지지 않는다(위젯 가시성은 GPU 결과를 모르는 게임 스레드가 건드리지 않는다).
 * 켜지지 않은 기록(CPU 가 투영하는 마커 · 숨긴 마커)은 건드리지 않는다.
 *
 * 바인딩 계약: 읽기 t0 입력 행(g_MarkerRows, float4), 쓰기 u0 캔버스 사각형 버퍼(CanvasQuad — canvas.hlsl 이 읽는 같은 버퍼).
 * 입력 행 배치는 아래 kRow*, C++: CanvasMarkerProjection::record — dispatchCompute( ceil(마커 수 / 64), 1, 1 ).
 */

SW_ROOT_CONSTANTS_BEGIN
{
    uint g_MarkerDebugMode; // 1 = 보기 모드 MarkerSlots — 앵커의 네 번째 값에 인스턴스 칸 유무 코드를 쓴다(canvas.hlsl 이 위젯을 칠한다). 0 = 끔
};
SW_ROOT_CONSTANTS_END

SW_DECLARE_STRUCTURED_BUFFER( float4, g_MarkerRows, 0 );
SW_DECLARE_STRUCTURED_BUFFER( InstanceData, g_MarkerInstances, 1 ); // GPUScene 인스턴스 버퍼 — 인스턴스 칸이 있는 마커만 읽는다(C++ 은 칸이 없으면 자리표를 건다)
SW_DECLARE_RW_STRUCTURED_BUFFER( CanvasQuad, g_MarkerQuadsRW, 0 );

// 입력 행 배치(C++ CanvasMarkerProjection::prepare 가 같은 순서로 올린다 — 값은 binding_slots.hlsli 12 절).
static const uint kRowViewProjection = SW_CANVAS_MARKER_ROW_VIEW_PROJECTION; // 행 0..3 — 행 벡터 규약 뷰 · 투영 행렬의 행(clip = p.x * r0 + p.y * r1 + p.z * r2 + p.w * r3)
static const uint kRowCamera         = SW_CANVAS_MARKER_ROW_CAMERA;          // 카메라 xyz, asuint( 마커 수 )
static const uint kRowViewport       = SW_CANVAS_MARKER_ROW_VIEWPORT;        // UI 뷰포트 xy, UI 배율, 가장자리 여백(UI 단위)
static const uint kRowLimits         = SW_CANVAS_MARKER_ROW_LIMITS;          // 카메라 뒤 판정 w, 거리 배율 최소, 최대, 0
static const uint kRowFirstMarker    = SW_CANVAS_MARKER_ROW_FIRST_MARKER;    // 마커마다 세 행 — A: 월드 점 xyz, 최대 거리 · B: 화면 오프셋 xy, 기준 거리, asuint( 비트 ) · C: 월드 오프셋 xyz, asuint( 인스턴스 칸, 없음 = kInvalidIndex )
static const uint kMarkerRowCount    = SW_CANVAS_MARKER_ROW_COUNT;
static const uint kNoInstance        = 0xFFFFFFFFu;

// 마커 비트(C++ CanvasMarkerFlag + 켜짐 비트).
static const uint kMarkerFlagClamp  = SW_CANVAS_MARKER_FLAG_CLAMP;
static const uint kMarkerFlagActive = SW_CANVAS_MARKER_FLAG_ACTIVE;

/// assert 의 범위 검사가 쓰는 버퍼 원소 수입니다(assert 변형에서만 평가된다).
uint getMarkerRowCount()
{
    uint count  = 0u;
    uint stride = 0u;
    g_MarkerRows.GetDimensions( count, stride );
    return count;
}

uint getMarkerInstanceCount()
{
    uint count  = 0u;
    uint stride = 0u;
    g_MarkerInstances.GetDimensions( count, stride );
    return count;
}

SW_NUMTHREADS( 64, 1, 1 )
void CSMain( uint3 dispatchID : SV_DispatchThreadID )
{
    SW_GPU_MESSAGE_THREAD( message, dispatchID.x );
    const float4 cameraRow   = g_MarkerRows[kRowCamera];
    const uint   markerCount = asuint( cameraRow.w );
    const uint   index       = dispatchID.x;
    if ( index >= markerCount )
        return;
    const uint rowAt = kRowFirstMarker + index * kMarkerRowCount;
    SW_GPU_ASSERT( message, rowAt + kMarkerRowCount <= getMarkerRowCount(), "marker input row %u is outside the row buffer", rowAt );
    const float4 rowA = g_MarkerRows[rowAt];
    const float4 rowB = g_MarkerRows[rowAt + 1u];
    const uint   bits = asuint( rowB.w );
    const float4 rowC = g_MarkerRows[rowAt + 2u];
    if ( ( bits & kMarkerFlagActive ) == 0u )
        return;

    const float4 viewport = g_MarkerRows[kRowViewport];
    const float4 limits   = g_MarkerRows[kRowLimits];
    const float2 viewSize = viewport.xy;
    const float  uiScale  = viewport.z;
    const float  margin   = viewport.w;

    // 인스턴스 칸이 있으면 GPUScene 인스턴스 변환의 위치(행 벡터 행렬의 4 번째 행) + 월드 오프셋이다 — GPU 가 옮기는 인스턴스도 따라간다. 없으면 게임 스레드가 보낸 월드 점이다.
    const uint instanceSlot = asuint( rowC.w );
    SW_GPU_ASSERT( message, instanceSlot == kNoInstance || instanceSlot < getMarkerInstanceCount(), "marker instance slot %u is outside the GPUScene instance buffer", instanceSlot );
    const float3 world = instanceSlot != kNoInstance ? g_MarkerInstances[instanceSlot]._world[3].xyz + rowC.xyz : rowA.xyz;
    SW_GPU_WARN( message, GPUMessage::isFinite( world ), "marker world point is NaN or infinite (x %f)", world.x );
    const float dist = length( cameraRow.xyz - world );
    float4      rect = float4( 0.0f, 0.0f, 0.0f, 0.0f ); // 배율 0 = 접힘(그려지지 않는다)
    if ( CanvasMarkerMath::isTooFar( dist, rowA.w ) == false )
    {
        const float scale = CanvasMarkerMath::computeDistanceScale( dist, rowB.z, limits.y, limits.z );

        const float4 world4 = float4( world, 1.0f );
        const float4 clip   = world4.x * g_MarkerRows[kRowViewProjection] + world4.y * g_MarkerRows[kRowViewProjection + 1u] + world4.z * g_MarkerRows[kRowViewProjection + 2u] +
                              world4.w * g_MarkerRows[kRowViewProjection + 3u];
        SW_GPU_WARN( message, GPUMessage::isFinite( clip ), "marker projection produced a NaN or infinite clip position (w %f)", clip.w );
        const CanvasMarkerScreen screen = CanvasMarkerMath::placeOnScreen( clip.x, clip.y, clip.w, viewSize.x, viewSize.y, rowB.x, rowB.y, margin, limits.x,
                                                                           ( bits & kMarkerFlagClamp ) != 0u );
        if ( screen._bVisible != 0u )
            rect = float4( round( screen._x * uiScale ), round( screen._y * uiScale ), scale, 0.0f ); // 물리 픽셀 정수(글자가 흐려지지 않게 — UIScreenMarkers::publishCanvasAnchors 와 같다)
    }
    // 보기 모드 MarkerSlots — 1 인스턴스 칸이 있고 인스턴스 버퍼 안이다 · 2 칸이 없다(월드 점을 게임 스레드가 보낸다) · 3 칸이 인스턴스 버퍼 밖이다. 0 이면 끔이다.
    if ( SW_ROOT( g_MarkerDebugMode ) != 0u )
        rect.w = instanceSlot == kNoInstance ? 2.0f : ( instanceSlot < getMarkerInstanceCount() ? 1.0f : 3.0f );
    g_MarkerQuadsRW[index]._rect = rect;
}

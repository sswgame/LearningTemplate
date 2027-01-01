/**
 * surface_deform_simulate.hlsl — 표면 변형 층(발자국 · 바퀴 자국 · 젖은 자국 · 수면 물결) 시뮬레이션(컴퓨트). 디스패치 하나가 하는 일은 루트 상수 `_mode` 가 고른다(SW_SURFACE_DEFORM_MODE_*).
 *
 * 자국은 타일(SW_SURFACE_TILE_SIZE 칸 정사각) 풀에 있다. 타일은 층의 월드 격자에 붙어 있어 창이 옮겨 가도 칸을 옮기지 않고, 창을 벗어난 타일도 풀에 남아 돌아오면 그동안 흐른 시간만큼 메워 되살린다.
 *   작업 버퍼의 타일 기록이 (창 기준 자리, 풀 번호, 흐른 시간, 자국 목록)이고, 자국은 받은 차례대로 제 시각에 찍는다(겹침 규칙이 차례에 기댄다). 풀 번호가 없는 타일은 자국 없이 텍스처만 쓴다.
 * 물결은 창 크기의 높이 두 벌(이번 걸음 · 지난 걸음)이다. 창이 옮겨 가도 칸을 밀지 않게 칸 자리를 창 크기로 감아 쓴다(원환 주소).
 * 마지막에 창의 RGBA8 텍스처에 쓴다 — 지면 · 지형 · 물 셰이더가 surface/surface_deform_layer.hlsli 로 읽는다.
 * 그림 전용이다 — 충돌 · 내비 · 높이장은 고치지 않는다.
 *
 * 바인딩: 루트 상수 SurfaceDeformRootConstants, 작업 t0, 상태 u0(타일 풀 뒤에 물결 두 벌), 출력 텍스처는 RW 칸 0(쓰기만). C++: SurfaceDeformLayer::simulate.
 */
#define SW_RW_SLOT0_GL_FORMAT "rgba8" // 슬롯 0 은 RGBA8 출력이다 — GL 은 묶은 포맷과 선언 포맷이 같아야 한다
#include "binding/binding.hlsli"
#include "shared/common/root_constant_blocks.h"
#include "shared/surface/surface_deform_math.hlsli"

SW_ROOT_CONSTANTS_BEGIN
{
    SurfaceDeformRootConstants g_Root;
};
SW_ROOT_CONSTANTS_END

// 타일 기록 → 자국 → 누를 물결 차례로 이어 담은 원소(칸의 뜻은 C++ SurfaceDeformLayer.cpp 의 write* 함수가 채우는 차례다).
SW_DECLARE_STRUCTURED_BUFFER( float4, g_SurfaceDeformJobs, 0 );
SW_DECLARE_RW_STRUCTURED_BUFFER( float, g_SurfaceDeformStateRW, 0 );

/** @brief 창의 칸 @p cell 이 @p layer 벌(0 · 1)에서 차지하는 물결 원소 번호입니다. */
uint getRippleIndex( uint2 cell, uint layer )
{
    const uint resolution = SW_ROOT( g_Root )._resolution;
    const uint ringX      = ( SW_ROOT( g_Root )._ringX + cell.x ) % resolution;
    const uint ringZ      = ( SW_ROOT( g_Root )._ringZ + cell.y ) % resolution;
    return SW_ROOT( g_Root )._rippleBase + ( layer * resolution + ringZ ) * resolution + ringX;
}

/** @brief 칸 @p cell 에서 창 가장자리까지의 칸 수입니다(가장자리 줄은 0). */
uint getEdgeDistance( uint2 cell )
{
    const uint2 toEnd = SW_ROOT( g_Root )._resolution - 1u - cell;
    return min( min( cell.x, cell.y ), min( toEnd.x, toEnd.y ) );
}

/** @brief 지난 창 밖이었거나 가장자리인 칸의 물결을 지우고, 이번에 받은 물결을 두 벌에서 함께 뺍니다(함께 빼야 멈춘 물이 눌린 자리에서 출발한다). */
void prepareRipple( uint2 cell )
{
    const int2 previousCell = int2( cell ) + int2( SW_ROOT( g_Root )._shiftX, SW_ROOT( g_Root )._shiftZ );
    const int  resolution   = int( SW_ROOT( g_Root )._resolution );
    const bool bInPrevious  = previousCell.x >= 0 && previousCell.y >= 0 && previousCell.x < resolution && previousCell.y < resolution;
    const bool bInner       = getEdgeDistance( cell ) > 0u;
    const bool bKeep        = bInPrevious && bInner && SW_ROOT( g_Root )._reset == 0u;
    float      dent         = 0.0f;
    if ( bInner )
    {
        for ( uint pressIndex = 0u; pressIndex < SW_ROOT( g_Root )._pressCount; ++pressIndex )
        {
            const float4 press = g_SurfaceDeformJobs[SW_ROOT( g_Root )._pressBegin + pressIndex]; // (칸 자리 x, 칸 자리 z, 반지름 칸, 깊이 m)
            dent += SurfaceDeformMath::computeRippleDent( float( cell.x ) + 0.5f - press.x, float( cell.y ) + 0.5f - press.y, press.z, press.w );
        }
    }
    for ( uint layer = 0u; layer < 2u; ++layer )
    {
        const uint  index             = getRippleIndex( cell, layer );
        const float kept              = bKeep ? g_SurfaceDeformStateRW[index] : 0.0f;
        g_SurfaceDeformStateRW[index] = kept - dent;
    }
}

/** @brief 물결 한 걸음입니다 — 이웃은 읽는 벌에서만 읽고 다른 벌의 제 칸에 쓴다. */
void stepRipple( uint2 cell )
{
    const uint layer  = SW_ROOT( g_Root )._rippleHalf;
    const uint edge   = getEdgeDistance( cell );
    const uint target = getRippleIndex( cell, 1u - layer );
    float      next   = 0.0f; // 가장자리 줄은 늘 0 이라 창 밖 이웃을 읽지 않는다
    if ( edge > 0u )
    {
        const float current     = g_SurfaceDeformStateRW[getRippleIndex( cell, layer )];
        const float neighborSum = g_SurfaceDeformStateRW[getRippleIndex( cell + uint2( 1u, 0u ), layer )] + g_SurfaceDeformStateRW[getRippleIndex( cell - uint2( 1u, 0u ), layer )] +
                                  g_SurfaceDeformStateRW[getRippleIndex( cell + uint2( 0u, 1u ), layer )] + g_SurfaceDeformStateRW[getRippleIndex( cell - uint2( 0u, 1u ), layer )];
        next                    = SurfaceDeformMath::stepRipple( current, g_SurfaceDeformStateRW[target], neighborSum, SW_ROOT( g_Root )._keepScale, SW_ROOT( g_Root )._previousScale,
                                                                 SW_ROOT( g_Root )._neighborScale, float( edge ) );
    }
    g_SurfaceDeformStateRW[target] = next;
}

/** @brief 칸의 값 @p texel(높이, 메워지는 속도, 젖음, 마르는 속도)을 @p seconds 만큼 메우고 말립니다. */
float4 advanceTexel( float4 texel, float seconds )
{
    texel.x = SurfaceDeformMath::recoverHeight( texel.x, texel.y, seconds );
    texel.z = SurfaceDeformMath::dryWetness( texel.z, texel.w, seconds );
    return texel;
}

/** @brief 자국 하나(작업 버퍼의 @p markElement 부터 원소 넷)를 칸 자리 @p position(창 최소 기준 m)에 찍은 값입니다. */
float4 applyMark( float4 texel, uint markElement, float2 position )
{
    const float4 place  = g_SurfaceDeformJobs[markElement];      // (중심 x, 중심 z, 앞 방향 x, 앞 방향 z)
    const float4 shape  = g_SurfaceDeformJobs[markElement + 1u]; // (너비, 길이, 깊이 또는 젖음, 테두리 높이)
    const float4 detail = g_SurfaceDeformJobs[markElement + 2u]; // (테두리 폭, 메워지는 속도 또는 마르는 속도, 홈 회전, 홈 수)
    const uint   type   = uint( g_SurfaceDeformJobs[markElement + 3u].x );
    const float2 offset = position - place.xy;
    const float  right  = offset.x * place.w - offset.y * place.z;
    const float  ahead  = dot( offset, place.zw );
    if ( type == SW_SURFACE_MARK_WET )
    {
        const float wetness = SurfaceDeformMath::computeWetPrint( right, ahead, shape.x, shape.y, shape.z );
        if ( wetness > texel.z )
            texel.zw = float2( wetness, detail.y );
    }
    else
    {
        const float height = SurfaceDeformMath::computeMarkHeight( type, right, ahead, shape.x, shape.y, shape.z, shape.w, detail.x, detail.w, detail.z );
        if ( SurfaceDeformMath::isHeightReplaced( texel.x, height ) )
            texel.xy = float2( height, detail.y );
    }
    return texel;
}

/** @brief 타일 @p tileIndex 의 칸 @p local 을 이번 시각까지 풀고, 창 안이면 텍스처에 씁니다. */
void simulateTile( uint2 local, uint tileIndex )
{
    const float4 place = g_SurfaceDeformJobs[tileIndex * SW_SURFACE_JOB_TILE_ELEMENTS];      // (타일 첫 칸의 창 칸 x, z, 풀 번호(없으면 음수), 새 타일 1)
    const float4 marks = g_SurfaceDeformJobs[tileIndex * SW_SURFACE_JOB_TILE_ELEMENTS + 1u]; // (마지막으로 푼 뒤 흐른 시간, 첫 자국 원소, 자국 수, 0)
    const int2   cell  = int2( place.xy ) + int2( local );
    float4       texel = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    if ( place.z >= 0.0f )
    {
        const uint stateIndex = ( ( uint( place.z ) * SW_SURFACE_TILE_SIZE + local.y ) * SW_SURFACE_TILE_SIZE + local.x ) * SW_SURFACE_TEXEL_FLOATS;
        if ( place.w == 0.0f )
            texel = float4( g_SurfaceDeformStateRW[stateIndex], g_SurfaceDeformStateRW[stateIndex + 1u], g_SurfaceDeformStateRW[stateIndex + 2u], g_SurfaceDeformStateRW[stateIndex + 3u] );
        const float2 position  = ( float2( cell ) + 0.5f ) * SW_ROOT( g_Root )._texelSize;
        const uint   markCount = uint( marks.z );
        float        remaining = marks.x;
        for ( uint markIndex = 0u; markIndex < markCount; ++markIndex )
        {
            const uint  markElement = uint( marks.y ) + markIndex * SW_SURFACE_JOB_MARK_ELEMENTS;
            const float seconds     = max( remaining - g_SurfaceDeformJobs[markElement + 3u].y, 0.0f ); // 자국을 찍은 시각까지
            texel                   = applyMark( advanceTexel( texel, seconds ), markElement, position );
            remaining -= seconds;
        }
        texel                                   = advanceTexel( texel, remaining );
        g_SurfaceDeformStateRW[stateIndex]      = texel.x;
        g_SurfaceDeformStateRW[stateIndex + 1u] = texel.y;
        g_SurfaceDeformStateRW[stateIndex + 2u] = texel.z;
        g_SurfaceDeformStateRW[stateIndex + 3u] = texel.w;
    }
    const int resolution = int( SW_ROOT( g_Root )._resolution );
    if ( cell.x >= 0 && cell.y >= 0 && cell.x < resolution && cell.y < resolution )
    {
        float ripple = 0.0f;
        if ( SW_ROOT( g_Root )._rippleOn != 0u )
            ripple = g_SurfaceDeformStateRW[getRippleIndex( uint2( cell ), SW_ROOT( g_Root )._rippleHalf )];
        const float depthRange = SW_ROOT( g_Root )._depthRange;
        Bindless::storeRwTexture2D( SW_ROOT( g_Root )._outputIndex, uint2( cell ),
                                    float4( SurfaceDeformPacking::encodeSink( texel.x, depthRange ), SurfaceDeformPacking::encodeRise( texel.x, depthRange ), SurfaceDeformPacking::encodeWetness( texel.z ),
                                            SurfaceDeformPacking::encodeRipple( ripple, depthRange ) ) );
    }
}

SW_NUMTHREADS( 8, 8, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID )
{
    const uint mode = SW_ROOT( g_Root )._mode;
    if ( mode == SW_SURFACE_DEFORM_MODE_TILES )
    {
        simulateTile( dispatchThreadID.xy, dispatchThreadID.z );
    }
    else if ( dispatchThreadID.x < SW_ROOT( g_Root )._resolution && dispatchThreadID.y < SW_ROOT( g_Root )._resolution )
    {
        if ( mode == SW_SURFACE_DEFORM_MODE_RIPPLE_PREPARE )
            prepareRipple( dispatchThreadID.xy );
        else
            stepRipple( dispatchThreadID.xy );
    }
}

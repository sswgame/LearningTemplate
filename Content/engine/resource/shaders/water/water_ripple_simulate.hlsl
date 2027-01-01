/**
 * water_ripple_simulate.hlsl — 물 잔물결 층(항적 · 물거품) 시뮬레이션(컴퓨트). 디스패치 하나가 격자(SW_WATER_RIPPLE_SIZE 의 제곱) 전체의 한 걸음이고 스레드 하나가 텍셀 하나다.
 *
 * 격자는 시점을 따라가는 월드 창이다. 지난 상태(지난 창 기준)를 옮긴 텍셀 수만큼 비껴 읽어 파동 방정식 한 걸음을 풀고(WaterRippleMath::stepVelocity · stepHeight),
 * 원천(배 · 헤엄치는 몸 — C++ WaterWakeComponent)이 덮는 자리의 물을 눌러 내리고 거품을 남긴다. 눌린 물이 되돌아오며 퍼지는 것이 항적이다.
 * 상태는 텍셀마다 (높이 m, 수직 속도 m/s, 거품 0..1, 0) 이고 구조 버퍼 둘을 번갈아 쓴다. 같은 값을 RGBA16F 텍스처에도 쓴다. 물 셰이더(water/water_ripple.hlsli)는 네이티브 bindless 에서 텍스처를, 에뮬에서 상태 버퍼를 읽는다.
 * 그림 전용이다 — 부력 · 수면 질의(게임 판정)는 CPU 의 거스트너 식 그대로다.
 *
 * 바인딩: 루트 상수 WaterRippleRootConstants, 원천 t0, 지난 상태 t1, 이번 상태 u0, 출력 텍스처는 RW 칸 0(쓰기만). C++: WaterRippleRenderer::simulate.
 */
#define SW_RW_SLOT0_GL_FORMAT "rgba16f" // 슬롯 0 은 RGBA16F 출력이다 — GL 은 묶은 포맷과 선언 포맷이 같아야 한다
#include "binding/binding.hlsli"
#include "shared/common/root_constant_blocks.h"
#include "shared/water/water_ripple_math.hlsli"
#include "shared/water/water_ripple_params.h"

SW_ROOT_CONSTANTS_BEGIN
{
    WaterRippleRootConstants g_Root;
};
SW_ROOT_CONSTANTS_END

SW_DECLARE_STRUCTURED_BUFFER( float4, g_WaterRippleSources, 0 );  // 원천마다 원소 둘: (월드 x, 월드 z, 반지름 m, 눌린 깊이 m) · (거품 0..1, 0, 0, 0)
SW_DECLARE_STRUCTURED_BUFFER( float4, g_WaterRipplePrevious, 1 ); // 지난 상태(지난 창 기준)
SW_DECLARE_RW_STRUCTURED_BUFFER( float4, g_WaterRippleStateRW, 0 );

/** @brief 지난 창의 텍셀 @p texel 의 상태입니다. 창 밖이거나 다시 시작하는 걸음이면 0 이다(이른 반환 없이 출구가 하나다). */
float4 loadPrevious( int2 texel )
{
    float4     state   = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    const bool bInside = texel.x >= 0 && texel.y >= 0 && texel.x < int( SW_WATER_RIPPLE_SIZE ) && texel.y < int( SW_WATER_RIPPLE_SIZE );
    if ( bInside && SW_ROOT( g_Root )._reset == 0u )
        state = g_WaterRipplePrevious[uint( texel.y ) * SW_WATER_RIPPLE_SIZE + uint( texel.x )];
    return state;
}

SW_NUMTHREADS( 8, 8, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID )
{
    if ( dispatchThreadID.x >= SW_WATER_RIPPLE_SIZE || dispatchThreadID.y >= SW_WATER_RIPPLE_SIZE )
        return;
    const int2   texel       = int2( dispatchThreadID.xy );
    const int2   source      = texel + int2( SW_ROOT( g_Root )._shiftX, SW_ROOT( g_Root )._shiftZ );
    const float4 center      = loadPrevious( source );
    const float  neighborSum = loadPrevious( source + int2( 1, 0 ) ).r + loadPrevious( source - int2( 1, 0 ) ).r + loadPrevious( source + int2( 0, 1 ) ).r + loadPrevious( source - int2( 0, 1 ) ).r;
    const float  deltaTime   = SW_ROOT( g_Root )._deltaTime;
    const float  heightKeep  = SW_ROOT( g_Root )._heightKeep;
    float        velocity    = WaterRippleMath::stepVelocity( center.g, center.r, neighborSum, SW_ROOT( g_Root )._propagation, deltaTime, heightKeep );
    float        height      = WaterRippleMath::stepHeight( center.r, velocity, deltaTime, heightKeep );
    float        foam        = center.b * SW_ROOT( g_Root )._foamKeep;

    const float2 world = float2( SW_ROOT( g_Root )._windowMinX, SW_ROOT( g_Root )._windowMinZ ) + ( float2( texel ) + 0.5f ) * SW_ROOT( g_Root )._texelSize;
    for ( uint sourceIndex = 0u; sourceIndex < SW_ROOT( g_Root )._sourceCount; ++sourceIndex )
    {
        const float4 shape         = g_WaterRippleSources[sourceIndex * 2u];
        const float  falloff       = WaterRippleMath::computeFalloff( length( world - shape.xy ), shape.z );
        const float  pressedHeight = WaterRippleMath::pressHeight( height, shape.w, falloff );
        velocity                   = WaterRippleMath::pressVelocity( velocity, height, pressedHeight );
        height                     = pressedHeight;
        foam                       = max( foam, falloff * g_WaterRippleSources[sourceIndex * 2u + 1u].x );
    }
    const float edgeFade = WaterRippleMath::computeEdgeFade( float( texel.x ), float( texel.y ), float( SW_WATER_RIPPLE_SIZE ) );
    const float edgeKeep = pow( edgeFade, deltaTime * kWaterRippleEdgeReferenceRate );

    const float4 state               = float4( height * edgeKeep, velocity * edgeKeep, saturate( foam ), 0.0f );
    const uint   stateIndex          = dispatchThreadID.y * SW_WATER_RIPPLE_SIZE + dispatchThreadID.x;
    g_WaterRippleStateRW[stateIndex] = state;
    Bindless::storeRwTexture2D( SW_ROOT( g_Root )._outputIndex, dispatchThreadID.xy, state );
}

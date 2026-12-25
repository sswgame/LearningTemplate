/**
 * water_ripple.hlsli — 물 잔물결 층(C++ WaterRippleRenderer, water/water_ripple_simulate.hlsl 이 쓴 상태 텍스처)을 읽는 함수 묶음. 물 셰이더(water.hlsl)의 픽셀 단계가 쓴다.
 *
 * 층은 머티리얼 칸이 아니라 프레임이 거는 값이다 — 엔진 상수 g_WaterRippleParams(창)와 g_WaterRippleControl(상태 텍스처의 bindless 번호 · 텍셀 크기).
 * 엔진 텍스처 역할 칸(32)이 가득 차 번호를 상수로 싣는다(가상 그림자 풀과 같은 길). 그래서 네이티브 bindless 백엔드(DX12 · Vulkan)만 읽고,
 * 에뮬 백엔드는 C++ 가 층을 켜지 않아 0 이다. 텍셀은 (높이 m, 그 앞 걸음의 높이, 거품 0..1, 0) 이고 창 밖은 0, 가장자리는 서서히 0 으로 줄인다.
 * 높이는 정점을 옮기지 않는다 — 수면 메시의 정점 간격(m 단위)이 잔물결 텍셀보다 성겨 노멀 기울임과 거품으로만 그린다(언리얼 Water 의 Fluid Simulation 노멀 · 유니티 HDRP Foam Generator 자리).
 */

#ifndef SW_ENGINE_WATERRIPPLE_HLSLI
#define SW_ENGINE_WATERRIPPLE_HLSLI

#include "binding/binding.hlsli"

// 창 가장자리에서 잔물결을 0 으로 줄이는 폭의 역수(창 너비 비율) — 1/16 안쪽부터 줄인다(64 m 창이면 4 m).
static const float kWaterRippleEdgeFadeScale = 16.0f;

/** @brief 물 잔물결 층 읽기입니다(파일 머리말 참고). */
struct WaterRipple
{
    static bool   isBound();
    static float4 sampleState( float2 worldXZ );
    static float  sampleFoam( float2 worldXZ );
    static float3 tiltNormal( float3 normal, float2 worldXZ );
};

/** @brief 이번 프레임에 층이 걸렸는가입니다. */
static bool WaterRipple::isBound()
{
    return g_WaterRippleParams.w > 0.0f;
}

#if defined( SW_NATIVE_BINDLESS )
/** @brief 월드 (x, z) 의 층 텍셀(밉 0)에 창 가장자리 감쇠를 곱한 값입니다. 층이 없거나 창 밖이면 0 이다. 이른 반환 없이 출구가 하나다. */
static float4 WaterRipple::sampleState( float2 worldXZ )
{
    float4 state = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    SW_BRANCH if ( WaterRipple::isBound() )
    {
        const float2 uv   = ( worldXZ - g_WaterRippleParams.xy ) * g_WaterRippleParams.z;
        const float2 edge = min( uv, 1.0f - uv );
        const float  fade = saturate( min( edge.x, edge.y ) * kWaterRippleEdgeFadeScale );
        state             = Bindless::sampleIndexLevelZero( uint( g_WaterRippleControl.x ), 0u, saturate( uv ) ) * fade;
    }
    return state;
}
#else
// 상태 텍스처는 bindless 번호로만 읽는다 — 에뮬 백엔드(DX11 · GL · WebGPU)는 C++ 가 층을 켜지 않는다.
static float4 WaterRipple::sampleState( float2 worldXZ )
{
    return float4( 0.0f, 0.0f, 0.0f, 0.0f );
}
#endif

/** @brief 월드 (x, z) 에 남은 항적 거품(0..1)입니다. */
static float WaterRipple::sampleFoam( float2 worldXZ )
{
    return saturate( WaterRipple::sampleState( worldXZ ).b );
}

/**
 * @brief 노멀 @p normal 을 잔물결 높이의 기울기만큼 기울입니다 — 높이장 y = h(x, z) 의 노멀은 (-dh/dx, 1, -dh/dz) 쪽이고, 중앙 차분 간격은 텍셀 하나다.
 * @details 층이 없으면 @p normal 그대로다.
 */
static float3 WaterRipple::tiltNormal( float3 normal, float2 worldXZ )
{
    float3 result = normal;
    SW_BRANCH if ( WaterRipple::isBound() )
    {
        const float  step     = max( g_WaterRippleControl.y, 1e-3f );
        const float  left     = WaterRipple::sampleState( worldXZ - float2( step, 0.0f ) ).r;
        const float  right    = WaterRipple::sampleState( worldXZ + float2( step, 0.0f ) ).r;
        const float  back     = WaterRipple::sampleState( worldXZ - float2( 0.0f, step ) ).r;
        const float  front    = WaterRipple::sampleState( worldXZ + float2( 0.0f, step ) ).r;
        const float2 gradient = float2( right - left, front - back ) / ( 2.0f * step );
        result                = normalize( normal + float3( -gradient.x, 0.0f, -gradient.y ) );
    }
    return result;
}

#endif // SW_ENGINE_WATERRIPPLE_HLSLI

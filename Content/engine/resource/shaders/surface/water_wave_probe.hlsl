// 거스트너 파도 프로브 — CPU(WaterWaveMath)와 대조할 GPU 테스트가 읽는 컴퓨트다. 그 테스트(옛 RenderPassGPUTest.WaterWaveShaderMatchesCPU)는 3f70e665f3 에서 지워져 지금은 읽는 테스트가 없다.
// water.hlsl 이 정점을 옮기는 **같은 함수**(gerstner.hlsli 의 Gerstner::computeDisplacement)를 표본 자리마다 부르고, 변위 (x, y, z) 의 float 비트를
// RGBA8 텍스처에 그대로 싣는다 — 표본 하나 = 한 행의 텍셀 여섯(성분마다 16 비트 둘). 16 비트는 G(위 바이트) · A(아래 바이트)에 싣는다:
// 백엔드가 RGBA 를 BGRA 로 돌려줘도 G · A 는 자리가 같다.
// 바인딩 계약: 대상 텍스처는 registerBindlessTextureUAV 인덱스(DX12/Vulkan) 또는 SW_SLOT_COMPUTE_TEXTURE_UAV0 슬롯 서수(DX11/GL)를 루트 상수로 받는다.
#include "binding/binding.hlsli"
#include "surface/gerstner.hlsli"

SW_ROOT_CONSTANTS_BEGIN
{
    uint   g_TargetIndex;
    uint   g_SampleCount;
    float  g_Time;
    float  g_Gravity;
    float4 g_Wave0;
    float4 g_Wave1;
    float4 g_Wave2;
};
SW_ROOT_CONSTANTS_END

/** @brief 16 비트 하나를 G(위 바이트) · A(아래 바이트)에 싣는다. */
float4 encodeHalfWord( uint word )
{
    return float4( 0.0f, (float)( ( word >> 8 ) & 0xFFu ) / 255.0f, 0.0f, (float)( word & 0xFFu ) / 255.0f );
}

SW_NUMTHREADS( 64, 1, 1 )
void CSMain( uint3 dispatchThreadID : SV_DispatchThreadID )
{
    const uint sampleIndex = dispatchThreadID.x;
    if ( sampleIndex >= SW_ROOT( g_SampleCount ) )
        return;
    // 표본 자리 — 시험의 CPU 쪽과 같은 식이다.
    const float2  origin = float2( -20.0f + (float)( sampleIndex % 8u ) * 5.25f, -15.0f + (float)( sampleIndex / 8u ) * 4.125f );
    GerstnerWaves waves;
    waves._wave0              = SW_ROOT( g_Wave0 );
    waves._wave1              = SW_ROOT( g_Wave1 );
    waves._wave2              = SW_ROOT( g_Wave2 );
    waves._wave3              = float4( 0.0f, 1.0f, 0.0f, 0.0f );
    const float3 displacement = Gerstner::computeDisplacement( origin, SW_ROOT( g_Time ), SW_ROOT( g_Gravity ), waves );
    const uint3  bits         = asuint( displacement );
    Bindless::storeRwTexture2D( SW_ROOT( g_TargetIndex ), uint2( 0u, sampleIndex ), encodeHalfWord( bits.x & 0xFFFFu ) );
    Bindless::storeRwTexture2D( SW_ROOT( g_TargetIndex ), uint2( 1u, sampleIndex ), encodeHalfWord( bits.x >> 16 ) );
    Bindless::storeRwTexture2D( SW_ROOT( g_TargetIndex ), uint2( 2u, sampleIndex ), encodeHalfWord( bits.y & 0xFFFFu ) );
    Bindless::storeRwTexture2D( SW_ROOT( g_TargetIndex ), uint2( 3u, sampleIndex ), encodeHalfWord( bits.y >> 16 ) );
    Bindless::storeRwTexture2D( SW_ROOT( g_TargetIndex ), uint2( 4u, sampleIndex ), encodeHalfWord( bits.z & 0xFFFFu ) );
    Bindless::storeRwTexture2D( SW_ROOT( g_TargetIndex ), uint2( 5u, sampleIndex ), encodeHalfWord( bits.z >> 16 ) );
}

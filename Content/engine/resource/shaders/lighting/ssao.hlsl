#include "binding/binding.hlsli"
#include "common/fullscreen.hlsli"

#if defined( SW_AO_NORMAL_FROM_DEPTH )
    #error "ssao.hlsl reads the G-buffer normal at every tap - a pass without GBufferNormal uses gtao.hlsl (_shaderPath) for SW_AO_NORMAL_FROM_DEPTH"
#endif

float4 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    float     depth        = PassTexture::sampleDepth( input._uv ).r;
    float3    normal       = PassTexture::sampleNormal( input._uv );
    float2    texel        = g_OutlineParams.yz;
    float     occlusion    = 0.0f;
    const int kSampleCount = 4;
    float2    arrOffset[4] = {
        float2( -texel.x, 0 ), float2( texel.x, 0 ), float2( 0, -texel.y ), float2( 0, texel.y ) };
    SW_UNROLL for ( int sampleIndex = 0; sampleIndex < kSampleCount; ++sampleIndex )
    {
        float  sampleDepth     = PassTexture::sampleDepth( input._uv + arrOffset[sampleIndex] * 2.0f ).r;
        float3 sampleNormal    = PassTexture::sampleNormal( input._uv + arrOffset[sampleIndex] * 2.0f );
        float  depthDifference = saturate( ( sampleDepth - depth ) * 40.0f );
        float  normalAgreement = saturate( dot( normal, sampleNormal ) );
        occlusion += ( 1.0f - depthDifference ) * ( 0.5f + 0.5f * normalAgreement );
    }
    occlusion = saturate( occlusion / kSampleCount );
    // gba 0.5 는 굽은 노멀 없음(0 벡터)이다 — 조명이 표면 노멀을 쓴다(PassTexture::sampleAmbientOcclusion).
    return float4( occlusion, 0.5f, 0.5f, 0.5f );
}

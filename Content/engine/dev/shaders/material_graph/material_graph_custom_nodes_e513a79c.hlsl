// clang-format off
// Generated from dev/engine/materials/material_graph/custom_nodes.materialgraph.xml by MaterialGraphCompiler - edit the graph, not this file.
#include "lighting/lighting.hlsli"

SW_MATERIAL_BEGIN
{
    float _alphaCutoff;
    float _frequency;
    SW_MATERIAL_PADDING( 0 );
    SW_MATERIAL_PADDING( 1 );
}
SW_MATERIAL_END

#include "material/material_graph.hlsli"

// File dev/engine/shaders/custom/wave_bands.hlsli
/**
 * wave_bands.hlsli — 머티리얼 그래프 견본(materials/material_graph/custom_nodes)이 쓰는 손으로 쓴 함수입니다.
 * CustomFunction 노드와 팩 노드 HeightTint(materials/material_graph/testbed.matnodes.xml)가 이 파일을 생성 셰이더에 붙여 넣는다. #include 는 쓰지 못한다.
 */

#ifndef SW_TESTBED_WAVEBANDS_HLSLI
#define SW_TESTBED_WAVEBANDS_HLSLI

/** UV 의 가로 방향으로 0 ~ 1 을 오가는 띠입니다. frequency 는 한 UV 에 드는 띠의 수입니다. */
float computeWaveBands( float2 uv, float frequency )
{
    return 0.5f + 0.5f * sin( uv.x * frequency * 6.2831853f );
}

/** 높이(0 ~ 1)가 높을수록 밝게 칠합니다. */
float3 tintByHeight( float3 color, float height )
{
    return color * lerp( 0.6f, 1.2f, saturate( height ) );
}

#endif // SW_TESTBED_WAVEBANDS_HLSLI

// Stripe (Custom)
float3 sw_custom_3( PixelContext context, float Mask, float3 Warm, float3 Cold )
{
return lerp( Cold, Warm, Mask );
}

MaterialGraphOutput evaluateMaterialGraph( PixelContext context )
{
    // Frequency (ScalarParameter)
    const float n1_Out = context._material._frequency;
    // Bands (CustomFunction)
    const float n2_Out = computeWaveBands( context._uv, n1_Out );
    // Stripe (Custom)
    const float3 n3_Out = sw_custom_3( context, n2_Out, float3( 1.0f, 0.55f, 0.2f ), float3( 0.1f, 0.3f, 0.9f ) );
    // Tint (HeightTint)
    const float3 n4_Out = tintByHeight( n3_Out, n2_Out );
    MaterialGraphOutput output;
    output._baseColor = n4_Out;
    output._metallic = 0.0f;
    output._roughness = 0.6f;
    output._normal = context._normal;
    output._emissive = float3( 0.0f, 0.0f, 0.0f );
    output._alpha = 1.0f;
    return output;
}

#include "material/material_graph_main.hlsli"

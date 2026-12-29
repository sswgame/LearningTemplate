/**
 * hand_written_stripes.hlsl — 손으로 쓴 머티리얼 셰이더 견본입니다(materials/shader_authoring/hand_written_stripes.material 이 연결합니다).
 * materials/material_graph/custom_nodes 그래프(Custom · CustomFunction · 팩 노드)와 같은 식을 여기에 직접 적습니다. 시나리오 testbed/shader_authoring 이 두 그림이 같은지 보므로,
 * 그래프 쪽 본문(.materialgraph.xml · shaders/custom/wave_bands.hlsli · testbed.matnodes.xml)이 바뀌면 판정이 집니다. 견줄 대상이라 wave_bands.hlsli 를 include 하지 않습니다.
 */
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

MaterialGraphOutput evaluateMaterialGraph( PixelContext context )
{
    const float  band   = 0.5f + 0.5f * sin( context._uv.x * context._material._frequency * 6.2831853f );
    const float3 stripe = lerp( float3( 0.1f, 0.3f, 0.9f ), float3( 1.0f, 0.55f, 0.2f ), band );

    MaterialGraphOutput output;
    output._baseColor = stripe * lerp( 0.6f, 1.2f, saturate( band ) );
    output._metallic  = 0.0f;
    output._roughness = 0.6f;
    output._normal    = context._normal;
    output._emissive  = float3( 0.0f, 0.0f, 0.0f );
    output._alpha     = 1.0f;
    return output;
}

#include "material/material_graph_main.hlsli"

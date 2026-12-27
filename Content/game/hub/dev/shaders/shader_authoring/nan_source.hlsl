/**
 * nan_source.hlsl — NaN 을 일부러 내는 머티리얼 셰이더입니다(시나리오 testbed/nan_check 가 GPU NaN 검사를 켜고 이 픽셀을 세는지 본다).
 * 음수 제곱근은 파라미터로 받는다. 상수로 적으면 컴파일러가 접어 경고를 내거나 없앤다.
 */
#include "lighting/lighting.hlsli"

SW_MATERIAL_BEGIN
{
    float _alphaCutoff;
    float _radicand;
    SW_MATERIAL_PADDING( 0 );
    SW_MATERIAL_PADDING( 1 );
}
SW_MATERIAL_END

#define SW_MATERIAL_GRAPH_EMISSIVE
#include "material/material_graph.hlsli"

MaterialGraphOutput evaluateMaterialGraph( PixelContext context )
{
    MaterialGraphOutput output;
    output._baseColor = float3( 0.5f, 0.5f, 0.5f );
    output._metallic  = 0.0f;
    output._roughness = 0.6f;
    output._normal    = context._normal;
    output._emissive  = sqrt( context._material._radicand ).xxx;
    output._alpha     = 1.0f;
    return output;
}

#include "material/material_graph_main.hlsli"

// clang-format off
// Generated from dev/engine/materials/material_graph/clearcoat_paint.materialgraph.xml by MaterialGraphCompiler - edit the graph, not this file.
#define SW_SHADING_MODEL_LAYERED
#define MATERIAL_LOBE_COAT
#define SW_MATERIAL_GRAPH_SHADING_MODEL 5
#define SW_MATERIAL_GRAPH_COAT_SHADING_MODEL 5
#include "lighting/lighting.hlsli"

SW_MATERIAL_BEGIN
{
    float4 _paintColor;
    float _alphaCutoff;
    float _coat;
    float _coatRoughness;
    SW_MATERIAL_PADDING( 0 );
}
SW_MATERIAL_END

#include "material/material_graph.hlsli"

MaterialGraphOutput evaluateMaterialGraph( PixelContext context )
{
    // Paint (ColorParameter)
    const float4 n1_RGBA = context._material._paintColor;
    const float3 n1_RGB = n1_RGBA.rgb;
    const float n1_A = n1_RGBA.a;
    // Flake (GradientNoise)
    const float n2_Out = SurfaceFunction::computeGradientNoise( context._worldPosition / max( 0.01f, 0.0001f ) );
    // BaseRough (Remap)
    const float n3_Out = 0.35f + ( n2_Out - 0.0f ) * ( ( 0.55f - 0.35f ) / ( 1.0f - 0.0f ) );
    // Coat (ScalarParameter)
    const float n4_Out = context._material._coat;
    // CoatRough (ScalarParameter)
    const float n5_Out = context._material._coatRoughness;
    MaterialGraphOutput output;
    output._baseColor = n1_RGB;
    output._metallic = 0.5f;
    output._roughness = n3_Out;
    output._normal = context._normal;
    output._emissive = float3( 0.0f, 0.0f, 0.0f );
    output._alpha = 1.0f;
    output._specular = 0.5f;
    output._clearCoat = n4_Out;
    output._clearCoatRoughness = n5_Out;
    output._subsurfaceColor = float3( 0.0f, 0.0f, 0.0f );
    output._transmissionColor = float3( 0.0f, 0.0f, 0.0f );
    output._transmissionWrap = 0.5f;
    output._sheenColor = float3( 0.0f, 0.0f, 0.0f );
    output._sheenRoughness = 0.5f;
    output._cloth = 1.0f;
    output._anisotropy = 0.0f;
    output._tangent = SW_MATERIAL_GRAPH_TANGENT( context ).xyz;
    output._irisNormal = context._normal;
    output._irisMask = 0.0f;
    return output;
}

#include "material/material_graph_main.hlsli"

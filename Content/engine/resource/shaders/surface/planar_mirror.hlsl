/**
 * @file planar_mirror.hlsl
 * @brief 평면 거울 — 반사 카메라(PlanarReflectionComponent)가 그린 렌더 텍스처를 좌우를 뒤집어 빛 없이 낸다.
 * @details 반사 카메라는 거울 너머에서 보는 쪽을 향하므로 그 그림의 왼쪽이 보는 사람의 오른쪽이다.
 */
#include "lighting/lighting.hlsli"

// planar_mirror.material 의 프로퍼티와 이름 · 순서 · 타입이 같다.
SW_MATERIAL_BEGIN
{
    float4 _color; ///< 거울 색조(흰색이면 그대로 비친다)
    uint   _albedoMap;
    // 원소 크기를 16 의 배수로 — DX 의 촘촘한 간격과 GL std430 배열 간격이 같아야 한다(ShaderBindingValidator::validateStructuredElementLayouts). 머티리얼 속성이 아니다
    SW_MATERIAL_PADDING( 0 );
    SW_MATERIAL_PADDING( 1 );
    SW_MATERIAL_PADDING( 2 );
}
SW_MATERIAL_END

#if defined( MATERIAL_ALPHA_CUTOFF )
    #error "planar_mirror.hlsl has no alpha cutoff property (MaterialSurface._alphaCutoff)"
#endif

#define SW_MATERIAL_UNLIT
#define SW_MATERIAL_DEFAULT_VARYINGS
#include "material/material_shader.hlsli"

MaterialSurface computeMaterialSurface( PixelContext context )
{
    const float4 reflection = MaterialTexture::sampleIndex( context._material._albedoMap, float2( 1.0f - context._uv.x, context._uv.y ) );

    MaterialSurface surface;
    surface._albedo    = float4( context._material._color.rgb * reflection.rgb, 1.0f );
    surface._normal    = context._normal;
    surface._roughness = kRoughDielectricRoughness;
    surface._metallic  = kRoughDielectricMetallic;
    return surface;
}

#include "material/material_shader_main.hlsli"

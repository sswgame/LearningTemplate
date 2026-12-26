/**
 * sprite_2d.hlsl — 2D 스프라이트(유니티 Sprite-Unlit-Default). 텍스처 × 머티리얼 색 × 정점 색 × 인스턴스 색을 조명 없이 그린다.
 *
 * 머티리얼 셰이더 뼈대(material_shader.hlsli · material_shader_main.hlsli)의 사용자다. 이 파일은 사용자 보간 칸 · 표면 훅만 정의하고, 픽셀 스냅 · 프레임 UV · 텍스처 읽기는 sprite_common.hlsli 가 sprite_2d_lit.hlsl 과 함께 쓴다.
 * 스프라이트 머티리얼은 MATERIAL_VERTEX_DEFORM(픽셀 스냅이 오프셋이다) · MATERIAL_BLEND_TRANSLUCENT(알파를 쓴다)를 가진다.
 */
#include "lighting/lighting.hlsli"

SW_MATERIAL_BEGIN
{
    float4 _color;
    float4 _uvRect;
    float4 _swapFrom0; ///< 팔레트 교체: rgb 원본 색 · a 허용 거리
    float4 _swapFrom1;
    float4 _swapFrom2;
    float4 _swapFrom3;
    float4 _swapTo0; ///< rgb 바꿀 색 · a 가 0 이면 그 칸은 꺼짐
    float4 _swapTo1;
    float4 _swapTo2;
    float4 _swapTo3;
    uint   _albedoMap;
    uint   _pointFilter;
    uint   _premultipliedTexture;
    float  _blurRadius; ///< 프레임 크기의 비율(0 = 끔)
}
SW_MATERIAL_END

#if defined( MATERIAL_ALPHA_CUTOFF )
    #error "sprite_2d.hlsl has no alpha cutoff property (MaterialSurface._alphaCutoff) — add one to the material struct and fill it in computeMaterialSurface"
#endif

// 훅 선택(material_shader.hlsli) — 조명 없음. 정점이 만든 UV(아틀라스 프레임) · 색(인스턴스 색)을 사용자 보간 칸으로 넘긴다. 머티리얼은 픽셀에서만 읽는다.
#define SW_MATERIAL_UNLIT
#define SW_MATERIAL_CUSTOM_VARYINGS
struct MaterialVaryings
{
    float2 _frameUv   : TEXCOORD8;  // 인스턴스의 UV 사각형(아틀라스 프레임)이 들어간 UV
    float4 _tinted    : TEXCOORD9;  // 정점 색 × 인스턴스 색
    float4 _flash     : TEXCOORD10; // 인스턴스 사용자 값 1(타격 번쩍임)
    float4 _frameRect : TEXCOORD11;
};
#include "material/material_shader.hlsli"
#include "sprite/sprite_common.hlsli"

MaterialVaryings computeMaterialVaryings( VertexContext context )
{
    MaterialVaryings varyings;
    varyings._frameUv   = SpriteFrame::computeFrameUv( context );
    varyings._tinted    = SpriteFrame::computeTint( context );
    varyings._flash     = context._instance.getCustomData( 1u );
    varyings._frameRect = context._instance.computeUvRect();
    return varyings;
}

MaterialSurface computeMaterialSurface( PixelContext context )
{
    const MaterialData material     = context._material;
    const float2       uv           = SpriteFrame::computeMaterialUv( context );
    float4             textureColor = float4( 1.0f, 1.0f, 1.0f, 1.0f );
    if ( material._albedoMap != kInvalidIndex )
    {
        // 프리멀티플라이 텍스처(월드 공간 UI 의 렌더 텍스처 — 캔버스가 프리멀티플라이로 그린다)는 곧은 알파로 되돌려 받는다 — 투명 블렌드가 SrcAlpha 를 다시 곱한다.
        textureColor     = SpriteFrame::sampleColor( material, material._albedoMap, uv, context._user._frameRect, material._premultipliedTexture != 0u );
        textureColor.rgb = SpriteFrame::applyPaletteSwap( material, textureColor.rgb );
    }

    MaterialSurface surface;
    surface._albedo     = textureColor * material._color * context._user._tinted;
    surface._albedo.rgb = SpriteFrame::applyFlash( surface._albedo.rgb, context._user._flash );
    surface._normal     = context._normal;
    surface._roughness  = kRoughDielectricRoughness;
    surface._metallic   = kRoughDielectricMetallic;
    return surface;
}

#include "material/material_shader_main.hlsli"

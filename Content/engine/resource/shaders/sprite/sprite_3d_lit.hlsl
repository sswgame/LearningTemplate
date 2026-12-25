/**
 * sprite_3d_lit.hlsl — 3D 장면에 세우는 도트 스프라이트(HD-2D). 3D 광원을 받고 그림자를 드리우고 받는다(언리얼 Paper2D 의 Masked Lit · Godot Sprite3D shaded).
 *
 * 알파로 오려(alphaMode="Mask") 불투명으로 그리므로 깊이 · 그림자 패스가 같은 표면 훅으로 그림 모양의 그림자를 만든다. 조명은 기본 PBR 이라 포워드 · 디퍼드가 같다.
 * 정점은 픽셀 스냅하지 않는다(원근 카메라). 아틀라스 프레임 · 색 · 팔레트 교체는 sprite_2d.hlsl 과 sprite_common.hlsli 를 함께 쓴다.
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
    float  _blurRadius; ///< 프레임 크기의 비율(0 = 끔)
    float  _alphaCutoff;
}
SW_MATERIAL_END

#define SW_MATERIAL_DEFAULT_LIGHTING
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
    float4             textureColor = float4( 1.0f, 1.0f, 1.0f, 1.0f );
    if ( material._albedoMap != kInvalidIndex )
        textureColor = SpriteFrame::sampleColor( material, material._albedoMap, SpriteFrame::computeMaterialUv( context ), context._user._frameRect, false );
    textureColor.rgb = SpriteFrame::applyPaletteSwap( material, textureColor.rgb );

    MaterialSurface surface;
    surface._albedo     = textureColor * material._color * context._user._tinted;
    surface._albedo.rgb = SpriteFrame::applyFlash( surface._albedo.rgb, context._user._flash );
    surface._normal     = context._normal;
    surface._roughness  = kRoughDielectricRoughness;
    surface._metallic   = kRoughDielectricMetallic;
    surface.setAlphaCutoff( material._alphaCutoff );
    return surface;
}

#include "material/material_shader_main.hlsli"

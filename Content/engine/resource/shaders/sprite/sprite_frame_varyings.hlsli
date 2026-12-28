// shader-syntax-check: not-standalone — 진입점이 조명 훅 매크로와 SW_MATERIAL_BEGIN 머티리얼 칸을 먼저 정의한 뒤 include 한다
/**
 * sprite_frame_varyings.hlsli — sprite_2d.hlsl · sprite_3d_lit.hlsl 이 함께 쓰는 사용자 보간 칸(프레임 UV · 색 · 번쩍임 · 프레임 사각형)과 그 채움 훅.
 *
 * material_shader.hlsli 는 `MaterialVaryings` 를 먼저 알아야 해서 이 파일이 구조체 · 뼈대 1단 include · 채움 함수를 차례로 둔다.
 * 진입점은 둘 대신 이 파일을 include 하고, 표면 훅 뒤에 material_shader_main.hlsli 를 include 한다.
 */

#ifndef SW_ENGINE_SPRITEFRAMEVARYINGS_HLSLI
#define SW_ENGINE_SPRITEFRAMEVARYINGS_HLSLI

#define SW_MATERIAL_CUSTOM_VARYINGS
struct MaterialVaryings
{
    float2 _frameUV   : TEXCOORD8;  // 인스턴스의 UV 사각형(아틀라스 프레임)이 들어간 UV
    float4 _tinted    : TEXCOORD9;  // 정점 색 × 인스턴스 색
    float4 _flash     : TEXCOORD10; // 인스턴스 사용자 값 1(타격 번쩍임)
    float4 _frameRect : TEXCOORD11;
};
#include "material/material_shader.hlsli"
#include "sprite/sprite_common.hlsli"

MaterialVaryings computeMaterialVaryings( VertexContext context )
{
    MaterialVaryings varyings;
    varyings._frameUV   = SpriteFrame::computeFrameUV( context );
    varyings._tinted    = SpriteFrame::computeTint( context );
    varyings._flash     = context._instance.getCustomData( 1u );
    varyings._frameRect = context._instance.computeUVRect();
    return varyings;
}

#endif // SW_ENGINE_SPRITEFRAMEVARYINGS_HLSLI

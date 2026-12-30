/**
 * gbuffer.hlsl — 머티리얼 셰이더가 없는 배치의 G버퍼 패스. 정점 색이 알베도, 거친 유전체다.
 *
 * 머티리얼 셰이더 뼈대(material_shader.hlsli · material_shader_main.hlsli)의 **머티리얼 없는 사용자**(SW_MATERIAL_NONE)다 — 머티리얼 구조체가 없고 표면 훅만 정의한다.
 * 정점 로드(VAT · 모프 · 스킨) · 위치 · 노멀 · G버퍼 서명 · 보기 모드는 뼈대가 한다(머티리얼 셰이더의 G버퍼 패스와 같은 코드다).
 */
#include "lighting/lighting.hlsli"

// 훅 선택(material_shader.hlsli) — 머티리얼 없음. 조명 훅이 G버퍼의 셰이딩 모델 번호를 정한다(PixelContext::getShadingModel): 조명 없음을 고르면 디퍼드 조명 패스가 알베도를 그대로 내
// 포워드(forward_lit.hlsl)와 그림이 갈린다.
#define SW_MATERIAL_NONE
#define SW_MATERIAL_DEFAULT_LIGHTING
#define SW_MATERIAL_DEFAULT_VARYINGS
#include "material/material_shader.hlsli"

MaterialSurface computeMaterialSurface( PixelContext context )
{
    MaterialSurface surface;
    surface._albedo    = context._color;
    surface._normal    = context._normal;
    surface._roughness = kRoughDielectricRoughness;
    surface._metallic  = kRoughDielectricMetallic;
    return surface;
}

#include "material/material_shader_main.hlsli"

/**
 * shadow_depth.hlsl — 머티리얼 셰이더가 없는 배치의 깊이 패스(그림자 `SW_PASS_SHADOW` · 깊이 프리패스 `SW_PASS_DEPTH_PREPASS`).
 *
 * 머티리얼 셰이더 뼈대(material_shader.hlsli · material_shader_main.hlsli)의 **머티리얼 없는 사용자**(SW_MATERIAL_NONE)다 — 훅을 하나도 정의하지 않는다.
 * 위치는 뼈대가 만든다: 그림자도 같은 정점(VAT · 모프 · 스킨)을 봐야 하고, 깊이 프리패스는 **카메라** 깊이를 기본 패스(forward_lit · gbuffer)와 같은 함수로
 * 내 LessEqual 을 통과한다(비트까지 같은 깊이 — 위치를 만드는 코드가 뼈대 한 곳뿐이다).
 * 그림자를 끈 머티리얼(MATERIAL_TAG_SHADOW_CAST_OFF)의 배치는 그림자 패스가 그리지 않는다(RenderPassTypeInfo::getDefaultMaterialFilter). 모양을 머티리얼 코드가 정하는 배치(알파 컷오프 · 변위 · 정점 변형)의 깊이는
 * 두 깊이 패스 모두 머티리얼 셰이더가 그린다(RenderPassTypeInfo::usesMaterialShaderForDepth).
 * 픽셀 스테이지는 등장 디더 변형에만 붙는다(RenderPassTypeInfo::needsFadeDitherPixelStage) — 기본 패스와 같은 픽셀을 버려 프리패스 · 그림자가 맞는다.
 */
#include "lighting/lighting.hlsli"

#define SW_MATERIAL_NONE
#define SW_MATERIAL_UNLIT
#define SW_MATERIAL_DEFAULT_VARYINGS
#include "material/material_shader.hlsli"

// 깊이 패스는 표면을 읽지 않는다(알파 컷오프는 머티리얼 셰이더의 몫이다) — 정의할 훅이 없다.

#include "material/material_shader_main.hlsli"

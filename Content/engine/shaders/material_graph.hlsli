/**
 * material_graph.hlsli — 머티리얼 그래프가 낸 셰이더의 1단: 뼈대 선택과 그래프 출력 형식. 생성된 셰이더는 칸 선언 뒤에 이 파일을, 평가 함수 뒤에 material_graph_main.hlsli 를 include 한다.
 *
 * 조명은 pbr_lit 과 같은 코드다(기본 PBR — material_shader_main.hlsli 의 `computeSelectedLighting`). 그래프가 적는 것은 표면 값뿐이고 패스 · 깊이 · 순열은 뼈대가 정한다.
 * 스위치: SW_MATERIAL_GRAPH_EMISSIVE — 자체 발광을 쓴다. 디퍼드에서는 G버퍼 패스가 장면 색에 미리 적는다(G버퍼 명세 판 3 — 포워드 전용이 아니다).
 *         SW_MATERIAL_GRAPH_HAIR — 출력 노드의 셰이딩 모델이 Hair 다(hair_shading.hlsli — Marschner 근사). 컴파일러가 칸 `_hairShift` · `_hairScatter` · `_hairStrandAxis`
 *         를 덧붙이고 표면 모델 Hair 를 적는다(모델이 MATERIAL_FORWARD_ONLY 를 낸다). 거칠기 핀이 세로 거칠기, 기본색 핀이 흡수 색이고 금속도는 쓰지 않는다. 가닥 방향은 정점 탄젠트(축 0) · 바이탄젠트(축 1)다.
 *         SW_MATERIAL_GRAPH_SHADING_MODEL · SW_MATERIAL_GRAPH_COAT_SHADING_MODEL — 겹 셰이딩 모델(Subsurface · Cloth · ClearCoat · Eye · ThinTranslucent · Anisotropic)의 G버퍼 번호.
 *         컴파일러가 lighting.hlsli 앞에 SW_SHADING_MODEL_LAYERED 와 엽 define 을 함께 적는다. appearance_lit.hlsl 과 같은 겹 BRDF 로 그리고, 엽 하나를 번호 + 사용자 칸 네 채널로
 *         G버퍼에 싣는다(디퍼드 그대로). ClearCoat 핀이 있는 픽셀만 코트판 번호를 쓴다. 덧붙임 핀(Specular · ClearCoat · SheenColor …)은 이 스위치가 있을 때만 칸이 있다.
 *         SW_MATERIAL_GRAPH_UNLIT — 셰이딩 모델 Unlit. 기본색 + 발광을 조명 없이 그린다(언리얼 Unlit 의 Emissive Color 자리).
 *         SW_MATERIAL_GRAPH_OCCLUSION — AmbientOcclusion 핀을 이었다. 앰비언트 · 프로브 빛에만 곱한다(SW_MATERIAL_OCCLUSION).
 *         SW_MATERIAL_GRAPH_OBJECT_POSITION — 평가 함수가 `context._user._objectPosition` 을 읽는다(ObjectPosition 노드). 정점이 오브젝트 원점을 보간 칸으로 넘긴다.
 */

#ifndef SW_ENGINE_MATERIALGRAPH_HLSLI
#define SW_ENGINE_MATERIALGRAPH_HLSLI

#if defined( SW_MATERIAL_GRAPH_HAIR )
    #define SW_MATERIAL_CUSTOM_LIGHTING // G버퍼 변형은 뼈대(material_shader.hlsli)가 멈춘다 — 셰이딩 훅이 없다
#elif defined( SW_MATERIAL_GRAPH_SHADING_MODEL )
    #define SW_MATERIAL_CUSTOM_LIGHTING
    #define SW_MATERIAL_CUSTOM_SHADING
#elif defined( SW_MATERIAL_GRAPH_UNLIT )
    #define SW_MATERIAL_UNLIT
#else
    #define SW_MATERIAL_DEFAULT_LIGHTING
#endif
#if defined( SW_MATERIAL_GRAPH_OCCLUSION )
    #define SW_MATERIAL_OCCLUSION
#endif
// ObjectPosition 노드를 쓴 그래프만 보간 칸 하나를 더 쓴다. 픽셀 단계는 인스턴스 버퍼를 읽지 못해서다(GL 은 구조 버퍼를 두 단계가 읽으면 링크를 거절한다 — binding.hlsli 9 절).
#if defined( SW_MATERIAL_GRAPH_OBJECT_POSITION )
    #define SW_MATERIAL_CUSTOM_VARYINGS
struct MaterialVaryings
{
    nointerpolation float3 _objectPosition : TEXCOORD8; // 인스턴스 월드 행렬의 이동 행
};
#else
    #define SW_MATERIAL_DEFAULT_VARYINGS
#endif
#if !defined( SW_PASS_SHADOW ) && !defined( SW_PASS_DEPTH_PREPASS )
    #define SW_MATERIAL_USES_TANGENT
#endif
#if defined( SW_MATERIAL_GRAPH_EMISSIVE )
    #define SW_MATERIAL_EMISSIVE
#endif
#include "material_shader.hlsli"
#include "normal_map.hlsli"
#include "material_functions.hlsli" // 함수 묶음 노드(SurfaceFunction::*) — MaterialGraphNodes.cpp 의 "Surface Function" 묶음

// 알파 컷오프의 깊이 패스에는 탄젠트 칸이 없다 — 그 패스는 표면의 알파만 읽어 이 값의 영향을 받지 않는다.
#if defined( SW_MATERIAL_USES_TANGENT )
    #define SW_MATERIAL_GRAPH_TANGENT( pixelContext ) pixelContext._tangent
#else
    #define SW_MATERIAL_GRAPH_TANGENT( pixelContext ) float4( 1.0f, 0.0f, 0.0f, 1.0f )
#endif

#if defined( SW_MATERIAL_GRAPH_OBJECT_POSITION )
MaterialVaryings computeMaterialVaryings( VertexContext context )
{
    MaterialVaryings varyings;
    varyings._objectPosition = context._instance._world[3].xyz; // 행 벡터 규약이라 넷째 행이 이동이다
    return varyings;
}
#endif

/** @brief 장면 깊이를 읽는 그래프 노드(DepthFade)의 식입니다. */
struct MaterialGraphDepth
{
    static float computeDepthFade( float3 worldPosition, float2 screenUv, float fadeDistance );
};

/**
 * @brief 이 픽셀 뒤 장면까지의 뷰 깊이 차를 @p fadeDistance 로 나눠 0..1 로 자른다(언리얼 DepthFade).
 * @details 장면 깊이 사본(SceneDepthCopy)은 반투명 앞에 뜬다. 사본이 걸리지 않은 패스(불투명 · G버퍼)는 1 이라 그림을 바꾸지 않는다.
 */
static float MaterialGraphDepth::computeDepthFade( float3 worldPosition, float2 screenUv, float fadeDistance )
{
    float fade = 1.0f;
    SW_BRANCH if ( g_SceneDepthCopyIndex != kInvalidIndex )
    {
        const float  sceneDepth = Bindless::sampleIndexWith( SW_ENGINE_ROLE( SceneDepthCopy ), SW_SAMPLER_POINT_CLAMP, screenUv ).r;
        const float3 scene      = Transform::computeWorldPositionFromDepth( screenUv, sceneDepth );
        fade                    = saturate( ( View::computeViewDepth( scene ) - View::computeViewDepth( worldPosition ) ) / max( fadeDistance, 1e-4f ) );
    }
    return fade;
}

/** @brief 그래프 출력 노드의 칸입니다. 이름은 노드 핀(`BaseColor` → `_baseColor`, `MaterialGraphNodes.cpp`)과 같다. */
struct MaterialGraphOutput
{
    float3 _baseColor;
    float  _metallic;
    float  _roughness;
    float3 _normal;
    float3 _emissive;
    float  _alpha;
#if defined( SW_MATERIAL_GRAPH_OCCLUSION )
    float _ambientOcclusion;
#endif
#if defined( SW_MATERIAL_GRAPH_SHADING_MODEL )
    float  _specular; ///< 유전체 F0 = 0.08 × 값(언리얼 Specular, 0.5 → 0.04)
    float  _clearCoat;
    float  _clearCoatRoughness;
    float3 _subsurfaceColor;   ///< 채널마다 감쌈(Subsurface · Eye 공막)
    float3 _transmissionColor; ///< 뒤에서 오는 빛의 색(Subsurface · ThinTranslucent)
    float  _transmissionWrap;
    float3 _sheenColor;
    float  _sheenRoughness;
    float  _cloth; ///< 0 이면 GGX 반사, 1 이면 시엔(언리얼 Cloth 핀)
    float  _anisotropy;
    float3 _tangent;
    float3 _irisNormal;
    float  _irisMask;
#endif
};

#endif // SW_ENGINE_MATERIALGRAPH_HLSLI

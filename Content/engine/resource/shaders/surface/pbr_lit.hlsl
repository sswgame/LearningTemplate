/**
 * @file pbr_lit.hlsl
 * @brief 텍스처 PBR 머티리얼 셰이더 — glTF 금속도 · 거칠기 머티리얼 그대로(알베도 · 노멀 · ORM 맵). 스캔 · 사진 기반 에셋(Poly Haven 등)이 쓴다.
 * @details 머티리얼 셰이더 뼈대(material_shader.hlsli · material_shader_main.hlsli)의 사용자다. `forward_lit.hlsl`(색 · 알베도 하나)과 조명 식이 같다(lighting.hlsli).
 *          ORM 맵은 glTF 배치다 — R 가림(AO) · G 거칠기 · B 금속도. 거칠기 · 금속도는 맵 × 머티리얼 값(glTF 의 factor)이다.
 *          `_worldTileSize` 가 0 보다 크면 메시 UV 대신 월드 좌표를 축 정렬로 투영한다(그 길이 m 마다 한 번 반복) — 늘린 큐브 · 평면(바닥 · 벽)이 늘어나지 않고 타일링된다
 *          (언리얼 WorldAlignedTexture 와 같은 생각, 축 하나만 골라 섞지는 않는다).
 *          머티리얼 define: `MATERIAL_ALPHA_CUTOFF`(glTF alphaMode MASK — 잎 · 꽃) · `MATERIAL_TWO_SIDED`(glTF doubleSided — 컬링은 PSO 변형이 끄고 뒷면 노멀은 뼈대가 뒤집는다) ·
 *          `MATERIAL_DISPLACEMENT`(높이 맵 변위 — 헐 · 도메인이 붙은 변형으로 윤곽까지 바뀐다, material_displacement.hlsli).
 *          변위가 없는 변형(GL · 웹 · 모바일)의 깊이감은 시차 오클루전(_parallaxHeightRatio — 같은 높이 맵)과 디테일 맵(_detailTiling)이 낸다(SurfaceFunction 시차 · 디테일 절).
 *          발광(_emissiveColor × _emissiveStrength × _emissiveMap)은 머티리얼의 surfaceModel 이 Emissive 일 때만 더한다. Lit 변형은 발광 텍스처를 읽지 않는다.
 *          출처: glTF 2.0 material.emissiveFactor · emissiveTexture, KHR_materials_emissive_strength(https://github.com/KhronosGroup/glTF).
 *          가림(ORM R)은 간접광(앰비언트 · 프로브)에만 든다(SW_MATERIAL_OCCLUSION — 직접광은 그림자가 가린다, 언리얼 · 유니티 · Godot 과 같다).
 */
#include "lighting/lighting.hlsli"

// pbr_material.material 의 프로퍼티 순서 · 타입과 1:1 이다(머티리얼 패커는 리플렉션 오프셋으로 채운다).
SW_MATERIAL_BEGIN
{
    float4 _color;
    float  _roughness;
    float  _metallic;
    float  _normalScale;
    float  _occlusionStrength;
    float  _worldTileSize;
    float  _alphaCutoff; // MATERIAL_ALPHA_CUTOFF 일 때 이 값보다 작은 알파를 버린다(glTF alphaMode MASK 의 alphaCutoff)
    uint   _albedoMap;
    uint   _normalMap;
    uint   _ormMap;
    // 변위(MATERIAL_DISPLACEMENT 일 때만 읽는다 — material_displacement.hlsli 머리말). 높이 맵 R 이 _displacementMidLevel 이면 제자리, 위는 노멀 방향으로 _displacementScale m 까지
    uint  _displacementMap;
    float _displacementScale;
    float _displacementMidLevel;
    float _tessellationDensity;   // 각 1 rad 당 분할 수 — 1 m 변을 10 m 에서 보면 0.1 rad × 밀도
    float _tessellationMaxFactor; // 변 계수 상한(64 이하)
    // 시차 오클루전(POM — 변위 높이 맵을 같이 읽는다, _displacementMidLevel 이 메시 면). 높이 비율 0 이면 끈다. MATERIAL_DISPLACEMENT 변형은 윤곽까지 바뀌므로 읽지 않는다
    float _parallaxHeightRatio; // 높이 1 의 깊이(UV 단위)
    float _parallaxMinSteps;    // 정면 걸음 수
    float _parallaxMaxSteps;    // 스치는 각 걸음 수(품질 Low · Medium 은 8 까지 — kParallaxStepCap)
    // 디테일 맵(배율 0 이면 끈다). 알베도는 선형 0.5 가 중립, 노멀은 바탕 노멀 위에 RNM 으로 얹는다
    uint  _detailAlbedoMap;
    uint  _detailNormalMap;
    float _detailTiling; // 디테일 UV = 메시 UV × 이 값
    float _detailAlbedoStrength;
    float _detailNormalScale;
    // 발광(surfaceModel Emissive 일 때만 읽는다). 텍스처가 없으면 흰색이라 색 × 세기다
    uint  _emissiveMap;
    float _emissiveStrength;
    // 구조체는 float4 여덟 개(128 바이트)다 — DX 의 촘촘한 간격과 GL std430 배열 간격이 같아야 한다(ShaderBindingValidator::validateStructuredElementLayouts). 칸을 더하면 16 의 배수로 채운다
    float4 _emissiveColor;
}
SW_MATERIAL_END

// 시차 걸음 수 상한(kParallaxStepCap)을 머티리얼 품질로 고른다. 품질 define 은 MATERIAL_QUALITY_SWITCH 를 적은 머티리얼에만 온다 — 빠뜨리면 모든 단계가 조용히 High 갈래라 쿠킹에서 멈춘다.
#if defined( MATERIAL_DOMAIN_SURFACE ) && !defined( MATERIAL_QUALITY_SWITCH )
    #error "pbr_lit.hlsl reads MATERIAL_QUALITY: list MATERIAL_QUALITY_SWITCH in the material's _alwaysDefines"
#endif

#define SW_MATERIAL_DEFAULT_LIGHTING
#define SW_MATERIAL_OCCLUSION
#if defined( MATERIAL_SURFACE_MODEL_EMISSIVE )
    #define SW_MATERIAL_EMISSIVE
#endif
#define SW_MATERIAL_DEFAULT_VARYINGS
#if !defined( SW_PASS_SHADOW ) && !defined( SW_PASS_DEPTH_PREPASS )
    #define SW_MATERIAL_USES_TANGENT
#endif
#include "common/normal_map.hlsli"
#include "material/material_functions.hlsli"
#include "material/material_shader.hlsli"

/**
 * @brief 월드 축 정렬 투영 UV 와 그 탄젠트입니다. 노멀이 가장 큰 축의 면에 투영하고, 벽은 위가 이미지 위다.
 * @details UV 는 3 축 투영과 같은 함수다(SurfaceFunction::computeTriplanarFaceUV — 여섯 면 모두 거울상이 아니다). 탄젠트는 그 UV 의 dP/du 다.
 *          탄젠트 손잡이는 메시와 같은 규약이다 — cross( N, T ) × w 가 -dP/dv(수면: UV = xz, T = +x, w = +1 — `WaterBodyComponent`).
 */
void computeWorldAlignedUV( float3 worldPosition, float3 normal, float tileSize, out float2 outUV, out float4 outTangent )
{
    const uint axis = SurfaceFunction::findDominantAxis( normal );
    outUV           = SurfaceFunction::computeTriplanarFaceUV( worldPosition, normal, axis ) / tileSize;
    outTangent      = SurfaceFunction::computeTriplanarFaceTangent( normal, axis );
}

/**
 * @brief 메시 UV 를 이 머티리얼이 텍스처를 읽을 자리로 옮깁니다(월드 축 정렬 투영 · 시차 오클루전). 표면과 발광이 같은 자리를 읽습니다.
 * @param outUVDx 시차로 옮기기 전 UV 의 화면 미분입니다(@p outUVDy 도).
 */
void applySurfaceUV( inout PixelContext inoutContext, out float2 outUVDx, out float2 outUVDy )
{
#if defined( SW_MATERIAL_USES_TANGENT )
    if ( inoutContext._material._worldTileSize > 0.0f )
        computeWorldAlignedUV( inoutContext._worldPosition, inoutContext._normal, inoutContext._material._worldTileSize, inoutContext._uv, inoutContext._tangent );
#endif
    // 머티리얼 값 분기 안의 읽기는 이 미분으로 고른다 — WGSL 은 비균일 흐름의 미분 · 암시 밉 읽기를 거절한다.
    outUVDx = ddx( inoutContext._uv );
    outUVDy = ddy( inoutContext._uv );
#if defined( SW_MATERIAL_USES_TANGENT ) && !defined( MATERIAL_DISPLACEMENT )
    if ( inoutContext._material._parallaxHeightRatio > 0.0f && inoutContext._material._displacementMap != kInvalidIndex )
    {
        const float3 tangentView = computeTangentView( View::computeToView( inoutContext._worldPosition ), inoutContext._normal, inoutContext._tangent );
        inoutContext._uv         = SurfaceFunction::computeParallaxOcclusionUV( inoutContext._material._displacementMap, inoutContext._uv, outUVDx, outUVDy, tangentView,
                                                                                inoutContext._material._parallaxHeightRatio, inoutContext._material._displacementMidLevel,
                                                                                inoutContext._material._parallaxMinSteps, inoutContext._material._parallaxMaxSteps );
    }
#endif
}

#if defined( SW_MATERIAL_EMISSIVE )
float3 computeMaterialEmissive( PixelContext context )
{
    float2 uvDx;
    float2 uvDy;
    applySurfaceUV( context, uvDx, uvDy );
    return context._material._emissiveColor.rgb * context._material._emissiveStrength * MaterialTexture::sampleIndex( context._material._emissiveMap, context._uv ).rgb;
}
#endif

MaterialSurface computeMaterialSurface( PixelContext context )
{
    float2 uvDx;
    float2 uvDy;
    applySurfaceUV( context, uvDx, uvDy );
    const float4 albedoTexture = MaterialTexture::sampleIndex( context._material._albedoMap, context._uv );
    // ORM 이 없으면(kInvalidIndex · bindless 에뮬 백엔드) 흰색이라 가림 1 · 거칠기 · 금속도는 머티리얼 값 그대로다.
    const float3 orm       = MaterialTexture::sampleIndex( context._material._ormMap, context._uv ).rgb;
    const float  occlusion = lerp( 1.0f, orm.r, saturate( context._material._occlusionStrength ) );

    MaterialSurface surface;
    surface._albedo = context._color * context._material._color * albedoTexture;
    surface.setOcclusion( occlusion );
    surface._normal          = context.computeMappedNormal( context._material._normalMap, context._material._normalScale, context._uv );
    const float detailTiling = context._material._detailTiling;
    if ( detailTiling > 0.0f )
    {
        const float2 detailUV = context._uv * detailTiling;
        const float3 detail   = MaterialTexture::sampleGrad( context._material._detailAlbedoMap, detailUV, uvDx * detailTiling, uvDy * detailTiling ).rgb;
        const float  strength = context._material._detailAlbedoMap == kInvalidIndex ? 0.0f : context._material._detailAlbedoStrength; // 없는 맵은 흰색이라 두 배로 밝아진다
        surface._albedo.rgb   = SurfaceFunction::blendDetailAlbedo( surface._albedo.rgb, detail, strength );
#if defined( SW_MATERIAL_USES_TANGENT )
        // 바탕 노멀을 탄젠트 공간에서 다시 읽어 RNM 으로 섞는다(applyNormalMap 은 분기 밖이라 암시 밉 읽기 그대로 둔다).
        const uint   normalMap   = context._material._normalMap;
        const float3 baseNormal  = normalMap == kInvalidIndex
                                     ? float3( 0.0f, 0.0f, 1.0f )
                                     : decodeTangentNormal( MaterialTexture::sampleGrad( normalMap, context._uv, uvDx, uvDy ), context._material._normalScale );
        const float3 detailTexel = decodeTangentNormal( MaterialTexture::sampleGrad( context._material._detailNormalMap, detailUV, uvDx * detailTiling, uvDy * detailTiling ),
                                                        context._material._detailNormalScale );
        const float3 blended     = SurfaceFunction::blendNormalRNM( normalize( baseNormal ), normalize( detailTexel ) );
        surface._normal          = context._material._detailNormalMap == kInvalidIndex ? surface._normal : transformTangentNormal( blended, context._normal, context._tangent );
#endif
    }
    surface._roughness = saturate( orm.g * context._material._roughness );
    surface._metallic  = saturate( orm.b * context._material._metallic );
    surface.setAlphaCutoff( context._material._alphaCutoff ); // 알파 컷오프 머티리얼만 싣는다 — 깊이 · 본 패스가 같은 값으로 오린다
    return surface;
}

#include "material/material_shader_main.hlsli"

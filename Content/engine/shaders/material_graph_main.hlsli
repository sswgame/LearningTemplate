/**
 * material_graph_main.hlsli — 머티리얼 그래프가 낸 셰이더의 2단: 그래프 평가(`evaluateMaterialGraph`)를 뼈대의 훅으로 잇는다. 생성된 셰이더의 맨 끝에서 include 한다.
 */

#ifndef SW_ENGINE_MATERIALGRAPHMAIN_HLSLI
#define SW_ENGINE_MATERIALGRAPHMAIN_HLSLI

MaterialSurface computeMaterialSurface( PixelContext context )
{
    const MaterialGraphOutput graph = evaluateMaterialGraph( context );
    MaterialSurface           surface;
    surface._albedo    = float4( graph._baseColor, graph._alpha );
    surface._normal    = graph._normal;
    surface._roughness = saturate( graph._roughness );
    surface._metallic  = saturate( graph._metallic );
    surface.setAlphaCutoff( context._material._alphaCutoff ); // 알파 컷오프 머티리얼만 싣는다 — 깊이 · 본 패스가 같은 값으로 오린다
#if defined( SW_MATERIAL_GRAPH_OCCLUSION )
    surface.setOcclusion( saturate( graph._ambientOcclusion ) );
#endif
#if defined( SW_MATERIAL_GRAPH_UNLIT )
    surface._albedo.rgb += graph._emissive; // 조명 훅이 알베도를 그대로 낸다
#endif
    return surface;
}

#if defined( SW_MATERIAL_GRAPH_SHADING_MODEL )
/** @brief 겹 셰이딩 모델 — 그래프 출력을 겹 BRDF 와 G버퍼 사용자 칸으로 옮긴다. 칸의 뜻은 shading_model_ids.hlsli 표이고 appearance_lit.hlsl 과 같은 묶음이다. */
struct MaterialGraphLobes
{
    static bool hasStoredCoat( MaterialGraphOutput graph ); // 코트 칸에 실을 만큼 코트가 있는지(8 비트 칸의 반 단계)
    static SurfaceBRDF makeBRDF( PixelContext context, MaterialSurface surface, MaterialGraphOutput graph );
    static float4 computeCustomData( MaterialGraphOutput graph );
};

static bool MaterialGraphLobes::hasStoredCoat( MaterialGraphOutput graph )
{
    return saturate( graph._clearCoat ) > 0.5f / 255.0f;
}

/** @brief 꺼진 엽(define 없음)의 설정은 부르지 않는다 — 투과 설정은 빛 받는 범위를 넓혀 다른 모델의 그림을 바꾼다. */
static SurfaceBRDF MaterialGraphLobes::makeBRDF( PixelContext context, MaterialSurface surface, MaterialGraphOutput graph )
{
    const float3 albedo      = ViewMode::overrideLightingAlbedo( surface._albedo.rgb );
    SurfaceBRDF  brdf        = SurfaceBRDF::makePBR( albedo, context._worldPosition, surface._normal, surface._roughness, surface._metallic );
    const float  dielectric  = 0.08f * saturate( graph._specular );
    brdf._pbr._specularColor = lerp( float3( dielectric, dielectric, dielectric ), albedo, surface._metallic );
    brdf._occlusion          = surface.getOcclusion();
    brdf.setCoat( graph._clearCoat, graph._clearCoatRoughness );
    #if defined( MATERIAL_LOBE_SHEEN )
    brdf.setSheen( graph._sheenColor, graph._sheenRoughness, graph._cloth );
    #endif
    #if defined( MATERIAL_LOBE_SUBSURFACE )
    brdf.setSubsurface( graph._subsurfaceColor );
    #endif
    #if defined( MATERIAL_LOBE_TRANSMISSION )
    brdf.setTransmission( graph._transmissionColor, graph._transmissionWrap );
    #endif
    #if defined( MATERIAL_LOBE_ANISOTROPY )
    brdf.setAnisotropy( graph._tangent, graph._anisotropy );
    #endif
    #if defined( MATERIAL_LOBE_IRIS )
    brdf.setIris( normalize( graph._irisNormal ), graph._irisMask );
    #endif
    return brdf;
}

    #if SW_MATERIAL_GRAPH_SHADING_MODEL == SW_SHADING_MODEL_ID_EYE
static float4 MaterialGraphLobes::computeCustomData( MaterialGraphOutput graph )
{
    // 홍채 픽셀은 산란 자리에 홍채 노멀을 싣는다(홍채는 산란하지 않는다).
    const float  irisMask = saturate( graph._irisMask );
    const float4 iris     = float4( SurfaceShading::packCoat( saturate( graph._clearCoat ), graph._clearCoatRoughness ), Octahedral::encode( normalize( graph._irisNormal ) ) * 0.5f + 0.5f, irisMask );
    return irisMask > 0.5f / 255.0f ? iris : float4( saturate( graph._clearCoat ), saturate( graph._clearCoatRoughness ), graph._subsurfaceColor.r, 0.0f );
}
    #elif SW_MATERIAL_GRAPH_SHADING_MODEL == SW_SHADING_MODEL_ID_SUBSURFACE
static float4 MaterialGraphLobes::computeCustomData( MaterialGraphOutput graph )
{
    // 디퍼드는 투과 색을 알베도 × 세기로 푼다(deferred_lighting.hlsl). 세기는 투과 색의 가장 밝은 채널이다.
    const float3 wrap         = max( graph._subsurfaceColor, float3( 0.0f, 0.0f, 0.0f ) );
    const float  transmission = SurfaceShading::findBrightest( graph._transmissionColor );
    const float4 coated       = float4( SurfaceShading::findBrightest( wrap ), SurfaceShading::packChroma( wrap ), saturate( graph._clearCoat ),
                                        SurfaceShading::packPair( SurfaceShading::packCoatRoughness( graph._clearCoatRoughness ), transmission ) );
    return MaterialGraphLobes::hasStoredCoat( graph ) ? coated : float4( wrap, transmission );
}
    #elif SW_MATERIAL_GRAPH_SHADING_MODEL == SW_SHADING_MODEL_ID_CLOTH
static float4 MaterialGraphLobes::computeCustomData( MaterialGraphOutput graph )
{
    const float  sheenPair = SurfaceShading::packPair( saturate( graph._sheenRoughness ), saturate( graph._cloth ) );
    const float4 coated    = float4( SurfaceShading::findBrightest( graph._sheenColor ), SurfaceShading::packChroma( graph._sheenColor ), sheenPair,
                                     SurfaceShading::packCoat( saturate( graph._clearCoat ), graph._clearCoatRoughness ) );
    return MaterialGraphLobes::hasStoredCoat( graph ) ? coated : float4( graph._sheenColor, sheenPair );
}
    #elif SW_MATERIAL_GRAPH_SHADING_MODEL == SW_SHADING_MODEL_ID_ANISOTROPIC
static float4 MaterialGraphLobes::computeCustomData( MaterialGraphOutput graph )
{
    const float coat = MaterialGraphLobes::hasStoredCoat( graph ) ? SurfaceShading::packCoat( saturate( graph._clearCoat ), graph._clearCoatRoughness ) : 0.0f;
    return float4( Octahedral::encode( normalize( graph._tangent ) ) * 0.5f + 0.5f, clamp( graph._anisotropy, -1.0f, 1.0f ) * 0.5f + 0.5f, coat );
}
    #elif SW_MATERIAL_GRAPH_SHADING_MODEL == SW_SHADING_MODEL_ID_THIN_TRANSLUCENT
static float4 MaterialGraphLobes::computeCustomData( MaterialGraphOutput graph )
{
    const float  wrap   = saturate( graph._transmissionWrap );
    const float4 coated = float4( SurfaceShading::findBrightest( graph._transmissionColor ), SurfaceShading::packChroma( graph._transmissionColor ),
                                  SurfaceShading::packCoat( saturate( graph._clearCoat ), graph._clearCoatRoughness ), wrap );
    return MaterialGraphLobes::hasStoredCoat( graph ) ? coated : float4( graph._transmissionColor, wrap );
}
    #elif SW_MATERIAL_GRAPH_SHADING_MODEL == SW_SHADING_MODEL_ID_CLEAR_COAT
static float4 MaterialGraphLobes::computeCustomData( MaterialGraphOutput graph )
{
    return float4( saturate( graph._clearCoat ), saturate( graph._clearCoatRoughness ), 0.0f, 0.0f );
}
    #else
        #error "SW_MATERIAL_GRAPH_SHADING_MODEL names a model without a G-buffer encoding here (MaterialGraphCompileResult.cpp kArrShadingModel)"
    #endif

/** @brief G버퍼 셰이딩 값 — 번호(코트가 있는 픽셀은 코트판) · 사용자 칸 · 반사율 · 발광. */
SurfaceShading computeMaterialShading( PixelContext context, MaterialSurface surface )
{
    const MaterialGraphOutput graph   = evaluateMaterialGraph( context );
    SurfaceShading            shading = SurfaceShading::make( MaterialGraphLobes::hasStoredCoat( graph ) ? SW_MATERIAL_GRAPH_COAT_SHADING_MODEL : SW_MATERIAL_GRAPH_SHADING_MODEL );
    shading._specular                 = saturate( graph._specular );
    shading._customData               = MaterialGraphLobes::computeCustomData( graph );
    shading._emissive                 = graph._emissive;
    return shading;
}

    #if SW_VIEWMODE_SKIPS_LIGHTING
float4 computeMaterialLighting( PixelContext context, MaterialSurface surface )
{
    return surface._albedo; // 보기 모드 Unlit — 조명 · 그림자 없이 표면 색
}
    #else
float4 computeMaterialLighting( PixelContext context, MaterialSurface surface )
{
    const MaterialGraphOutput graph  = evaluateMaterialGraph( context );
    const SurfaceBRDF         brdf   = MaterialGraphLobes::makeBRDF( context, surface, graph );
    const float               shadow = Shadow::sampleAtWorld( context._worldPosition, surface._normal );
    return float4( brdf.shadeLights( context._worldPosition, shadow ) + graph._emissive, surface._albedo.a );
}
    #endif
#endif

#if defined( SW_MATERIAL_EMISSIVE )
float3 computeMaterialEmissive( PixelContext context )
{
    const MaterialGraphOutput graph = evaluateMaterialGraph( context );
    return graph._emissive;
}
#endif

#if defined( SW_MATERIAL_GRAPH_HAIR )
    #include "hair_shading.hlsli"
    // 깊이 패스에는 탄젠트 칸이 없고 조명 훅도 부르지 않는다 — 가닥 방향을 읽는 몸통은 색 패스에만 둔다.
    #if !defined( SW_MATERIAL_USES_TANGENT )
float4 computeMaterialLighting( PixelContext context, MaterialSurface surface )
{
    return surface._albedo;
}
    #elif SW_VIEWMODE_SKIPS_LIGHTING
float4 computeMaterialLighting( PixelContext context, MaterialSurface surface )
{
    return surface._albedo;
}
    #else
/** @brief 셰이딩 모델 Hair 의 조명 — hair.hlsl 과 같은 빛 고리(앰비언트 한 번 + 빛마다 R · TT · TRT + 다중 산란)다. 자체 발광 핀이 있으면 더한다. */
float4 computeMaterialLighting( PixelContext context, MaterialSurface surface )
{
    const float3 albedo   = ViewMode::overrideLightingAlbedo( surface._albedo.rgb );
    const float3 tangentU = context._tangent.xyz;
    const float3 tangentV = -cross( context._normal, tangentU ) * CommonMath::computeBitangentSign( context._tangent.w ); // 메시 규약: cross( N, T ) × w = −dP/dv

    HairSurface hair;
    hair._baseColor = albedo;
    hair._roughness = surface._roughness;
    hair._shift     = context._material._hairShift;
    hair._specular  = 1.0f;
    hair._scatter   = context._material._hairScatter;
    hair._tangent   = normalize( context._material._hairStrandAxis > 0.5f ? tangentV : tangentU );

    float3 color = HairShading::shadeLights( hair, context._worldPosition, surface._normal, context._renderLayerMask );
        #if defined( SW_MATERIAL_GRAPH_EMISSIVE )
    color += computeMaterialEmissive( context );
        #endif
    return float4( color, surface._albedo.a );
}
    #endif
#endif

#include "material_shader_main.hlsli"

#endif // SW_ENGINE_MATERIALGRAPHMAIN_HLSLI

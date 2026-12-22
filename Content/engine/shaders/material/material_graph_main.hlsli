// shader-syntax-check: not-standalone — 머티리얼 그래프 뼈대의 진입점 몸통이라 생성 소스가 material_graph.hlsli 와 그래프 출력을 먼저 둔다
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
/** @brief 겹 셰이딩 모델 — 그래프 출력을 겹 BRDF 와 G버퍼 엽 값으로 옮긴다. 사용자 칸 묶기는 appearance_lit.hlsl 과 같은 SurfaceShading::makeLayered 다. */
struct MaterialGraphLobes
{
    static SurfaceBRDF  makeBRDF( PixelContext context, MaterialSurface surface, MaterialGraphOutput graph );
    static GBufferLobes makeLobes( MaterialGraphOutput graph );
};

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

/** @brief 그래프 핀 값을 G버퍼 엽 값으로 — 핀은 범위가 열려 있어 여기서 saturate · normalize 한다. 모델이 읽지 않는 엽도 채운다(묶기가 번호로 고른다). */
static GBufferLobes MaterialGraphLobes::makeLobes( MaterialGraphOutput graph )
{
    GBufferLobes lobes       = GBufferLobes::make();
    lobes._coatWeight        = saturate( graph._clearCoat );
    lobes._coatRoughness     = graph._clearCoatRoughness;
    lobes._subsurfaceWrap    = max( graph._subsurfaceColor, float3( 0.0f, 0.0f, 0.0f ) );
    lobes._transmissionColor = graph._transmissionColor;
    lobes._transmissionWrap  = saturate( graph._transmissionWrap );
    lobes._sheenColor        = graph._sheenColor;
    lobes._sheenRoughness    = saturate( graph._sheenRoughness );
    lobes._sheenWeight       = saturate( graph._cloth );
    lobes._tangent           = normalize( graph._tangent );
    lobes._anisotropy        = clamp( graph._anisotropy, -1.0f, 1.0f );
    lobes._irisNormal        = normalize( graph._irisNormal );
    lobes._irisWeight        = saturate( graph._irisMask );
    return lobes;
}

/** @brief G버퍼 셰이딩 값 — 번호(코트가 있는 픽셀은 코트판) · 사용자 칸 · 반사율 · 발광. */
SurfaceShading computeMaterialShading( PixelContext context, MaterialSurface surface )
{
    const MaterialGraphOutput graph   = evaluateMaterialGraph( context );
    SurfaceShading            shading = SurfaceShading::makeLayered( SW_MATERIAL_GRAPH_SHADING_MODEL, SW_MATERIAL_GRAPH_COAT_SHADING_MODEL, context._lightingChannels, MaterialGraphLobes::makeLobes( graph ) );
    shading._specular                 = saturate( graph._specular );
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
    return float4( brdf.shadeLights( context._worldPosition, shadow, context._lightingChannels ) + graph._emissive, surface._albedo.a );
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

    float3 color = HairShading::shadeLights( hair, context._worldPosition, surface._normal, surface.getOcclusion(), context._lightingChannels );
        #if defined( SW_MATERIAL_GRAPH_EMISSIVE )
    color += computeMaterialEmissive( context );
        #endif
    return float4( color, surface._albedo.a );
}
    #endif
#endif

#include "material/material_shader_main.hlsli"

#endif // SW_ENGINE_MATERIALGRAPHMAIN_HLSLI

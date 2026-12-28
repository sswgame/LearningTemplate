/**
 * @file forward_lit.hlsl
 * @brief 기본 PBR 머티리얼 셰이더 — 정점 색 × 머티리얼 색 × 알베도 텍스처를 금속도 · 거칠기 PBR 로 비춘다.
 * @details 머티리얼 셰이더 뼈대(material_shader.hlsli · material_shader_main.hlsli)의 사용자다. 이 파일은 훅만 정의한다.
 *          정점 변형 · 그림자 · 깊이 패스 · G버퍼 서명 · 보기 모드 · 반투명 알파는 뼈대가 한다.
 *          조명은 뼈대의 기본 PBR 이다(디퍼드 조명 패스와 같은 식).
 *          머티리얼 define: `MATERIAL_WORLD_UV`(월드 좌표 트라이플래너 UV — 블록아웃용) · `MATERIAL_BLEND_TRANSLUCENT`(반투명, 머티리얼 alphaMode="Blend" 와 짝).
 *          `MATERIAL_UV_OFFSET`(알베도 UV 이동 `_uvOffset` — 벨트. 값은 컴포넌트가 인스턴스로 준다) · `MATERIAL_TEAM_MASK`(`_color` 를 팀 색 마스크에만).
 *          알파 컷오프는 이 셰이더에 없다(`MATERIAL_ALPHA_CUTOFF` 는 `#error`) — 컷오프 프로퍼티가 필요하면 머티리얼 구조체에 더하고 표면 훅이 채운다.
 */
#include "lighting/lighting.hlsli"

// default_material.material 의 프로퍼티 순서·타입과 1:1 (color/roughness/metallic/albedoMap). 머티리얼 패커는
// 리플렉션 오프셋(StructuredBuffer 원소 레이아웃)으로 채우므로 여기 순서를 바꾸면 에셋도 같이 바꿔야 한다.
// 금속도 · 거칠기는 PBR 조명 식(lighting.hlsli Lighting::shadeLights)과 G버퍼 머티리얼 칸(SurfaceOutput::store)이 읽는다.
SW_MATERIAL_BEGIN
{
    float4 _color;
    float  _roughness;
    float  _metallic;
    uint   _albedoMap;
    // 원소 크기를 16 의 배수로 — DX 의 촘촘한 간격과 GL std430 배열 간격이 같아야 한다(ShaderBindingValidator::validateStructuredElementLayouts). 머티리얼 속성이 아니다
    SW_MATERIAL_PADDING( 0 );
#if defined( MATERIAL_UV_OFFSET )
    // 알베도 UV 이동(벨트 흐름). 시간이 아니라 컴포넌트가 실제 이동 거리로 준다. std430 의 float2 는 8 바이트 정렬이라 이 자리(32)에 둔다
    float2 _uvOffset;
    SW_MATERIAL_PADDING( 1 );
    SW_MATERIAL_PADDING( 2 );
#endif
#if defined( MATERIAL_TEAM_MASK )
    // 팀 색 마스크(StarCraft · Age of Empires 의 팀 색 자리). `_color`(팀 색)는 마스크가 고른 곳을 덮고, 나머지는 정점 색 × lerp( `_neutralColor`, `_color`, `_teamBaseWeight` ) 다.
    // 마스크 = `_teamMaskMap`(r, 없으면 1) × 정점 색이 `_teamKeyColor` 에서 `_teamKeyTolerance` 안(허용치 0 이면 1). UV 가 팀 색 자리를 못 나누는 모델은 강조 파트의 색으로 고른다.
    float4 _neutralColor;
    float4 _teamKeyColor;
    uint   _teamMaskMap;
    float  _teamKeyTolerance;
    float  _teamBaseWeight;
    SW_MATERIAL_PADDING( 3 );
#endif
}
SW_MATERIAL_END

#if defined( MATERIAL_ALPHA_CUTOFF )
    #error "forward_lit.hlsl has no alpha cutoff property (MaterialSurface._alphaCutoff) — add one to the material struct and fill it in computeMaterialSurface"
#endif

#define SW_MATERIAL_DEFAULT_LIGHTING
#define SW_MATERIAL_DEFAULT_VARYINGS
#include "material/material_functions.hlsli"
#include "material/material_shader.hlsli"

#if defined( MATERIAL_WORLD_UV )
// 월드 좌표 UV(트라이플래너) — 메시 UV 대신 월드 위치로 텍스처를 읽는다. 텍스처 한 장이 1 m 이고 면의 방향(노멀)에 따라 세 축 투영을 섞는다.
// 언리얼 WorldGridMaterial 과 같은 블록아웃용이다 — 메시 크기와 상관없이 한 칸이 1 m 라 거리 · 높이를 눈으로 잴 수 있다(prototypegrid_*.material).
static const float kWorldUVTilesPerMeter = 1.0f;
static const float kTriplanarSharpness   = 4.0f; // 노멀 성분의 거듭제곱 — 클수록 축 사이 섞이는 띠가 좁다
float4             sampleWorldTriplanar( uint textureIndex, float3 worldPosition, float3 worldNormal )
{
    float3 weight = pow( abs( worldNormal ), kTriplanarSharpness );
    weight /= max( weight.x + weight.y + weight.z, 1e-4f );
    const float3 scaledPosition = worldPosition * kWorldUVTilesPerMeter;
    // 면마다 거울상이 아닌 UV(옆면은 위가 텍스처 위) — SurfaceFunction::sampleTriplanar 와 같은 투영이다.
    return SurfaceFunction::sampleTriplanar( textureIndex, scaledPosition, worldNormal, weight, 1.0f );
}

float4 sampleSurfaceTexture( PixelContext context )
{
    return sampleWorldTriplanar( context._material._albedoMap, context._worldPosition, context._normal );
}
#else
float4 sampleSurfaceTexture( PixelContext context )
{
    #if defined( MATERIAL_UV_OFFSET )
    return MaterialTexture::sampleIndex( context._material._albedoMap, context._uv + context._material._uvOffset );
    #else
    return MaterialTexture::sampleIndex( context._material._albedoMap, context._uv );
    #endif
}
#endif

MaterialSurface computeMaterialSurface( PixelContext context )
{
    // 정점 색 x 머티리얼 색 x 알베도 텍스처. 텍스처 인덱스가 없거나(kInvalidIndex) 백엔드가 bindless 에뮬(DX11/GL)이면 흰색이 곱해진다 —
    // 자세한 이유는 binding.hlsli 의 MaterialTexture::sampleIndex 주석 참고.
    const float4    surfaceTexture = sampleSurfaceTexture( context );
    MaterialSurface surface;
#if defined( MATERIAL_TEAM_MASK )
    const float  tolerance  = context._material._teamKeyTolerance;
    const float  keyMatch   = ( tolerance > 0.0f ) ? step( distance( context._color.rgb, context._material._teamKeyColor.rgb ), tolerance ) : 1.0f;
    const float  teamWeight = keyMatch * MaterialTexture::sampleIndex( context._material._teamMaskMap, context._uv ).r;
    const float4 baseColor  = context._color * lerp( context._material._neutralColor, context._material._color, context._material._teamBaseWeight );
    surface._albedo         = lerp( baseColor, context._material._color, teamWeight ) * surfaceTexture;
#else
    surface._albedo = context._color * context._material._color * surfaceTexture;
#endif
    surface._normal    = context._normal;
    surface._roughness = context._material._roughness;
    surface._metallic  = context._material._metallic;
    return surface;
}

#include "material/material_shader_main.hlsli"

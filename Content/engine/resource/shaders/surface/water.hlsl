/**
 * water.hlsl — 물(WaterBodyComponent). 거스트너 파도로 정점을 옮기고, 깊이 색 · 프레넬 반사(화면 공간 반사 → 반사 프로브 → 스카이 라이트, 하늘이 없으면 Sky Color) · 주광 반사광 · 잔물결 ·
 * 물가 · 물마루 거품으로 칠한다.
 *
 * 머티리얼 셰이더 뼈대(material_shader.hlsli · material_shader_main.hlsli)의 사용자다. 이 파일은 월드 위치 오프셋(파도) · 사용자 보간 칸 · 표면 · 조명 훅만
 * 정의한다. 위치는 뼈대가 만든다 — 파도는 오프셋으로만 준다(물은 MATERIAL_VERTEX_DEFORM 을 가진다).
 *
 * 머티리얼은 **정점 셰이더만** 읽는다 — GL(ARB_gl_spirv)은 구조버퍼를 정점 · 픽셀 두 단계에서 읽으면 링크를 거절한다. 픽셀이 필요한 값은
 * 사용자 보간 칸으로 넘긴다. 굴절은 반투명 앞에 떠 둔 장면 색 사본(`g_SceneColorCopyIndex` — 파이프라인의 SceneColorCopy 패스)을 파도 노멀로 비껴 읽고,
 * 화면 공간 두께는 장면 깊이 사본(`g_SceneDepthCopyIndex` — SceneDepthCopy 패스)에서 구한다. 사본이 걸리지 않은 파이프라인(2D 등)은 굴절 없이 알파 블렌드이고,
 * 깊이 사본만 없으면 두께는 컴포넌트가 지형에서 재어 정점 색 알파에 구워 둔 깊이(m)를 쓴다. 정점 색 rg 는 강의 흐름 방향 × 급류 배율(호수는 0, 속력 · 호수 속도는 _waveParams),
 * b 는 급류 · 낙수의 거친 정도(0..1 — 거품을 세우고 잔물결을 키운다)다.
 */
#define SW_EXTRA_ENGINE_TEXTURE_COUNT 2 // 표면 변형 층 · 잔물결
#include "lighting/lighting.hlsli"

// 보기 모드 Roughness · Metallic 이 보이는 값 — 물은 매끈한 유전체다.
static const float kSurfaceRoughness = 0.0f;
static const float kSurfaceMetallic  = 0.0f;
// 물 몸통(Lighting::shadeLights)의 거칠기 — 몸통은 확산만 받고 반사는 프레넬 · 주광 반사가 따로 한다(같은 빛이 두 번 반짝이지 않게 가장 거친 값).
static const float kBodyRoughness = 1.0f;
// 물의 수직 반사율(굴절률 1.33).
static const float kWaterF0 = 0.02f;
// 주광 반짝임의 지각 거칠기 — 블린-퐁 지수 180 과 엽 폭이 같은 GGX α = √(2 / (180 + 2)) ≈ 0.105 의 제곱근이다. 0 이면 해가 점 하나로 줄어 반짝임이 사라진다.
static const float kGlintRoughness = 0.32f;
// 굴절 — 파도 노멀의 xz 를 화면 uv 오프셋으로 쓰는 세기(uv 단위)와, 그 오프셋이 다 차는 물 두께(m). 얕은 물가는 오프셋이 0 에 가까워 가장자리가 튀지 않는다.
static const float kRefractionStrength  = 0.05f;
static const float kRefractionFullDepth = 1.5f;
// 물이 장면을 가리는 정도 = 1 - exp(-두께 × 이 값). 깊이 사본이 걸려 장면까지의 실제 두께를 알 때만 쓴다(1/m).
static const float kAbsorptionPerMeter = 0.8f;
// 깊이 비교의 여유(장치 깊이) — 물 표면과 같은 깊이의 장면(물가에 닿은 바닥)을 물 앞으로 오판하지 않는다.
static const float kDepthCompareBias = 1e-5f;
// 물마루 거품 — 파도 수평 변위의 야코비안(Gerstner::computeFolding)이 Start 아래로 내려가면 거품이 생기고 Full 에서 다 찬다.
// 가파름 합 1 의 파도에서 가장 모인 물마루가 0 근처라 그 아래 절반쯤에서 거품이 선다.
static const float kCrestFoamStart = 0.6f;
static const float kCrestFoamFull  = 0.25f;
// 거품 끊기 노이즈 — 월드 m 당 칸 수와 시간 축 속도(1/s). 노이즈가 문턱을 흔들어 거품 양이 적은 가장자리부터 조각난다.
static const float kFoamNoiseScale    = 1.6f;
static const float kFoamNoiseSpeed    = 0.35f;
static const float kFoamNoiseSoftness = 0.35f;
// 무늬 흐름 — 속도는 물 컴포넌트의 흐름(_waveParams, 부력과 같은 값)이고 아래는 흐름 맵 주기(s)다. 흐름은 굽이마다 달라 `위치 - 흐름 × 시간` 은 무늬가 끝없이 찢어진다.
// 두 표본의 간격(속도 × 주기 / 2)이 가장 짧은 물결의 반파장(약 0.54 m)에 닿으면 서로 지워, 기준 속도(m/s)보다 빠른 물은 주기를 줄인다. 위상 노이즈(1/m)는 약해지는 순간이 화면 전체에 동시에 오지 않게 한다.
static const float kFlowReferenceSpeed  = 0.8f;
static const float kFlowCycleSeconds    = 1.0f;
static const float kFlowPhaseNoiseScale = 0.1f;
// 머티리얼 품질 Low · Medium(모바일 판)은 화면 공간 반사를 건너뛰고 반사 프로브 · 하늘만 읽는다. 거품 노이즈 옥타브도 줄인다.
// 품질 define 은 MATERIAL_QUALITY_SWITCH 를 적은 머티리얼에만 온다 — 빠뜨리면 모든 단계가 조용히 High 갈래라 쿠킹에서 멈춘다.
#if defined( MATERIAL_DOMAIN_SURFACE ) && !defined( MATERIAL_QUALITY_SWITCH )
    #error "water.hlsl reads MATERIAL_QUALITY: list MATERIAL_QUALITY_SWITCH in the material's _alwaysDefines"
#endif
#if defined( MATERIAL_QUALITY ) && MATERIAL_QUALITY <= 1
    #define SW_WATER_SCREEN_REFLECTION 0
static const uint kFoamNoiseOctaves = 2u; // 1 이면 FXC 가 computeFbm 의 [loop] 를 한 번 도는 고리로 경고한다(X3557)
#else
    #define SW_WATER_SCREEN_REFLECTION 1
static const uint kFoamNoiseOctaves = 3u;
#endif
// 화면 공간 반사 — 반사 광선을 월드에서 걸으며 장면 깊이 사본과 만나는 자리를 찾는다. 걸음은 제곱으로 늘어 가까운 곳이 촘촘하다.
static const uint  kReflectionTraceSteps    = 16u;
static const uint  kReflectionRefineSteps   = 4u;
static const float kReflectionTraceDistance = 40.0f; // m
static const float kReflectionHitThickness  = 0.5f;  // m — 걸음 길이가 더 길면 걸음 길이를 쓴다(얇은 물체를 건너뛰지 않게)
static const float kReflectionEdgeFade      = 0.1f;  // 화면 가장자리에서 반사가 옅어지는 폭(uv)
#include "common/mask_volume.hlsli"
#include "scene/scene_refraction.hlsli"
#include "surface/gerstner.hlsli"
#include "surface/surface_deform_layer.hlsli"
#include "water/water_ripple.hlsli"

// water.material 의 프로퍼티와 같은 이름 · 타입이다.
SW_MATERIAL_BEGIN
{
    float4 _wave0;
    float4 _wave1;
    float4 _wave2;
    float4 _wave3;
    float4 _waterParams; // x = 파도 시간, y = 깊은 색이 다 차는 깊이, z = 거품 폭, w = 잔물결 세기
    float4 _shallowColor;
    float4 _deepColor;
    float4 _skyColor;
    float4 _waveParams; // x = 파도 분산의 중력(m/s²) — 컴포넌트가 설정된 물리 중력을 싣는다, y = 강의 흐름 속력(m/s), zw = 호수의 흐름 속도(x · z, m/s)
    float4 _shore0;     // 물가 원: x = 월드 x, y = 월드 z, z = 반지름(0 이면 빈 칸), w = 원에서 1 m 멀어질 때의 깊이
    float4 _shore1;
    float4 _shore2;
    float4 _shore3;
}
SW_MATERIAL_END

#if defined( MATERIAL_ALPHA_CUTOFF )
    #error "water.hlsl has no alpha cutoff property (MaterialSurface._alphaCutoff) — add one to the material struct and fill it in computeMaterialSurface"
#endif

// 훅 선택(material_shader.hlsli) — 머티리얼은 정점에서만 읽고 픽셀이 쓸 값은 사용자 보간 칸으로 넘긴다. 조명(몸통 + 프레넬 + 주광 반사 + 거품)은 직접 정의한다.
#define SW_MATERIAL_READ_IN_VERTEX
#define SW_MATERIAL_CUSTOM_LIGHTING
#define SW_MATERIAL_OWN_WEATHER // 물은 젖지 않는다 — 빗방울 링만 표면 훅이 얹는다
#define SW_MATERIAL_CUSTOM_VARYINGS
struct MaterialVaryings
{
    float4 _waterColor : TEXCOORD8;  // rgb = 깊이로 섞은 물 색, a = 불투명도
    float4 _toView     : TEXCOORD9;  // xyz = 표면에서 카메라 쪽(정규화 전), w = 물가 원의 거품 양(0..1 로 자르기 전 — 거리에 선형이라 보간이 맞다)
    float4 _shading    : TEXCOORD10; // x = 거품, y = 파도 시간, z = 잔물결 세기, w = 깊이(m)
    float3 _skyColor   : TEXCOORD11;
    float4 _flow       : TEXCOORD12; // xy = 한 주기에 흐르는 거리(m), z = 파도 시간 / 흐름 주기, w = 옆 가장자리 흩어짐(0..1)
    float3 _waveNormal : TEXCOORD13; // 거스트너 파도의 노멀(정규화 전 — 메시 노멀이 아니다)
};
#include "material/material_functions.hlsli"
#include "material/material_shader.hlsli"

/** @brief 거스트너 파도 넷(머티리얼 프로퍼티)입니다. */
GerstnerWaves loadWaves( MaterialData material )
{
    GerstnerWaves waves;
    waves._wave0 = material._wave0;
    waves._wave1 = material._wave1;
    waves._wave2 = material._wave2;
    waves._wave3 = material._wave3;
    return waves;
}

/** @brief 월드 위치 오프셋 — 파도 변위. 파도는 월드 (x, z) 의 함수다(CPU 질의 WaterWaveMath 가 같은 원점으로 같은 값을 낸다). */
float3 computeWorldPositionOffset( VertexContext context )
{
    return Gerstner::computeDisplacement( context._worldPosition.xz, context._material._waterParams.x, context._material._waveParams.x, loadWaves( context._material ) );
}

// 물가 원이 없는 자리의 깊이(m). 어떤 거품 폭 · 깊은 색 깊이보다 크다.
static const float kNoShoreDepth = 10000.0f;

/** @brief 원 @p circle 이 만드는 @p position 의 깊이(m). 원 안은 음수이고 빈 칸은 `kNoShoreDepth` 다. */
float computeShoreDepth( float2 position, float4 circle )
{
    return circle.z > 0.0f ? ( length( position - circle.xy ) - circle.z ) * circle.w : kNoShoreDepth;
}

MaterialVaryings computeMaterialVaryings( VertexContext context )
{
    const MaterialData  material = context._material;
    const GerstnerWaves waves    = loadWaves( material );
    const float         time     = material._waterParams.x;

    MaterialVaryings varyings;
    // 파도는 월드 (x, z) 의 함수다 — 변위를 더하기 전의 원점으로 노멀 · 접힘을 구한다.
    float3 tangentX;
    float3 tangentZ;
    Gerstner::computeTangents( context._worldPosition.xz, time, material._waveParams.x, waves, tangentX, tangentZ );
    varyings._waveNormal = Gerstner::computeNormalFromTangents( tangentX, tangentZ );

    const float2 shorePosition = context._worldPosition.xz;
    const float  shoreDepth    = min( min( computeShoreDepth( shorePosition, material._shore0 ), computeShoreDepth( shorePosition, material._shore1 ) ),
                                      min( computeShoreDepth( shorePosition, material._shore2 ), computeShoreDepth( shorePosition, material._shore3 ) ) );
    const float  depth         = max( min( context._input._color.a, shoreDepth ), 0.0f );
    const float  depthFactor   = saturate( depth / max( material._waterParams.y, 1e-3f ) );
    varyings._waterColor       = lerp( material._shallowColor, material._deepColor, depthFactor );
    const float foamWidth      = material._waterParams.z;
    // 지형 물가의 거품이다. 원의 물가는 아래 `shoreRamp` 가 픽셀에서 자른다.
    const float shoreFoam = ( foamWidth > 0.0f ) ? saturate( 1.0f - max( context._input._color.a, 0.0f ) / foamWidth ) : 0.0f;
    // 물마루 거품: 수평 변위가 면을 모으는 곳(야코비안이 작다). 거품 폭이 0 인 물은 거품을 끈 저작이라 물마루 거품도 없다.
    const float crestFoam = ( foamWidth > 0.0f ) ? saturate( ( kCrestFoamStart - Gerstner::computeFolding( tangentX, tangentZ ) ) / ( kCrestFoamStart - kCrestFoamFull ) ) : 0.0f;
    // 급류 · 낙수(정점 색 b)도 거품을 끈 저작이면 거품이 없다. 잔물결은 거친 만큼 두 배까지 커진다.
    const float turbulence     = saturate( context._input._color.b );
    const float turbulenceFoam = ( foamWidth > 0.0f ) ? turbulence : 0.0f;
    varyings._shading          = float4( max( max( shoreFoam, crestFoam ), turbulenceFoam ), time, saturate( material._waterParams.w * ( 1.0f + turbulence ) ), depth );
    varyings._skyColor         = material._skyColor.rgb;
    // 주기는 물 하나에 균일한 속력으로 정한다 — 픽셀마다의 흐름 크기로 정하면 시간 / 주기가 자리마다 벌어져 무늬가 찢어진다.
    const float flowSpeed = max( material._waveParams.y, length( material._waveParams.zw ) );
    const float flowCycle = kFlowCycleSeconds * kFlowReferenceSpeed / max( flowSpeed, kFlowReferenceSpeed );
    varyings._flow        = float4( ( context._input._color.rg * material._waveParams.y + material._waveParams.zw ) * flowCycle, time / flowCycle,
                                    saturate( context._input._color.b - 1.0f ) );

    // 카메라 쪽 방향: 이 정점의 화면 자리를 가까운 면과 먼 면으로 되돌려 그 차를 쓴다 — 원근 · 직교 모두 맞다. 화면 자리는 뼈대가 만든 최종 클립 위치다.
    const float2 ndc       = context._clipPosition.xy / max( context._clipPosition.w, 1e-5f );
    const float4 nearPoint = mul( float4( ndc, 0.0f, 1.0f ), g_InvViewProj );
    const float4 farPoint  = mul( float4( ndc, 1.0f, 1.0f ), g_InvViewProj );
    // 원의 물가 거품은 픽셀에서 자른다. 정점(2 m 간격)에서 자르면 1 m 안팎의 띠가 끊긴다.
    const float shoreRamp = ( foamWidth > 0.0f ) ? 1.0f - shoreDepth / foamWidth : 0.0f;
    varyings._toView      = float4( nearPoint.xyz / nearPoint.w - farPoint.xyz / farPoint.w, shoreRamp );
    return varyings;
}

/** @brief 월드 (x, z) 의 흐름 두 위상. 흐름이 0 인 호수는 두 표본이 같은 자리라 위상이 그림에 닿지 않는다. */
MaterialFlowPhase computeWaterFlowPhases( float2 position, float cycles )
{
    return SurfaceFunction::computeFlowPhases( cycles + SurfaceFunction::computeValueNoise( float3( position * kFlowPhaseNoiseScale, 0.0f ) ) );
}

/** @brief 위상 @p phase 의 무늬 좌표 — 주기 가운데가 제자리라 흘려 미는 거리는 속도 × 주기 / 2 를 넘지 않는다. */
float2 computeFlowedPosition( float2 position, float2 travel, float phase )
{
    return position - travel * ( phase - 0.5f );
}

/** @brief 사인 셋의 기울기. */
float2 computeRippleSlope( float2 drift, float time )
{
    const float2 slopeA = float2( cos( drift.x * 2.3f + time * 1.7f ), cos( drift.y * 2.9f - time * 1.3f ) );
    const float2 slopeB = float2( cos( ( drift.x + drift.y ) * 4.1f + time * 2.6f ), cos( ( drift.x - drift.y ) * 3.7f - time * 2.2f ) ) * 0.5f;
    return ( slopeA + float2( slopeB.x + slopeB.y, slopeB.x - slopeB.y ) ) * 0.12f;
}

/** @brief 작은 물결 노멀 — 흐름 방향으로 흘러가는 기울기 둘을 섞는다. */
float3 computeRippleNormal( float2 position, float time, float3 flow )
{
    const MaterialFlowPhase phase  = computeWaterFlowPhases( position, flow.z );
    const float2            slopeA = computeRippleSlope( computeFlowedPosition( position, flow.xy, phase._phaseA ), time );
    const float2            slopeB = computeRippleSlope( computeFlowedPosition( position, flow.xy, phase._phaseB ), time );
    const float2            slope  = lerp( slopeA, slopeB, phase._blend );
    return normalize( float3( -slope.x, 1.0f, -slope.y ) );
}

/** @brief 거품 양 @p foamAmount 를 흐르는 3 차원 노이즈로 끊은 값(0..1). */
float computeBrokenFoam( float2 drift, float time, float foamAmount )
{
    const float noise = SurfaceFunction::computeFbm( float3( drift * kFoamNoiseScale, time * kFoamNoiseSpeed ), kFoamNoiseOctaves );
    return smoothstep( 0.0f, kFoamNoiseSoftness, foamAmount - noise * ( 1.0f - kFoamNoiseSoftness ) );
}

MaterialSurface computeMaterialSurface( PixelContext context )
{
    const float3 rippleNormal = computeRippleNormal( context._worldPosition.xz, context._user._shading.y, context._user._flow.xyz );

    MaterialSurface surface;
    surface._albedo = float4( context._user._waterColor.rgb, 1.0f );
    surface._normal = normalize( lerp( context._user._waveNormal, normalize( context._user._waveNormal + rippleNormal - float3( 0.0f, 1.0f, 0.0f ) ), context._user._shading.z ) );
    // 상호작용 물결 — 발 · 탄 · 강체가 수면을 누른 자리의 고리(표면 변형 층의 물결 채널, C++ SurfaceDeformSubsystem::applyRipple)가 노멀을 기울인다. 반사 · 굴절이 그 노멀을 따라 일렁인다.
    surface._normal = SurfaceDeformLayer::tiltNormalByRipple( surface._normal, context._worldPosition.xz );
    // 항적 — 배 · 헤엄치는 몸이 남긴 잔물결 층(컴퓨트 시뮬레이션)의 기울기만큼 더 기울인다. 층이 없으면 그대로다.
    surface._normal = WaterRipple::tiltNormal( surface._normal, context._worldPosition.xz );
    // 비가 오면 물 표면에도 빗방울 링이 돈다(지형 · 환경 표면 웅덩이와 같은 함수 — 물 위는 웅덩이 정도 1). 굴절 오프셋이 노멀을 따라 물 밑이 일렁인다.
    SurfaceFunction::applyRainRipples( surface._normal, context._worldPosition.xz, 1.0f, g_SwMaterialTime, g_MaterialGlobalRain.x * SurfaceFunction::computeRainExposure( context._worldPosition, surface._normal ) );
    surface._roughness = kSurfaceRoughness;
    surface._metallic  = kSurfaceMetallic;
    return surface;
}

#if SW_VIEW_MODE_SKIPS_LIGHTING
void computeWaterLighting( PixelContext context, float3 normal, float3 toView, float roughness, out float3 outBody, out float outSpecular )
{
    // 보기 모드 Unlit — 물 색 그대로, 주광 반사 없음(하늘 반사 · 거품은 조명이 아니라 표면 색이라 남긴다).
    outBody     = context._user._waterColor.rgb;
    outSpecular = 0.0f;
}
#else
void computeWaterLighting( PixelContext context, float3 normal, float3 toView, float roughness, out float3 outBody, out float outSpecular )
{
    outBody = Lighting::shadeLights( context._user._waterColor.rgb, context._worldPosition, normal, kBodyRoughness, kSurfaceMetallic, 1.0f, context._lightingChannels );

    // 주광의 반사는 3D 표면과 같은 GGX 다(SurfacePBR::evaluateSpecular — 프레넬 · 가시성 · 다중 산란 배율). 정규화된 엽이라 반짝임 세기가 거칠기와 빛 각도를 따른다.
    // 거칠기는 반짝임 폭과 뼈대의 스페큘러 AA 값 중 큰 쪽이다. 잔물결 · 빗방울 노멀이 촘촘하면 반짝임이 넓어져 깜박이지 않는다. 언리얼 · 유니티 HDRP 물도 GGX 주광 반사다.
    const float3 toLight       = normalize( -g_KeyLightDirIntensity.xyz );
    SurfacePBR   glint         = SurfacePBR::make( float3( 0.0f, 0.0f, 0.0f ), max( roughness, kGlintRoughness ), 0.0f );
    glint._specularColor       = float3( kWaterF0, kWaterF0, kWaterF0 );
    const float normalDotLight = saturate( dot( normal, toLight ) );
    outSpecular                = 0.0f;
    // shortcut: 빛 고리가 읽은 방향광 그림자를 주광 반사가 한 번 더 읽는다(PCF 4 탭, PCSS 는 캐스케이드당 32 탭). 물 화면 비율이 측정에 잡히면 shadeLights 가 그 값을 돌려준다.
    SW_BRANCH if ( normalDotLight > 0.0f )
    {
        outSpecular = glint.evaluateSpecular( normal, toView, toLight, normalDotLight, max( saturate( dot( normal, toView ) ), 1e-4f ) ).r * g_KeyLightDirIntensity.w *
                      Shadow::sampleAtWorld( context._worldPosition, normal );
    }
}
#endif

/**
 * @brief 반사 환경 — 이 위치를 덮는 반사 프로브(시차 보정 상자)를 가중 평균하고, 모자란 몫은 하늘(스카이 라이트, 없으면 머티리얼 Sky Color)로 채운다.
 *        섞는 규칙은 불투명 표면의 Lighting 환경광(lighting.hlsli shadeAmbient 의 반사 프로브 몫)과 같다. 프로브가 없으면 하늘 그대로다.
 */
float3 sampleReflectionEnvironment( float3 worldPosition, float3 reflectDirection, float3 skyColor, uint receiverChannels )
{
    float3 sky = skyColor;
    SW_BRANCH if ( SkyLight::isEnabled() )
    {
        sky = SkyLight::sampleSpecular( reflectDirection, kSurfaceRoughness );
    }
    float3      reflectionSum    = float3( 0.0f, 0.0f, 0.0f );
    float       reflectionWeight = 0.0f;
    LightCursor cursor           = LightCursor::begin( worldPosition, receiverChannels );
    LightData   light;
    while ( cursor.next( light ) )
    {
        if ( (uint)( light._directionType.w + 0.5f ) != SW_LIGHT_TYPE_REFLECTION_PROBE )
            continue;
        const float4 reflection = light.sampleReflectionProbe( worldPosition, reflectDirection, kSurfaceRoughness );
        reflectionSum += reflection.rgb * reflection.a;
        reflectionWeight += reflection.a;
    }
    return ( reflectionSum + sky * max( 1.0f - reflectionWeight, 0.0f ) ) / max( reflectionWeight, 1.0f );
}

#if SW_WATER_SCREEN_REFLECTION
/** @brief 월드 점을 화면 uv · 장치 깊이로 옮긴다. 카메라 뒤면 거짓. */
bool projectToScreen( float3 worldPosition, out float2 outUV, out float outDepth )
{
    const float4 clip = mul( float4( worldPosition, 1.0f ), g_ViewProj );
    const float3 ndc  = clip.xyz / max( clip.w, 1e-6f );
    outUV             = ndc.xy * float2( 0.5f, -0.5f ) + float2( 0.5f, 0.5f );
    outDepth          = ndc.z;
    return clip.w > 1e-6f;
}

/**
 * @brief 화면 공간 반사 — 반사 광선이 장면 깊이 사본의 면 뒤로 들어간 첫 걸음을 찾고, 그 앞 걸음과의 사이를 이분해 맞은 자리의 장면 색 사본을 읽는다.
 * @return rgb = 맞은 자리의 장면 색, a = 믿음(화면 가장자리 · 먼 거리 · 카메라 쪽 광선에서 0 으로). 못 맞으면 0.
 * @details 물은 반투명이라 SSR 패스(screen_space_reflection.hlsl, G버퍼 불투명만)가 닿지 않고 HZB 도 이 패스에 걸리지 않는다. 그래서 굴절이 쓰는 두 사본을 직선으로 걷는다
 *          (언리얼 Single Layer Water 가 물에 SSR 을 따로 돌리고, Godot 물 예제가 screen_texture · depth_texture 로 반사를 읽는 자리). 깊이 · 색 모두 밉 0 으로 읽는다(루프 안 미분 없음).
 */
float4 traceSceneReflection( float3 origin, float3 direction, float3 toView, float2 pixel )
{
    const float jitter    = CommonMath::computeInterleavedGradientNoise( pixel );
    float       previousT = 0.0f;
    float       hitT      = -1.0f;
    SW_LOOP_ON_FXC for ( uint step = 1u; step <= kReflectionTraceSteps; ++step )
    {
        const float  fraction = ( (float)step - jitter ) / (float)kReflectionTraceSteps;
        const float  t        = kReflectionTraceDistance * fraction * fraction;
        const float3 rayPoint = origin + direction * t;
        float2       uv;
        float        depth;
        if ( projectToScreen( rayPoint, uv, depth ) == false || any( uv != saturate( uv ) ) )
            break;
        const float sceneDepth = Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( SceneDepthCopy ), uv ).r;
        if ( depth > sceneDepth + kDepthCompareBias )
        {
            // 같은 화면 자리라 두 점은 한 시선 위에 있다 — 그 사이 거리가 장면 면 뒤로 들어간 깊이(원근 · 직교 모두 맞다).
            const float gap = length( rayPoint - Transform::computeWorldPositionFromDepth( uv, sceneDepth ) );
            if ( gap <= max( kReflectionHitThickness, t - previousT ) )
            {
                hitT = t;
                break;
            }
        }
        previousT = t;
    }

    float4 result = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    SW_BRANCH if ( hitT > 0.0f )
    {
        float nearT = previousT;
        float farT  = hitT;
        SW_LOOP_ON_FXC for ( uint refine = 0u; refine < kReflectionRefineSteps; ++refine )
        {
            const float middleT = 0.5f * ( nearT + farT );
            float2      uv;
            float       depth;
            projectToScreen( origin + direction * middleT, uv, depth );
            const bool bBehind = depth > Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( SceneDepthCopy ), uv ).r + kDepthCompareBias;
            farT               = bBehind ? middleT : farT;
            nearT              = bBehind ? nearT : middleT;
        }
        float2 hitUV;
        float  hitDepth;
        projectToScreen( origin + direction * farT, hitUV, hitDepth );
        const float2 edge       = min( hitUV, 1.0f - hitUV );
        const float  edgeFade   = saturate( min( edge.x, edge.y ) / kReflectionEdgeFade );
        const float  distFade   = 1.0f - farT / kReflectionTraceDistance;
        const float  facingFade = saturate( 1.0f - dot( direction, toView ) ); // 카메라 쪽으로 돌아오는 광선은 화면에 그 면이 없다
        result                  = float4( Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( SceneColorCopy ), hitUV ).rgb, edgeFade * distFade * facingFade );
    }
    return result;
}
#endif

float4 computeMaterialLighting( PixelContext context, MaterialSurface surface )
{
    const float3 normal = surface._normal;
    const float3 toView = normalize( context._user._toView.xyz );

    // 프레넬(슐릭, 물 F0) — 비스듬히 볼수록 하늘이 비친다. 거울면이라 환경 반사율이 곧 F(N·V)이고 다중 산란 배율은 1 이다.
    const float fresnel = ShadingMath::computeFresnelSchlick( kWaterF0, dot( normal, toView ) );
    float3      body;
    float       specular;
    computeWaterLighting( context, normal, toView, surface._roughness, body, specular );

    // 반사 — 반사 프로브 · 하늘(sampleReflectionEnvironment) 위에 화면 공간 반사가 맞은 자리를 얹는다(언리얼 반사 우선순위: SSR → 반사 캡처 → 스카이 라이트).
    // 하늘이 없는 장면은 머티리얼의 Sky Color 가 하늘 자리다(하늘 없는 장면의 물이 비추는 색을 저작한 값, 조명식의 앰비언트 색과 같은 자리).
    // 모바일 품질은 화면 공간 반사를 건너뛴다(SW_WATER_SCREEN_REFLECTION). 잔물결 · 빗방울 링이 노멀을 흔들면 비치는 상도 흔들린다.
    const float3 reflectDirection = reflect( -toView, normal );
    float3       reflection       = sampleReflectionEnvironment( context._worldPosition, reflectDirection, context._user._skyColor, context._lightingChannels );
#if SW_WATER_SCREEN_REFLECTION
    SW_BRANCH if ( SceneRefraction::isAvailable() && g_SceneDepthCopyIndex != kInvalidIndex )
    {
        const float4 traced = traceSceneReflection( context._worldPosition, reflectDirection, toView, context._position.xy );
        reflection          = lerp( reflection, traced.rgb, traced.a );
    }
#endif
    float3 color = lerp( body, reflection, fresnel ) + specular * g_KeyLightColor.rgb;
    float  alpha = saturate( max( context._user._waterColor.a, fresnel ) + specular );

    // 거품(물가 + 물마루) — 정점이 낸 거품 양을 흐르는 3 차원 노이즈로 끊는다. 양이 많은 곳은 다 덮고 적은 가장자리부터 조각난다
    // (언리얼 Water 의 거품 텍스처 마스크 · Godot 물 예제의 노이즈 텍스처 문턱과 같은 모양, 텍스처 대신 머티리얼 라이브러리 노이즈).
    // 항적 거품(잔물결 층)은 물가 · 물마루 거품과 같은 노이즈로 끊는다.
    const float foamAmount = max( max( context._user._shading.x, saturate( context._user._toView.w ) ), WaterRipple::sampleFoam( context._worldPosition.xz ) );
    float       foam       = 0.0f;
    SW_BRANCH if ( foamAmount > 0.0f )
    {
        // 노이즈가 아니라 끊은 결과를 섞는다 — 노이즈를 먼저 섞으면 분산이 줄어 거품 양이 주기마다 오르내린다.
        const float2            position = context._worldPosition.xz;
        const float             time     = context._user._shading.y;
        const MaterialFlowPhase phase    = computeWaterFlowPhases( position, context._user._flow.z );
        const float             foamA    = computeBrokenFoam( computeFlowedPosition( position, context._user._flow.xy, phase._phaseA ), time, foamAmount );
        const float             foamB    = computeBrokenFoam( computeFlowedPosition( position, context._user._flow.xy, phase._phaseB ), time, foamAmount );
        foam                             = lerp( foamA, foamB, phase._blend );
    }
    color = lerp( color, float3( 0.92f, 0.95f, 0.97f ), foam );
    alpha = max( alpha, foam );

    // 폭포의 옆 가장자리는 흐르는 노이즈로 찢어 뒤가 비친다. 바깥일수록 남는 물이 적다.
    float       cover      = 1.0f;
    const float edgeAmount = context._user._flow.w;
    SW_BRANCH if ( edgeAmount > 0.0f )
    {
        const float2            position = context._worldPosition.xz;
        const float             time     = context._user._shading.y;
        const float             amount   = 1.0f - 0.8f * edgeAmount;
        const MaterialFlowPhase phase    = computeWaterFlowPhases( position, context._user._flow.z );
        const float             coverA   = computeBrokenFoam( computeFlowedPosition( position, context._user._flow.xy, phase._phaseA ), time, amount );
        const float             coverB   = computeBrokenFoam( computeFlowedPosition( position, context._user._flow.xy, phase._phaseB ), time, amount );
        cover                            = lerp( coverA, coverB, phase._blend );
    }

    // 안개는 물 표면 자기 거리로 표면 색에만 입힌다 — 아래에서 섞는 장면 사본은 이미 자기 거리의 안개를 입었다(안개 패스가 사본 앞이다).
    color = SceneFog::apply( color, SceneFog::computeSurface( context._worldPosition ), 1.0f );

    // 굴절 · 화면 공간 두께 — 장면 색 사본이 걸린 파이프라인은 물 뒤의 장면을 파도 노멀로 비껴 읽어 물 색과 섞고, 그 픽셀을 불투명하게 덮는다(장면 색은 이미 이 섞기의 한 항이다).
    // 사본은 반투명 전체 앞에 떠 둔 것이라 물보다 먼저 그려진 다른 반투명은 이 픽셀에서 지워진다. 인덱스는 패스 상수라 분기가 고르다.
    SW_BRANCH if ( SceneRefraction::isAvailable() )
    {
        const float2 screenUV  = context._position.xy * g_SourceTexel.xy;
        float        thickness = context._user._shading.w; // 정점에 구운 깊이(m) — 깊이 사본이 없을 때의 두께
        float2       refractUV = screenUV;
        SW_BRANCH if ( g_SceneDepthCopyIndex != kInvalidIndex )
        {
            // 장면까지의 실제 두께: 이 픽셀의 장면 깊이로 월드 위치를 복원해 물 표면과의 거리를 잰다. 물보다 앞에 있는 물체(장면 깊이가 더 작다)는 두께 0 이다.
            const float  sceneDepth    = Bindless::sampleIndexWith( SW_ENGINE_ROLE( SceneDepthCopy ), SW_SAMPLER_POINT_CLAMP, screenUV ).r;
            const float3 scenePosition = Transform::computeWorldPositionFromDepth( screenUV, sceneDepth );
            const bool   bSceneBehind  = sceneDepth + kDepthCompareBias >= context._position.z;
            thickness                  = bSceneBehind ? length( scenePosition - context._worldPosition ) : 0.0f;
            // 비껴 읽은 자리가 물 앞의 물체면 그 물체의 색을 끌어오지 않는다(굴절을 버리고 제자리를 읽는다 — 유리와 같은 한 벌, scene_refraction.hlsli).
            const float2 offsetUV = normal.xz * kRefractionStrength * saturate( thickness / kRefractionFullDepth );
            refractUV             = SceneRefraction::resolveUV( screenUV, offsetUV, context._position.z );
            alpha                 = max( alpha, 1.0f - exp( -thickness * kAbsorptionPerMeter ) );
        }
        else
        {
            refractUV = saturate( screenUV + normal.xz * kRefractionStrength * saturate( thickness / kRefractionFullDepth ) );
        }
        const float3 refracted = SceneRefraction::sampleColor( refractUV, 0.0f );
        color                  = lerp( refracted, color, alpha * cover );
        alpha                  = 1.0f;
    }
    else
    {
        alpha *= cover;
    }
    // 마스크 볼륨(배 선체 안 등)이 물 표면을 끈 자리는 그리지 않는다(언리얼 Water Body Exclusion Volume · 유니티 HDRP Water Excluder 자리).
    // 버리지 않고 알파 0 의 검정을 낸다 — 블렌드가 뒤 장면을 그대로 두고, 이 뒤 storeSurface 의 미분 읽기가 버린 픽셀 없이 이웃과 맞는다(binding.hlsli 8-1 절).
    const bool bMasked = MaskVolume::isMasked( context._worldPosition, SW_MASK_CHANNEL_WATER_SURFACE );
    return bMasked ? float4( 0.0f, 0.0f, 0.0f, 0.0f ) : float4( color, alpha );
}

#include "material/material_shader_main.hlsli"

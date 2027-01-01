/**
 * binding_output.hlsli — binding.hlsli 의 12 절: 픽셀 출력(`SurfaceOutput`)과 보기 모드.
 * binding.hlsli 앞 절에 기댄다. 단독으로 include 해도 되게 binding.hlsli 를 먼저 넣는다(binding.hlsli 를 거쳐 들어오면 가드로 건너뛴다).
 */
#ifndef SW_ENGINE_BINDING_OUTPUT_HLSLI
#define SW_ENGINE_BINDING_OUTPUT_HLSLI

#include "binding/binding.hlsli"

// ------------------------------------------------------------------------------
// 12) 픽셀 출력 — **같은 머티리얼 셰이더가 포워드와 G버퍼 양쪽에 쓰인다.**
//     머티리얼이 셰이더 경로를 정하므로(usesMaterialShader) G버퍼 패스도 머티리얼의 .hlsl 로 그린다.
//     그 셰이더가 SV_TARGET 하나만 내면 **G버퍼의 노멀 타깃이 클리어 값 그대로 남아**, 디퍼드 조명이 모든 픽셀을
//     같은 노멀로 계산한다(오류도 경고도 없이).
//     언리얼이 같은 머티리얼을 패스별 셰이더 **타입**으로 감싸는 것에 해당한다. 여기서는 패스가 define 을
//     추가하고(SW_PASS_GBUFFER), 출력 서명이 그 define 을 따라간다.
// ------------------------------------------------------------------------------
// 화면 속도(이번 UV - 지난 UV) — 색을 내는 지오메트리 패스가 함께 쓴다. G버퍼는 명세(C++ GBufferLayout 판 2)의 넷째 MRT, 포워드 불투명 · 반투명은 출력을 선언한 패스만
// SW_PASS_VELOCITY 로 둘째 타깃이다(C++ kPassVelocityDefine). 값은 픽셀 단계가 보간한 이번 · 지난 클립 위치로 구해(ScreenVelocity::computeFromClip)
// SurfaceShading::_velocity 로 넘긴다. 언리얼 베이스 패스의 속도 출력(r.VelocityOutputPass=1)과 같은 자리라 속도만 따로 그리는 패스를 두지 않는다.
// 반투명은 여기에 반응 마스크(셋째 타깃, SW_PASS_REACTIVE — C++ kPassReactiveDefine)를 더한다(TranslucentHistory).
// 픽셀마다의 값(속도 · 왜곡 · LOD 항목)을 변경 가능한 static 전역으로 나르지 않는다. 숨은 상태를 DX12 컴파일러가 잘못 읽은 일이 있다(ac5604b384).
#if defined( SW_PASS_GBUFFER ) || defined( SW_PASS_VELOCITY )
    #define SW_WRITES_VELOCITY 1
#else
    #define SW_WRITES_VELOCITY 0
#endif

// 양쪽 다 **구조체**다. 포워드 쪽을 `float4` 로 두면 `SurfaceOutput PSMain(...)` 에 반환
// 시맨틱이 사라져 DXC 가 "Semantic must be defined for all outputs" 로 거절한다 — 그러면 머티리얼
// 셰이더가 통째로 컴파일되지 않아 화면이 빈다(실제로 한 번 그랬다).
#include "shared/surface/shading_math.hlsli"
#include "shared/surface/shading_model_ids.h" // 셰이딩 모델 칸 묶기 · 풀기(ShadingModelPacking — C++ GBufferTexelDecoder 와 같은 글)

/** @brief 화면 속도의 식 하나 — 쓰는 쪽(머티리얼 표면 · 입자 · 머리카락)과 읽는 쪽(TAA · 모션 블러)이 함께 쓴다. */
struct ScreenVelocity
{
    static float2 computeFromClip( float4 currentClip, float4 previousClip );
    static bool   isSky( float depth, float2 velocity ); // 하늘(깊이 1)이고 속도가 0 — 하늘 위에 반투명이 쓴 속도는 그대로 쓴다
};

/**
 * @brief 이번 · 지난 클립 위치의 화면 속도(이번 UV - 지난 UV)입니다.
 * @details 지난 위치가 카메라 뒤(w ≤ 0)면 속도를 0 으로 둔다 — 재투영할 자리가 없다(읽는 쪽은 이번 자리의 기록을 쓴다). UV 의 y 는 NDC 와 반대다(motion_blur.hlsl 과 같은 식).
 *          이번 위치는 TAA 지터를 실은 래스터 행렬의 것이라 지터(g_TemporalJitter.xy)를 뺀다 — 지난 위치(g_PreviousViewProj)는 지터가 없다. 빼지 않으면 서 있는 화면도 속도가 흔들린다.
 */
static float2 ScreenVelocity::computeFromClip( float4 currentClip, float4 previousClip )
{
    const float2 currentNdc  = currentClip.xy / currentClip.w - g_TemporalJitter.xy;
    const float2 previousNdc = previousClip.xy / max( previousClip.w, 1e-5f );
    return ( previousClip.w > 0.0f ) ? ( currentNdc - previousNdc ) * float2( 0.5f, -0.5f ) : float2( 0.0f, 0.0f );
}

static bool ScreenVelocity::isSky( float depth, float2 velocity )
{
    return depth >= SW_DEPTH_CLEAR_FAR && all( velocity == float2( 0.0f, 0.0f ) );
}

#if defined( SW_PASS_REACTIVE )
    #if !defined( SW_TAA_TRANSLUCENT_VELOCITY_OPACITY )
        #error "SW_TAA_TRANSLUCENT_VELOCITY_OPACITY is not defined - the engine injects it from EngineConfig _render._taa*"
    #endif
/** @brief 반투명의 기록 칸(속도 · 반응 마스크)에 낼 값입니다. 두 칸의 블렌드는 패스가 미리 곱한 알파(src + dst × (1 - a))로 고정한다(C++ RenderPipelineAsset). */
struct TranslucentHistory
{
    static float4 packVelocity( float2 velocity, float coverage ); // 덮임이 문턱 이상이면 덮고(a 1), 아니면 뒤 표면의 속도를 남긴다(a 0) — 두 속도의 평균은 어느 쪽도 아니다
    static float4 packReactive( float coverage );                  // 덮임을 겹쳐 쌓는다 — 1 - Π(1 - a)
};

static float4 TranslucentHistory::packVelocity( float2 velocity, float coverage )
{
    const float weight = coverage >= SW_TAA_TRANSLUCENT_VELOCITY_OPACITY ? 1.0f : 0.0f;
    return float4( velocity * weight, 0.0f, weight );
}

static float4 TranslucentHistory::packReactive( float coverage )
{
    return float4( coverage, 0.0f, 0.0f, coverage );
}
#endif

/**
 * @brief G버퍼 사용자 칸에 실을 엽 값. 겹 셰이딩(appearance_lit) · 머티리얼 그래프 · 환경 표면이 채우고 SurfaceShading::makeLayered 하나가 묶는다.
 * @details 칸 배치는 shading_model_ids.h 표, 푸는 쪽은 deferred_lighting.hlsl applyShadingModel 이다. 묶기 식이 셰이더마다 따로 있으면 한쪽만 고친 칸이 조용히 다르게 풀린다.
 *          값의 범위 정리(saturate · normalize)는 채우는 쪽이 한다. 묶기는 값을 그대로 싣는다(언리얼 FGBufferData 를 EncodeGBuffer 하나가 묶는 자리).
 */
struct GBufferLobes
{
    float  _coatWeight; ///< 0..1
    float  _coatRoughness;
    float3 _subsurfaceWrap;
    float3 _transmissionColor;
    float  _transmissionWrap;
    float3 _sheenColor;
    float  _sheenRoughness;
    float  _sheenWeight;
    float3 _tangent;
    float  _anisotropy; ///< -1..1
    float3 _irisNormal;
    float  _irisWeight; ///< 홍채 마스크. 눈이 아니면 0

    static GBufferLobes make();          // 모두 0 — 모델이 읽지 않는 엽은 채우지 않아도 된다
    bool                hasStoredCoat(); // 코트 칸에 실을 만큼 코트가 있는지(8 비트 칸의 반 단계)
};

/**
 * @brief G버퍼에 싣는 셰이딩 값 — 셰이딩 모델 번호 · 반사율 · 가림 · 사용자 칸 · 자체 발광(G버퍼 명세 판 3). 포워드에서는 색을 덮는 보기 모드만 읽는다.
 * @details 사용자 칸의 뜻은 번호마다 다르다(shading_model_ids.h 표). 자체 발광은 G버퍼 패스가 장면 색(LitColor)에 미리 적고 디퍼드 조명이 그 위에 더한다
 *          — 그래서 발광 머티리얼도 디퍼드로 그린다(언리얼이 베이스 패스에서 발광을 장면 색에 쓰는 것과 같다).
 */
struct SurfaceShading
{
    uint   _shadingModel;     ///< SW_SHADING_MODEL_ID_*
    float  _specular;         ///< 유전체 반사율(언리얼 Specular — 0.5 가 F0 0.04, 피부 · 물 · 보석은 다르다)
    float  _occlusion;        ///< 머티리얼 가림(SSAO 와 곱한다)
    float4 _customData;       ///< 번호마다의 사용자 칸(0..1)
    float3 _emissive;         ///< 자체 발광(HDR)
    uint   _lightingChannels; ///< 받는 쪽 조명 채널 비트(PixelContext::_lightingChannels). 알베도 알파 위 4 비트에 실린다(encodeShadingModel)
    float2 _velocity;         ///< 화면 속도(이번 UV - 지난 UV). 속도를 쓰는 패스(SW_WRITES_VELOCITY)만 낸다. 포워드 속도 패스도 읽는다
    float2 _distortion;       ///< 화면 왜곡 오프셋(화면 UV). 왜곡 누적 패스(SW_PASS_DISTORTION)만 낸다(가산 블렌드)
    float  _viewDepth;        ///< 뷰 깊이(m). 가중 누적 패스(SW_PASS_WEIGHTED_TRANSPARENT)만 무게를 정하는 데 읽는다
    uint   _lodEntry;         ///< 보기 모드 LODLevel · LODFade 의 가시 항목. 못 받았으면 0xFFFFFFFF(회색)

    static SurfaceShading make( uint shadingModel, uint lightingChannels );
    static SurfaceShading makeLayered( uint shadingModel, uint coatShadingModel, uint lightingChannels, GBufferLobes lobes ); // 코트가 있는 픽셀은 코트판 번호 + 그 번호의 사용자 칸
    static float4         packCustomData( uint shadingModel, GBufferLobes lobes );                                            // 번호마다의 사용자 칸(shading_model_ids.h 표)
    static uint           resolveViewMode( uint shadingModel );                                                               // 보기 모드가 조명을 끄면 Unlit
    static float          packPair( float high, float low );                                                                  // 0..1 둘을 8 비트 칸 하나에(4 비트씩 — 천의 시엔 거칠기 · 무게)
    static float2         unpackPair( float packed );                                                                         // packPair 의 역 — (high, low)
    static float          packCoat( float weight, float roughness );
    static float2         unpackCoat( float packed );           // packCoat 의 역 — (무게, 거칠기)
    static float          packCoatRoughness( float roughness ); // 코트 거칠기의 0..1 칸 값(제곱근) — unpackCoatRoughness 가 푼다
    static float          unpackCoatRoughness( float packed );
    static float          findBrightest( float3 color ); // 가장 밝은 채널
    static float          packChroma( float3 color );    // 색조를 8 비트 칸 하나에 — 밝기는 findBrightest 가 따로 든다
    static float3         unpackColor( float brightest, float packedChroma );
};

/** @brief 보기 모드가 바꾸는 색. 값은 SurfaceShading 이 나르므로 새 모드가 표면 값을 하나 더 읽어도 함수 인자는 그대로다. */
struct ViewMode
{
    static float4 computeMipColor( float lod );
#if defined( SW_NO_TEXTURE_LOD_QUERY ) && defined( SW_VIEW_MODE_MIPMAPS )
    static float computeTextureLOD( Texture2D textureObject, float2 uv ); // WGSL 에 LOD 조회가 없다 — 크기와 미분으로(binding_texture.hlsli)
#endif
    static float3 computeLightComplexityColor( uint visitCount );
    static float3 computeLODLevelColor( uint entry );
    static float3 computeLODFadeColor( uint entry );
    static float3 computeShadingPathColor( uint shadingModel ); // 보기 모드 ShadingPath — 이 변형이 그리는 셰이딩 경로의 색
    static uint   computeLobeCount( uint shadingModel );        // 보기 모드 ShaderComplexity
    static float3 computeTexelDensityColor( float density );    // 보기 모드 TexelDensity
    static float4 computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading );
    static float3 overrideLightingAlbedo( float3 albedo ); // LightingOnly 만 표면 색을 회색으로 바꾼다
    static void   applyToSurface( inout float4 inoutLitColor, inout float4 inoutAlbedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, inout SurfaceShading inoutShading );
    static float3 computeShadowCascadeColor( float3 worldPosition, float3 albedo ); // 보기 모드 ShadowCascades
};

struct SurfaceOutput
{
#if defined( SW_PASS_GBUFFER )
    // MRT 순서는 C++ GBufferLayout::kArrAttachment 와 같다(판 3 — 여섯 장).
    float4 _albedo     : SV_TARGET0; // rgb 알베도, a 셰이딩 모델 번호 · 조명 채널(SurfaceOutput::encodeShadingModel)
    float2 _normal     : SV_TARGET1; // R16G16_SNORM — Octahedral::encode(월드 노멀)
    float4 _material   : SV_TARGET2; // SurfaceOutput::encodeGbufferMaterial
    float2 _velocity   : SV_TARGET3; // R16G16 실수 — 이번 UV - 지난 UV(SurfaceShading::_velocity)
    float4 _customData : SV_TARGET4; // 번호마다의 사용자 칸
    float4 _sceneColor : SV_TARGET5; // 자체 발광 — 장면 색(LitColor)에 미리 적는다. 디퍼드 조명이 더한다
#elif defined( SW_PASS_VELOCITY )
    float4 _color : SV_TARGET0;
    #if defined( SW_PASS_REACTIVE )
    float4 _velocity : SV_TARGET1; // 반투명 — 알파가 덮는지를 정한다(TranslucentHistory::packVelocity)
    float4 _reactive : SV_TARGET2; // R8 — 반응 마스크(TranslucentHistory::packReactive)
    #else
    float2 _velocity : SV_TARGET1; // R16G16 실수 — 이번 UV - 지난 UV(SurfaceShading::_velocity)
    #endif
#elif defined( SW_PASS_DISTORTION )
    float4 _distortion : SV_TARGET0; // R16G16 실수 — rg 화면 UV 오프셋(SurfaceShading::_distortion), a 1(가산 블렌드의 SrcAlpha)
#elif defined( SW_PASS_WEIGHTED_TRANSPARENT )
    // 두 타깃의 블렌드는 같다(색 One · One, 알파 Zero · InvSourceAlpha). 푸는 쪽은 weighted_transparent_resolve.hlsl 이다.
    float4 _accumulation : SV_TARGET0; // R16G16B16A16 실수 — rgb 알파와 무게를 곱한 색의 합, a 투과율의 곱(클리어 1)
    float4 _weight       : SV_TARGET1; // R16G16 실수 — r 알파와 무게의 합(클리어 0)
#else
    float4 _color : SV_TARGET0;
#endif

    static SurfaceOutput store( float4 litColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading );
    static SurfaceOutput pack( float4 litColor, float4 albedo, float3 worldNormal, float roughness, float metallic, SurfaceShading shading ); // 패스의 출력 서명대로 담는다
    static float4        encodeGbufferMaterial( float roughness, float metallic, float specular, float occlusion );
    static float         encodeShadingModel( uint shadingModel, uint lightingChannels );
    static uint          decodeShadingModel( float encoded );
    static uint          decodeLightingChannels( float encoded );
#if defined( SW_PASS_WEIGHTED_TRANSPARENT )
    static float computeTransparentWeight( float alpha, float viewDepth ); // 가중 누적의 무게 — 가깝고 불투명할수록 크다
#endif
};

// ------------------------------------------------------------------------------
// 라이트 목록과 라이트 그리드 읽기 — 조명 식(lighting.hlsli 의 커서)과 보기 모드 Light Complexity(G버퍼 · 포워드 표면)가 같은 함수를 쓴다.
// 라이트 원소 구조체와 버퍼(g_SwLights)는 lighting.hlsli 다. 여기는 개수와 그리드(g_SwLightGrid, t12)만 안다.
// ------------------------------------------------------------------------------
// 뷰마다의 라이트 그리드(32 비트 단어, 배치는 binding_slots.h 10 절). CPU 생산자와 GPU 생산자가 같은 슬롯에 건다 — 읽는 함수는 LightGrid::loadWord 하나다.
SW_DECLARE_STRUCTURED_BUFFER( uint, g_SwLightGrid, SW_SLOT_LIGHT_GRID_SRV );

/** @brief 이번 패스에 바인딩된 라이트 수입니다. 라이트 버퍼가 바인딩되지 않았으면 0 이고, 그 씬은 앰비언트만 받습니다(키 라이트로 대신하지 않습니다). */
static uint LightGrid::computeLightCount()
{
    return ( g_SwLightsIndex == kInvalidIndex ) ? 0u : g_SwLightCount;
}

/**
 * @brief 지금 뷰의 라이트 그리드 단어 하나를 읽습니다. @p wordIndex 는 그리드 첫 단어 기준입니다(binding_slots.h 10절의 배치).
 * @details 이 함수만 그리드의 위치를 안다(g_SwLightGrid, t12 — CPU · GPU 생산자가 같은 슬롯에 건다).
 */
static uint LightGrid::loadWord( uint wordIndex )
{
    // 검사와 읽기가 한 곳이다 — 범위 밖이면 0(DX12 루트 SRV 는 경계 검사가 없다). 삼항은 양쪽을 다 평가하므로 if 로 읽기를 막는다.
    const uint word   = g_SwLightGridBase + wordIndex;
    const bool bValid = word < g_SwLightGridWordCount;
    uint       value  = 0u;
    if ( bValid )
        value = g_SwLightGrid[word];
    return value;
}

/** @brief 지금 뷰에 라이트 그리드가 있는지 — 버퍼가 걸려 있고 이 뷰의 그리드 첫 단어가 있어야 한다. 없으면 커서는 목록 전체를 돈다. */
static bool LightGrid::hasGrid()
{
    return g_SwLightGridIndex != kInvalidIndex && g_SwLightGridBase != kInvalidIndex;
}

/**
 * @brief 이 월드 위치가 든 클러스터 번호입니다. C++ `LightGrid::computeClusterIndex` 와 같은 식입니다(LightGridTest 가 C++ 쪽으로 확인한다).
 * @details 클러스터는 지금 뷰의 NDC 를 X · Y 칸으로, 깊이를 조각으로 나눈 것이다. 원근은 클립 w 의 로그 조각, 직교는 NDC z 의 선형 조각이다.
 *          NDC 로 정의하므로 화면 크기 · 해상도 배율과 무관하다. 화면 밖 위치는 가장자리 칸으로 자른다.
 */
static uint LightGrid::computeCluster( float3 worldPosition )
{
    const uint   dimX          = LightGrid::loadWord( SW_LIGHT_GRID_WORD_DIM_X );
    const uint   dimY          = LightGrid::loadWord( SW_LIGHT_GRID_WORD_DIM_Y );
    const uint   dimZ          = LightGrid::loadWord( SW_LIGHT_GRID_WORD_DIM_Z );
    const bool   bPerspective  = LightGrid::loadWord( SW_LIGHT_GRID_WORD_PERSPECTIVE ) != 0u;
    const float  nearDepth     = asfloat( LightGrid::loadWord( SW_LIGHT_GRID_WORD_NEAR_DEPTH ) );
    const float  sliceScale    = asfloat( LightGrid::loadWord( SW_LIGHT_GRID_WORD_SLICE_SCALE ) );
    const float4 clip          = mul( float4( worldPosition, 1.0f ), g_ViewProj );
    const float3 ndc           = clip.xyz / clip.w;
    const uint   tileX         = LightGrid::computeTile( ndc.x, dimX );
    const uint   tileY         = LightGrid::computeTile( ndc.y, dimY );
    const float  slicePosition = LightGrid::computeSlicePosition( bPerspective ? clip.w : ndc.z, bPerspective, nearDepth, sliceScale );
    const uint   slice         = min( (uint)max( slicePosition, 0.0f ), dimZ - 1u );
    return ( slice * dimY + tileY ) * dimX + tileX;
}

/**
 * @brief 이 월드 위치를 비추는 라이트 수입니다(전역 구간 포함). 그리드가 없으면 목록 전체의 수입니다. 보기 모드 Light Complexity 가 색으로 보입니다.
 * @details 커서가 도는 항목 수와 같다 — 조명 식이 실제로 도는 비용이다(언리얼 Light Complexity, 유니티 Forward+ 디버그 보기).
 */
static uint LightGrid::computeVisitCount( float3 worldPosition )
{
    uint visitCount = LightGrid::computeLightCount();
    if ( visitCount > 0u && LightGrid::hasGrid() )
    {
        const uint clusterWord = LightGrid::loadWord( SW_LIGHT_GRID_WORD_CLUSTER_BASE ) + LightGrid::computeCluster( worldPosition ) * SW_LIGHT_GRID_WORDS_PER_CLUSTER;
        visitCount             = LightGrid::loadWord( SW_LIGHT_GRID_WORD_GLOBAL_COUNT ) + LightGrid::loadWord( clusterWord + 1u );
    }
    return visitCount;
}

// 보기 모드 Unlit · Normals · Depth · Overdraw — 조명 · 그림자 · 림 · 반사를 컴파일 아웃한다. 조명을 하는 셰이더는 **모두** 이 매크로로 가르고,
// 내보낼 색은 SurfaceOutput::store 가 보기 모드대로 바꾼다(ViewMode::computeColor). C++ 정본은 RenderViewMode.h 의 보기 모드 표다 —
// 이름이 어긋나면 컴파일은 되고 그림만 안 바뀌므로 RenderPassTypeInfoTest.PassAndViewModeDefinesAreReadByTheirShaders 가 표의 이름을 셰이더 글과 견준다.
#if defined( SW_VIEW_MODE_UNLIT ) || defined( SW_VIEW_MODE_NORMALS ) || defined( SW_VIEW_MODE_DEPTH ) || defined( SW_VIEW_MODE_OVERDRAW ) ||                          \
    defined( SW_VIEW_MODE_ROUGHNESS ) || defined( SW_VIEW_MODE_METALLIC ) || defined( SW_VIEW_MODE_MIPMAPS ) || defined( SW_VIEW_MODE_LIGHT_COMPLEXITY ) ||           \
    defined( SW_VIEW_MODE_WIRE_OVERLAY ) || defined( SW_VIEW_MODE_LOD_LEVEL ) || defined( SW_VIEW_MODE_LOD_FADE ) || defined( SW_VIEW_MODE_SHADING_PATH ) ||          \
    defined( SW_VIEW_MODE_SHADOW_CASCADE ) || defined( SW_VIEW_MODE_BASE_COLOR ) || defined( SW_VIEW_MODE_EMISSIVE ) || defined( SW_VIEW_MODE_MATERIAL_OCCLUSION ) || \
    defined( SW_VIEW_MODE_WORLD_POSITION ) || defined( SW_VIEW_MODE_SHADER_COMPLEXITY ) || defined( SW_VIEW_MODE_TEXEL_DENSITY )
    #define SW_VIEW_MODE_SKIPS_LIGHTING 1
#else
    #define SW_VIEW_MODE_SKIPS_LIGHTING 0
#endif

// 겹친 층을 더하는 모드 — PSO 가 더하기 블렌드다(RenderViewModeInfo::_bAdditiveNoDepth). G버퍼 출력이 이것으로 갈린다(SurfaceOutput::pack).
#if defined( SW_VIEW_MODE_OVERDRAW ) || defined( SW_VIEW_MODE_SHADER_COMPLEXITY )
    #define SW_VIEW_MODE_ADDS_LAYERS 1
#else
    #define SW_VIEW_MODE_ADDS_LAYERS 0
#endif

// 보기 모드 LightingOnly — 조명은 그대로 계산하고 표면 색만 이 회색으로 바꾼다(언리얼 Lighting Only). 포워드는 Lighting::shadeLights 가,
// 디퍼드는 G버퍼 알베도 칸(SurfaceOutput::store)이 바꾼다 — 디퍼드 조명 패스는 보기 모드 변형이 없으므로 G버퍼에서 바꿔야 한다.
#define SW_VIEW_MODE_LIGHTING_ONLY_ALBEDO float3( 0.5f, 0.5f, 0.5f )

#if defined( SW_VIEW_MODE_LIGHTING_ONLY )
static float3 ViewMode::overrideLightingAlbedo( float3 albedo )
{
    return SW_VIEW_MODE_LIGHTING_ONLY_ALBEDO;
}
#else
static float3 ViewMode::overrideLightingAlbedo( float3 albedo )
{
    return albedo;
}
#endif

// 보기 모드 LODLevel · LODFade — 그리는 인스턴스의 가시 목록 항목(컬링이 쓴 LOD 단계 3 비트 + 크로스페이드 코드 5 비트)을 정점 단계가 픽셀로 넘긴 값이다.
// 항목을 못 받은 셰이더(머티리얼 셰이더가 아닌 것)는 kInvalidIndex 그대로라 회색으로 보인다. 정점 → 픽셀 칸은 머티리얼 셰이더(material_shader.hlsli)만 가진다.
// 매크로로 남긴 이유: 칸은 구조체 **필드 선언**이라 함수가 될 수 없다(SW_APPEARANCE_VARYING 과 같다). 퍼뮤테이션이 칸의 유무를 가른다.
// SW_LOD_DEBUG_READ 는 항목 값(식)이다. PixelContext::_lodEntry 를 거쳐 SurfaceShading::_lodEntry 로 보기 모드 색에 간다.
#if defined( SW_VIEW_MODE_LOD_LEVEL ) || defined( SW_VIEW_MODE_LOD_FADE )
    #define SW_LOD_DEBUG_VARYING                       nointerpolation uint _lodEntryBits : TEXCOORD7;
    #define SW_LOD_DEBUG_WRITE( output, instanceSlot ) ( output )._lodEntryBits = InstanceData::resolveEntry( instanceSlot );
    #define SW_LOD_DEBUG_READ( input )                 ( ( input )._lodEntryBits )
#else
    #define SW_LOD_DEBUG_VARYING
    #define SW_LOD_DEBUG_WRITE( output, instanceSlot )
    #define SW_LOD_DEBUG_READ( input ) 0xFFFFFFFFu
#endif

static const float  kViewModeDepthRange           = 100.0f;                        // Depth 보기: 이 뷰 공간 깊이(m)에서 흰색
static const float  kViewModeOverdrawStep         = 0.08f;                         // Overdraw 보기: 한 번 그릴 때 더하는 밝기(12 겹이면 흰색)
static const float  kViewModeLightComplexityMax   = 16.0f;                         // Light Complexity 보기: 이 라이트 수부터 빨강
static const float3 kViewModeWireOverlayColor     = float3( 0.02f, 0.02f, 0.02f ); // ShadedWireframe 의 선 색(셰이딩한 면 위에 겹친다)
static const float  kViewModeWorldPositionPeriod  = 10.0f;                         // World Position 보기: 색이 한 바퀴 도는 거리(m)
static const float  kViewModeShaderComplexityStep = 0.02f;                         // Shader Complexity 보기: 비용 1 에 더하는 밝기(50 이면 빨강이 꽉 찬다)
static const float  kViewModeTexelDensityTarget   = 512.0f;                        // Texel Density 보기: 초록으로 보일 텍셀 / m(3 인칭 게임이 흔히 잡는 기준)

/** @brief 라이트 수를 색 띠로 바꿉니다 — 0 은 검정, 1 부터 파랑 · 초록 · 노랑 · 빨강(kViewModeLightComplexityMax 이상)이다. */
static float3 ViewMode::computeLightComplexityColor( uint visitCount )
{
    const float  ratio  = saturate( (float)visitCount / kViewModeLightComplexityMax );
    const float3 cold   = lerp( float3( 0.0f, 0.1f, 0.8f ), float3( 0.0f, 0.9f, 0.2f ), saturate( ratio * 3.0f ) );
    const float3 warm   = lerp( float3( 1.0f, 0.9f, 0.0f ), float3( 1.0f, 0.0f, 0.0f ), saturate( ratio * 3.0f - 2.0f ) );
    const float3 middle = lerp( cold, float3( 1.0f, 0.9f, 0.0f ), saturate( ratio * 3.0f - 1.0f ) );
    return ( visitCount == 0u ) ? float3( 0.0f, 0.0f, 0.0f ) : ( ratio > 2.0f / 3.0f ? warm : middle );
}

static const float3 kViewModeLODLevelColor[8] = { float3( 0.10f, 0.80f, 0.20f ), float3( 0.60f, 0.85f, 0.15f ), float3( 0.95f, 0.90f, 0.10f ), float3( 0.95f, 0.50f, 0.10f ),
                                                  float3( 0.90f, 0.10f, 0.10f ), float3( 0.70f, 0.15f, 0.80f ), float3( 0.15f, 0.30f, 0.95f ), float3( 0.10f, 0.80f, 0.85f ) };

/** @brief LOD 단계(가시 항목의 3 비트)를 색으로 바꿉니다 — 0 초록 · 1 연두 · 2 노랑 · 3 주황 · 4 빨강 · 5 보라 · 6 파랑 · 7 청록. 항목을 못 받았으면(kInvalidIndex 칸) 회색이다. */
static float3 ViewMode::computeLODLevelColor( uint entry )
{
    return entry == 0xFFFFFFFFu ? float3( 0.5f, 0.5f, 0.5f ) : kViewModeLODLevelColor[( entry >> kVisibleEntryLevelShift ) & kVisibleEntryLevelMask];
}

/**
 * @brief 크로스페이드 코드(가시 항목의 위쪽 5비트 — 직전 단계 비트 16 | 진행 L = 1 ~ 15)를 색으로 바꿉니다.
 * @details 전환 없음(코드 0)은 어두운 회색, 새 단계는 초록 · 직전 단계는 빨강이고 진행 L 이 클수록 밝다(새 단계는 L / 16 의 픽셀이 남고 직전 단계는 상보 패턴이 남는다 — 두 색이 겹치지도 비지도 않으면 디더가 맞는 것이다).
 *          항목을 못 받았으면 회색이다.
 */
static float3 ViewMode::computeLODFadeColor( uint entry )
{
    if ( entry == 0xFFFFFFFFu )
        return float3( 0.5f, 0.5f, 0.5f );
    const uint  code     = entry >> kVisibleEntryFadeShift;
    const float progress = float( code & 15u ) / 15.0f;
    const float shade    = 0.3f + 0.7f * progress;
    if ( code == 0u )
        return float3( 0.15f, 0.15f, 0.15f );
    return ( code & 16u ) != 0u ? float3( 0.95f, 0.15f, 0.10f ) * shade : float3( 0.10f, 0.90f, 0.25f ) * shade;
}

/**
 * @brief 보기 모드 ShadingPath 의 색 — 이 셰이더 변형이 어느 경로로 그리는지는 컴파일 때 정해진다(패스 define · 머티리얼 define).
 * @details 디퍼드 G버퍼 조명 파랑 · G버퍼 조명 없음 청회색 · 포워드 전용(MATERIAL_FORWARD_ONLY — 디퍼드가 G버퍼에서 뺀 배치) 주황 · 반투명 보라 · 포워드 초록 · 포워드 조명 없음 짙은 초록.
 *          조명 없음은 셰이딩 모델 번호로 본다 — SW_MATERIAL_UNLIT 은 이 파일을 include 한 뒤에 정의하는 셰이더가 있어 여기서는 늘 꺼져 보인다.
 *          C++ 정본은 RenderViewMode.h 의 `RenderViewMode::ShadingPath` 설명이다.
 */
#if defined( SW_PASS_GBUFFER )
static float3 ViewMode::computeShadingPathColor( uint shadingModel )
{
    return shadingModel == SW_SHADING_MODEL_ID_UNLIT ? float3( 0.35f, 0.55f, 0.60f ) : float3( 0.20f, 0.45f, 0.95f );
}
#elif defined( MATERIAL_BLEND_TRANSLUCENT )
static float3 ViewMode::computeShadingPathColor( uint shadingModel )
{
    return float3( 0.75f, 0.35f, 0.90f );
}
#elif defined( MATERIAL_FORWARD_ONLY )
static float3 ViewMode::computeShadingPathColor( uint shadingModel )
{
    return float3( 0.95f, 0.55f, 0.15f );
}
#else
static float3 ViewMode::computeShadingPathColor( uint shadingModel )
{
    return shadingModel == SW_SHADING_MODEL_ID_UNLIT ? float3( 0.10f, 0.45f, 0.20f ) : float3( 0.25f, 0.80f, 0.35f );
}
#endif

/**
 * @brief 보기 모드 ShaderComplexity 가 라이트 하나에 세는 엽 수입니다 — 조명 없음 0, 기본 PBR 1, 엽 하나를 더한 모델 2, 머리카락(R · TT · TRT)과 코트판 3 이다.
 * @details 셰이딩 모델 번호가 없는 자체 조명(툰 · 물)은 기본 PBR 번호라 1 로 센다.
 */
static uint ViewMode::computeLobeCount( uint shadingModel )
{
    // 한 줄에 여러 case 를 거는 switch 는 쓰지 않는다 — tint 의 SPIR-V 읽기가 거절한다("switch fallthrough not supported").
    const bool bThreeLobes  = shadingModel == SW_SHADING_MODEL_ID_HAIR || shadingModel == SW_SHADING_MODEL_ID_SUBSURFACE_COAT || shadingModel == SW_SHADING_MODEL_ID_CLOTH_COAT ||
                              shadingModel == SW_SHADING_MODEL_ID_THIN_TRANSLUCENT_COAT;
    const uint litLobeCount = shadingModel == SW_SHADING_MODEL_ID_DEFAULT_LIT ? 1u : ( bThreeLobes ? 3u : 2u );
    return shadingModel == SW_SHADING_MODEL_ID_UNLIT ? 0u : litLobeCount;
}

static const float3 kViewModeTexelDensityColor[5] = { float3( 0.20f, 0.40f, 1.00f ), float3( 0.15f, 0.80f, 0.90f ), float3( 0.20f, 0.90f, 0.20f ), float3( 1.00f, 0.90f, 0.15f ),
                                                      float3( 1.00f, 0.15f, 0.10f ) };

/** @brief 텍셀 밀도(텍셀 / m)를 기준(kViewModeTexelDensityTarget)의 배수로 색칠합니다 — 1/4 이하 파랑 · 1/2 청록 · 같음 초록 · 2 배 노랑 · 4 배 이상 빨강. 0 은 읽은 텍스처가 없어 회색이다. */
static float3 ViewMode::computeTexelDensityColor( float density )
{
    const float octave = clamp( round( log2( max( density, 1e-6f ) / kViewModeTexelDensityTarget ) ), -2.0f, 2.0f );
    return density > 0.0f ? kViewModeTexelDensityColor[(uint)( octave + 2.0f )] : float3( 0.5f, 0.5f, 0.5f );
}

static uint ShadowCascade::count()
{
    return (uint)( g_ShadowCascadeLayout.x + 0.5f );
}

/** @brief 캐스케이드 c 의 상수(배율, 이동 x, 이동 y, 깊이 끝)입니다. */
static float4 ShadowCascade::load( uint cascadeIndex )
{
    return ( cascadeIndex == 0u ) ? g_ShadowCascade0 : ( cascadeIndex == 1u ) ? g_ShadowCascade1
                                                 : ( cascadeIndex == 2u )     ? g_ShadowCascade2
                                                                              : g_ShadowCascade3;
}

/** @brief 카메라 뷰 깊이(`g_ViewProj` 의 클립 w)가 든 첫 캐스케이드입니다. 마지막 캐스케이드 끝을 지났으면 count() 다. */
static uint ShadowCascade::select( float viewDepth )
{
    const uint cascadeCount = ShadowCascade::count();
    uint       cascadeIndex = cascadeCount;
    SW_UNROLL for ( uint index = 0u; index < SW_SHADOW_CASCADE_MAX; ++index )
    {
        if ( cascadeIndex == cascadeCount && index < cascadeCount && viewDepth <= ShadowCascade::load( index ).w )
            cascadeIndex = index;
    }
    return cascadeIndex;
}

static const float3 kViewModeShadowCascadeColor[SW_SHADOW_CASCADE_MAX] = { float3( 0.90f, 0.15f, 0.15f ), float3( 0.15f, 0.85f, 0.20f ), float3( 0.20f, 0.35f, 0.95f ),
                                                                           float3( 0.95f, 0.85f, 0.15f ) };

/**
 * @brief 보기 모드 ShadowCascades 의 색입니다. 그림자 읽기와 같은 고르기(ShadowCascade::select)로 캐스케이드 0 빨강 · 1 초록 · 2 파랑 · 3 노랑이고, 그림자 거리 밖은 회색이다.
 * @details 모양이 보이도록 알베도 밝기를 곱한다(언리얼 Visualize Shadow Cascades 는 조명 위에 색을 섞는다 — 여기는 조명을 빼는 다른 보기 모드와 같은 길이다).
 */
static float3 ViewMode::computeShadowCascadeColor( float3 worldPosition, float3 albedo )
{
    const uint   cascadeIndex = ShadowCascade::select( mul( float4( worldPosition, 1.0f ), g_ViewProj ).w );
    const float  shade        = 0.35f + 0.65f * dot( albedo, kLuminanceWeights );
    const float3 color        = cascadeIndex < ShadowCascade::count() ? kViewModeShadowCascadeColor[min( cascadeIndex, SW_SHADOW_CASCADE_MAX - 1u )] : float3( 0.5f, 0.5f, 0.5f );
    return color * shade;
}

/**
 * @brief 보기 모드가 바꾼 표면 색이다. Lit 에서는 부르지 않는다(SW_VIEW_MODE_SKIPS_LIGHTING 이 0).
 * @details Overdraw 는 알파 0 을 낸다 — PSO 가 프리멀티플라이 블렌드(색 One / InvSourceAlpha)라 알파 0 이 더하기가 된다.
 *          Depth 는 클립 w(원근 카메라의 뷰 공간 깊이)다. 직교 카메라는 w 가 1 이라 한 색이다.
 */
#if defined( SW_VIEW_MODE_ROUGHNESS )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    return float4( saturate( roughness ).xxx, 1.0f );
}
#elif defined( SW_VIEW_MODE_METALLIC )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    return float4( saturate( metallic ).xxx, 1.0f );
}
#elif defined( SW_VIEW_MODE_NORMALS )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    return float4( normalize( worldNormal ) * 0.5f + 0.5f, 1.0f );
}
#elif defined( SW_VIEW_MODE_DEPTH )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    const float viewDepth = Transform::computeClipPosition( float4( worldPosition, 1.0f ), g_ViewProj ).w;
    return float4( saturate( viewDepth / kViewModeDepthRange ).xxx, 1.0f );
}
#elif defined( SW_VIEW_MODE_OVERDRAW )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    return float4( kViewModeOverdrawStep, kViewModeOverdrawStep * 0.5f, kViewModeOverdrawStep * 0.15f, 0.0f );
}
#elif defined( SW_VIEW_MODE_LOD_LEVEL )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    return float4( ViewMode::computeLODLevelColor( shading._lodEntry ), 1.0f );
}
#elif defined( SW_VIEW_MODE_LOD_FADE )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    return float4( ViewMode::computeLODFadeColor( shading._lodEntry ), 1.0f );
}
#elif defined( SW_VIEW_MODE_WIRE_OVERLAY )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    // ShadedWireframe 의 두 번째 드로우 — PSO 가 삼각형을 선으로 그리므로 단색이면 외곽선이다.
    return float4( kViewModeWireOverlayColor, 1.0f );
}
#elif defined( SW_VIEW_MODE_SHADING_PATH )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    return float4( ViewMode::computeShadingPathColor( shading._shadingModel ), 1.0f );
}
#elif defined( SW_VIEW_MODE_EMISSIVE )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    return float4( saturate( shading._emissive ), 1.0f );
}
#elif defined( SW_VIEW_MODE_MATERIAL_OCCLUSION )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    return float4( saturate( shading._occlusion ).xxx, 1.0f );
}
#elif defined( SW_VIEW_MODE_WORLD_POSITION )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    return float4( frac( worldPosition / kViewModeWorldPositionPeriod ), 1.0f );
}
#elif defined( SW_VIEW_MODE_SHADER_COMPLEXITY )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    // 층 하나의 비용 = 표면 평가 1 + 조명 식이 도는 라이트 수 × 셰이딩 모델의 엽 수. 알파 0 은 더하기다(Overdraw 와 같은 PSO).
    const float cost = 1.0f + (float)( LightGrid::computeVisitCount( worldPosition ) * ViewMode::computeLobeCount( shading._shadingModel ) );
    return float4( float3( 1.0f, 0.5f, 0.15f ) * ( cost * kViewModeShaderComplexityStep ), 0.0f );
}
#elif defined( SW_VIEW_MODE_TEXEL_DENSITY )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    // 픽셀 하나가 덮는 텍셀 수(알베도 알파 - 1, MaterialTexture::sampleTexelFootprint) ÷ 같은 픽셀이 덮는 월드 길이(m).
    const float3 worldArea  = cross( ddx( worldPosition ), ddy( worldPosition ) );
    const float  pixelTexel = max( albedo.a - 1.0f, 0.0f );
    return float4( ViewMode::computeTexelDensityColor( pixelTexel / max( sqrt( length( worldArea ) ), 1e-6f ) ), 1.0f );
}
#elif defined( SW_VIEW_MODE_SHADOW_CASCADE )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    return float4( ViewMode::computeShadowCascadeColor( worldPosition, albedo.rgb ), 1.0f );
}
#elif defined( SW_VIEW_MODE_BASE_COLOR )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    // 톤맵을 건너뛰는 표면 값 보기라(_bShowsBuffer) 알베도가 화면에 그대로 간다. Unlit 은 같은 알베도를 톤맵한다.
    return float4( albedo.rgb, 1.0f );
}
#elif defined( SW_VIEW_MODE_LIGHT_COMPLEXITY )
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    // 조명 식이 이 위치에서 도는 라이트 수 — 커서(LightCursor::begin)와 같은 그리드를 읽는다. 표면에서 세므로 디퍼드도 G버퍼가 색을 넘긴다.
    return float4( ViewMode::computeLightComplexityColor( LightGrid::computeVisitCount( worldPosition ) ), 1.0f );
}
#else
static float4 ViewMode::computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    // Unlit — 셰이더가 조명 없이 만든 색(알베도) 그대로.
    return float4( albedo.rgb, shadedColor.a );
}
#endif

/**
 * @brief 보기 모드가 표면의 색을 바꾼다 — 색을 덮는 모드(SW_VIEW_MODE_SKIPS_LIGHTING)는 최종 색과 알베도를 그 모드의 색으로, LightingOnly 는 알베도만 회색으로.
 * @details 색을 덮는 모드는 발광도 지운다. G버퍼 패스가 발광을 장면 색에 적고 디퍼드 조명이 그 위에 더하므로, 남기면 발광 머티리얼의 노멀 · 거칠기 색에 발광이 섞인다.
 */
#if SW_VIEW_MODE_SKIPS_LIGHTING
static void ViewMode::applyToSurface( inout float4 inoutLitColor, inout float4 inoutAlbedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, inout SurfaceShading inoutShading )
{
    inoutLitColor          = ViewMode::computeColor( inoutLitColor, inoutAlbedo, worldNormal, worldPosition, roughness, metallic, inoutShading );
    inoutAlbedo            = float4( inoutLitColor.rgb, inoutAlbedo.a );
    inoutShading._emissive = float3( 0.0f, 0.0f, 0.0f );
}
#else
static void ViewMode::applyToSurface( inout float4 inoutLitColor, inout float4 inoutAlbedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, inout SurfaceShading inoutShading )
{
    inoutAlbedo = float4( ViewMode::overrideLightingAlbedo( inoutAlbedo.rgb ), inoutAlbedo.a );
}
#endif

// G버퍼 알베도의 알파는 **셰이딩 모델 번호**다(shading_model_ids.h — 0 은 클리어: 그리지 않았다). 디퍼드 조명이 번호마다 사용자 칸을 푼다.
// 디퍼드 조명 패스는 머티리얼 PSO 가 아니라 뷰 모드를 모르므로, 뷰 모드를 받는 G버퍼 패스가 픽셀마다 적어 넘긴다(언리얼 G버퍼의 ShadingModelID 와 같은 자리).
// G버퍼 명세의 판이다 — C++ `GBufferLayout::kVersion`(Renderer/Pipeline/GBufferLayout.h)과 같아야 한다(단위 테스트 GBufferLayoutTest 가 맞춘다).
// 첨부 · 채널 · 인코딩을 바꾸면 두 곳을 함께 올린다. 판 3: 번호 · 반사율 · 가림 · 화면 속도 · 사용자 칸 · 발광.
#define SW_GBUFFER_LAYOUT_VERSION 0

static SurfaceShading SurfaceShading::make( uint shadingModel, uint lightingChannels )
{
    SurfaceShading shading;
    shading._lightingChannels = lightingChannels;
    shading._shadingModel     = shadingModel;
    shading._specular         = 0.5f;
    shading._occlusion        = 1.0f;
    shading._customData       = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    shading._emissive         = float3( 0.0f, 0.0f, 0.0f );
    shading._velocity         = float2( 0.0f, 0.0f );
    shading._distortion       = float2( 0.0f, 0.0f );
    shading._viewDepth        = 0.0f;
    shading._lodEntry         = 0xFFFFFFFFu;
    return shading;
}

/** @brief 0..1 둘을 4 비트씩(16 단계) 8 비트 UNORM 칸 하나에 싣는다 — 위 4 비트 @p high, 아래 4 비트 @p low. 읽는 쪽은 unpackPair 하나다. */
static float SurfaceShading::packPair( float high, float low )
{
    const uint highBits = (uint)round( saturate( high ) * 15.0f );
    const uint lowBits  = (uint)round( saturate( low ) * 15.0f );
    return (float)( highBits * 16u + lowBits ) / 255.0f;
}

static float2 SurfaceShading::unpackPair( float packed )
{
    const uint bits = (uint)round( saturate( packed ) * 255.0f );
    return float2( (float)( bits >> 4u ), (float)( bits & 15u ) ) / 15.0f;
}

/** @brief 코트 거칠기 칸 — 제곱근으로 싣는다. 물 · 눈물 · 기름막은 0.02 ~ 0.3 이라 4 비트 단계를 매끈한 쪽에 몰아야 하이라이트 크기가 튀지 않는다. */
static float SurfaceShading::packCoatRoughness( float roughness )
{
    return sqrt( saturate( roughness ) );
}

static float SurfaceShading::unpackCoatRoughness( float packed )
{
    return packed * packed;
}

static float SurfaceShading::packCoat( float weight, float roughness )
{
    return SurfaceShading::packPair( weight, SurfaceShading::packCoatRoughness( roughness ) );
}

static float2 SurfaceShading::unpackCoat( float packed )
{
    const float2 pair = SurfaceShading::unpackPair( packed );
    return float2( pair.x, SurfaceShading::unpackCoatRoughness( pair.y ) );
}

static float SurfaceShading::findBrightest( float3 color )
{
    return max( color.r, max( color.g, color.b ) );
}

/** @brief 색조 — 합 1 로 나눈 빨강 · 초록의 몫을 4 비트씩. 산란 색 · 시엔 색은 머티리얼 상수에 마스크 하나를 곱한 값이라 색조가 픽셀마다 흔들리지 않는다. */
static float SurfaceShading::packChroma( float3 color )
{
    const float  sum   = color.r + color.g + color.b;
    const float2 share = sum > 1e-5f ? color.rg / sum : float2( 1.0f / 3.0f, 1.0f / 3.0f );
    return SurfaceShading::packPair( share.x, share.y );
}

static float3 SurfaceShading::unpackColor( float brightest, float packedChroma )
{
    const float2 share  = SurfaceShading::unpackPair( packedChroma );
    const float3 chroma = float3( share, max( 1.0f - share.x - share.y, 0.0f ) );
    return chroma * ( brightest / max( SurfaceShading::findBrightest( chroma ), 1e-3f ) );
}

static GBufferLobes GBufferLobes::make()
{
    GBufferLobes lobes;
    lobes._coatWeight        = 0.0f;
    lobes._coatRoughness     = 0.0f;
    lobes._subsurfaceWrap    = float3( 0.0f, 0.0f, 0.0f );
    lobes._transmissionColor = float3( 0.0f, 0.0f, 0.0f );
    lobes._transmissionWrap  = 0.0f;
    lobes._sheenColor        = float3( 0.0f, 0.0f, 0.0f );
    lobes._sheenRoughness    = 0.0f;
    lobes._sheenWeight       = 0.0f;
    lobes._tangent           = float3( 1.0f, 0.0f, 0.0f );
    lobes._anisotropy        = 0.0f;
    lobes._irisNormal        = float3( 0.0f, 0.0f, 1.0f );
    lobes._irisWeight        = 0.0f;
    return lobes;
}

bool GBufferLobes::hasStoredCoat()
{
    return _coatWeight > 0.5f / 255.0f;
}

static SurfaceShading SurfaceShading::makeLayered( uint shadingModel, uint coatShadingModel, uint lightingChannels, GBufferLobes lobes )
{
    SurfaceShading shading = SurfaceShading::make( lobes.hasStoredCoat() ? coatShadingModel : shadingModel, lightingChannels );
    shading._customData    = SurfaceShading::packCustomData( shading._shadingModel, lobes );
    return shading;
}

/**
 * @brief 셰이딩 모델 번호를 키로 사용자 칸을 묶는다. 칸 배치는 shading_model_ids.h 표, 역은 deferred_lighting.hlsl applyShadingModel 이다.
 * @details 코트판 번호는 색을 밝은 채널 + 색조(packChroma)로 줄여 코트 칸을 만든다. 칸이 없는 번호(Unlit · DefaultLit · Hair)는 0 이다.
 */
static float4 SurfaceShading::packCustomData( uint shadingModel, GBufferLobes lobes )
{
    const float coat = SurfaceShading::packCoat( lobes._coatWeight, lobes._coatRoughness );
    // 디퍼드는 산란 모델의 투과 색을 알베도 × 세기로 푼다. 세기는 투과 색의 가장 밝은 채널이다.
    const float transmission = SurfaceShading::findBrightest( lobes._transmissionColor );
    const float sheenPair    = SurfaceShading::packPair( lobes._sheenRoughness, lobes._sheenWeight );
    float4      customData   = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    switch ( shadingModel )
    {
        case SW_SHADING_MODEL_ID_SUBSURFACE:
            customData = float4( lobes._subsurfaceWrap, transmission );
            break;
        case SW_SHADING_MODEL_ID_SUBSURFACE_COAT:
            customData = float4( SurfaceShading::findBrightest( lobes._subsurfaceWrap ), SurfaceShading::packChroma( lobes._subsurfaceWrap ), lobes._coatWeight,
                                 SurfaceShading::packPair( SurfaceShading::packCoatRoughness( lobes._coatRoughness ), transmission ) );
            break;
        case SW_SHADING_MODEL_ID_CLOTH:
            customData = float4( lobes._sheenColor, sheenPair );
            break;
        case SW_SHADING_MODEL_ID_CLOTH_COAT:
            customData = float4( SurfaceShading::findBrightest( lobes._sheenColor ), SurfaceShading::packChroma( lobes._sheenColor ), sheenPair, coat );
            break;
        case SW_SHADING_MODEL_ID_CLEAR_COAT:
            customData = float4( lobes._coatWeight, lobes._coatRoughness, 0.0f, 0.0f );
            break;
        case SW_SHADING_MODEL_ID_EYE:
            // 홍채 픽셀(8 비트 칸에서 0 이 아닌 마스크)은 산란 자리에 홍채 노멀을 싣는다. 홍채는 산란하지 않는다.
            customData = lobes._irisWeight > 0.5f / 255.0f ? float4( coat, Octahedral::encode( lobes._irisNormal ) * 0.5f + 0.5f, lobes._irisWeight )
                                                           : float4( lobes._coatWeight, lobes._coatRoughness, lobes._subsurfaceWrap.r, 0.0f );
            break;
        case SW_SHADING_MODEL_ID_THIN_TRANSLUCENT:
            customData = float4( lobes._transmissionColor, lobes._transmissionWrap );
            break;
        case SW_SHADING_MODEL_ID_THIN_TRANSLUCENT_COAT:
            customData = float4( SurfaceShading::findBrightest( lobes._transmissionColor ), SurfaceShading::packChroma( lobes._transmissionColor ), coat, lobes._transmissionWrap );
            break;
        case SW_SHADING_MODEL_ID_ANISOTROPIC:
            // 코트판 번호가 따로 없다 — a 칸이 비어 코트를 함께 싣는다.
            customData = float4( Octahedral::encode( lobes._tangent ) * 0.5f + 0.5f, lobes._anisotropy * 0.5f + 0.5f, lobes.hasStoredCoat() ? coat : 0.0f );
            break;
        default:
            break;
    }
    return customData;
}

#if SW_VIEW_MODE_SKIPS_LIGHTING
static uint SurfaceShading::resolveViewMode( uint shadingModel )
{
    return SW_SHADING_MODEL_ID_UNLIT;
}
#else
static uint SurfaceShading::resolveViewMode( uint shadingModel )
{
    return shadingModel;
}
#endif

/**
 * @brief 셰이딩 모델 번호(아래 4 비트)와 조명 채널(위 4 비트)을 8 비트 UNORM 칸 값으로. 읽는 쪽은 decodeShadingModel · decodeLightingChannels 다.
 * @details 식은 C++ 와 함께 읽는 shading_model_ids.h `ShadingModelPacking` 이다.
 */
static float SurfaceOutput::encodeShadingModel( uint shadingModel, uint lightingChannels )
{
    return ShadingModelPacking::encodeShadingModel( shadingModel, lightingChannels );
}

static uint SurfaceOutput::decodeShadingModel( float encoded )
{
    return ShadingModelPacking::decodeShadingModel( encoded );
}

/** @brief 칸 값의 받는 쪽 조명 채널 비트입니다. 디퍼드 조명이 이것으로 빛을 거른다. */
static uint SurfaceOutput::decodeLightingChannels( float encoded )
{
    return ShadingModelPacking::decodeLightingChannels( encoded );
}

/**
 * @brief G버퍼 머티리얼 칸(첨부 GBufferMaterial, R8G8B8A8_UNORM)에 적을 값 — r 금속도, g 거칠기(지각 거칠기, 제곱 전), b 반사율(Specular), a 머티리얼 가림.
 * @details 읽는 쪽은 11-3 절 PassTexture::loadGbufferMaterial 하나다. "그려졌다" 는 알베도 알파의 번호가 0 이 아닌 것이다(판 1 의 a 표시는 번호와 겹쳐 뺐다).
 */
static float4 SurfaceOutput::encodeGbufferMaterial( float roughness, float metallic, float specular, float occlusion )
{
    return float4( saturate( metallic ), saturate( roughness ), saturate( specular ), saturate( occlusion ) );
}

/**
 * @brief 표면을 **패스가 원하는 모양**으로 내보낸다.
 * @param roughness · metallic 보기 모드 Roughness · Metallic 이 보이는 값이다. 기본값을 두지 않는다 — 셰이더마다 자기 값(머티리얼 칸이나 그 셰이더의 정의)을 넘긴다.
 * @details 포워드는 셰이딩한 색 하나, G버퍼는 알베도(알파 = 셰이딩 모델) · 월드 노멀 · 머티리얼(금속도 · 거칠기) 셋. 노멀 인코딩은 한 군데뿐이어야
 *          한다 — 쓰는 쪽(여기)과 읽는 쪽(deferred_lighting)이 어긋나면 조명이 조용히 틀린다.
 *          보기 모드(Unlit · Normals · Depth · Overdraw)의 색도 여기서 바꾼다. G버퍼는 그 색을 알베도 칸에 셰이딩 모델 Unlit 으로 적어
 *          디퍼드 조명 패스가 그대로 낸다 — 조명 패스는 보기 모드 변형이 없다. 층을 더하는 모드(SW_VIEW_MODE_ADDS_LAYERS)만 장면 색에 바로 더한다.
 */
static SurfaceOutput SurfaceOutput::store( float4 litColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, SurfaceShading shading )
{
    ViewMode::applyToSurface( litColor, albedo, worldNormal, worldPosition, roughness, metallic, shading );
    return SurfaceOutput::pack( litColor, albedo, worldNormal, roughness, metallic, shading );
}

#if defined( SW_PASS_GBUFFER ) && SW_VIEW_MODE_ADDS_LAYERS
/**
 * @brief 층을 더하는 보기 모드의 G버퍼 — 색을 장면 색(LitColor)에만 더하고 번호 칸은 클리어 값(NONE)으로 남겨 디퍼드 조명 패스가 건너뛰게 한다.
 * @details 알베도 칸에 적으면 알파(번호 · 조명 채널)가 블렌드 계수가 되어 앞 층을 덮고, 겹칠 때마다 번호가 더해져 다른 셰이딩 모델로 풀린다.
 */
static SurfaceOutput SurfaceOutput::pack( float4 litColor, float4 albedo, float3 worldNormal, float roughness, float metallic, SurfaceShading shading )
{
    SurfaceOutput output;
    output._albedo     = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    output._normal     = float2( 0.0f, 0.0f );
    output._material   = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    output._velocity   = float2( 0.0f, 0.0f );
    output._customData = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    output._sceneColor = litColor;
    return output;
}
#elif defined( SW_PASS_GBUFFER )
static SurfaceOutput SurfaceOutput::pack( float4 litColor, float4 albedo, float3 worldNormal, float roughness, float metallic, SurfaceShading shading )
{
    SurfaceOutput output;
    output._albedo     = float4( albedo.rgb, SurfaceOutput::encodeShadingModel( SurfaceShading::resolveViewMode( shading._shadingModel ), shading._lightingChannels ) );
    output._normal     = Octahedral::encode( normalize( worldNormal ) );
    output._material   = SurfaceOutput::encodeGbufferMaterial( roughness, metallic, shading._specular, shading._occlusion );
    output._velocity   = shading._velocity;
    output._customData = saturate( shading._customData );
    output._sceneColor = float4( shading._emissive, 1.0f );
    return output;
}
#elif defined( SW_PASS_VELOCITY )
static SurfaceOutput SurfaceOutput::pack( float4 litColor, float4 albedo, float3 worldNormal, float roughness, float metallic, SurfaceShading shading )
{
    SurfaceOutput output;
    output._color = litColor;
    #if defined( SW_PASS_REACTIVE )
    const float coverage = saturate( litColor.a );
    output._velocity     = TranslucentHistory::packVelocity( shading._velocity, coverage );
    output._reactive     = TranslucentHistory::packReactive( coverage );
    #else
    output._velocity = shading._velocity;
    #endif
    return output;
}
#elif defined( SW_PASS_DISTORTION )
static SurfaceOutput SurfaceOutput::pack( float4 litColor, float4 albedo, float3 worldNormal, float roughness, float metallic, SurfaceShading shading )
{
    SurfaceOutput output;
    output._distortion = float4( shading._distortion, 0.0f, 1.0f );
    return output;
}
#elif defined( SW_PASS_WEIGHTED_TRANSPARENT )
/**
 * @brief 순서 대신 깊이로 앞뒤를 가르는 무게다(McGuire · Bavoil 2013 식 7 의 꼴). 거리 둘(SW_TRANSPARENT_WEIGHT_NEAR_RANGE · SW_TRANSPARENT_WEIGHT_FAR_RANGE, m)과 상한은 패스 XML 이 준다.
 * @details 앞 항은 가까운 층끼리, 뒤 항은 먼 층끼리의 차이를 벌린다. 아래 상한(1e-2)은 멀리서도 무게가 0 이 되어 평균이 깨지지 않게 한다.
 */
static float SurfaceOutput::computeTransparentWeight( float alpha, float viewDepth )
{
    const float nearRatio = viewDepth / SW_TRANSPARENT_WEIGHT_NEAR_RANGE;
    const float farRatio  = viewDepth / SW_TRANSPARENT_WEIGHT_FAR_RANGE;
    const float farSquare = farRatio * farRatio;
    return alpha * clamp( 10.0f / ( 1e-5f + nearRatio * nearRatio + farSquare * farSquare * farSquare ), 1e-2f, SW_TRANSPARENT_WEIGHT_MAX );
}

/**
 * @brief 곧은 알파 색을 무게와 함께 두 타깃으로 나눈다.
 * @details 더한 값이 half 를 넘으면 무한이 평균에 남으므로 층 하나를 자른다. 겹침 보기 모드(Overdraw)는 알파 0 에 더할 색을 내므로 무게 없이 그대로 더한다(합성이 무게 0 을 그 뜻으로 읽는다).
 */
static SurfaceOutput SurfaceOutput::pack( float4 litColor, float4 albedo, float3 worldNormal, float roughness, float metallic, SurfaceShading shading )
{
    const float  kMaxLayer = 8000.0f;
    const float  alpha     = saturate( litColor.a );
    const float  weight    = SurfaceOutput::computeTransparentWeight( alpha, shading._viewDepth );
    const float3 layer     = alpha > 0.0f ? litColor.rgb * weight : litColor.rgb;
    // 색이 상한을 넘으면 무게도 같은 비율로 줄인다 — 색만 자르면 밝은 층의 평균이 어두워진다.
    const float   scale = min( 1.0f, kMaxLayer / max( SurfaceShading::findBrightest( layer ), 1e-3f ) );
    SurfaceOutput output;
    output._accumulation = float4( layer * scale, alpha );
    output._weight       = float4( weight * scale, 0.0f, 0.0f, 0.0f );
    return output;
}
#else
static SurfaceOutput SurfaceOutput::pack( float4 litColor, float4 albedo, float3 worldNormal, float roughness, float metallic, SurfaceShading shading )
{
    SurfaceOutput output;
    output._color = litColor;
    return output;
}
#endif

#endif // SW_ENGINE_BINDING_OUTPUT_HLSLI

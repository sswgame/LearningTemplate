/**
 * lighting.hlsli — 씬 라이트 목록과 **조명 식 하나**.
 *
 * 포워드(`forward_lit.hlsl`)와 디퍼드(`deferred_lighting.hlsl`)가 이 파일의 같은 함수를 부른다.
 * 조명 식을 두 벌 두면 둘은 반드시 갈라진다("경로마다 다른 그림"). 언리얼도 포워드와 디퍼드가 같은 `FDeferredLightingCommon` 을 나눠 쓴다.
 *
 * 라이트는 상수버퍼가 아니라 **구조버퍼**(t8, `SW_SLOT_LIGHT_SRV`)다 — 개수가 씬마다 다르고,
 * 패스당 한 번 걸면 드로우 사이에 바인딩이 바뀌지 않는다(이 엔진의 규약).
 *
 * 그림자 맵은 **아틀라스 둘**이다(C++ `ShadowSetup.h`, 감사 RN-4). 방향광 아틀라스(ShadowMap)는 캐스케이드마다 사분면 하나(하나뿐이면 아틀라스 전체)를,
 * 점광 · 스폿 아틀라스(LocalShadowMap)는 점광이 칸 여섯(면마다 90° 원근), 스폿이 칸 하나를 쓴다. 필터 함수는 읽을 아틀라스(SW_ENGINE_ROLE 쌍)를 받는다. 어느 빛이 그림자를 받는지는 원소의 `params.x` 가 말하고,
 * 점광 · 스폿은 `params.w` 가 라이트 버퍼 꼬리(g_SwLightCount 부터)의 첫 타일 원소를 가리킨다.
 */

#ifndef SW_ENGINE_LIGHTING_HLSLI
#define SW_ENGINE_LIGHTING_HLSLI

#include "binding/binding.hlsli"

// 씬 라이트 한 개(LightData)의 정의는 light_data.hlsli 하나다 — 컴퓨트(light_grid.hlsl)도 같은 파일을 쓴다. float4 로만 채운 이유는 그 파일 머리 주석.
#include "shared/lighting/light_data.hlsli"
// 셰이딩 모델의 스칼라 식(GGX · 프레넬 · 시엔 …) 한 벌 — C++ 단위 테스트도 같은 파일을 읽는다(shared/surface/shading_math.hlsli).
#include "shared/surface/shading_math.hlsli"

SW_DECLARE_STRUCTURED_BUFFER( LightData, g_SwLights, SW_SLOT_LIGHT_SRV );

// PBR 칸이 없는 표면(머티리얼 없는 배치 · 스프라이트 · 툰 · 잎 · 왜곡 · 사용자 색 · 화면)은 거친 유전체로 본다. 조명 식과 보기 모드 Roughness · Metallic 이 이 값을 받는다.
static const float kRoughDielectricRoughness = 1.0f;
static const float kRoughDielectricMetallic  = 0.0f;

/** @brief 빛 버퍼 읽기 — 빛 구간은 g_SwLightCount, 뒤에 붙은 그림자 타일까지는 g_SwLightElementCount 가 범위다. */
struct LightBuffer
{
    static LightData loadElement( uint element );
};

/** @brief 빛 버퍼(빛 + 그림자 타일 꼬리)의 원소 하나입니다. 범위 밖이면 0 원소다 — 검사와 읽기가 한 곳이다(DX12 루트 SRV 는 경계 검사가 없다). */
static LightData LightBuffer::loadElement( uint element )
{
    const bool bValid = element < g_SwLightElementCount;
    LightData  light;
    light._positionRadius = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    light._colorIntensity = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    light._directionType  = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    light._params         = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    light._extra          = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    if ( bValid )
        light = g_SwLights[element];
    return light;
}

/**
 * @brief 3D 빛 하나의 확장 원소(빛별 옵션, binding_slots.hlsli 8 절의 SW_LIGHT_TYPE_EXTENSION 배치)를 읽은 값입니다. C++ 은 GPULightExtension::makeElement 한 곳이 쓴다.
 * @details 빛 원소의 extra.w 가 원소 번호다(0 이면 확장 없음). 확장이 없는 빛은 기본값(채널 0, 쿠키 · 프로필 없음)이라 버퍼를 더 읽지 않는다.
 */
struct LightExtension
{
    uint   _lightingChannels; // 조명 채널 비트
    int    _profileBase;      // IES 프로필 표의 첫 원소(g_SwLightProbes), SW_LIGHT_NO_PROFILE 이면 없다
    int    _cookieCell;       // 쿠키 아틀라스 칸, SW_LIGHT_NO_COOKIE_CELL 이면 없다
    float3 _cookieAxis;       // 빛의 로컬 +X(월드) — 쿠키 +U · IES 수평각 0°
    float3 _forwardAxis;      // 빛의 로컬 +Z(월드) — 점광 쿠키의 가운데 · IES 수직각 0°

    static LightExtension load( float typeSlot, float linkSlot );
    bool                  affectsChannels( uint receiverChannels );
    float3                sampleSpotCookie( float3 lightPosition, float3 lightDirection, float cosOuter, float3 worldPosition );
    float3                samplePointCookie( float3 lightPosition, float3 worldPosition );
    float3                toLightLocal( float3 direction );
};

/** @brief 쿠키 아틀라스(패스 역할 `LightCookieAtlas`) 읽기 — 2D 빛과 3D 빛이 같은 칸 배치를 읽는다(C++ LightCookieAtlas::computeCellRect). */
struct LightCookie
{
    static float3 sampleAtlasCell( int cell, float2 cellUV );
};

/**
 * @brief 쿠키 칸 @p cell 의 칸 안 uv @p cellUV([0, 1], 위가 v = 0) 색입니다. 칸이 없거나 아틀라스가 안 걸렸으면 흰색입니다.
 * @details 칸 가장자리는 반 텍셀 안쪽으로 잘라 이웃 칸이 번지지 않게 한다. 두 조건을 `||` 로 묶지 않고 겹친다 — DXC 의 단락 평가 phi 를 NVIDIA GL 이 틀린 적이 있다(light_2d_cookie 골든).
 */
static float3 LightCookie::sampleAtlasCell( int cell, float2 cellUV )
{
    float3 color = float3( 1.0f, 1.0f, 1.0f );
    SW_BRANCH if ( cell >= 0 )
    {
        SW_BRANCH if ( g_LightCookieAtlasIndex != kInvalidIndex )
        {
            const float  cells   = (float)SW_LIGHT_COOKIE_CELLS_PER_ROW;
            const float  inset   = 0.5f * cells / (float)SW_LIGHT_COOKIE_ATLAS_SIZE;
            const float2 origin  = float2( (float)( (uint)cell % SW_LIGHT_COOKIE_CELLS_PER_ROW ), (float)( (uint)cell / SW_LIGHT_COOKIE_CELLS_PER_ROW ) );
            const float2 atlasUV = ( origin + clamp( saturate( cellUV ), inset, 1.0f - inset ) ) / cells;
            color                = PassTexture::sampleLightCookieAtlas( atlasUV ).rgb;
        }
    }
    return color;
}

/** @brief 빛 원소의 종류 칸 @p typeSlot(directionType.w)과 확장 번호 칸 @p linkSlot(extra.w)으로 확장을 읽습니다. 확장을 받지 않는 종류(2D 빛 — extra.w 가 쿠키 칸)거나 번호가 0 이면 기본값이다. */
static LightExtension LightExtension::load( float typeSlot, float linkSlot )
{
    const uint     lightType = (uint)( typeSlot + 0.5f );
    const uint     element   = (uint)( linkSlot + 0.5f );
    LightExtension extension;
    extension._lightingChannels = SW_LIGHTING_CHANNEL_DEFAULT_MASK;
    extension._profileBase      = SW_LIGHT_NO_PROFILE;
    extension._cookieCell       = SW_LIGHT_NO_COOKIE_CELL;
    extension._cookieAxis       = float3( 1.0f, 0.0f, 0.0f );
    extension._forwardAxis      = float3( 0.0f, 0.0f, 1.0f );
    SW_BRANCH if ( element > 0u )
    {
        SW_BRANCH if ( LightTypeMask::has( SW_LIGHT_TYPE_EXTENSION_MASK, lightType ) )
        {
            const LightData raw         = LightBuffer::loadElement( element );
            extension._lightingChannels = (uint)( raw._positionRadius.x + 0.5f );
            extension._profileBase      = (int)floor( raw._positionRadius.y + 0.5f );
            extension._cookieCell       = (int)floor( raw._extra.w + 0.5f );
            extension._cookieAxis       = raw._directionType.xyz;
            extension._forwardAxis      = raw._colorIntensity.xyz;
        }
    }
    return extension;
}

/** @brief 받는 쪽 채널 비트 @p receiverChannels 와 이 빛의 채널이 겹치면 true 입니다(언리얼 Lighting Channels 와 같은 겹침 판정). */
bool LightExtension::affectsChannels( uint receiverChannels )
{
    return ( _lightingChannels & receiverChannels ) != 0u;
}

/**
 * @brief 받는 쪽 조명 채널 비트 @p receiverChannels(InstanceData::getLightingChannels 와 같은 뜻)를 이 원소가 비추면 true 입니다.
 * @details 확장을 받는 3D 빛만 조명 채널로 거른다. 프로브 · 2D 원소는 늘 통과한다(언리얼도 조명 채널이 반사 캡처 · 간접광을 거르지 않는다).
 */
bool LightData::affectsReceiver( uint receiverChannels )
{
    const uint lightType = (uint)( _directionType.w + 0.5f );
    bool       bAffects  = true;
    SW_BRANCH if ( LightTypeMask::has( SW_LIGHT_TYPE_EXTENSION_MASK, lightType ) )
    {
        bAffects = LightExtension::load( _directionType.w, _extra.w ).affectsChannels( receiverChannels );
    }
    return bAffects;
}

/**
 * @brief 스폿 쿠키 색입니다. 쿠키가 없으면 흰색입니다.
 * @details 쿠키는 바깥 원뿔을 덮는 정사각 투영이다(유니티 Spot Light Cookie · Godot light_projector 와 같은 덮개). +U 는 확장의 쿠키 축(빛의 로컬 +X), +V 는 cross( 빛 방향, 쿠키 축 ) 의 반대다(텍스처는 위가 v = 0).
 */
float3 LightExtension::sampleSpotCookie( float3 lightPosition, float3 lightDirection, float cosOuter, float3 worldPosition )
{
    const float3 delta    = worldPosition - lightPosition;
    const float  depth    = max( dot( delta, lightDirection ), 1e-4f );
    const float  sinOuter = sqrt( saturate( 1.0f - cosOuter * cosOuter ) );
    const float  tanOuter = max( sinOuter / max( cosOuter, 1e-4f ), 1e-4f );
    const float3 upAxis   = cross( lightDirection, _cookieAxis );
    const float2 local    = float2( dot( delta, _cookieAxis ), dot( delta, upAxis ) ) / ( depth * tanOuter ); // [-1, 1] 이 바깥 원뿔
    return LightCookie::sampleAtlasCell( _cookieCell, float2( local.x * 0.5f + 0.5f, 0.5f - local.y * 0.5f ) );
}

/** @brief 월드 방향 @p direction 을 빛의 로컬 틀(x = 로컬 +X, y = cross( 로컬 +Z, 로컬 +X ), z = 로컬 +Z)로 옮깁니다. 스폿 쿠키의 +V 축과 같은 틀이다. */
float3 LightExtension::toLightLocal( float3 direction )
{
    return float3( dot( direction, _cookieAxis ), dot( direction, cross( _forwardAxis, _cookieAxis ) ), dot( direction, _forwardAxis ) );
}

/**
 * @brief 점광 쿠키 색입니다. 쿠키가 없으면 흰색입니다.
 * @details 쿠키 텍스처는 빛 로컬 방향의 옥타헤드럴 사상(Octahedral::encode)이다. 텍스처 가운데가 로컬 +Z, +U 가 로컬 +X 쪽이다(위가 v = 0).
 *          큐브 여섯 칸 대신 칸 하나라 아틀라스 칸을 아끼고 모바일에서 한 번만 읽는다(유니티 HDRP 도 점광 쿠키를 옥타헤드럴로 아틀라스에 담는다. 언리얼 Light Function 은 머티리얼이라 견줄 자리가 없다).
 */
float3 LightExtension::samplePointCookie( float3 lightPosition, float3 worldPosition )
{
    const float3 local   = toLightLocal( worldPosition - lightPosition );
    const float2 encoded = Octahedral::encode( normalize( local + float3( 0.0f, 0.0f, 1e-6f ) ) );
    return LightCookie::sampleAtlasCell( _cookieCell, float2( encoded.x * 0.5f + 0.5f, 0.5f - encoded.y * 0.5f ) );
}

// 라이트 프로브의 SH9(프로브 하나가 float4 일곱 개). 볼륨 원소(SW_LIGHT_TYPE_PROBE_VOLUME)가 첫 프로브 번호를 싣는다 — 읽는 함수는 LightProbe::load 하나다.
SW_DECLARE_STRUCTURED_BUFFER( float4, g_SwLightProbes, SW_SLOT_LIGHT_PROBE_SRV );

// 이 헤더가 내놓는 함수의 묶음 — 선언만 둔다(정의는 아래, binding.hlsli 0-1 절과 같은 방식). 빛 원소 하나의 함수는 LightData(light_data.hlsli) 멤버다.
/** @brief 그림자 아틀라스 읽기 — 방향광 캐스케이드와 필터(필터는 아틀라스 둘이 같이 쓴다). 점광 · 스폿은 LightData::sampleLocalShadow 다. */
struct Shadow
{
    static float filterAtlas( uint atlasIndex, uint atlasSlot, float2 uv, float depth, float texelUV, bool bClamp, float2 clampMin, float2 clampMax );
    static bool  usesSoftFilter();
    static float findBlockerDepth( uint atlasIndex, uint atlasSlot, float2 uv, float depth, float texelUV, float2 clampMin, float2 clampMax, float searchTexels, out bool outFound );
    static float filterDisk( uint atlasIndex, uint atlasSlot, float2 uv, float depth, float texelUV, float2 clampMin, float2 clampMax, float radiusTexels );
    static bool  usesMomentMap();
    static float sampleMomentMap( float2 uv, float depth, float texelUV, float2 clampMin, float2 clampMax );
    static float sampleCascade( uint cascadeIndex, float3 worldPosition, float3 worldNormal, out bool outInside );
    static float sampleVirtualPages( float3 worldPosition, float3 worldNormal );
    static float sampleAtWorld( float3 worldPosition, float3 worldNormal );
    static float sampleBeforeLightLoop( float3 worldPosition, float3 worldNormal );
};

/** @brief 라이트 프로브 SH9(g_SwLightProbes). */
struct LightProbe
{
    static float4 readElement( uint elementIndex );
    static float4 load( uint probeIndex, uint element );
    static float3 evaluateSphericalHarmonics( uint probeIndex, float3 normal );
    static float3 evaluateElements( float4 arrElement[SW_LIGHT_PROBE_FLOAT4_COUNT], float3 normal );
    static float2 loadVisibilityTexel( uint firstElement, uint texel );
    static float2 sampleVisibilityMoments( uint firstElement, float3 direction );
};

// 프로브 GI 빛샘 막기 계수 — 값은 Config/Engine/EngineConfig.json `_render._probeVisibility` 가 정본이고 엔진이 모든 컴파일에 define 으로 넣는다(ShaderCompiler::appendEngineDefines).
#if !defined( SW_PROBE_NORMAL_BIAS ) || !defined( SW_PROBE_VIEW_BIAS ) || !defined( SW_PROBE_BACKFACE_FLOOR ) || !defined( SW_PROBE_CHEBYSHEV_EXPONENT )
    #error "SW_PROBE_* is not defined - the engine injects it from EngineConfig _render._probeVisibility"
#endif
static const float kProbeNormalBias        = SW_PROBE_NORMAL_BIAS;        // 표면을 노멀 쪽으로 띄우는 거리(가장 짧은 프로브 간격의 비율)
static const float kProbeViewBias          = SW_PROBE_VIEW_BIAS;          // 표면을 카메라 쪽으로 띄우는 거리(같은 비율)
static const float kProbeBackfaceFloor     = SW_PROBE_BACKFACE_FLOOR;     // 표면 뒤 프로브의 가중 하한
static const float kProbeChebyshevExponent = SW_PROBE_CHEBYSHEV_EXPONENT; // 체비쇼프 가시성 지수

/** @brief 반사 프로브 텍셀 읽기. 원소 하나의 반사는 LightData::sampleReflectionProbe 다. */
struct ReflectionProbe
{
    static float2 encodeOctahedral( float3 direction );
    static float3 sampleLevel( uint firstTexel, uint resolution, uint level, float2 uv );
    static float3 sampleRoughness( uint firstTexel, uint resolution, uint levelCount, float2 uv, float roughness );
};

/**
 * @brief 스카이 라이트 — 씬의 하늘을 거칠기 단계마다 거른 환경광(FrameCB g_SkyLight,배치는 binding_slots.hlsli 8 절). 반사 프로브 · 프로브 볼륨이 덮지 않는 곳의 환경광이다.
 * @details 언리얼 Sky Light · 유니티 Environment Reflections / Lighting(Skybox) · Godot Sky 자리. 라이트 원소가 아니라 엔진 상수라 라이트 루프 밖(물의 하늘 반사)에서도 읽는다.
 */
struct SkyLight
{
    static bool   isEnabled();
    static float3 sampleSpecular( float3 direction, float roughness );
    static float3 sampleDiffuse( float3 normal );
};

/**
 * @brief 사각형 면광원의 LTC 적분(Heitz · Dupuy · Hill · Neubelt 2016). 원소 하나의 셰이딩은 LightData::evaluateRectLight 다.
 * @details 표(C++ LTCTable, 프로브 버퍼 t13)는 GGX 엽을 코사인 분포로 되돌리는 M⁻¹ 과 반사율이다. 꼭짓점을 M⁻¹ 로 옮겨 코사인의 다각형 적분(변마다 닫힌 꼴)으로 반사를 푼다.
 *          지평선 자르기는 다각형을 자르지 않고 구 근사(ShadingMath::computeLTCClippedSphereFormFactor)로 한다. 언리얼 Rect Light 도 같은 LTC 다(기억에 의존한 비교).
 */
struct RectLight
{
    static float3 toLocal( float3 vec, float3 tangent, float3 bitangent, float3 normal );
    static float3 integrateEdge( float3 from, float3 to );
    static float3 integrateQuad( float3 corner0, float3 corner1, float3 corner2, float3 corner3 );
    static float3 applyInverseMatrix( float4 inverseMatrix, float3 vec );
    static void   loadTable( uint firstElement, float roughness, float normalDotView, out float4 outInverseMatrix, out float4 outAmplitude );
};

/**
 * @brief 조명 식 — 포워드와 디퍼드가 같은 함수를 부른다.
 * @details 빛 · 앰비언트 밖에서 더하는 림 항은 두지 않는다. 언리얼 · 유니티 기본 Lit 처럼 가장자리 밝기는 환경 반사의 프레넬(`computeEnvironmentSpecular`)이 낸다.
 */
struct Lighting
{
    static float3 shadeLights( float3 albedo, float3 worldPosition, float3 normal, float roughness, float metallic, float occlusion, uint receiverChannels );
};

/**
 * @brief 아틀라스의 한 점 둘레를 3x3 PCF 로 비교합니다 — 탭 하나가 2x2 쌍선형 비교라 가장자리의 텍셀 계단이 보이지 않는다(가장자리가 텍셀 세 개 폭으로 번진다).
 * @details 값은 텍셀 간격으로 놓은 쌍선형 탭 아홉의 평균이고, 읽기는 넷이다. 축마다 아홉 탭의 합은 텍셀 넷에 (1-f, 1, 1, f)/3 의 가중이라, 앞 둘은
 *          가중 (2-f)/3 인 쌍선형 탭 하나로, 뒤 둘은 (1+f)/3 인 탭 하나로 같은 값이 나온다(언리얼 · 유니티 URP 도 가중 쌍선형 탭으로 읽기를 줄인다).
 * @param atlasIndex 읽을 아틀라스 — `SW_ENGINE_ROLE( ShadowMap )` 또는 `SW_ENGINE_ROLE( LocalShadowMap )` 로 (atlasIndex, atlasSlot) 둘을 넘긴다
 * @param texelUV  아틀라스 텍셀 하나의 UV 폭
 * @param clampMin 탭을 이 사각형 안으로 자른다(칸 경계 — 옆 칸을 읽지 않게). 텍셀 중심이라 탭 위치를 자르는 것이 텍셀 번호를 자르는 것과 같다. 아틀라스 전체면 자르지 않아도 된다(bClamp = false).
 */
static float Shadow::filterAtlas( uint atlasIndex, uint atlasSlot, float2 uv, float depth, float texelUV, bool bClamp, float2 clampMin, float2 clampMax )
{
    const float2 texel    = uv / texelUV - 0.5f;
    const float2 base     = floor( texel );
    const float2 fraction = texel - base;
    const float2 weight0  = 2.0f - fraction; // 가중 × 3
    const float2 weight1  = 1.0f + fraction;
    float2       tap0     = ( base - 0.5f + 1.0f / weight0 ) * texelUV;     // 텍셀 base-1 + 1/(2-f) 의 uv
    float2       tap1     = ( base + 1.5f + fraction / weight1 ) * texelUV; // 텍셀 base+1 + f/(1+f) 의 uv
    if ( bClamp )
    {
        tap0 = clamp( tap0, clampMin, clampMax );
        tap1 = clamp( tap1, clampMin, clampMax );
    }
#if defined( DX11 )
    // FXC 만 탭 넷(x · y 마다 앞 탭 · 뒤 탭)을 반복으로 돈다 — FXC 는 빛 고리 · 캐스케이드 안에 펼친 비교 읽기를 한 덩어리로 최적화해 컴파일 시간이 는다(common.hlsli `SW_UNROLL_EXCEPT_FXC` 와 같은 까닭,
    // appearance_lit 픽셀 12 변형의 fxc CPU 시간 312.5 → 294.4 초). 식은 아래와 같고 더하는 차례도 같다. 다른 컴파일러는 아래 펼친 식 그대로다 — 반복을 `[unroll]` 로 적으면 DXC 의 DXIL 이 달라진다
    // (forward_lit 픽셀: 곱 8 개가 묶이고 분기 6 개가 는다).
    float lit = 0.0f;
    SW_LOOP for ( uint tap = 0u; tap < 4u; ++tap )
    {
        const bool   bSecondX = ( tap & 1u ) != 0u;
        const bool   bSecondY = ( tap & 2u ) != 0u;
        const float2 tapUV    = float2( bSecondX ? tap1.x : tap0.x, bSecondY ? tap1.y : tap0.y );
        const float  weight   = ( bSecondX ? weight1.x : weight0.x ) * ( bSecondY ? weight1.y : weight0.y );
        lit += weight * Bindless::sampleShadowComparison( atlasIndex, atlasSlot, tapUV, depth );
    }
#else
    const float lit = weight0.x * weight0.y * Bindless::sampleShadowComparison( atlasIndex, atlasSlot, tap0, depth ) +
                      weight1.x * weight0.y * Bindless::sampleShadowComparison( atlasIndex, atlasSlot, float2( tap1.x, tap0.y ), depth ) +
                      weight0.x * weight1.y * Bindless::sampleShadowComparison( atlasIndex, atlasSlot, float2( tap0.x, tap1.y ), depth ) +
                      weight1.x * weight1.y * Bindless::sampleShadowComparison( atlasIndex, atlasSlot, tap1, depth );
#endif
    return lit * ( 1.0f / 9.0f );
}

/** @brief 그림자 필터 품질이 PCSS 인지입니다(g_ShadowFilter.x — C++ ShadowFilterMode). 아니면 위의 3x3 PCF 그대로다(모멘트 필터도 깊이를 읽는 자리는 PCF 다). */
static bool Shadow::usesSoftFilter()
{
    return (uint)( g_ShadowFilter.x + 0.5f ) == SW_SHADOW_FILTER_PCSS;
}

/** @brief 이 패스가 방향광 그림자를 깊이 대신 모멘트 맵(shadow_moment.hlsl)으로 읽는지입니다. 모멘트 패스가 돌지 않은 뷰는 칸이 비어 필터 값과 상관없이 깊이를 읽는다. */
static bool Shadow::usesMomentMap()
{
#if defined( SW_SURFACE_READS_SHADOW_MOMENT )
    return g_ShadowMomentIndex != kInvalidIndex;
#else
    return false;
#endif
}

/**
 * @brief 모멘트 맵에서 방향광 가림을 잽니다(1 = 빛). 블러는 굽는 패스가 했고 여기서는 이웃 네 텍셀만 섞는다.
 * @details 지수는 텍셀마다 가림을 구해 섞고(저장값이 로그라 먼저 섞으면 식이 아니다), 분산은 모멘트를 섞은 뒤 한 번 구한다. 셰이더가 직접 섞는 것은 32 비트 실수 형식의 선형 필터가
 *          모든 장치에 있지 않아서다(WebGPU `float32-filterable` 은 선택 기능).
 */
static float Shadow::sampleMomentMap( float2 uv, float depth, float texelUV, float2 clampMin, float2 clampMax )
{
    const float2 position    = uv / texelUV - 0.5f;
    const float2 base        = floor( position );
    const float2 blend       = position - base;
    const float  receiver    = ShadingMath::computeShadowMomentDepth( depth, g_ShadowFilter.y );
    float2       moment      = float2( 0.0f, 0.0f );
    float        exponential = 0.0f;
    SW_UNROLL for ( uint corner = 0u; corner < 4u; ++corner )
    {
        const float2 offset = float2( corner & 1u, corner >> 1u );
        const float2 axis   = lerp( 1.0f - blend, blend, offset );
        const float  weight = axis.x * axis.y;
        const float2 tapUV  = clamp( ( base + offset + 0.5f ) * texelUV, clampMin, clampMax );
        const float2 stored = Bindless::loadEngineTexel( SW_ENGINE_ROLE( ShadowMoment ), int2( tapUV / texelUV ) ).rg;
        moment += stored * weight;
        exponential += ShadingMath::computeExponentialShadowVisibility( stored.x, receiver, g_ShadowFilter.z ) * weight;
    }
    const bool bExponential = (uint)( g_ShadowFilter.x + 0.5f ) == SW_SHADOW_FILTER_EXPONENTIAL;
    return bExponential ? exponential : ShadingMath::computeVarianceShadowVisibility( moment.x, moment.y, receiver, g_ShadowFilter.z, g_ShadowFilter.w );
}

/**
 * @brief PCSS 1 단계 — 반지름 @p searchTexels 안에서 받는 점보다 빛에 가까운 깊이(가리개)의 평균 NDC 깊이를 찾습니다. 탭은 4x4 격자이고 원본 깊이를 텍셀 그대로 읽는다(비교 샘플러가 아니다).
 * @param outFound 가리개가 하나도 없으면 false — 그 점은 다 빛을 받으므로 필터를 건너뛴다.
 */
static float Shadow::findBlockerDepth( uint atlasIndex, uint atlasSlot, float2 uv, float depth, float texelUV, float2 clampMin, float2 clampMax, float searchTexels, out bool outFound )
{
    float blockerSum   = 0.0f;
    float blockerCount = 0.0f;
    SW_UNROLL_EXCEPT_FXC for ( int offsetY = 0; offsetY < 4; ++offsetY )
    {
        SW_UNROLL_EXCEPT_FXC for ( int offsetX = 0; offsetX < 4; ++offsetX )
        {
            const float2 offset = ( float2( offsetX, offsetY ) - 1.5f ) * ( searchTexels / 1.5f );
            const float2 tapUV  = clamp( uv + offset * texelUV, clampMin, clampMax );
            const float  stored = Bindless::loadEngineTexel( atlasIndex, atlasSlot, int2( tapUV / texelUV ) ).r;
            if ( stored < depth )
            {
                blockerSum += stored;
                blockerCount += 1.0f;
            }
        }
    }
    outFound = atlasIndex != kInvalidIndex && blockerCount > 0.0f;
    return outFound ? blockerSum / blockerCount : depth;
}

/** @brief PCSS 2 단계 — 반지름 @p radiusTexels 의 4x4 격자 비교 탭(탭 하나가 2x2 쌍선형 비교)입니다. 탭은 칸 사각형 안으로 자른다. */
static float Shadow::filterDisk( uint atlasIndex, uint atlasSlot, float2 uv, float depth, float texelUV, float2 clampMin, float2 clampMax, float radiusTexels )
{
    float lit = 0.0f;
    SW_UNROLL_EXCEPT_FXC for ( int offsetY = 0; offsetY < 4; ++offsetY )
    {
        SW_UNROLL_EXCEPT_FXC for ( int offsetX = 0; offsetX < 4; ++offsetX )
        {
            const float2 offset = ( float2( offsetX, offsetY ) - 1.5f ) * ( radiusTexels / 1.5f );
            lit += Bindless::sampleShadowComparison( atlasIndex, atlasSlot, clamp( uv + offset * texelUV, clampMin, clampMax ), depth );
        }
    }
    return lit * ( 1.0f / 16.0f );
}

/**
 * @brief 방향광 캐스케이드 하나에서 가림을 잽니다(1 = 빛). 그 캐스케이드 볼륨 밖이면 @p outInside 가 false 이고 값은 1 이다.
 * @details 캐스케이드는 기준 볼륨(g_LightViewProj)과 빛 회전 · 깊이 구간이 같아 xy 만 배율 · 이동으로 옮긴다. 텍셀이 배율만큼 작으므로
 *          노멀 오프셋 · 깊이 바이어스(g_ShadowParams.z · x 는 기준 볼륨의 값)도 배율로 나눈다. 칸 원점은 사분면 c 다(칸 배율 0.5 일 때).
 */
static float Shadow::sampleCascade( uint cascadeIndex, float3 worldPosition, float3 worldNormal, out bool outInside )
{
    const float4 cascade        = ShadowCascade::load( cascadeIndex );
    const float  scale          = cascade.x;
    const float3 samplePosition = worldPosition + worldNormal * ( g_ShadowParams.z / scale );
    const float4 lightClip      = mul( float4( samplePosition, 1.0f ), g_LightViewProj );
    const float3 ndc            = lightClip.xyz / lightClip.w;
    const float2 tileUV         = ( ndc.xy * scale + cascade.yz ) * float2( 0.5f, -0.5f ) + 0.5f;
    const float  tileScale      = g_ShadowCascadeLayout.y;
    const float2 tileOrigin     = float2( cascadeIndex & 1u, cascadeIndex >> 1u ) * tileScale;
    const float2 uv             = tileOrigin + tileUV * tileScale;
    outInside                   = lightClip.w > 0.0f && tileUV.x >= 0.0f && tileUV.x <= 1.0f && tileUV.y >= 0.0f && tileUV.y <= 1.0f && ndc.z >= 0.0f && ndc.z <= 1.0f;

    // 바이어스(g_ShadowParams.x · z)가 없으면 자기 자신에 그림자가 져 표면이 줄무늬가 된다(shadow acne). 간격은 아틀라스 텍셀 하나의 UV 폭이다.
    // 칸이 아틀라스 전체가 아니면 탭을 칸 안(반 텍셀 안쪽)으로 자른다 — 옆 사분면은 다른 캐스케이드의 깊이다.
    const float  texelUV  = g_ShadowParams.w * tileScale;
    const bool   bClamp   = tileScale < 1.0f;
    const float2 clampMin = tileOrigin + 0.5f * texelUV;
    const float2 clampMax = tileOrigin + tileScale - 0.5f * texelUV;
    const float  depth    = ndc.z - g_ShadowParams.x / scale;
    float        lit      = 1.0f;
    // 분기는 "칸 안 → 그 안에서 품질" 으로 겹친다. `outInside && 품질` / `else if ( outInside )` 로 두면 NVIDIA GL(ARB_gl_spirv)이 칸 밖 점도 안으로 컴파일해
    // 잘린 탭이 그늘을 읽었다 — 캐스케이드 상자 옆면 밖 바닥이 직선 경계로 어두웠다(kaykit_combat GL 10%, 같은 SPIR-V 의 Vulkan 은 맞다).
    SW_BRANCH if ( outInside )
    {
        SW_BRANCH if ( Shadow::usesMomentMap() )
        {
            lit = Shadow::sampleMomentMap( uv, depth, texelUV, clampMin, clampMax );
        }
        else SW_BRANCH if ( Shadow::usesSoftFilter() )
        {
            // PCSS — 반그림자 폭은 NDC 깊이 차 × g_ShadowFilter.y(기준 볼륨 텍셀) × 캐스케이드 배율이다(C++ ShadowFilter 와 같은 글 ShadingMath).
            // 가리개 찾기 반지름은 이 점이 가질 수 있는 가장 넓은 반그림자(가리개가 깊이 0)다.
            const float searchTexels = ShadingMath::computeDirectionalShadowKernelRadius( depth, 0.0f, g_ShadowFilter.y, scale, g_ShadowFilter.w, g_ShadowFilter.z );
            bool        bBlocked     = false;
            const float blocker      = Shadow::findBlockerDepth( SW_ENGINE_ROLE( ShadowMap ), uv, depth, texelUV, clampMin, clampMax, searchTexels, bBlocked );
            const float radius       = ShadingMath::computeDirectionalShadowKernelRadius( depth, blocker, g_ShadowFilter.y, scale, g_ShadowFilter.w, g_ShadowFilter.z );
            lit                      = bBlocked ? Shadow::filterDisk( SW_ENGINE_ROLE( ShadowMap ), uv, depth, texelUV, clampMin, clampMax, radius ) : 1.0f;
        }
        else
        {
            lit = Shadow::filterAtlas( SW_ENGINE_ROLE( ShadowMap ), uv, depth, texelUV, bClamp, clampMin, clampMax );
        }
    }
    // 세기는 g_ShadowParams.y — 완전한 검정이 아니라 "얼마나 어두워지는가" 다.
    return lerp( 1.0f - g_ShadowParams.y, 1.0f, saturate( lit ) );
}

/**
 * @brief 가상 그림자 페이지에서 방향광 가림을 잽니다(1 = 빛, g_ShadowParams.y 세기 적용). 페이지가 없는 점은 1 이다 — 캐스케이드와의 최솟값으로 쓴다.
 * @details 머리 원소 둘(빛 축 · 상수, 레벨 창)과 페이지 표는 g_SwLights 의 빛 뒤 g_VirtualShadowElement - 1 자리다(C++ VirtualShadowClipmap::appendElements).
 *          가장 촘촘한 레벨부터 그 점의 페이지가 풀에 있는지 본다. 페이지는 정적 메시만 담으므로 움직이는 메시의 그림자는 캐스케이드가 맡는다.
 */
#if defined( SW_SURFACE_READS_VIRTUAL_SHADOW )
static float Shadow::sampleVirtualPages( float3 worldPosition, float3 worldNormal )
{
    float result = 1.0f;
    SW_BRANCH if ( g_VirtualShadowElement != 0u )
    {
        const uint      first  = g_SwLightCount + g_VirtualShadowElement - 1u;
        const LightData header = LightBuffer::loadElement( first );
        const LightData levels = LightBuffer::loadElement( first + 1u );
        // 레벨마다 (창 원점 x, y, 페이지 한 변 m, 0)
        const float4 arrLevel[4] = { levels._positionRadius, levels._colorIntensity, levels._directionType, levels._params };
        // 반복은 페이지만 고른다. 텍스처는 밖에서 한 번 읽어 필터 탭이 레벨 수만큼 펼쳐지지 않는다.
        uint   pageEntry      = 0u; // 풀 칸 + 1
        float  pageTexelWorld = 0.0f;
        float3 pagePosition   = float3( 0.0f, 0.0f, 0.0f );
        float2 pageFraction   = float2( 0.0f, 0.0f );
        for ( uint level = 0u; level < 4u; ++level )
        {
            const float pageSize   = arrLevel[level].z;
            const float texelWorld = pageSize / header._extra.z;
            // 페이지를 고르기 전에 노멀 오프셋을 먹인다 — 텍셀 크기가 레벨마다 다르다.
            const float3 samplePosition = worldPosition + worldNormal * ( header._extra.y * texelWorld );
            const float2 pageCoord      = float2( dot( samplePosition, header._positionRadius.xyz ), dot( samplePosition, header._colorIntensity.xyz ) ) / pageSize;
            const int2   local          = int2( floor( pageCoord ) ) - int2( arrLevel[level].xy );
            const bool   bInWindow      = pageEntry == 0u && all( local >= int2( 0, 0 ) ) && all( local < int2( 16, 16 ) );
            SW_BRANCH if ( bInWindow )
            {
                const uint      entryIndex   = level * 256u + uint( local.y ) * 16u + uint( local.x );
                const LightData table        = LightBuffer::loadElement( first + 2u + entryIndex / 20u );
                const float4    arrVector[5] = { table._positionRadius, table._colorIntensity, table._directionType, table._params, table._extra };
                pageEntry                    = uint( arrVector[( entryIndex % 20u ) / 4u][entryIndex % 4u] );
                pageTexelWorld               = texelWorld;
                pagePosition                 = samplePosition;
                pageFraction                 = pageCoord - floor( pageCoord );
            }
        }
        const float depth   = ( dot( pagePosition, header._directionType.xyz ) - header._colorIntensity.w ) * header._directionType.w;
        const bool  bInPage = pageEntry != 0u && depth >= 0.0f && depth <= 1.0f;
        SW_BRANCH if ( bInPage )
        {
            const float2 pageUV   = pageFraction * header._params.y + header._params.x;
            const uint   slot     = pageEntry - 1u;
            const float2 cell     = float2( slot % 16u, slot / 16u );
            const float2 uv       = ( cell + float2( pageUV.x, 1.0f - pageUV.y ) ) * header._params.z;
            const float  texelUV  = header._params.w;
            const float2 clampMin = cell * header._params.z + 0.5f * texelUV;
            const float2 clampMax = ( cell + 1.0f ) * header._params.z - 0.5f * texelUV;
            const float  bias     = header._extra.x * pageTexelWorld * header._directionType.w;
            const float  lit      = Shadow::filterAtlas( SW_ENGINE_ROLE( VirtualShadowPool ), uv, depth - bias, texelUV, true, clampMin, clampMax );
            result                = lerp( 1.0f - g_ShadowParams.y, 1.0f, saturate( lit ) );
        }
    }
    return result;
}
#else
static float Shadow::sampleVirtualPages( float3 worldPosition, float3 worldNormal )
{
    return 1.0f;
}
#endif

/**
 * @brief 이 픽셀이 방향광 그림자 맵에서 얼마나 가려졌는지 — 1 이면 빛을 다 받고, 0 에 가까울수록 그늘이다.
 * @param worldNormal 받는 면의 월드 노멀(정규화) — 노멀 오프셋에 쓴다
 * @details 월드 위치를 **라이트 클립 공간으로 투영해** 샘플한다. 그림자 맵을 화면 UV 로 읽으면 그림자가 아니라
 *          "깊이 텍스처를 화면에 붙인 무늬" 라, 카메라가 움직이면 그늘이 물체를 따라오지 않고 화면에 붙는다.
 *          바이어스는 둘이다 — 노멀 쪽으로 `g_ShadowParams.z`(m) 띄운 점을 읽고(노멀 오프셋), 깊이에서 `g_ShadowParams.x`(NDC)를 뺀다.
 *          둘 다 CPU 가 텍셀 크기로 정한다(`DirectionalShadowProjection::computeShaderParams`). 깊이 바이어스만 키우면 그림자가 물체 발치에서 떨어진다.
 *
 *          캐스케이드는 카메라 뷰 깊이(`g_ViewProj` 의 클립 w — 원근에서 뷰 z, 직교에서 1)로 고른다. 끝에서 `g_ShadowCascadeLayout.z` 만큼은
 *          다음 캐스케이드와 섞어 경계가 줄로 보이지 않게 한다(유니티 URP Cascade Blend). 고른 캐스케이드 볼륨 밖이면 다음 캐스케이드를 읽는다.
 *          그림자 거리 끝은 `g_ShadowCascadeLayout.w` 부터 옅어진다(빛의 Distance Fade, 기본 0 — 칼로 자른 끝).
 * @note 맵 밖은 1(가려지지 않음)이다. 0 으로 두면 그림자 볼륨 밖이 통째로 검게 죽는다. early-return 이 없다(GL 드라이버 함정, binding.hlsli MorphPool::computeElement).
 */
static float Shadow::sampleAtWorld( float3 worldPosition, float3 worldNormal )
{
    float result = 1.0f;
    if ( g_ShadowMapIndex != kInvalidIndex )
    {
        const uint  cascadeCount = ShadowCascade::count();
        const float viewDepth    = mul( float4( worldPosition, 1.0f ), g_ViewProj ).w;
        const uint  cascadeIndex = ShadowCascade::select( viewDepth );
        if ( cascadeIndex < cascadeCount )
        {
            bool        bInside    = false;
            const float first      = Shadow::sampleCascade( cascadeIndex, worldPosition, worldNormal, bInside );
            result                 = first;
            const uint  nextIndex  = cascadeIndex + 1u;
            const float splitEnd   = ShadowCascade::load( cascadeIndex ).w;
            const float splitStart = ( cascadeIndex == 0u ) ? 0.0f : ShadowCascade::load( cascadeIndex - 1u ).w;
            const float blendWidth = max( ( splitEnd - splitStart ) * g_ShadowCascadeLayout.z, 1e-4f );
            const float blend      = saturate( ( viewDepth - ( splitEnd - blendWidth ) ) / blendWidth );
            const bool  bUseNext   = nextIndex < cascadeCount && ( bInside == false || blend > 0.0f );
            if ( bUseNext )
            {
                bool        bNextInside = false;
                const float second      = Shadow::sampleCascade( nextIndex, worldPosition, worldNormal, bNextInside );
                result                  = ( bInside == false ) ? second : lerp( first, second, bNextInside ? blend : 0.0f );
            }
            // 가상 그림자 페이지가 있는 프레임의 주 시점 캐스케이드는 움직이는 메시만 담는다 — 정적 메시는 페이지에서 온다.
            result = min( result, Shadow::sampleVirtualPages( worldPosition, worldNormal ) );
            // 그림자 거리 끝 — g_ShadowCascadeLayout.w 에서 마지막 캐스케이드 끝까지 1 로 옅어진다(언리얼 ShadowDistanceFadeoutFraction). 1e30 이면 옅어지지 않는다.
            const float fadeStart = g_ShadowCascadeLayout.w;
            const float shadowEnd = ShadowCascade::load( cascadeCount - 1u ).w;
            const float fade      = saturate( ( viewDepth - fadeStart ) / max( shadowEnd - fadeStart, 1e-4f ) );
            result                = lerp( result, 1.0f, fade );
        }
    }
    return result;
}

/**
 * @brief D3D11 에서 방향광 그림자를 빛 루프 앞에서 읽습니다. 다른 백엔드는 `computeShadow` 가 루프 안에서 읽으므로 1 입니다.
 * @details FXC 는 캐스케이드 읽기가 빛 루프 안에 있으면 ForwardOpaque 가 2.8 → 12.5 ms 였다(부하 시나리오 panels). D3D12 · Vulkan 은 루프 안 지연 읽기가 25~30% 빠르다.
 */
static float Shadow::sampleBeforeLightLoop( float3 worldPosition, float3 worldNormal )
{
#if defined( DX11 )
    return Shadow::sampleAtWorld( worldPosition, worldNormal );
#else
    return 1.0f;
#endif
}

/**
 * @brief 점광 · 스폿 하나의 그림자 — 1 이면 그 빛을 다 받는다. 그림자 칸이 없는 빛(`params.x` 가 0)이면 1 이다.
 * @details 점광 · 스폿 아틀라스(LocalShadowMap)를 읽는다. 타일 원소 둘을 읽는다 — [0] 아틀라스 자리를 접은 뷰-투영(행 넷), [1] 칸 uv 사각형(xy 최소, zw 최대) · (노멀 오프셋 / m, 깊이 바이어스 / m, 텍셀 UV 폭, 세기).
 *          원근 칸은 텍셀 크기가 거리에 비례하므로 바이어스에 빛까지의 거리를 곱한다. 깊이 바이어스는 NDC 가 아니라 **빛 쪽으로 옮긴 월드 점**으로 준다
 *          (원근 깊이는 비선형이라 NDC 상수가 거리마다 다른 월드 길이가 된다). 점광은 빛에서 본 방향의 가장 큰 축으로 면을 고른다(+X −X +Y −Y +Z −Z).
 */
float LightData::sampleLocalShadow( float3 worldPosition, float3 worldNormal )
{
    const uint   lightType = (uint)( _directionType.w + 0.5f );
    const float3 fromLight = worldPosition - _positionRadius.xyz;
    const float3 axis      = abs( fromLight );
    uint         faceIndex = 0u;
    if ( lightType == SW_LIGHT_TYPE_POINT )
    {
        if ( axis.x >= axis.y && axis.x >= axis.z )
            faceIndex = ( fromLight.x >= 0.0f ) ? 0u : 1u;
        else if ( axis.y >= axis.z )
            faceIndex = ( fromLight.y >= 0.0f ) ? 2u : 3u;
        else
            faceIndex = ( fromLight.z >= 0.0f ) ? 4u : 5u;
    }
    const uint      element    = g_SwLightCount + (uint)( _params.w + 0.5f ) + faceIndex * SW_SHADOW_TILE_ELEMENT_COUNT;
    const LightData matrixRows = LightBuffer::loadElement( element );
    const LightData info       = LightBuffer::loadElement( element + 1u );
    const float4x4  viewProj   = float4x4( matrixRows._positionRadius, matrixRows._colorIntensity, matrixRows._directionType, matrixRows._params );

    const float  distance       = length( fromLight );
    const float3 toLight        = -fromLight / max( distance, 1e-4f );
    const float3 samplePosition = worldPosition + worldNormal * ( info._colorIntensity.x * distance ) + toLight * ( info._colorIntensity.y * distance );
    const float4 lightClip      = mul( float4( samplePosition, 1.0f ), viewProj );
    const float3 ndc            = lightClip.xyz / lightClip.w;
    const float2 uv             = ndc.xy * float2( 0.5f, -0.5f ) + 0.5f;
    const bool   bInside        = lightClip.w > 0.0f && ndc.z >= 0.0f && ndc.z <= 1.0f && uv.x >= info._positionRadius.x && uv.x <= info._positionRadius.z &&
                                  uv.y >= info._positionRadius.y && uv.y <= info._positionRadius.w;
    const float  texelUV        = info._colorIntensity.z;
    float        lit            = 1.0f;
    // 분기는 "칸 안 → 그 안에서 품질" 으로 겹친다(Shadow::sampleCascade 와 같은 까닭 — `a && b` / `else if ( a )` 모양을 NVIDIA GL 이 잘못 컴파일했다).
    SW_BRANCH if ( bInside )
    {
        SW_BRANCH if ( Shadow::usesSoftFilter() )
        {
            // PCSS — info._directionType 은 (가까운 면, 먼 면, 거리 1 m 의 텍셀 길이, 원천 반지름)이다(C++ FrameShadowData::populateLocalShadows).
            // 반그림자 반지름(텍셀) = 원천 반지름 × (받는 깊이 − 가리개 깊이) / 가리개 깊이 ÷ (텍셀 길이 × 받는 깊이) — C++ ShadowFilter 와 같은 글 ShadingMath.
            const float4 soft          = info._directionType;
            const float  receiverDepth = ShadingMath::linearizePerspectiveDepth( ndc.z, soft.x, soft.y );
            bool         bBlocked      = false;
            const float  blockerNdc    = Shadow::findBlockerDepth( SW_ENGINE_ROLE( LocalShadowMap ), uv, ndc.z, texelUV, info._positionRadius.xy, info._positionRadius.zw, g_ShadowFilter.z, bBlocked );
            const float  blockerDepth  = ShadingMath::linearizePerspectiveDepth( blockerNdc, soft.x, soft.y );
            const float  radius        = ShadingMath::computeLocalShadowKernelRadius( receiverDepth, blockerDepth, soft.w, soft.z, g_ShadowFilter.w, g_ShadowFilter.z );
            lit                        = bBlocked ? Shadow::filterDisk( SW_ENGINE_ROLE( LocalShadowMap ), uv, ndc.z, texelUV, info._positionRadius.xy, info._positionRadius.zw, radius ) : 1.0f;
        }
        else
        {
            lit = Shadow::filterAtlas( SW_ENGINE_ROLE( LocalShadowMap ), uv, ndc.z, texelUV, true, info._positionRadius.xy, info._positionRadius.zw );
        }
    }
    return lerp( 1.0f - info._colorIntensity.w, 1.0f, saturate( lit ) );
}

/**
 * @brief 빛 하나가 이 점에 드리우는 그림자 항입니다(1 = 그림자 없음). 방향광은 캐스케이드 맵을, 점광 · 스폿은 자기 타일을 읽는다.
 * @details 조명 식이 셋(`Lighting::shadeLights` · 머리카락 · 셀 셰이딩 `toon.hlsl`)이어도 그림자 항은 이 한 벌이다. 조명 고리가 빛을 거른 뒤 부르므로, 그 빛의
 *          응답이 없는 픽셀(해를 등진 PBR 면)은 그림자 맵을 읽지 않는다. D3D11 만은 @p directionalShadow(`Shadow::sampleBeforeLightLoop`)를 쓴다.
 */
float LightData::computeShadow( float3 worldPosition, float3 worldNormal, float directionalShadow )
{
    const uint lightType = (uint)( _directionType.w + 0.5f );
    float      shadow    = 1.0f;
    // 삼항 · `&&` 로 묶지 않고 분기를 겹친다 — 두 맵을 다 읽지 않게, 그리고 Shadow::sampleCascade 의 NVIDIA GL 함정을 피하게.
    SW_BRANCH if ( _params.x > 0.5f )
    {
        SW_BRANCH if ( lightType == SW_LIGHT_TYPE_DIRECTIONAL )
        {
#if defined( DX11 )
            shadow = directionalShadow;
#else
            shadow = Shadow::sampleAtWorld( worldPosition, worldNormal );
#endif
        }
        else
        {
            shadow = sampleLocalShadow( worldPosition, worldNormal );
        }
    }
    // 접촉 그림자 — 채널(_extra.z = 채널 + 1, C++ FrameShadowData::populateContactShadows)을 받은 3D 빛만 그 마스크 채널을 읽는다. 화면 자리는 월드 점을 투영해 구한다
    // (포워드 · 디퍼드가 같은 식). 패스가 마스크를 걸지 않았으면 1 이다. 방향광은 그림자 맵과 같은 세기(g_ShadowParams.y)로 어두워진다.
    // 받는 종류는 처리 마스크가 정한다(C++ populateContactShadows 와 같은 표) — 2D 빛 · 면광원의 _extra.z 는 다른 뜻이라 보지 않는다.
    const uint channel   = (uint)( _extra.z + 0.5f );
    const bool bReceives = LightTypeMask::has( SW_LIGHT_TYPE_CONTACT_SHADOW_MASK, lightType );
    if ( bReceives && channel > 0u )
    {
        const float4 clip     = mul( float4( worldPosition, 1.0f ), g_ViewProj );
        const float2 screenUV = clip.xy / max( clip.w, 1e-4f ) * float2( 0.5f, -0.5f ) + 0.5f;
        const float4 mask     = PassTexture::sampleContactShadow( screenUV );
        const float  contact  = ( channel == 1u ) ? mask.x : ( channel == 2u ) ? mask.y
                                                       : ( channel == 3u )     ? mask.z
                                                                               : mask.w;
        const float  strength = ( lightType == SW_LIGHT_TYPE_DIRECTIONAL ) ? g_ShadowParams.y : 1.0f;
        shadow                = min( shadow, lerp( 1.0f - strength, 1.0f, contact ) );
    }
    // 구름 그림자 — 맵은 키 라이트(해) 방향으로 구웠으므로 그 방향의 방향광만 받는다(언리얼 Volumetric Cloud 의 Cloud Shadow on Atmosphere Sun Light). 패스가 걸지 않았으면 1 이다.
    const bool bKeyDirectional = lightType == SW_LIGHT_TYPE_DIRECTIONAL && dot( _directionType.xyz, g_KeyLightDirIntensity.xyz ) > 0.999f * length( g_KeyLightDirIntensity.xyz );
    if ( bKeyDirectional )
        shadow *= PassTexture::sampleCloudShadow( worldPosition, -_directionType.xyz );
    return shadow;
}

/**
 * @brief 3D 빛 하나가 이 위치에 닿는 방향과 감쇠를 구합니다. 한 방향으로 줄지 않는 종류(처리 마스크 Punctual 밖 — 면광원 · 2D 빛 · 2D 그림자 토막)면 false 입니다.
 * @param outToLight 표면에서 빛으로 가는 단위 방향
 * @param outAttenuation 거리 · 원뿔 감쇠(방향광은 1). 세기와 색은 곱하지 않는다
 * @details 조명 식이 둘(이 파일의 `Lighting::shadeLights` · 셀 셰이딩 `toon.hlsl`)이어도 "빛이 어디서 얼마나 오는가" 는 한 벌이다 —
 *          감쇠를 두 곳에 적으면 같은 점광이 두 머티리얼에 다른 반경으로 닿는다.
 * @note early-return 이 없다 — GL 드라이버가 early-return 모양을 잘못 컴파일한 적이 있다(binding.hlsli MorphPool::computeElement).
 */
bool LightData::computeIncidence( float3 worldPosition, out float3 outToLight, out float outAttenuation )
{
    const uint lightType = (uint)( _directionType.w + 0.5f );
    // 받는 종류는 처리 마스크가 정한다(C++ LightTypeTable). 2D 빛 · 그림자 토막은 빛 받는 스프라이트(lighting_2d.hlsli), 면광원은 evaluateRectLight 의 것이다.
    const bool bLight3d    = LightTypeMask::has( SW_LIGHT_TYPE_PUNCTUAL_MASK, lightType );
    float3     toLight     = -_directionType.xyz;
    float      attenuation = 1.0f;
    if ( bLight3d && lightType != SW_LIGHT_TYPE_DIRECTIONAL )
    {
        // 점광과 스폿은 거리 감쇠가 같다 — 스폿은 거기에 원뿔을 곱할 뿐이다. 식은 ShadingMath 한 벌이다(C++ 빛 프로브 베이크도 부른다).
        // 반경 밖은 0 이 되어 그 빛이 계산에서 빠진다.
        const float3 delta    = _positionRadius.xyz - worldPosition;
        const float  distance = length( delta );
        toLight               = delta / max( distance, kLightFalloffEpsilon );
        // 반경에서 0 이 되는 (1 - d / r)² 창이다(역제곱이 아니다). 반경 밖은 0 이라 그 빛이 계산에서 빠지고 타일 컬링이 그 반경을 쓴다.
        attenuation = ShadingMath::computeRadiusFalloff( distance, _positionRadius.w );
        // 스폿은 원뿔을 곱한다. `dot(빛이 나아가는 방향, 빛에서 표면으로 가는 방향)` 이 1 에 가까울수록 원뿔 중심이다.
        if ( lightType == SW_LIGHT_TYPE_SPOT )
            attenuation *= ShadingMath::computeSpotConeFalloff( dot( _directionType.xyz, -toLight ), _params.y, _params.z );
    }
    outToLight     = toLight;
    outAttenuation = attenuation;
    return bLight3d;
}

/** @brief IES 광도 표(binding_slots.hlsli 8 절의 SW_LIGHT_PROFILE_* 배치, C++ IESProfile::bakeTable) 읽기입니다. */
struct LightProfile
{
    static float read( uint base, uint horizontal, uint vertical );
    static float evaluate( int base, float3 localDirection );
};

/** @brief 표의 칸 (@p horizontal, @p vertical) 값입니다. float4 하나에 수직 칸 넷이 든다. */
static float LightProfile::read( uint base, uint horizontal, uint vertical )
{
    const float4 packed = LightProbe::readElement( base + horizontal * ( SW_LIGHT_PROFILE_VERTICAL_COUNT / 4u ) + ( vertical >> 2u ) );
    return packed[vertical & 3u];
}

/**
 * @brief 빛 로컬 방향 @p localDirection(z = 빛 축, x = 수평각 0°)의 광도 비율(0 ~ 1)입니다. 표가 없으면(@p base < 0) 1 입니다.
 * @details 수직각은 빛 축에서 잰 각(LM-63 Type C 의 0° = 기구 아래), 수평각은 로컬 +X 에서 로컬 y 쪽으로 돈 각이다. 두 각 모두 쌍선형이고 수평각은 360° 에서 처음으로 감긴다.
 */
static float LightProfile::evaluate( int base, float3 localDirection )
{
    float profile = 1.0f;
    SW_BRANCH if ( base >= 0 )
    {
        const float3 direction          = normalize( localDirection + float3( 0.0f, 0.0f, 1e-6f ) );
        const float  vertical           = acos( clamp( direction.z, -1.0f, 1.0f ) ) / kPi * (float)( SW_LIGHT_PROFILE_VERTICAL_COUNT - 1u );
        const float  turn               = atan2( direction.y, direction.x ) / ( 2.0f * kPi );
        const float  horizontal         = ( turn - floor( turn ) ) * (float)SW_LIGHT_PROFILE_HORIZONTAL_COUNT;
        const uint   v0                 = min( (uint)vertical, SW_LIGHT_PROFILE_VERTICAL_COUNT - 1u );
        const uint   v1                 = min( v0 + 1u, SW_LIGHT_PROFILE_VERTICAL_COUNT - 1u );
        const uint   h0                 = min( (uint)horizontal, SW_LIGHT_PROFILE_HORIZONTAL_COUNT - 1u );
        const uint   h1                 = ( h0 + 1u ) % SW_LIGHT_PROFILE_HORIZONTAL_COUNT;
        const float  verticalFraction   = saturate( vertical - (float)v0 );
        const float  horizontalFraction = saturate( horizontal - (float)h0 );
        const uint   first              = (uint)base;
        const float  row0               = lerp( LightProfile::read( first, h0, v0 ), LightProfile::read( first, h0, v1 ), verticalFraction );
        const float  row1               = lerp( LightProfile::read( first, h1, v0 ), LightProfile::read( first, h1, v1 ), verticalFraction );
        profile                         = lerp( row0, row1, horizontalFraction );
    }
    return profile;
}

/**
 * @brief 점 근사 빛(computeIncidence 가 true 인 빛)이 이 위치에 주는 색 × 세기 × 감쇠 @p attenuation × 빛 필터(쿠키 · IES)입니다.
 * @details 조명 식(Lighting::shadeLights · 툰 · 머리카락)은 빛 색을 직접 곱하지 않고 이 함수를 부른다. 쿠키 · IES 같은 빛별 필터가 한 곳에서 모든 식에 걸린다.
 *          확장 원소가 없는 빛(extra.w = 0)은 버퍼를 더 읽지 않는다. 필터를 받는 종류는 IES 마스크(점광 · 스폿)이고 3D 쿠키를 받는 종류도 같다.
 *          IES 는 언리얼의 기본값(IES 밝기를 쓰지 않음)처럼 가장 밝은 방향을 1 로 둔 비율만 곱한다. 빛 세기는 적은 값 그대로다.
 */
float3 LightData::computeRadiance( float3 worldPosition, float attenuation )
{
    const uint lightType = (uint)( _directionType.w + 0.5f );
    float3     radiance  = _colorIntensity.rgb * ( _colorIntensity.a * attenuation );
    SW_BRANCH if ( _extra.w > 0.5f )
    {
        SW_BRANCH if ( LightTypeMask::has( SW_LIGHT_TYPE_LIGHT_PROFILE_MASK, lightType ) )
        {
            LightExtension extension = LightExtension::load( _directionType.w, _extra.w );
            SW_BRANCH if ( extension._cookieCell >= 0 )
            {
                if ( lightType == SW_LIGHT_TYPE_SPOT )
                    radiance *= extension.sampleSpotCookie( _positionRadius.xyz, _directionType.xyz, _params.y, worldPosition );
                else
                    radiance *= extension.samplePointCookie( _positionRadius.xyz, worldPosition );
            }
            radiance *= LightProfile::evaluate( extension._profileBase, extension.toLightLocal( worldPosition - _positionRadius.xyz ) );
        }
    }
    return radiance;
}

/** @brief 라이트 프로브 버퍼(g_SwLightProbes, t13)의 원소 하나입니다 — 이 함수만 그 버퍼를 읽는다(SH9 · 반사 프로브 텍셀이 같은 버퍼다). */
static float4 LightProbe::readElement( uint elementIndex )
{
    // 범위 밖이면 0 — 검사와 읽기가 한 곳이다(DX12 루트 SRV 는 경계 검사가 없다).
    const bool bValid = elementIndex < g_SwLightProbeElementCount;
    float4     value  = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    if ( bValid )
        value = g_SwLightProbes[elementIndex];
    return value;
}

/**
 * @brief 라이트 프로브 하나의 SH9 원소 @p element(0..SW_LIGHT_PROBE_FLOAT4_COUNT-1)를 읽습니다. 이 함수만 프로브의 위치를 안다(g_SwLightProbes, t13).
 */
static float4 LightProbe::load( uint probeIndex, uint element )
{
    return LightProbe::readElement( probeIndex * SW_LIGHT_PROBE_FLOAT4_COUNT + element );
}

/**
 * @brief 프로브 하나의 SH9 를 노멀 @p normal 로 평가합니다. 결과는 조도 / π 다 — 알베도에 곱하면 램버트 반사광이다(앰비언트와 같은 단위).
 * @details C++ `SH9Color::makeGPUElement` 가 상수를 미리 곱해 둔 배치(유니티 ShadeSH9)다: A · (n, 1) + B · (xy, yz, z², xz) + C · (x² − y²).
 *          SphericalHarmonicsTest.GPUElementEvaluatesToIrradianceOverPi 가 같은 식을 C++ 로 확인한다.
 */
static float3 LightProbe::evaluateSphericalHarmonics( uint probeIndex, float3 normal )
{
    float4 arrElement[SW_LIGHT_PROBE_FLOAT4_COUNT];
    SW_UNROLL_EXCEPT_FXC for ( uint element = 0u; element < SW_LIGHT_PROBE_FLOAT4_COUNT; ++element )
    {
        arrElement[element] = LightProbe::load( probeIndex, element );
    }
    return LightProbe::evaluateElements( arrElement, normal );
}

/** @brief SH9 원소 일곱 @p arrElement 를 노멀 @p normal 로 평가합니다 — 원소가 프로브 버퍼(프로브 볼륨)에서 오든 상수(스카이 라이트)에서 오든 식은 이 하나다. */
static float3 LightProbe::evaluateElements( float4 arrElement[SW_LIGHT_PROBE_FLOAT4_COUNT], float3 normal )
{
    const float4 linearInput    = float4( normal, 1.0f );
    const float4 quadraticInput = normal.xyzz * normal.yzzx;
    const float  squareInput    = normal.x * normal.x - normal.y * normal.y;
    const float3 linearTerm     = float3( dot( arrElement[0], linearInput ), dot( arrElement[1], linearInput ), dot( arrElement[2], linearInput ) );
    const float3 quadraticTerm  = float3( dot( arrElement[3], quadraticInput ), dot( arrElement[4], quadraticInput ), dot( arrElement[5], quadraticInput ) );
    return max( linearTerm + quadraticTerm + arrElement[6].rgb * squareInput, 0.0f );
}

/** @brief 프로브 가시성 모먼트 묶음(@p firstElement 부터, binding_slots.hlsli 8 절)의 텍셀 하나 — (평균 거리, 거리²의 평균)입니다. float4 하나에 텍셀 둘이다. */
static float2 LightProbe::loadVisibilityTexel( uint firstElement, uint texel )
{
    const float4 pair = LightProbe::readElement( firstElement + ( texel >> 1u ) );
    return ( texel & 1u ) != 0u ? pair.zw : pair.xy;
}

/**
 * @brief 프로브 하나의 거리 모먼트를 방향 @p direction 으로 쌍선형 샘플합니다(가장자리는 자른다 — 반사 프로브 sampleLevel 과 같은 규칙).
 * @return (평균 거리, 거리²의 평균). 거리²의 평균이 0 인 텍셀(광선이 아직 닿지 않음)은 빼고 남은 텍셀로 다시 나눈다 — 모두 모르면 (0, 0)(가리지 않는다).
 */
static float2 LightProbe::sampleVisibilityMoments( uint firstElement, float3 direction )
{
    const uint   resolution = SW_PROBE_VISIBILITY_RESOLUTION;
    const float  lastTexel  = (float)( resolution - 1u );
    const float2 texel      = clamp( Octahedral::encodeTexture( direction ) * (float)resolution - 0.5f, 0.0f, lastTexel );
    const uint2  low        = uint2( floor( texel ) );
    const uint2  high       = min( low + 1u, uint2( resolution - 1u, resolution - 1u ) );
    const float2 blend      = texel - float2( low );
    float2       sum        = float2( 0.0f, 0.0f );
    float        weightSum  = 0.0f;
    SW_UNROLL_EXCEPT_FXC for ( uint corner = 0u; corner < 4u; ++corner )
    {
        const uint2  pick    = uint2( corner & 1u, corner >> 1u );
        const uint2  cell    = low + ( high - low ) * pick;
        const float2 axis    = lerp( 1.0f - blend, blend, float2( pick ) );
        const float2 moments = LightProbe::loadVisibilityTexel( firstElement, cell.y * resolution + cell.x );
        const float  weight  = moments.y > 0.0f ? axis.x * axis.y : 0.0f;
        sum += moments * weight;
        weightSum += weight;
    }
    return weightSum > 0.0f ? sum / weightSum : float2( 0.0f, 0.0f );
}

/**
 * @brief 프로브 볼륨 원소 하나(binding_slots.hlsli 8 절의 SW_LIGHT_TYPE_PROBE_VOLUME 배치)에서 이 위치의 간접광을 구합니다.
 * @return rgb = 조도 / π(이웃 프로브 여덟의 가중 보간), a = 가중치 — 상자 안이면 1, 밖이면 0 이다. 상자 밖을 가장 가까운 프로브로 자르지 않는다
 *         (IndirectLighting.md P3 계약 — 볼륨이 없는 곳은 볼륨의 빛을 받지 않는다). 프로브 버퍼가 안 걸렸으면 0 이다.
 * @param normal 표면 노멀 — 띄우기 · 뒷면 가중에 쓴다
 * @param irradianceNormal SH 를 읽는 방향. GTAO 굽은 노멀이 있으면 그것이고 없으면 노멀이다(언리얼이 간접 확산을 굽은 노멀로 읽는 자리)
 * @param toView 표면에서 카메라 쪽 단위 벡터 — 자기 그림자 바이어스에 쓴다
 * @param outSkyVisibility 반사 앰비언트에 곱할 하늘 보임 — lerp( 1, 프로브 하늘 보임(원소 6 의 w), 볼륨의 하늘 가림 세기 colorIntensity.w ). 세기가 0(베이크 · 기본)이거나 상자 밖이면 1 이다.
 * @details 빛샘 막기(DDGI 모양, RTXGI · Adria): 표면을 노멀 · 시선 쪽으로 띄운 점(가장 짧은 간격 × 계수)으로 이웃 프로브와 삼선형 비율을 고르고, 프로브마다
 *          삼선형 비율 × 뒷면 가중(프로브가 표면 뒤면 줄인다) × 체비쇼프 가시성(실시간 볼륨의 거리 모먼트 — 벽 너머면 0 에 가깝다)으로 가중해 그 합으로 나눈다.
 *          가중 식은 shading_math.hlsli ShadingMath::computeProbeVisibilityWeight 하나다(C++ 테스트가 같은 파일을 잰다). 상자 안팎은 띄우기 전 위치로 본다.
 */
float4 LightData::sampleProbeVolume( float3 worldPosition, float3 normal, float3 irradianceNormal, float3 toView, out float outSkyVisibility )
{
    const float3 origin      = _colorIntensity.xyz;
    const float3 spacing     = max( _directionType.xyz, 1e-4f );
    const uint3  count       = uint3( _params.xyz + 0.5f );
    const uint   probeBase   = (uint)( _params.w + 0.5f );
    const uint   momentBase  = (uint)( _extra.x + 0.5f );
    const bool   bHasMoments = _extra.y > 0.5f;
    const float3 lastCell    = float3( max( count, 1u ) - 1u );
    const float3 local       = ( worldPosition - origin ) / spacing;
    // 프로브가 하나뿐인 축은 그 축의 두께가 0 이다 — 간격 반 안을 안으로 본다.
    const float3 multiAxis = float3( count > 1u ); // 1 이면 그 축에 프로브가 둘 이상
    // 상자 면에 놓인 표면(볼륨 바닥을 바닥에 맞춘 무대)은 안이다 — 디퍼드는 깊이에서 위치를 되살려 면 위의 점이 칸의 1/10000 쯤 밖으로 흔들린다(포워드는 정확히 면 위).
    // 여유는 칸의 1% 다. 이것이 없으면 디퍼드의 바닥만 볼륨 밖으로 판정돼 간접광을 잃었다(screen_space_gi 시나리오).
    const float  kFaceSlack    = 0.01f;
    const float3 lowBound      = multiAxis * 0.5f - 0.5f - kFaceSlack;
    const float3 highBound     = lerp( float3( 0.5f, 0.5f, 0.5f ), lastCell, multiAxis ) + kFaceSlack;
    const bool   bInside       = all( local >= lowBound ) && all( local <= highBound ) && g_SwLightProbesIndex != kInvalidIndex;
    const float  minSpacing    = min( spacing.x, min( spacing.y, spacing.z ) );
    const float3 biased        = worldPosition + ( normal * kProbeNormalBias + toView * kProbeViewBias ) * minSpacing;
    const float3 clamped       = clamp( ( biased - origin ) / spacing, 0.0f, lastCell );
    const uint3  cell          = min( uint3( clamped ), uint3( max( lastCell - 1.0f, 0.0f ) ) );
    const float3 blend         = saturate( clamped - float3( cell ) ) * multiAxis;
    const uint3  nextOffset    = uint3( count > 1u );
    const float  skyOcclusion  = saturate( _colorIntensity.w );
    float3       result        = float3( 0.0f, 0.0f, 0.0f );
    float        skyVisibility = 0.0f;
    float        weightSum     = 0.0f;
    if ( bInside )
    {
        SW_UNROLL_EXCEPT_FXC for ( uint corner = 0u; corner < 8u; ++corner )
        {
            const uint3  pick          = uint3( corner & 1u, ( corner >> 1u ) & 1u, ( corner >> 2u ) & 1u );
            const uint3  probeCell     = cell + pick * nextOffset;
            const float3 axisWeight    = lerp( 1.0f - blend, blend, float3( pick ) );
            const uint   probeLocal    = ( probeCell.z * count.y + probeCell.y ) * count.x + probeCell.x;
            const uint   probeIndex    = probeBase + probeLocal;
            const float3 probePosition = origin + float3( probeCell ) * spacing;
            const float3 toProbe       = probePosition - worldPosition;
            const float3 fromProbe     = biased - probePosition;
            const float  distance      = length( fromProbe );
            float2       moments       = float2( 0.0f, 0.0f );
            // 조건 하나의 분기다 — `a && b` 분기를 NVIDIA GL 이 잘못 컴파일한다(위 그림자 칸 분기와 같은 까닭). 거리 0 근처는 방향이 아무래도 d ≤ 평균이라 보인다.
            SW_BRANCH if ( bHasMoments )
            {
                moments = LightProbe::sampleVisibilityMoments( momentBase + probeLocal * SW_PROBE_VISIBILITY_FLOAT4_COUNT, fromProbe / max( distance, 1e-4f ) );
            }
            const float normalDotToProbe = dot( normal, toProbe * rsqrt( max( dot( toProbe, toProbe ), 1e-8f ) ) );
            const float visibility       = ShadingMath::computeProbeVisibilityWeight( normalDotToProbe, distance, moments.x, moments.y, kProbeBackfaceFloor, kProbeChebyshevExponent );
            const float cornerWeight     = axisWeight.x * axisWeight.y * axisWeight.z * visibility;
            result += LightProbe::evaluateSphericalHarmonics( probeIndex, irradianceNormal ) * cornerWeight;
            skyVisibility += LightProbe::load( probeIndex, 6u ).w * cornerWeight;
            weightSum += cornerWeight;
        }
    }
    const float normalizer = weightSum > 0.0f ? 1.0f / weightSum : 0.0f;
    outSkyVisibility       = bInside ? lerp( 1.0f, saturate( skyVisibility * normalizer ), skyOcclusion ) : 1.0f;
    return float4( result * normalizer, bInside ? 1.0f : 0.0f );
}

/**
 * @brief 길이 1 의 방향을 옥타헤드럴 사각형의 UV([0, 1]²)로 접습니다(+Y 가 가운데). C++ `ReflectionProbeAsset::encodeOctahedral` 과 같은 식이다.
 * @details G버퍼 노멀과 같은 접기(Octahedral::encode — +Z 가 가운데)에 축을 xzy 로 바꿔 넣은 것이다(0 은 양수 부호도 같다). 식을 두 벌 두지 않는다.
 */
static float2 ReflectionProbe::encodeOctahedral( float3 direction )
{
    return Octahedral::encode( direction.xzy ) * 0.5f + 0.5f;
}

/** @brief 반사 프로브의 한 거칠기 단계를 방향 @p direction 으로 쌍선형 샘플합니다. 사각형 가장자리는 자른다(C++ `ReflectionProbeAsset::sampleLevel` 과 같다). */
static float3 ReflectionProbe::sampleLevel( uint firstTexel, uint resolution, uint level, float2 uv )
{
    const float  lastTexel = (float)( resolution - 1u );
    const float2 texel     = clamp( uv * (float)resolution - 0.5f, 0.0f, lastTexel );
    const uint2  low       = uint2( floor( texel ) );
    const uint2  high      = min( low + 1u, uint2( resolution - 1u, resolution - 1u ) );
    const float2 blend     = texel - float2( low );
    const uint   levelBase = firstTexel + level * resolution * resolution;
    const float3 topLeft   = LightProbe::readElement( levelBase + low.y * resolution + low.x ).rgb;
    const float3 topRight  = LightProbe::readElement( levelBase + low.y * resolution + high.x ).rgb;
    const float3 lowLeft   = LightProbe::readElement( levelBase + high.y * resolution + low.x ).rgb;
    const float3 lowRight  = LightProbe::readElement( levelBase + high.y * resolution + high.x ).rgb;
    return lerp( lerp( topLeft, topRight, blend.x ), lerp( lowLeft, lowRight, blend.x ), blend.y );
}

/**
 * @brief 거칠기 @p roughness 에 맞는 두 단계를 @p uv 에서 읽어 섞습니다 — 단계 l 의 거칠기는 l / (단계 수 − 1) 이다(C++ `ReflectionProbeAsset::computeLevelRoughness`).
 *        반사 프로브와 스카이 라이트가 같은 식을 쓴다. @p levelCount 는 2 이상이어야 한다(부르는 쪽이 본다).
 */
static float3 ReflectionProbe::sampleRoughness( uint firstTexel, uint resolution, uint levelCount, float2 uv, float roughness )
{
    const float levelPick = saturate( roughness ) * (float)( levelCount - 1u );
    const uint  lowLevel  = min( (uint)levelPick, levelCount - 1u );
    const uint  highLevel = min( lowLevel + 1u, levelCount - 1u );
    return lerp( ReflectionProbe::sampleLevel( firstTexel, resolution, lowLevel, uv ), ReflectionProbe::sampleLevel( firstTexel, resolution, highLevel, uv ), levelPick - (float)lowLevel );
}

/** @brief 이 뷰에 스카이 라이트가 있는지입니다 — 씬에 하늘이 있어 거른 원소가 올라갔고(단계 수 2 이상) 프로브 버퍼가 걸렸다. */
static bool SkyLight::isEnabled()
{
    return (uint)( g_SkyLight.y + 0.5f ) > 1u && g_SwLightProbesIndex != kInvalidIndex;
}

/**
 * @brief 방향 @p direction(길이 1 — 반사 방향)에서 오는 하늘빛을 거칠기 @p roughness 에 맞게 거른 값입니다. 하늘은 무한히 멀어 시차 보정이 없다.
 *        스카이 라이트가 없으면 0 이다 — 걸리지 않은 버퍼를 읽지 않도록 이 함수가 스스로 본다(부르는 쪽은 isEnabled 로 앰비언트 색과 고른다).
 */
static float3 SkyLight::sampleSpecular( float3 direction, float roughness )
{
    float3 radiance = float3( 0.0f, 0.0f, 0.0f );
    SW_BRANCH if ( SkyLight::isEnabled() )
    {
        const uint resolution = (uint)( g_SkyLight.x + 0.5f );
        const uint levelCount = (uint)( g_SkyLight.y + 0.5f );
        const uint firstTexel = (uint)( g_SkyLight.z + 0.5f );
        radiance              = ReflectionProbe::sampleRoughness( firstTexel, resolution, levelCount, ReflectionProbe::encodeOctahedral( direction ), roughness );
    }
    return radiance;
}

/** @brief 노멀 @p normal 인 면이 하늘에서 받는 확산 환경광(조도 / π — 앰비언트 색과 같은 단위)입니다. 스카이 라이트가 없으면 0 이다. */
static float3 SkyLight::sampleDiffuse( float3 normal )
{
    float3 irradiance = float3( 0.0f, 0.0f, 0.0f );
    SW_BRANCH if ( SkyLight::isEnabled() )
    {
        float4 arrElement[SW_LIGHT_PROBE_FLOAT4_COUNT] = { g_SkyLightAmbient0, g_SkyLightAmbient1, g_SkyLightAmbient2, g_SkyLightAmbient3,
                                                           g_SkyLightAmbient4, g_SkyLightAmbient5, g_SkyLightAmbient6 };
        irradiance                                     = LightProbe::evaluateElements( arrElement, normal );
    }
    return irradiance;
}

/**
 * @brief 반사 프로브 원소 하나(binding_slots.hlsli 8 절의 SW_LIGHT_TYPE_REFLECTION_PROBE 배치)에서 이 위치 · 반사 방향의 빛을 구합니다.
 * @return rgb = 거칠기에 맞게 거른 빛(두 단계 사이를 섞는다), a = 가중치 — 상자 안 깊이 들어가면 1, 경계 안쪽 섞는 폭에서 0 으로 떨어지고 상자 밖은 0.
 *         프로브 버퍼가 안 걸렸으면 0 이다. 텍셀은 단계마다 같은 크기라 거칠기 단계를 고르는 것은 번호 식 하나다.
 */
float4 LightData::sampleReflectionProbe( float3 worldPosition, float3 reflectDirection, float roughness )
{
    const float3 halfExtent = _colorIntensity.xyz;
    const float  blendWidth = max( _colorIntensity.w, 1e-3f );
    const float3 inside     = halfExtent - abs( worldPosition - _positionRadius.xyz ); // 축마다 경계까지 남은 거리(음수면 밖)
    const float  weight     = saturate( min( inside.x, min( inside.y, inside.z ) ) / blendWidth );
    const uint   resolution = (uint)( _params.x + 0.5f );
    const uint   levelCount = (uint)( _params.y + 0.5f );
    const uint   firstTexel = (uint)( _params.z + 0.5f );
    const bool   bUsable    = weight > 0.0f && resolution > 0u && levelCount > 1u && g_SwLightProbesIndex != kInvalidIndex;
    float3       radiance   = float3( 0.0f, 0.0f, 0.0f );
    if ( bUsable )
    {
        // 시차 보정: 표면에서 반사 방향으로 상자 벽에 닿는 점을 찾고, 찍은 위치에서 그 점을 보는 방향으로 읽는다(언리얼 Box Reflection Capture 와 같다). CPU 기준 구현은 테스트 TestReflectionProbeAsset 에 있다.
        const float3 safeDirection = float3( abs( reflectDirection.x ) < 1e-5f ? 1e-5f : reflectDirection.x, abs( reflectDirection.y ) < 1e-5f ? 1e-5f : reflectDirection.y,
                                             abs( reflectDirection.z ) < 1e-5f ? 1e-5f : reflectDirection.z );
        const float3 toMax         = ( _positionRadius.xyz + halfExtent - worldPosition ) / safeDirection;
        const float3 toMin         = ( _positionRadius.xyz - halfExtent - worldPosition ) / safeDirection;
        const float3 farAxis       = max( toMax, toMin );
        const float  hitDistance   = min( farAxis.x, min( farAxis.y, farAxis.z ) );
        const float3 toHit         = worldPosition + reflectDirection * hitDistance - _directionType.xyz;
        const float2 uv            = ReflectionProbe::encodeOctahedral( normalize( toHit ) );
        radiance                   = ReflectionProbe::sampleRoughness( firstTexel, resolution, levelCount, uv, roughness );
    }
    return float4( radiance, bUsable ? weight : 0.0f );
}

/** @brief 월드 벡터 @p vec 를 셰이딩 틀(x 탄젠트, y 바이탄젠트, z 노멀)로 옮깁니다. 행렬 곱 대신 내적 셋이다(로컬 행렬의 행 · 열 규약을 백엔드마다 따지지 않는다). */
static float3 RectLight::toLocal( float3 vec, float3 tangent, float3 bitangent, float3 normal )
{
    return float3( dot( vec, tangent ), dot( vec, bitangent ), dot( vec, normal ) );
}

/** @brief 단위 구 위 변 하나(@p from → @p to, 길이 1)의 벡터 폼 팩터입니다. 무게는 C++ 테스트와 같은 식(ShadingMath::computeLTCEdgeWeight)이다. */
static float3 RectLight::integrateEdge( float3 from, float3 to )
{
    return cross( from, to ) * ShadingMath::computeLTCEdgeWeight( dot( from, to ) );
}

/**
 * @brief 꼭짓점 넷(셰이딩 점 기준 벡터, 길이는 아무것)이 이루는 사각형의 벡터 폼 팩터입니다. 차례가 셰이딩 점에서 보아 시계 방향이면 z 가 양수다.
 * @details 폼 팩터 F 의 z 성분이 지평선 위 다각형의 정확한 코사인 적분 / π 이고, 길이 · z 로 지평선 자르기를 어림한다(computeLTCClippedSphereFormFactor).
 */
static float3 RectLight::integrateQuad( float3 corner0, float3 corner1, float3 corner2, float3 corner3 )
{
    const float3 v0 = normalize( corner0 );
    const float3 v1 = normalize( corner1 );
    const float3 v2 = normalize( corner2 );
    const float3 v3 = normalize( corner3 );
    return RectLight::integrateEdge( v0, v1 ) + RectLight::integrateEdge( v1, v2 ) + RectLight::integrateEdge( v2, v3 ) + RectLight::integrateEdge( v3, v0 );
}

/** @brief 표의 M⁻¹ 칸(m00, m02, m20, m22 — m11 은 1)을 셰이딩 틀 벡터에 곱합니다. */
static float3 RectLight::applyInverseMatrix( float4 inverseMatrix, float3 vec )
{
    return float3( inverseMatrix.x * vec.x + inverseMatrix.y * vec.z, vec.y, inverseMatrix.z * vec.x + inverseMatrix.w * vec.z );
}

/**
 * @brief LTC 표를 (거칠기, sqrt(1 - N·V)) 에서 쌍선형으로 읽습니다. 칸 배치는 binding_slots.hlsli 8 절 · C++ LTCTable.h 다.
 * @details 텍스처가 아니라 프로브 버퍼의 float4 라 쌍선형을 여기서 한다(반사 프로브 sampleLevel 과 같다). 표 끝 칸은 자른다.
 */
static void RectLight::loadTable( uint firstElement, float roughness, float normalDotView, out float4 outInverseMatrix, out float4 outAmplitude )
{
    const float  lastCell     = (float)( SW_LTC_TABLE_SIZE - 1u );
    const float2 cell         = saturate( float2( roughness, sqrt( saturate( 1.0f - normalDotView ) ) ) ) * lastCell;
    const uint2  low          = min( uint2( cell ), uint2( SW_LTC_TABLE_SIZE - 2u, SW_LTC_TABLE_SIZE - 2u ) );
    const float2 blend        = cell - float2( low );
    float4       matrixSum    = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    float4       amplitudeSum = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    SW_UNROLL_EXCEPT_FXC for ( uint corner = 0u; corner < 4u; ++corner )
    {
        const uint2  pick    = uint2( corner & 1u, corner >> 1u );
        const uint2  texel   = low + pick;
        const float2 axis    = lerp( 1.0f - blend, blend, float2( pick ) );
        const float  weight  = axis.x * axis.y;
        const uint   element = firstElement + ( texel.y * SW_LTC_TABLE_SIZE + texel.x ) * SW_LTC_FLOAT4_PER_CELL;
        matrixSum += LightProbe::readElement( element ) * weight;
        amplitudeSum += LightProbe::readElement( element + 1u ) * weight;
    }
    outInverseMatrix = matrixSum;
    outAmplitude     = amplitudeSum;
}

/**
 * @brief 면광원 원소 하나(binding_slots.hlsli 8 절의 SW_LIGHT_TYPE_RECT 배치)가 이 점에 주는 확산 + 반사(빛 색 · 세기 · 창 곱함)입니다.
 * @param diffuseColor · specularColor · roughness 표면의 바탕 PBR 층(SurfacePBR). 셰이딩 모델의 다른 엽(코트 · 시엔 …)은 면광원에서 빠진다
 * @details 세기는 복사 휘도 π · I / 면적이다 — 사각형이 아주 작으면 I · cos θ빛 · cos θ면 / d² 라 같은 세기의 역제곱 점광(빛 정면)과 같다.
 *          한 면 빛은 뒤에서 0, 양면 빛은 감은 차례를 뒤집어 같은 식이다. 표가 붙지 않은 원소(_params.w < 0 — 프로브 원소를 모으지 않은 경로)는 0 이다.
 * @note early-return 이 없다(GL 드라이버 함정, binding.hlsli MorphPool::computeElement).
 */
float3 LightData::evaluateRectLight( float3 worldPosition, float3 normal, float3 toView, float3 diffuseColor, float3 specularColor, float roughness )
{
    const float3 lightNormal = _directionType.xyz;
    // 반 너비는 축의 길이다(extra.w 는 확장 원소 번호, binding_slots.hlsli 8 절). C++ 이 반 너비에 하한을 두어 0 이 아니다.
    const float  halfWidth  = max( length( _extra.xyz ), 1e-6f );
    const float3 widthAxis  = _extra.xyz / halfWidth;
    const float3 heightAxis = cross( lightNormal, widthAxis );
    const float  halfHeight = _params.y;
    const bool   bTwoSided  = _params.z > 0.5f;
    const float  tableBase  = _params.w;
    const float3 offset     = worldPosition - _positionRadius.xyz;
    const float  side       = dot( offset, lightNormal );
    const bool   bFront     = side > 0.0f;
    // 창은 사각형에서 잰 거리로 건다 — 경계 구(positionRadius.w)는 감쇠 반경에 반 대각선을 더한 것이다(C++ RectLightComponent::writeGPULightTypeProperties).
    const float2 planar     = float2( dot( offset, widthAxis ), dot( offset, heightAxis ) );
    const float2 outside    = max( abs( planar ) - float2( halfWidth, halfHeight ), 0.0f );
    const float  distance   = sqrt( dot( outside, outside ) + side * side );
    const float  radius     = _positionRadius.w - sqrt( halfWidth * halfWidth + halfHeight * halfHeight );
    const float  window     = ShadingMath::computeAreaLightWindow( distance, radius );
    const bool   bReachable = ( bFront || bTwoSided ) && window > 0.0f && tableBase >= 0.0f && g_SwLightProbesIndex != kInvalidIndex;
    float3       result     = float3( 0.0f, 0.0f, 0.0f );
    SW_BRANCH if ( bReachable )
    {
        // 셰이딩 틀 — x 는 시선을 면에 내린 방향(표를 맞춘 틀과 같다). 시선이 노멀과 나란하면 엽이 노멀 둘레로 대칭이라 아무 탄젠트나 된다.
        const float3 alongSurface  = toView - normal * dot( normal, toView );
        const float  alongLength   = length( alongSurface );
        const float3 anyTangent    = normalize( abs( normal.z ) < 0.999f ? cross( float3( 0.0f, 0.0f, 1.0f ), normal ) : cross( float3( 1.0f, 0.0f, 0.0f ), normal ) );
        const float3 tangent       = alongLength > 1e-4f ? alongSurface / alongLength : anyTangent;
        const float3 bitangent     = cross( normal, tangent );
        const float3 halfWidthVec  = widthAxis * halfWidth;
        const float3 halfHeightVec = heightAxis * halfHeight;
        const float3 toCenter      = -offset;
        const float3 corner0       = RectLight::toLocal( toCenter - halfWidthVec - halfHeightVec, tangent, bitangent, normal );
        const float3 corner1       = RectLight::toLocal( toCenter + halfWidthVec - halfHeightVec, tangent, bitangent, normal );
        const float3 corner2       = RectLight::toLocal( toCenter + halfWidthVec + halfHeightVec, tangent, bitangent, normal );
        const float3 corner3       = RectLight::toLocal( toCenter - halfWidthVec + halfHeightVec, tangent, bitangent, normal );
        // 꼭짓점 차례는 빛 노멀 쪽에서 보아 반시계라 앞에서 보면 폼 팩터가 음수로 나온다 — 앞이면 뒤집고, 양면 빛의 뒤는 그대로 쓴다.
        const float  winding       = bFront ? -1.0f : 1.0f;
        const float3 diffuseVector = RectLight::integrateQuad( corner0, corner1, corner2, corner3 ) * winding;
        const float  diffuseFactor = ShadingMath::computeLTCClippedSphereFormFactor( length( diffuseVector ), diffuseVector.z );
        float4       inverseMatrix;
        float4       amplitude;
        RectLight::loadTable( (uint)( tableBase + 0.5f ), roughness, saturate( dot( normal, toView ) ), inverseMatrix, amplitude );
        const float3 specularVector = RectLight::integrateQuad( RectLight::applyInverseMatrix( inverseMatrix, corner0 ), RectLight::applyInverseMatrix( inverseMatrix, corner1 ),
                                                                RectLight::applyInverseMatrix( inverseMatrix, corner2 ), RectLight::applyInverseMatrix( inverseMatrix, corner3 ) ) *
                                      winding;
        const float  specularFactor = ShadingMath::computeLTCClippedSphereFormFactor( length( specularVector ), specularVector.z );
        // 점 · 방향 빛과 같은 다중 산란 배율(SurfacePBR::computeEnergyCompensation)을 곱한다. 면광원만 거친 금속에서 어두우면 빛 종류마다 그림이 갈린다.
        const float3 compensation = float3( ShadingMath::computeMultipleScatteringCompensation( specularColor.r, roughness ),
                                            ShadingMath::computeMultipleScatteringCompensation( specularColor.g, roughness ),
                                            ShadingMath::computeMultipleScatteringCompensation( specularColor.b, roughness ) );
        const float3 reflectance  = ( specularColor * amplitude.x + ( 1.0f - specularColor ) * amplitude.y ) * compensation;
        const float  area         = 4.0f * halfWidth * halfHeight;
        const float  radiance     = kPi * _colorIntensity.a / max( area, 1e-6f );
        result                    = ( diffuseColor * diffuseFactor + reflectance * specularFactor ) * _colorIntensity.rgb * ( radiance * window );
    }
    return result;
}

/**
 * 라이트 순회 커서. 조명 식(`Lighting::shadeLights`, 셀 셰이딩 `toon.hlsl`)은 라이트를 이 커서로만 돕니다.
 * 조명 식은 버퍼 번호를 직접 세지 않고, `LightCursor::begin` 로 커서를 연 뒤 `LightCursor::next` 가 거짓을 낼 때까지 돕니다.
 * 어느 라이트를 도는지(목록 전체 또는 클러스터의 라이트 목록)는 이 두 함수만 압니다. 그래서 컬링 방식을 바꿔도 조명 식은 그대로입니다.
 * 언리얼 `ForwardLightData` 의 그리드 순회, 유니티 Forward+ 의 `LIGHT_LOOP_BEGIN` 에 해당합니다.
 *
 *   LightCursor cursor = LightCursor::begin( worldPosition, receiverChannels );
 *   LightData   light;
 *   while ( cursor.next( light ) ) { ... }
 *
 * 받는 쪽 조명 채널(@p receiverChannels)이 커서의 필수 인자라 조명 채널 거르기를 빠뜨린 조명 고리를 쓸 수 없다. 채널이 없는 표면(볼륨 안개)은 SW_LIGHTING_CHANNEL_ALL_MASK 를 넘긴다.
 */
struct LightCursor
{
    uint _position;         // 첫 구간의 다음 항목. 그리드가 없으면 라이트 번호, 있으면 전역 구간(방향광)의 그리드 단어 번호다
    uint _end;              // 첫 구간의 끝
    uint _clusterPosition;  // 둘째 구간(이 위치의 클러스터 목록)의 다음 그리드 단어 번호. 그리드가 없으면 빈 구간이다
    uint _clusterEnd;       // 둘째 구간의 끝
    uint _bGrid;            // 1 이면 두 구간의 항목이 그리드 단어이고 라이트 번호는 그 단어에 있다
    uint _receiverChannels; // 받는 쪽 조명 채널 비트. 채널이 겹치지 않는 빛은 조명 식이 받지 않는 원소로 낸다

    static LightCursor begin( float3 worldPosition, uint receiverChannels );
    bool               next( out LightData outLight ); // 커서를 한 칸 옮긴다(멤버를 고친다)
};

/**
 * @brief 이 월드 위치를 비추는 라이트의 순회를 엽니다. 라이트 버퍼가 바인딩되지 않았으면 빈 커서입니다.
 * @details 지금 뷰에 라이트 그리드가 있으면(`LightGrid::hasGrid`) 전역 구간(방향광)과 이 위치의 클러스터 목록을 돈다. 없으면(`gv_lightCulling` 0) 목록 전체를 돈다.
 */
static LightCursor LightCursor::begin( float3 worldPosition, uint receiverChannels )
{
    LightCursor cursor;
    cursor._receiverChannels = receiverChannels;
    cursor._position         = 0u;
    cursor._end              = LightGrid::computeLightCount();
    cursor._clusterPosition  = 0u;
    cursor._clusterEnd       = 0u;
    cursor._bGrid            = 0u;
    if ( cursor._end > 0u && LightGrid::hasGrid() )
    {
        const uint cluster      = LightGrid::computeCluster( worldPosition );
        const uint indexBase    = LightGrid::loadWord( SW_LIGHT_GRID_WORD_INDEX_BASE );
        const uint clusterWord  = LightGrid::loadWord( SW_LIGHT_GRID_WORD_CLUSTER_BASE ) + cluster * SW_LIGHT_GRID_WORDS_PER_CLUSTER;
        cursor._position        = indexBase;
        cursor._end             = indexBase + LightGrid::loadWord( SW_LIGHT_GRID_WORD_GLOBAL_COUNT );
        cursor._clusterPosition = indexBase + LightGrid::loadWord( clusterWord );
        cursor._clusterEnd      = cursor._clusterPosition + LightGrid::loadWord( clusterWord + 1u );
        cursor._bGrid           = 1u;
    }
    return cursor;
}

/**
 * @brief 커서의 다음 라이트를 @p outLight 에 꺼냅니다. 남은 라이트가 없으면 거짓이고, @p outLight 는 어느 조명 식도 받지 않는 원소(2D 그림자 세그먼트)입니다.
 * @note early-return 이 없습니다. GL 드라이버가 early-return 형태를 잘못 컴파일한 적이 있습니다(binding.hlsli MorphPool::computeElement).
 *       남은 라이트가 없으면 버퍼를 읽지 않습니다. 바인딩되지 않은 버퍼를 읽으면 DX12 와 Vulkan 은 디바이스를 잃습니다.
 *       그리드의 라이트 번호가 라이트 수를 넘으면(그리드가 깨졌다) 그 항목은 조명 식이 받지 않는 원소로 건너뛴다 — 버퍼 밖을 읽지 않는다.
 *       조명 채널이 받는 쪽 채널과 겹치지 않는 빛도 같은 원소로 낸다(LightData::affectsReceiver). 조명 식마다 거르지 않아도 된다.
 */
bool LightCursor::next( out LightData outLight )
{
    const bool bFirst     = _position < _end;
    const bool bSecond    = ( bFirst == false ) && ( _clusterPosition < _clusterEnd );
    const bool bHasLight  = bFirst || bSecond;
    const uint entry      = bFirst ? _position : _clusterPosition;
    uint       lightIndex = entry;
    if ( bHasLight && _bGrid != 0u )
        lightIndex = LightGrid::loadWord( entry );
    outLight._positionRadius = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    outLight._colorIntensity = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    outLight._directionType  = float4( 0.0f, 0.0f, 0.0f, (float)SW_LIGHT_TYPE_SHADOW2D );
    outLight._params         = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    outLight._extra          = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    if ( bHasLight && lightIndex < g_SwLightCount )
    {
        LightData light = g_SwLights[lightIndex];
        if ( light.affectsReceiver( _receiverChannels ) )
            outLight = light;
    }
    _position += bFirst ? 1u : 0u;
    _clusterPosition += bSecond ? 1u : 0u;
    return bHasLight;
}

// ------------------------------------------------------------------------------
// 금속도 · 거칠기 PBR (IndirectLighting.md P5) — 언리얼 기본 셰이딩 모델과 같은 모양이다: 확산은 램버트, 반사는 GGX 분포 · 스미스 결합 가시성(근사) · 슐릭 프레넬.
// 단위: 이 엔진의 확산 항은 π 로 나누지 않는다(빛 세기가 π 를 품는다). 반사 항도 같은 단위가 되게 BRDF 에 π 를 곱한다 — 두 항의 비는 물리식과 같다.
// 툰(toon.hlsl)은 이 식을 쓰지 않는다(결정 기록 5-12 D2-12 — 툰은 별도 경로).
// ------------------------------------------------------------------------------
static const float kDielectricSpecular = 0.04f;                    // 유전체의 수직 반사율 F0(언리얼 Specular 0.5)
static const float kMinRoughness       = SW_SURFACE_MIN_ROUGHNESS; // 거칠기 0 의 GGX 는 점 하나라 반짝임이 사라지고 나눗셈이 터진다(필라멘트의 하한)

/** @brief PBR 표면 — 금속도가 기본 색을 확산색과 F0 로 나눈다(언리얼 DiffuseColor · SpecularColor). */
struct SurfacePBR
{
    float3 _diffuseColor;
    float3 _specularColor; // F0
    float  _roughness;     // 지각 거칠기(하한을 건 값)
    float  _alpha;         // GGX α = 거칠기²

    static SurfacePBR make( float3 baseColor, float roughness, float metallic );
    float3            evaluateSpecular( float3 normal, float3 toView, float3 toLight, float normalDotLight, float normalDotView );
    float3            computeEnvironmentSpecular( float normalDotView );
    float3            computeEnergyCompensation(); // 다중 산란 배율(ShadingMath::computeMultipleScatteringCompensation). 빛 반사와 환경 반사에 함께 곱한다
};

static SurfacePBR SurfacePBR::make( float3 baseColor, float roughness, float metallic )
{
    const float clampedMetallic = saturate( metallic );
    SurfacePBR  surface;
    surface._diffuseColor  = baseColor * ( 1.0f - clampedMetallic );
    surface._specularColor = lerp( float3( kDielectricSpecular, kDielectricSpecular, kDielectricSpecular ), baseColor, clampedMetallic );
    surface._roughness     = max( saturate( roughness ), kMinRoughness );
    surface._alpha         = surface._roughness * surface._roughness;
    return surface;
}

/** @brief 빛 하나의 반사 BRDF × π(엔진 단위) × N·L 입니다. 언리얼 `SpecularGGX` 의 D_GGX · Vis_SmithJointApprox · F_Schlick 과 같다. */
float3 SurfacePBR::evaluateSpecular( float3 normal, float3 toView, float3 toLight, float normalDotLight, float normalDotView )
{
    const float3 halfway       = normalize( toView + toLight );
    const float  normalDotHalf = saturate( dot( normal, halfway ) );
    const float  viewDotHalf   = saturate( dot( toView, halfway ) );
    // D · π — 분포의 1/π 와 엔진 단위의 π 가 지워진다. 식은 shading_math.hlsli 한 벌이다(셰이딩 모델의 다른 엽도 같은 식을 부른다).
    const float  distributionTimesPi = ShadingMath::computeDistributionGGXTimesPi( normalDotHalf, _alpha );
    const float  visibility          = ShadingMath::computeVisibilitySmithGGX( normalDotLight, normalDotView, _alpha );
    const float  fresnelWeight       = ShadingMath::computeSchlickWeight( viewDotHalf );
    const float3 fresnel             = _specularColor + ( 1.0f - _specularColor ) * fresnelWeight;
    return distributionTimesPi * visibility * fresnel * normalDotLight * computeEnergyCompensation();
}

/**
 * @brief 단일 산란 GGX 가 잃는 에너지를 되돌리는 배율입니다. 거친 금속이 어두워지지 않게 한다(언리얼 5 · 유니티 HDRP · Godot 4 의 다중 산란 보상 자리).
 * @details 표면 값(F0 · 거칠기)으로만 정해져 빛 고리 안에서 불러도 컴파일러가 고리 밖으로 꺼낸다. 칸으로 들고 있지 않는 것은 부른 뒤 F0 를 바꾸는 쪽
 *          (appearance_lit 의 Specular, 코트층 사본)이 있어서다.
 */
float3 SurfacePBR::computeEnergyCompensation()
{
    return float3( ShadingMath::computeMultipleScatteringCompensation( _specularColor.r, _roughness ), ShadingMath::computeMultipleScatteringCompensation( _specularColor.g, _roughness ),
                   ShadingMath::computeMultipleScatteringCompensation( _specularColor.b, _roughness ) );
}

/**
 * @brief 고른 환경광 아래의 반사 비율(반구 적분)의 근사입니다 — 언리얼 모바일 `EnvBRDFApprox`(Karis 2014).
 * @details 환경 반사의 빛은 반사 프로브(IndirectLighting.md P4)가 덮는 곳은 그 프로브의 빛, 아니면 스카이 라이트(거칠기로 거른 하늘), 하늘도 없으면 앰비언트 색 하나다
 *          (SurfaceBRDF::shadeLights). 이 비율을 곱해야 금속이 그늘에서 검게 죽지 않는다. 다중 산란 배율을 곱해 F0 = 1 이면 1 이 된다(흰 화로).
 */
float3 SurfacePBR::computeEnvironmentSpecular( float normalDotView )
{
    const float4 c0        = float4( -1.0f, -0.0275f, -0.572f, 0.022f );
    const float4 c1        = float4( 1.0f, 0.0425f, 1.04f, -0.04f );
    const float4 fitted    = _roughness * c0 + c1;
    const float  a004      = min( fitted.x * fitted.x, exp2( -9.28f * normalDotView ) ) * fitted.x + fitted.y;
    const float2 scaleBias = float2( -1.04f, 1.04f ) * a004 + fitted.zw;
    return ( _specularColor * scaleBias.x + scaleBias.y ) * computeEnergyCompensation();
}

// ------------------------------------------------------------------------------
// 표면 BRDF — 빛 하나의 응답과 앰비언트 · 반사 프로브의 가중을 내는 형식. 빛을 도는 고리(SurfaceBRDF::shadeLights)는 아래 한 벌이고,
// 셰이딩 모델(SW_SHADING_MODEL_LAYERED — shading_model.hlsli)은 같은 이름 · 같은 멤버의 형식을 대신 둔다(코트 · 시엔 · 피부 · 비등방 · 박막 · 머리결 · 투과 엽).
// 언리얼이 셰이딩 모델마다 BxDF 를 고르고 빛 고리는 하나인 것과 같은 자리다(기억에 의존한 비교). 기본은 금속도 · 거칠기 PBR 그대로다.
// ------------------------------------------------------------------------------
#if defined( SW_SHADING_MODEL_LAYERED )
    #include "surface/shading_model.hlsli"
#else
/** @brief 기본 표면 BRDF — 금속도 · 거칠기 PBR(SurfacePBR). */
struct SurfaceBRDF
{
    SurfacePBR _pbr;
    float3     _normal; ///< 월드 노멀(정규화)
    float3     _toView;
    float      _normalDotView;
    float      _occlusion;     ///< 방향 없는 가림(머티리얼 · SSAO) — 앰비언트 · 프로브 빛에만 곱한다(직접광은 그림자가 가린다). 기본 1
    float      _bentOcclusion; ///< 굽은 노멀 원뿔의 가림(GTAO). 확산에는 _occlusion 과 곱하고, 반사는 원뿔 겹침으로 가린다. 기본 1
    float3     _bentNormal;    ///< 가리지 않은 방향의 평균(GTAO). 간접 확산을 읽는 방향과 반사 가림의 가시 원뿔 축이다. 기본은 노멀

    static SurfaceBRDF makePBR( float3 albedo, float3 worldPosition, float3 normal, float roughness, float metallic );
    bool               receivesLight( float normalDotLight );                      // 이 N·L(자르지 않은 값)의 빛이 응답을 내는지
    float3             evaluateLight( float3 toLight, float normalDotLight );      // 빛 하나의 응답(빛 색 · 감쇠 · 그림자를 곱하기 전)
    float3             getAmbientDiffuseColor();                                   // 앰비언트 · 라이트 프로브가 곱하는 확산색
    float3             computeEnvironmentSpecular();                               // 앰비언트 · 반사 프로브가 곱하는 반사 비율(바탕층)
    float              getReflectionRoughness();                                   // 반사 프로브 단계를 고르는 거칠기(바탕층)
    float3             getReflectionDirection();                                   // 반사 프로브를 읽는 방향(바탕층)
    bool               hasCoatLayer();                                             // 둘째 반사층(클리어 코트)이 있는지 — 있으면 프로브를 코트 거칠기로 한 번 더 읽는다
    float3             computeCoatEnvironmentSpecular();                           // 코트층의 반사 비율(코트 없으면 0)
    float              getCoatReflectionRoughness();                               // 코트층의 반사 프로브 거칠기
    float3             shadeLights( float3 worldPosition, uint receiverChannels ); // 모든 빛 — 아래 한 벌. receiverChannels 는 받는 쪽 조명 채널(LightCursor)
};

static SurfaceBRDF SurfaceBRDF::makePBR( float3 albedo, float3 worldPosition, float3 normal, float roughness, float metallic )
{
    SurfaceBRDF brdf;
    brdf._pbr           = SurfacePBR::make( albedo, roughness, metallic );
    brdf._normal        = normal;
    brdf._toView        = View::computeToView( worldPosition );
    brdf._normalDotView = max( saturate( dot( normal, brdf._toView ) ), 1e-4f );
    brdf._occlusion     = 1.0f;
    brdf._bentOcclusion = 1.0f;
    brdf._bentNormal    = normal;
    return brdf;
}

bool SurfaceBRDF::receivesLight( float normalDotLight )
{
    return normalDotLight > 0.0f;
}

float3 SurfaceBRDF::evaluateLight( float3 toLight, float normalDotLight )
{
    const float clampedNormalDotLight = saturate( normalDotLight );
    return _pbr._diffuseColor * clampedNormalDotLight + _pbr.evaluateSpecular( _normal, _toView, toLight, clampedNormalDotLight, _normalDotView );
}

float3 SurfaceBRDF::getAmbientDiffuseColor()
{
    return _pbr._diffuseColor;
}

float3 SurfaceBRDF::computeEnvironmentSpecular()
{
    return _pbr.computeEnvironmentSpecular( _normalDotView );
}

float SurfaceBRDF::getReflectionRoughness()
{
    return _pbr._roughness;
}

float3 SurfaceBRDF::getReflectionDirection()
{
    return reflect( -_toView, _normal );
}

bool SurfaceBRDF::hasCoatLayer()
{
    return false;
}

float3 SurfaceBRDF::computeCoatEnvironmentSpecular()
{
    return float3( 0.0f, 0.0f, 0.0f );
}

float SurfaceBRDF::getCoatReflectionRoughness()
{
    return _pbr._roughness;
}
#endif

/**
 * @brief 이 표면을 이 위치를 비추는 **모든 라이트**로 셰이딩합니다. 빛 하나의 응답은 표면 BRDF(기본 PBR 또는 셰이딩 모델)가 낸다.
 * @details 방향광 그림자는 루프 앞에서 한 번, 지역 빛 그림자는 빛마다 `LightData::computeShadow` 가 읽는다. 3D 라이트가 하나도 없으면 앰비언트만 남습니다. 키 라이트로 대신 비추지 않습니다. 3D 씬은 방향광이나 스카이를 데이터로 가집니다(결정 기록 5-12 D2-13).
 *          이 위치를 덮는 라이트 프로브 볼륨(커서가 도는 SW_LIGHT_TYPE_PROBE_VOLUME 원소)이 있으면 확산 앰비언트 대신 그 볼륨들의 SH 를 가중 평균해 쓴다
 *          (IndirectLighting.md P3). 볼륨이 없는 곳은 지금까지의 앰비언트 그대로다. 이 위치를 덮는 반사 프로브(SW_LIGHT_TYPE_REFLECTION_PROBE 원소)가 있으면
 *          반사 앰비언트를 그 프로브가 찍어 거른 빛으로 바꾼다(P4 — 거칠기로 단계를 고르고 반사 방향으로 읽는다). 프로브가 없는 곳은 앰비언트 그대로다.
 *          앰비언트(프로브 밖의 환경광)는 씬에 하늘이 있으면 스카이 라이트다 — 확산은 하늘 SH9 의 조도 / π, 반사는 반사 방향 · 거칠기로 읽은 거른 하늘(SkyLight).
 *          하늘이 없으면 키 라이트 색 × 앰비언트 세기 하나다. 이것은 폴백이 아니라 "하늘 없는 장면" 의 정의다(언리얼의 Sky Light 없는 레벨 · 유니티 Environment Lighting Source = Color).
 *          우선순위: 반사 = 반사 프로브 → 스카이 라이트 → 앰비언트 색, 확산 = 프로브 볼륨 → 스카이 라이트 → 앰비언트 색.
 */
float3 SurfaceBRDF::shadeLights( float3 worldPosition, uint receiverChannels )
{
    // 앰비언트는 빛 목록과 무관하게 **한 번만** 더한다 — 라이트마다 더하면 빛을 늘릴수록 화면이 바랜다.
    const float3 ambient = g_KeyLightColor.rgb * g_KeyLightColor.a;
    // 가림은 아래 세 비율에 미리 곱한다. 확산은 AO 그대로다. 반사는 방향 없는 AO 를 시선 · 거칠기로 고친 값(Lagarde)과 GTAO 굽은 노멀 원뿔이 반사 원뿔과 겹친 몫(Jimenez)의 곱이다.
    // AO 를 반사에 그대로 곱하면 매끈한 면의 반사 프로브 · 하늘 빛이 틈과 구석으로 샌다(언리얼 · 유니티 HDRP · 필라멘트가 같은 자리에 둔다). 굽은 노멀이 없으면 원뿔 몫은 정확히 1 이다.
    const float  reflectionRoughness = getReflectionRoughness();
    const float  reflectionAlpha     = reflectionRoughness * reflectionRoughness;
    const float3 reflectDirection    = getReflectionDirection();
    const float3 diffuseColor        = getAmbientDiffuseColor() * ( _occlusion * _bentOcclusion );
    const float  specularOcclusion   = ShadingMath::computeSpecularOcclusion( _normalDotView, _occlusion, reflectionAlpha ) *
                                       ShadingMath::computeBentNormalSpecularOcclusion( _bentOcclusion, reflectionAlpha, dot( _bentNormal, reflectDirection ), dot( _normal, reflectDirection ) );
    const float3 environmentSpecular = computeEnvironmentSpecular() * specularOcclusion;
    // 클리어 코트는 둘째 반사층이다 — 코트 거칠기 · 표면 노멀의 반사로 프로브를 따로 읽는다(언리얼 ClearCoat 의 반사 환경과 같은 두 번 읽기). 코트 없는 표면은 컴파일러가 지운다.
    const bool   bCoatLayer              = hasCoatLayer();
    const float  coatRoughness           = getCoatReflectionRoughness();
    const float  coatAlpha               = coatRoughness * coatRoughness;
    const float3 coatReflectDirection    = reflect( -_toView, _normal );
    const float  coatSpecularOcclusion   = ShadingMath::computeSpecularOcclusion( _normalDotView, _occlusion, coatAlpha ) *
                                           ShadingMath::computeBentNormalSpecularOcclusion( _bentOcclusion, coatAlpha, dot( _bentNormal, coatReflectDirection ), _normalDotView );
    const float3 coatEnvironmentSpecular = computeCoatEnvironmentSpecular() * coatSpecularOcclusion;
    // 프로브 밖의 환경광(확산 · 바탕층 반사 · 코트층 반사). 하늘이 없으면 셋 다 앰비언트 색이고 아래 식은 예전 그대로다 — 하늘 없는 장면에 연산을 더하지 않는다.
    float3 diffuseAmbient  = ambient;
    float3 specularAmbient = ambient;
    float3 coatAmbient     = ambient;
    float3 lit             = ( diffuseColor + environmentSpecular + coatEnvironmentSpecular ) * ambient;
    SW_BRANCH if ( SkyLight::isEnabled() )
    {
        diffuseAmbient  = SkyLight::sampleDiffuse( _bentNormal );
        specularAmbient = SkyLight::sampleSpecular( reflectDirection, reflectionRoughness );
        coatAmbient     = specularAmbient;
        SW_BRANCH if ( bCoatLayer )
        {
            coatAmbient = SkyLight::sampleSpecular( coatReflectDirection, coatRoughness );
        }
        lit = diffuseColor * diffuseAmbient + environmentSpecular * specularAmbient + coatEnvironmentSpecular * coatAmbient;
    }
    float3 probeSum             = float3( 0.0f, 0.0f, 0.0f );
    float  probeWeight          = 0.0f;
    float  skyVisibilitySum     = 0.0f;
    float3 reflectionSum        = float3( 0.0f, 0.0f, 0.0f );
    float  reflectionWeight     = 0.0f;
    float3 coatReflectionSum    = float3( 0.0f, 0.0f, 0.0f );
    float  coatReflectionWeight = 0.0f;

    const float directionalShadow = Shadow::sampleBeforeLightLoop( worldPosition, _normal );

    LightCursor cursor = LightCursor::begin( worldPosition, receiverChannels );
    LightData   light;
    while ( cursor.next( light ) )
    {
        const uint lightType = (uint)( light._directionType.w + 0.5f );
        if ( lightType == SW_LIGHT_TYPE_PROBE_VOLUME )
        {
            float        probeSkyVisibility;
            const float4 probe = light.sampleProbeVolume( worldPosition, _normal, _bentNormal, _toView, probeSkyVisibility );
            probeSum += probe.rgb * probe.a;
            probeWeight += probe.a;
            skyVisibilitySum += probeSkyVisibility * probe.a;
            continue;
        }
        if ( lightType == SW_LIGHT_TYPE_REFLECTION_PROBE )
        {
            const float4 reflection = light.sampleReflectionProbe( worldPosition, reflectDirection, reflectionRoughness );
            reflectionSum += reflection.rgb * reflection.a;
            reflectionWeight += reflection.a;
            SW_BRANCH if ( bCoatLayer )
            {
                const float4 coatReflection = light.sampleReflectionProbe( worldPosition, coatReflectDirection, coatRoughness );
                coatReflectionSum += coatReflection.rgb * coatReflection.a;
                coatReflectionWeight += coatReflection.a;
            }
            continue;
        }
        // 이 고리가 셰이딩하는 종류는 처리 마스크가 정한다(C++ LightTypeTable — 2D 빛은 없다).
        if ( LightTypeMask::has( SW_LIGHT_TYPE_LIT_MASK, lightType ) == false )
            continue;
        // 면광원은 방향 하나로 줄지 않는다 — 사각형 적분(LTC)이 확산 · 반사를 함께 낸다. 바탕 PBR 층만 받는다(셰이딩 모델의 다른 엽은 점 · 방향 빛만).
        if ( lightType == SW_LIGHT_TYPE_RECT )
        {
            lit += light.evaluateRectLight( worldPosition, _normal, _toView, _pbr._diffuseColor, _pbr._specularColor, _pbr._roughness );
            continue;
        }
        float3 toLight;
        float  attenuation;
        if ( light.computeIncidence( worldPosition, toLight, attenuation ) == false )
            continue;

        // 기본 PBR 은 N·L > 0 만 받는다. 감싼 확산 · 투과 엽은 뒤에서 오는 빛도 받는다(receivesLight).
        const float normalDotLight = dot( _normal, toLight );
        if ( receivesLight( normalDotLight ) == false || attenuation <= 0.0f )
            continue;

        const float shadowTerm = light.computeShadow( worldPosition, _normal, directionalShadow );
        lit += evaluateLight( toLight, normalDotLight ) * light.computeRadiance( worldPosition, attenuation ) * shadowTerm;
    }
    // 볼륨이 덮는 곳은 확산 앰비언트(스카이 라이트 또는 앰비언트 색)를 프로브의 간접광으로 바꾼다(겹친 볼륨은 가중 평균). 덮지 않으면 아무 연산도 더하지 않는다.
    // 하늘 가림(실시간 볼륨의 세기)은 반사 앰비언트만 가린다 — 확산은 프로브 SH 가 이미 복셀로 가렸다. 세기 0 이면 하늘 보임 1 이라 이전 그림과 같다.
    const float skyVisibility = probeWeight > 0.0f ? skyVisibilitySum / probeWeight : 1.0f;
    if ( probeWeight > 0.0f )
    {
        lit += diffuseColor * ( probeSum / probeWeight - diffuseAmbient );
        lit -= ( environmentSpecular * specularAmbient + coatEnvironmentSpecular * coatAmbient ) * ( 1.0f - skyVisibility );
    }
    // 반사 프로브가 덮는 곳은 반사 앰비언트를 프로브의 빛으로 바꾼다(IndirectLighting.md P4). 겹친 프로브는 가중 평균이고, 가중치 합이 1 보다 작은 경계는
    // 모자란 몫을 앰비언트(스카이 라이트 또는 앰비언트 색)로 채워 상자 밖과 이어진다. 덮지 않으면 아무 연산도 더하지 않는다.
    if ( reflectionWeight > 0.0f )
    {
        const float3 occludedAmbient = specularAmbient * skyVisibility;
        const float3 environment     = ( reflectionSum + occludedAmbient * max( 1.0f - reflectionWeight, 0.0f ) ) / max( reflectionWeight, 1.0f );
        lit += environmentSpecular * ( environment - occludedAmbient );
    }
    if ( coatReflectionWeight > 0.0f )
    {
        const float3 occludedAmbient = coatAmbient * skyVisibility;
        const float3 environment     = ( coatReflectionSum + occludedAmbient * max( 1.0f - coatReflectionWeight, 0.0f ) ) / max( coatReflectionWeight, 1.0f );
        lit += coatEnvironmentSpecular * ( environment - occludedAmbient );
    }
    return lit;
}

/**
 * @brief 이 표면을 이 위치를 비추는 **모든 라이트**로 셰이딩합니다(금속도 · 거칠기 PBR).
 * @param albedo   기본 색(언리얼 BaseColor) — 금속도가 확산색과 F0 로 나눈다
 * @param worldPosition 월드 위치 — 점광의 거리 감쇠와 시선 방향에 쓴다
 * @param normal   월드 노멀 (정규화되어 있어야 한다)
 * @param roughness · metallic 머티리얼 칸(포워드) 또는 G버퍼 머티리얼 칸(디퍼드)의 값. 기본값을 두지 않는다 — 셰이더마다 자기 값을 넘긴다
 * @param occlusion 머티리얼 가림 — 앰비언트 · 프로브 빛에만 곱한다(SurfaceBRDF::_occlusion). 가림이 없으면 1
 * @details 셰이딩 모델 셰이더(SW_SHADING_MODEL_LAYERED)에서 불러도 엽이 모두 꺼진 PBR 이다(makePBR).
 */
static float3 Lighting::shadeLights( float3 albedo, float3 worldPosition, float3 normal, float roughness, float metallic, float occlusion, uint receiverChannels )
{
    // 보기 모드 LightingOnly 는 포워드 셰이더의 표면 색을 회색으로 바꾼다(ViewMode::overrideLightingAlbedo — binding.hlsli).
    albedo           = ViewMode::overrideLightingAlbedo( albedo );
    SurfaceBRDF brdf = SurfaceBRDF::makePBR( albedo, worldPosition, normal, roughness, metallic );
    brdf._occlusion  = occlusion;
    return brdf.shadeLights( worldPosition, receiverChannels );
}

#endif // SW_ENGINE_LIGHTING_HLSLI

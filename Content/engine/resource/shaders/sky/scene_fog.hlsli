/**
 * scene_fog.hlsli — 시선 한 줄에 쌓이는 안개(높이 안개 · 볼륨 안개 · 공중 원근). 안개 패스(fog.hlsl)는 불투명 면의 거리로, 반투명 · 입자 · 물은 자기 거리로 같은 식을 돈다.
 *
 * 반투명은 깊이를 쓰지 않아 화면 패스가 그 거리를 모른다. 그래서 안개 패스는 반투명 앞에 두고 반투명 셰이더가 여기서 자기 몫을 입는다
 * (언리얼 반투명의 Apply Fogging, 유니티 URP 의 MixFog 와 같은 자리). 상수는 프레임 공통이고, 텍스처(역할 FogVolume · SkyAerialPerspective)는 반투명 패스가
 * 안개 패스의 입력을 물려받아 건다(C++ `RenderPipelineAsset`). 안개 패스가 도는 뷰에서만 패스 플래그 SW_PASS_FLAG_SURFACE_FOG 가 켜진다.
 *
 * 안개 값은 프리멀티플라이(rgb = 산란, a = 불투명도)라 결과 = 색 × (1 − a) + rgb 다.
 */

#ifndef SW_ENGINE_SCENEFOG_HLSLI
#define SW_ENGINE_SCENEFOG_HLSLI

#include "binding/binding.hlsli"
#include "sky/fog_common.hlsli"

struct SceneFog
{
    static float4 sampleVolumeColumn( float2 uv, int slice );
    static float4 sampleVolume( float2 uv, float distance, float farDistance );
    static float4 applyAerialPerspective( float4 fog, float2 uv, float distanceMeters );
    static float3 computeRayOrigin( float2 ndcXy );
    static float4 compute( float2 uv, float3 origin, float3 direction, float distanceToSurface, bool bVolume );
    static float4 computeSurface( float3 worldPosition );
    static float3 apply( float3 color, float4 fog, float coverage );
    static float4 applyToSurface( float4 surfaceColor, float4 fog );
};

/**
 * @brief 화면 칸 쌍선형으로 읽은 조각 @p slice 의 누적 값입니다(조각 끝까지의 산란과 투과율). @p slice 가 -1 이면 시작(산란 0, 투과율 1)이다.
 *        아틀라스 배치는 volumetric_fog.hlsl 의 쓰기와 같다(FogMath::computeAtlasUV — 조각 띠 안에서만 섞는다).
 */
static float4 SceneFog::sampleVolumeColumn( float2 uv, int slice )
{
    const float4 value = Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( FogVolume ), FogMath::computeAtlasUV( uv, (uint)max( slice, 0 ) ) );
    return slice < 0 ? float4( 0.0f, 0.0f, 0.0f, 1.0f ) : value;
}

/**
 * @brief 이 화면 위치 · 시선 거리 @p distance 까지 누적된 산란(rgb)과 투과율(a)입니다. 조각 경계 b 의 값은 조각 b - 1 의 끝까지의 누적이라 경계 사이를 선형으로 읽는다.
 */
static float4 SceneFog::sampleVolume( float2 uv, float distance, float farDistance )
{
    const float boundary = FogMath::computeSlicePosition( distance, farDistance );
    const int   lower    = (int)floor( boundary );
    const float ratio    = boundary - (float)lower;
    const int   upper    = min( lower + 1, (int)SW_FOG_VOLUME_DIM_Z );
    return lerp( SceneFog::sampleVolumeColumn( uv, lower - 1 ), SceneFog::sampleVolumeColumn( uv, upper - 1 ), ratio );
}

/**
 * @brief 안개 결과 @p fog(프리멀티플라이 — 산란 rgb, 불투명도 a) 뒤에 공중 원근(대기 LUT, sky.hlsl)을 겹친다. 대기 모드가 아닌 뷰는 LUT 가 없어 @p fog 그대로다.
 * @details 장면 → 공중 원근 → 안개 차례로 덮는다: 결과 = 안개 + (1 − 안개 a) × (공중 원근 산란 + 장면 × 공중 원근 전달률). 블렌드가 스칼라 알파 하나라 전달률은 rgb 평균이다(Hillaire 2020 의 공중 원근 LUT 와 같다).
 *          산란은 해 복사휘도 1 당이라 하늘과 같은 해 복사휘도(키 라이트 색 × 해 배율 × 세기)를 곱한다.
 */
static float4 SceneFog::applyAerialPerspective( float4 fog, float2 uv, float distanceMeters )
{
    const float4 aerial      = PassTexture::sampleSkyAerialPerspective( uv, distanceMeters * kWorldMetersToKm );
    const float3 sunRadiance = g_KeyLightColor.rgb * ( g_SkyAtmosphereMie.w * g_SkyGround.w );
    const float  remaining   = 1.0f - fog.a;
    return float4( fog.rgb + remaining * aerial.rgb * sunRadiance, 1.0f - remaining * aerial.a );
}

/** @brief 화면 NDC 의 시선 원점입니다. 원근은 눈 — (0, 0, 1, 0) 의 역투영이 눈의 동차 좌표다 —, w 가 0 이면 직교라 화면 점의 가까운 면 점이다. */
static float3 SceneFog::computeRayOrigin( float2 ndcXy )
{
    const float4 nearHomogeneous = mul( float4( ndcXy, 0.0f, 1.0f ), g_InvViewProj );
    const float4 eyeHomogeneous  = mul( float4( 0.0f, 0.0f, 1.0f, 0.0f ), g_InvViewProj );
    const bool   bPerspective    = abs( eyeHomogeneous.w ) > 1.0e-6f;
    return bPerspective ? eyeHomogeneous.xyz / eyeHomogeneous.w : nearHomogeneous.xyz / nearHomogeneous.w;
}

/**
 * @brief 시선(@p origin + @p direction · s) 위 거리 @p distanceToSurface 까지 쌓인 안개입니다.
 * @details 평범한 안개는 FogMath 의 광학 두께이고 색은 안개 색에 방향광 쪽 산란(g_FogInscatter)을 더한 것이다. @p bVolume 이면 볼륨 거리 안은 froxel 누적,
 *          밖은 평범한 식으로 이어 붙인다. 안개가 없는 뷰(공중 원근만)는 안개 상수가 0 이라 안개 몫이 0 이다.
 */
static float4 SceneFog::compute( float2 uv, float3 origin, float3 direction, float distanceToSurface, bool bVolume )
{
    const float  sunWeight     = FogHeightMath::computeInscatterWeight( dot( direction, -g_KeyLightDirIntensity.xyz ), g_FogInscatter.w );
    const float3 fogColor      = g_FogColorDensity.rgb + g_FogInscatter.rgb * sunWeight;
    const float  startDistance = g_FogHeightParams.z;
    const float  farDistance   = g_FogVolumeParams.y;

    // 볼륨이 꺼졌으면 볼륨 거리를 0 으로 보아 전부 평범한 식이다. 볼륨 버퍼는 켠 프레임에만 걸린다 — 꺼졌을 때 읽지 않도록 값 선택이 아니라 분기로 읽는다.
    float4 volumeValue = float4( 0.0f, 0.0f, 0.0f, 1.0f );
    SW_BRANCH if ( bVolume )
    {
        volumeValue = SceneFog::sampleVolume( uv, min( distanceToSurface, farDistance ), farDistance );
    }
    const float  restStart      = bVolume ? max( startDistance, farDistance ) : startDistance;
    const float  restDepth      = FogMath::computeOpticalDepth( g_FogColorDensity, g_FogHeightParams, origin, direction, restStart, distanceToSurface );
    const float  restTransmit   = exp( -restDepth );
    const float  transmittance  = volumeValue.a * restTransmit;
    const float3 inscatter      = volumeValue.rgb + volumeValue.a * fogColor * ( 1.0f - restTransmit );
    const float  opacity        = 1.0f - transmittance;
    const float  clampedOpacity = min( g_FogHeightParams.w, opacity );
    const float  inscatterScale = opacity > 1.0e-6f ? clampedOpacity / opacity : 1.0f;
    const bool   bHeightFog     = g_FogHeightParams.w > 0.0f;
    const float4 fog            = bHeightFog ? float4( inscatter * inscatterScale, clampedOpacity ) : float4( 0.0f, 0.0f, 0.0f, 0.0f );
    return SceneFog::applyAerialPerspective( fog, uv, distanceToSurface );
}

/** @brief 반투명 · 입자 · 물의 표면 점 @p worldPosition 앞의 안개입니다. 안개 패스가 돌지 않는 뷰 · 파이프라인은 0(입히지 않음)이다. */
static float4 SceneFog::computeSurface( float3 worldPosition )
{
    float4 fog = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    SW_BRANCH if ( ( g_Flags & SW_PASS_FLAG_SURFACE_FOG ) != 0u )
    {
        const float4 clip     = mul( float4( worldPosition, 1.0f ), g_ViewProj );
        const float2 ndcXy    = clip.xy / max( abs( clip.w ), 1e-6f );
        const float3 origin   = SceneFog::computeRayOrigin( ndcXy );
        const float3 offset   = worldPosition - origin;
        const float  distance = length( offset );
        fog                   = SceneFog::compute( ndcXy * float2( 0.5f, -0.5f ) + 0.5f, origin, offset / max( distance, 1e-6f ), distance, g_FogVolumeParams.x > 0.5f );
    }
    return fog;
}

/** @brief 색 @p color 앞에 안개 @p fog 를 덮는다. @p coverage 는 색에 이미 곱해진 불투명도다(곧은 알파 1, 프리멀티플라이 a, 가산 0). */
static float3 SceneFog::apply( float3 color, float4 fog, float coverage )
{
    return color * ( 1.0f - fog.a ) + fog.rgb * coverage;
}

/**
 * @brief 표면 색을 머티리얼 블렌드에 맞게 안개에 넣는다. 블렌드 define 은 머티리얼의 블렌드 상태에서 온다(C++ `Material::computeShaderDefines`).
 * @details 가산은 산란을 더하지 않고(뒤 장면이 이미 담았다) 줄기만 한다. 곱하기는 안개가 짙을수록 1(아무것도 바꾸지 않음)로 간다. 순서 무관 누적은 블렌드 상태를 보지 않는다.
 */
static float4 SceneFog::applyToSurface( float4 surfaceColor, float4 fog )
{
#if defined( MATERIAL_BLEND_MULTIPLY ) && !defined( SW_PASS_WEIGHTED_TRANSPARENT )
    return float4( lerp( surfaceColor.rgb, float3( 1.0f, 1.0f, 1.0f ), fog.a ), surfaceColor.a );
#else
    #if defined( MATERIAL_BLEND_ADDITIVE ) && !defined( SW_PASS_WEIGHTED_TRANSPARENT )
    const float coverage = 0.0f;
    #elif defined( MATERIAL_BLEND_PREMULTIPLIED ) && !defined( SW_PASS_WEIGHTED_TRANSPARENT )
    const float coverage = surfaceColor.a;
    #else
    const float coverage = 1.0f;
    #endif
    return float4( SceneFog::apply( surfaceColor.rgb, fog, coverage ), surfaceColor.a );
#endif
}

#endif // SW_ENGINE_SCENEFOG_HLSLI

// 하늘 — 스카이 패스(RenderPassKind::Sky)와 대기 LUT 패스 넷(SkyTransmittanceLUT · SkyMultiScatteringLUT · SkyViewLUT · SkyAerialPerspective)이 이 파일 하나다(패스 define 이 고른다).
//
// 스카이 패스: 불투명 패스 뒤 · 반투명 앞에 풀스크린 삼각형을 깊이 1 에 그린다. 깊이 테스트(LessEqual)만 하고 쓰지 않으므로 아무것도 그리지 않은 곳(깊이 클리어 1)만 칠해진다.
// 씬에 하늘이 없으면 패스가 돌지 않는다(FrameRenderer). 모드 셋 — 그러데이션(g_SkyAtmosphereRayleigh.w = 0), 대기 산란(= 1), HDRI(= 2).
//   HDRI: 등장방형 HDR 텍스처(패스가 원본 역할 g_SourceColorIndex 로 건다, 다 읽기 전이면 검정)를 밉 0 에서 직접 쌍선형으로 읽는다 — 하드웨어 샘플은 이음매에서 미분이 튀어 낮은 밉 줄이 보이고, GL 의 엔진 칸은 클램프다. g_SkyHorizon.w 가 Y 축 회전(라디안), g_SkyGround.w 가 세기다. C++ SkyGradient::evaluateRadiance 가 같은 회전으로 SH9 계수를 평가하고, 계수는 Scripts/content/make_sky_hdri_prefabs.py 가 같은 방향 식으로 투영한다.
//   그러데이션: C++ SkyGradient::evaluateRadiance 와 같은 식이다 — 위는 천정 → 지평선, 아래는 땅 → 지평선, 지평선 쪽 비율 (1 - |y|)^지수, 마지막에 세기.
//     상수 배치: g_SkyZenith(rgb, w 지수) · g_SkyHorizon(rgb) · g_SkyGround(rgb, w 세기).
//   대기 산란: 하늘 보기 LUT(역할 SkyView)를 시선 방향으로 읽는다 × 해 복사휘도(키 라이트 색 × 해 배율 g_SkyAtmosphereMie.w × 세기 g_SkyGround.w). LUT 가 걸리지 않은 뷰는 검다(폴백 식이 없다).
//     해 원반(g_SkyAtmosphereGeometry.w 가 0 보다 크면)은 셰이더만 그린다 — 프로브 베이크는 원반을 넣지 않는다(방향광이 따로 비춘다). 원반 · 평면 구름의 해 빛은 전달률 LUT 를 읽는다.
//
// 대기 LUT(Hillaire 2020 "A Scalable and Production Ready Sky and Atmosphere Rendering Technique" — 언리얼 SkyAtmosphere 와 같은 자리, 크기도 같다):
//   전달률 T(r, μ) 256x64 — Bruneton 매개화(가로 μ, 세로 r, 텍셀 가운데 사이). 대기 끝까지 kTransmittanceSteps 구간의 소멸(레일리 + 미 + 오존 흡수)을 적분한다.
//   다중 산란 Ψ(h, μs) 32x32 — 구 64 방향(층화 균일)의 2 차 산란 L₂(해 → 등방 산란 → 이 점)와 전달 f_ms 를 평균해 L₂ / (1 − f_ms)(무한 차수의 등비 합).
//   하늘 보기 192x108 — 가로는 해 방위 기준 경도(u² = (1 − cos φ) / 2, 해 쪽에 텍셀이 몰린다), 세로는 지평선에 텍셀이 몰린 위도(지평선 = v 0.5). 텍셀마다 시선 kSkyViewSteps 구간에
//     (레일리 · 미 위상 × 해 전달률 + 산란 × Ψ)를 적분하고 땅에 닿으면 땅 반사를 더한다.
//   공중 원근 32x32 칸 × 32 조각 — 3D 텍스처가 RHI 에 없어 조각을 가로로 이은 2D(1024x32)다. 칸은 화면 UV, 조각 s 는 눈에서 (s + 1) km(kSkyAerialSliceKm)까지의 (산란 rgb, 평균 전달률)이다.
//     안개 패스(fog.hlsl)가 장면 위에 덮는다.
//   C++ SkyAtmosphere(SkyGradient.cpp)가 같은 식 · 같은 구간 수 · 같은 상수 · 같은 LUT 크기다(식을 고치면 두 곳을 함께). 반직선은 늘 반지름 r · 천정 코사인 μ 로 받는다 —
//   행성 반지름이 6360 km 라 좌표 제곱끼리 빼면 float 자리 수를 잃는다. LUT 패스는 텍셀마다 따로 적분하므로 픽셀 패스다(그룹 공유로 얻을 것이 없고, 에뮬 백엔드의 컴퓨트는 앞 LUT 를 읽지 못한다).
//
// 볼륨 구름(g_SkyCloudColor.w = 2): 저해상도 패스(volumetric_clouds.hlsl)가 먼저 걸어 둔 결과(역할 SkyClouds)를 하늘 위에 얹는다. 패스가 돌지 않은 뷰는 구름이 없다.
// 평면 구름(g_SkyCloudColor.w = 1): 눈 위 고정 고도의 평면(g_SkyCloudShape.y km)에 값 노이즈 fbm 을 놓고 바람으로 흘린다(시간 = g_SwMaterialTime). 레이마치 없음. 평면 위 점 = 눈 xz 를 원점으로 한 시선의 평면 교점이라
//     구름은 카메라를 따라온다(하늘 상자와 같다). 해 쪽으로 한 걸음 옮긴 밀도로 그늘을 어림하고, 지평선 근처는 평면이 너무 멀어 지운다. 구름은 프로브 베이크에 보이지 않는다.
#include "binding.hlsli"

struct PSInput
{
    float4 _position : SV_POSITION;
    float2 _clipXy : TEXCOORD0;
};

static const uint   kTransmittanceSteps         = 40u;                                       // C++ SkyAtmosphere::kTransmittanceStepCount
static const uint   kMultiScatteringSteps       = 20u;                                       // C++ SkyAtmosphere::kMultiScatteringStepCount
static const uint   kMultiScatteringSqrtSamples = 8u;                                        // C++ SkyAtmosphere::kMultiScatteringSqrtSampleCount
static const uint   kSkyViewSteps               = 30u;                                       // C++ SkyAtmosphere::kSkyViewStepCount
static const float2 kTransmittanceLUTSize       = float2( 256.0f, 64.0f );                   // C++ SkyAtmosphereTables::kTransmittanceWidth · kTransmittanceHeight
static const float  kMultiScatteringLUTSize     = 32.0f;                                     // C++ SkyAtmosphereTables::kMultiScatteringSize
static const uint   kSkyAerialCellCount         = 32u;                                       // 공중 원근 칸 한 변 = 첨부 SkyAerialPerspectiveLUT 의 세로(조각 수는 가로 / 세로 — 읽는 쪽은 크기에서 센다)
static const float  kRayleighScaleHeightKm      = 8.0f;                                      // C++ SkyAtmosphere::kRayleighScaleHeightKm
static const float  kMieExtinctionRatio         = 1.1f;                                      // C++ SkyAtmosphere::kMieExtinctionRatio
static const float3 kOzoneAbsorptionPerKm       = float3( 0.000650f, 0.001881f, 0.000085f ); // C++ SkyAtmosphere::kOzoneAbsorption*PerKm
static const float  kOzoneCenterKm              = 25.0f;                                     // C++ SkyAtmosphere::kOzoneCenterKm
static const float  kOzoneHalfWidthKm           = 15.0f;                                     // C++ SkyAtmosphere::kOzoneHalfWidthKm
static const float  kMinExtinctionPerKm         = 1.0e-6f;                                   // C++ SkyGradientInternal::kMinExtinctionPerKm — 이보다 작은 소멸은 구간 적분을 S · 길이로 센다
static const float  kSunDiscRadianceScale       = 50.0f;                                     // 원반이 번지도록 해 복사휘도에 곱하는 배율(셰이더만)
static const float  kCloudHorizonFadeStart      = SW_CLOUD_HORIZON_FADE_START;               // 이 y 아래는 구름이 없다(volumetric_clouds.hlsl 과 같은 값)
static const float  kCloudHorizonFadeRange      = SW_CLOUD_HORIZON_FADE_RANGE;               // 이 폭으로 서서히 나타난다
static const float  kCloudSunStepKm             = 0.35f;                                     // 그늘을 읽으려고 해 쪽으로 옮기는 평면 거리(km)
static const uint   kCloudOctaveCount           = 4u;

PSInput VSMain( uint vertexID : SV_VertexID )
{
    PSInput      output;
    const float2 clipXy = float2( ( vertexID == 1 ) ? 3.0f : -1.0f, ( vertexID == 2 ) ? 3.0f : -1.0f );
    // z = w 라 깊이가 1 이다(네 백엔드 모두 0~1 깊이 — GL 은 glClipControl ZERO_TO_ONE). LUT 패스는 깊이를 붙이지 않아 상관없다.
    output._position = float4( clipXy, 1.0f, 1.0f );
    output._clipXy   = clipXy;
    return output;
}

// ------------------------------------------------------------------------------
// 대기 식 — C++ SkyGradientInternal 과 한 줄씩 같다(거리 단위 km).
// ------------------------------------------------------------------------------
float getPlanetRadius()
{
    return g_SkyAtmosphereGeometry.x;
}

float getTopRadius()
{
    return g_SkyAtmosphereGeometry.x + g_SkyAtmosphereGeometry.y;
}

/** @brief 높이 하나의 매질 — 레일리 산란(rgb) · 미 산란 · 소멸(레일리 + 미 소멸 + 오존 흡수)입니다. */
struct AtmosphereMedium
{
    float3 _rayleigh;
    float  _mie;
    float3 _extinction;
};

AtmosphereMedium sampleMedium( float heightKm )
{
    const float      height       = max( heightKm, 0.0f );
    const float      densityOzone = max( 0.0f, 1.0f - abs( height - kOzoneCenterKm ) / kOzoneHalfWidthKm );
    AtmosphereMedium medium;
    medium._rayleigh   = g_SkyAtmosphereRayleigh.rgb * exp( -height / kRayleighScaleHeightKm );
    medium._mie        = g_SkyAtmosphereMie.x * exp( -height / g_SkyAtmosphereMie.y );
    medium._extinction = medium._rayleigh + medium._mie * kMieExtinctionRatio + kOzoneAbsorptionPerKm * densityOzone;
    return medium;
}

/** @brief 구간 하나를 지나며 쌓이는 빛 — 구간 안의 감쇠까지 적분한 꼴((S − S·T) / σt)이다. 소멸이 아주 작은 성분은 S · 길이다. */
float3 integrateStep( float3 source, float3 extinction, float3 stepTransmit, float stepLength )
{
    const float3 integrated = ( source - source * stepTransmit ) / max( extinction, kMinExtinctionPerKm );
    return lerp( source * stepLength, integrated, step( kMinExtinctionPerKm, extinction ) );
}

/** @brief 반지름 r · 천정 코사인 μ 의 반직선과 반지름 radius 의 구의 판별식 r²(μ² − 1) + radius² 입니다. */
float computeDiscriminant( float r, float mu, float radius )
{
    return ( radius - r ) * ( radius + r ) + r * r * mu * mu;
}

float computeDistanceToTop( float r, float mu )
{
    return max( 0.0f, -r * mu + sqrt( max( computeDiscriminant( r, mu, getTopRadius() ), 0.0f ) ) );
}

/** @brief 반직선이 행성에 닿으면 true 이고 @p outDistance 가 그 거리입니다. */
bool tryComputeDistanceToGround( float r, float mu, out float outDistance )
{
    const float discriminant = computeDiscriminant( r, mu, getPlanetRadius() );
    outDistance              = max( 0.0f, -r * mu - sqrt( max( discriminant, 0.0f ) ) );
    return mu < 0.0f && discriminant >= 0.0f;
}

/** @brief 반지름 r · 천정 코사인 μ 의 반직선 위 거리 t 인 점의 높이(km)입니다. r_t² − R² 를 바로 세어 뺄셈의 자리 수를 지킨다. */
float computeHeightAt( float r, float mu, float t )
{
    const float planetRadius      = getPlanetRadius();
    const float squaredOverPlanet = t * t + 2.0f * r * mu * t + ( r - planetRadius ) * ( r + planetRadius );
    const float radius            = sqrt( max( planetRadius * planetRadius + squaredOverPlanet, 0.0f ) );
    return squaredOverPlanet / ( radius + planetRadius );
}

/** @brief 0..1 값을 텍셀 가운데 사이로 옮긴다(첫 · 끝 텍셀 가운데가 0 · 1). */
float toSubUV( float value, float size )
{
    return 0.5f / size + value * ( 1.0f - 1.0f / size );
}

float fromSubUV( float uv, float size )
{
    return ( uv - 0.5f / size ) / ( 1.0f - 1.0f / size );
}

/** @brief 전달률 LUT 의 UV 입니다(Bruneton 매개화 — 가로 μ, 세로 r). */
float2 computeTransmittanceUV( float r, float mu )
{
    const float planetRadius       = getPlanetRadius();
    const float topRadius          = getTopRadius();
    const float topHorizonDistance = sqrt( ( topRadius - planetRadius ) * ( topRadius + planetRadius ) );
    const float horizonDistance    = sqrt( max( ( r - planetRadius ) * ( r + planetRadius ), 0.0f ) );
    const float distance           = computeDistanceToTop( r, mu );
    const float minimum            = topRadius - r;
    const float maximum            = horizonDistance + topHorizonDistance;
    const float distanceRatio      = maximum > minimum ? ( distance - minimum ) / ( maximum - minimum ) : 0.0f;
    return float2( toSubUV( saturate( distanceRatio ), kTransmittanceLUTSize.x ), toSubUV( saturate( horizonDistance / topHorizonDistance ), kTransmittanceLUTSize.y ) );
}

/** @brief 반지름 r 의 점에서 천정과 cosZenith 의 각을 이룬 방향으로 대기 끝까지의 전달률(LUT)입니다. 그 방향이 행성에 닿으면 0 입니다. */
float3 sampleTransmittance( float r, float cosZenith )
{
    float        groundDistance;
    const bool   bBlocked = tryComputeDistanceToGround( r, cosZenith, groundDistance );
    const float3 value    = Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( SkyTransmittance ), computeTransmittanceUV( r, cosZenith ) ).rgb;
    return bBlocked ? float3( 0.0f, 0.0f, 0.0f ) : value;
}

/** @brief 높이 · 해 천정 코사인의 다중 산란 Ψ(LUT)입니다. LUT 패스끼리는 원본(SourceColor) 역할로 건다. */
float3 sampleMultiScattering( float heightKm, float cosSunZenith )
{
    const float2 uv = float2( toSubUV( saturate( cosSunZenith * 0.5f + 0.5f ), kMultiScatteringLUTSize ), toSubUV( saturate( heightKm / g_SkyAtmosphereGeometry.y ), kMultiScatteringLUTSize ) );
    return Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( SourceColor ), uv ).rgb;
}

float getObserverRadius()
{
    return g_SkyAtmosphereGeometry.x + g_SkyAtmosphereGeometry.z;
}

/** @brief 해 쪽 단위 방향 — 키 라이트가 나아가는 방향의 반대다. 키 라이트가 없으면 바로 위다(해 색이 0 이라 빛은 없다). */
float3 computeToSun()
{
    const float3 lightTravel  = g_KeyLightDirIntensity.xyz;
    const float  travelLength = length( lightTravel );
    return travelLength > 1.0e-6f ? -lightTravel / travelLength : float3( 0.0f, 1.0f, 0.0f );
}

/**
 * @brief 눈에서 @p direction 으로 거리 @p maxDistanceKm(대기 끝 · 땅이 먼저면 거기까지)까지 걸은 (산란 rgb — 해 복사휘도 1 당, 전달률 rgb)입니다. 하늘 보기 · 공중 원근 텍셀 하나다.
 * @details C++ SkyAtmosphere::evaluateScattering 과 같은 적분이다. @p bAddGround 면 시선이 땅에 닿을 때 땅 반사를 더한다(하늘 보기만 — 공중 원근은 장면이 땅이다).
 */
float3 integrateView( float3 direction, float3 toSun, float maxDistanceKm, uint stepCount, bool bAddGround, out float3 outTransmittance )
{
    const float r            = getObserverRadius();
    const float mu           = direction.y;
    const float planetRadius = getPlanetRadius();
    float       groundDistance;
    const bool  bHitsGround = tryComputeDistanceToGround( r, mu, groundDistance );
    const float topDistance = computeDistanceToTop( r, mu );
    const float length      = min( bHitsGround ? min( groundDistance, topDistance ) : topDistance, maxDistanceKm );
    const float stepLength  = length / (float)stepCount;

    const float cosine        = dot( direction, toSun );
    const float phaseRayleigh = 3.0f / ( 16.0f * kPi ) * ( 1.0f + cosine * cosine );
    const float squaredG      = g_SkyAtmosphereMie.z * g_SkyAtmosphereMie.z;
    const float phaseMie      = 3.0f / ( 8.0f * kPi ) * ( ( 1.0f - squaredG ) * ( 1.0f + cosine * cosine ) ) /
                           ( ( 2.0f + squaredG ) * pow( max( 1.0f + squaredG - 2.0f * g_SkyAtmosphereMie.z * cosine, 1.0e-4f ), 1.5f ) );

    const float3 origin     = float3( 0.0f, r, 0.0f );
    float3       throughput = float3( 1.0f, 1.0f, 1.0f );
    float3       radiance   = float3( 0.0f, 0.0f, 0.0f );
    SW_LOOP for ( uint step = 0u; step < stepCount; ++step )
    {
        const float            t            = ( (float)step + 0.5f ) * stepLength;
        const float            height       = computeHeightAt( r, mu, t );
        const float            sampleRadius = planetRadius + height;
        const float            cosSun       = dot( origin + direction * t, toSun ) / sampleRadius;
        const AtmosphereMedium medium       = sampleMedium( height );
        const float3           scattering   = medium._rayleigh + medium._mie;
        const float3           single       = ( medium._rayleigh * phaseRayleigh + medium._mie * phaseMie ) * sampleTransmittance( sampleRadius, cosSun );
        const float3           source       = single + scattering * sampleMultiScattering( height, cosSun );
        const float3           stepTransmit = exp( -medium._extinction * stepLength );
        radiance += throughput * integrateStep( source, medium._extinction, stepTransmit, stepLength );
        throughput *= stepTransmit;
    }

    // 땅 — 해 빛을 받은 알베도가 시선 전달률만큼 줄어 눈에 온다(램버트, 1/π). 땅의 반사율은 g_SkyGround.rgb 다.
    const float3 groundPosition = origin + direction * length;
    const float  normalDotLight = dot( groundPosition, toSun ) / max( sqrt( dot( groundPosition, groundPosition ) ), 1.0e-4f );
    const bool   bGround        = bAddGround && bHitsGround && groundDistance <= maxDistanceKm;
    const float3 groundLight    = throughput * sampleTransmittance( planetRadius, normalDotLight ) * g_SkyGround.rgb * ( max( normalDotLight, 0.0f ) / kPi );
    outTransmittance            = throughput;
    return radiance + ( bGround ? groundLight : float3( 0.0f, 0.0f, 0.0f ) );
}

/** @brief 하늘 보기 LUT 의 세로 매개화 — 지평선의 천정각(π − β)과 지평선 아래 각 β 입니다. β 는 눈 높이에서 행성에 닿는 지평선이 수평 아래로 내려간 각이다. */
void computeHorizonAngles( out float outZenithHorizonAngle, out float outBeta )
{
    const float r               = getObserverRadius();
    const float planetRadius    = getPlanetRadius();
    const float horizonDistance = sqrt( max( ( r - planetRadius ) * ( r + planetRadius ), 0.0f ) );
    outBeta                     = acos( clamp( horizonDistance / r, -1.0f, 1.0f ) );
    outZenithHorizonAngle       = kPi - outBeta;
}

/** @brief 월드 방향 · 해 방향을 하늘 보기 LUT 의 UV 로 옮긴다(스카이 패스가 읽는다). */
float2 computeSkyViewUV( float3 direction, float3 toSun )
{
    float zenithHorizonAngle;
    float beta;
    computeHorizonAngles( zenithHorizonAngle, beta );
    const float  viewZenith = acos( clamp( direction.y, -1.0f, 1.0f ) );
    const float  above      = 0.5f * ( 1.0f - sqrt( saturate( 1.0f - viewZenith / zenithHorizonAngle ) ) );
    const float  below      = 0.5f + 0.5f * sqrt( saturate( ( viewZenith - zenithHorizonAngle ) / max( beta, 1.0e-4f ) ) );
    const float2 viewFlat   = direction.xz;
    const float2 sunFlat    = toSun.xz;
    const float  flatLength = sqrt( dot( viewFlat, viewFlat ) * dot( sunFlat, sunFlat ) );
    const float  cosAzimuth = flatLength > 1.0e-8f ? clamp( dot( viewFlat, sunFlat ) / flatLength, -1.0f, 1.0f ) : 1.0f;
    return float2( sqrt( saturate( 0.5f - 0.5f * cosAzimuth ) ), viewZenith < zenithHorizonAngle ? above : below );
}

// ------------------------------------------------------------------------------
// 대기 LUT 패스(풀스크린 픽셀 — 고정 크기 첨부 전체가 뷰포트다)
// ------------------------------------------------------------------------------
float2 computeTargetUV( PSInput input )
{
    return input._clipXy * float2( 0.5f, -0.5f ) + 0.5f;
}

#if defined( SW_PASS_SKY_TRANSMITTANCE_LUT )
float4 PSMain( PSInput input ) : SV_TARGET
{
    // 텍셀 UV → (r, μ): computeTransmittanceUV 의 역. C++ SkyGradientInternal::computeTransmittanceParams 와 같다.
    const float2 uv                 = computeTargetUV( input );
    const float  planetRadius       = getPlanetRadius();
    const float  topRadius          = getTopRadius();
    const float  distanceRatio      = saturate( fromSubUV( uv.x, kTransmittanceLUTSize.x ) );
    const float  radiusRatio        = saturate( fromSubUV( uv.y, kTransmittanceLUTSize.y ) );
    const float  topHorizonDistance = sqrt( ( topRadius - planetRadius ) * ( topRadius + planetRadius ) );
    const float  horizonDistance    = topHorizonDistance * radiusRatio;
    const float  r                  = sqrt( horizonDistance * horizonDistance + planetRadius * planetRadius );
    const float  minimum            = topRadius - r;
    const float  maximum            = horizonDistance + topHorizonDistance;
    const float  distance           = minimum + distanceRatio * ( maximum - minimum );
    const float  mu                 = distance <= 0.0f ? 1.0f : clamp( ( ( topRadius - r ) * ( topRadius + r ) - distance * distance ) / ( 2.0f * r * distance ), -1.0f, 1.0f );

    const float stepLength = computeDistanceToTop( r, mu ) / (float)kTransmittanceSteps;
    float3      depth      = float3( 0.0f, 0.0f, 0.0f );
    SW_LOOP for ( uint step = 0u; step < kTransmittanceSteps; ++step )
    {
        depth += sampleMedium( computeHeightAt( r, mu, ( (float)step + 0.5f ) * stepLength ) )._extinction * stepLength;
    }
    return float4( exp( -depth ), 1.0f );
}
#elif defined( SW_PASS_SKY_MULTI_SCATTERING_LUT )
float4 PSMain( PSInput input ) : SV_TARGET
{
    // 텍셀 → (해 천정 코사인, 높이). C++ SkyGradientInternal::integrateMultiScattering 과 같다 — 해 전달률은 전달률 LUT(역할 SkyTransmittance)를 읽는다.
    const float2 uv           = computeTargetUV( input );
    const float  cosSunZenith = saturate( fromSubUV( uv.x, kMultiScatteringLUTSize ) ) * 2.0f - 1.0f;
    const float  height       = saturate( fromSubUV( uv.y, kMultiScatteringLUTSize ) ) * g_SkyAtmosphereGeometry.y;
    const float  planetRadius = getPlanetRadius();
    const float  r            = planetRadius + height;
    const float3 toSun        = float3( sqrt( max( 1.0f - cosSunZenith * cosSunZenith, 0.0f ) ), cosSunZenith, 0.0f );
    float3       secondOrder  = float3( 0.0f, 0.0f, 0.0f );
    float3       transfer     = float3( 0.0f, 0.0f, 0.0f );
    SW_LOOP for ( uint row = 0u; row < kMultiScatteringSqrtSamples; ++row )
    {
        SW_LOOP for ( uint column = 0u; column < kMultiScatteringSqrtSamples; ++column )
        {
            const float  cosTheta  = 1.0f - 2.0f * ( (float)row + 0.5f ) / (float)kMultiScatteringSqrtSamples;
            const float  sinTheta  = sqrt( max( 1.0f - cosTheta * cosTheta, 0.0f ) );
            const float  phi       = 2.0f * kPi * ( (float)column + 0.5f ) / (float)kMultiScatteringSqrtSamples;
            const float3 direction = float3( sinTheta * cos( phi ), cosTheta, sinTheta * sin( phi ) );
            float        groundDistance;
            const bool   bHitsGround = tryComputeDistanceToGround( r, cosTheta, groundDistance );
            const float  length      = bHitsGround ? groundDistance : computeDistanceToTop( r, cosTheta );
            const float  stepLength  = length / (float)kMultiScatteringSteps;
            float3       throughput  = float3( 1.0f, 1.0f, 1.0f );
            SW_LOOP for ( uint step = 0u; step < kMultiScatteringSteps; ++step )
            {
                const float            t            = ( (float)step + 0.5f ) * stepLength;
                const float            sampleHeight = computeHeightAt( r, cosTheta, t );
                const float3           position     = float3( 0.0f, r, 0.0f ) + direction * t;
                const AtmosphereMedium medium       = sampleMedium( sampleHeight );
                const float3           scattering   = medium._rayleigh + medium._mie;
                const float3           sunTransmit  = sampleTransmittance( planetRadius + sampleHeight, dot( position, toSun ) / ( planetRadius + sampleHeight ) );
                const float3           stepTransmit = exp( -medium._extinction * stepLength );
                const float3           integrated   = throughput * integrateStep( scattering, medium._extinction, stepTransmit, stepLength );
                secondOrder += integrated * sunTransmit * ( 0.25f * kInvPi );
                transfer += integrated;
                throughput *= stepTransmit;
            }
            const float3 groundPosition = float3( 0.0f, r, 0.0f ) + direction * groundDistance;
            const float  normalDotLight = dot( groundPosition, toSun ) / max( sqrt( dot( groundPosition, groundPosition ) ), 1.0e-4f );
            const float3 groundLight    = throughput * sampleTransmittance( planetRadius, normalDotLight ) * g_SkyGround.rgb * ( max( normalDotLight, 0.0f ) / kPi );
            secondOrder += bHitsGround ? groundLight : float3( 0.0f, 0.0f, 0.0f );
        }
    }
    const float inverseCount = 1.0f / (float)( kMultiScatteringSqrtSamples * kMultiScatteringSqrtSamples );
    return float4( secondOrder * inverseCount / max( 1.0f - transfer * inverseCount, 1.0e-4f ), 1.0f );
}
#elif defined( SW_PASS_SKY_VIEW_LUT )
float4 PSMain( PSInput input ) : SV_TARGET
{
    // 텍셀 → 해 방위 기준 시선. 해는 +x 쪽 방위에 둔다(LUT 는 해 방위에 대해 좌우가 같아 경도 0..π 만 쓴다).
    const float2 uv = computeTargetUV( input );
    float        zenithHorizonAngle;
    float        beta;
    computeHorizonAngles( zenithHorizonAngle, beta );
    const float  aboveCoord = 1.0f - 2.0f * uv.y;
    const float  belowCoord = 2.0f * uv.y - 1.0f;
    const float  viewZenith = uv.y < 0.5f ? zenithHorizonAngle * ( 1.0f - aboveCoord * aboveCoord ) : zenithHorizonAngle + beta * belowCoord * belowCoord;
    const float  cosAzimuth = 1.0f - 2.0f * uv.x * uv.x;
    const float  sinAzimuth = sqrt( saturate( 1.0f - cosAzimuth * cosAzimuth ) );
    const float3 direction  = float3( sin( viewZenith ) * cosAzimuth, cos( viewZenith ), sin( viewZenith ) * sinAzimuth );
    const float  sunY       = computeToSun().y;
    const float3 toSun      = float3( sqrt( saturate( 1.0f - sunY * sunY ) ), sunY, 0.0f );
    float3       transmittance;
    return float4( integrateView( direction, toSun, 1.0e9f, kSkyViewSteps, true, transmittance ), 1.0f );
}
#elif defined( SW_PASS_SKY_AERIAL_PERSPECTIVE )
float4 PSMain( PSInput input ) : SV_TARGET
{
    // 텍셀 → (화면 칸, 깊이 조각). 조각은 가로로 이어 붙였다(칸 한 변 = 첨부 세로). 시선은 화면 칸 가운데의 것이다(volumetric_clouds.hlsl 과 같은 행벡터 규약).
    const uint2  texel     = uint2( input._position.xy );
    const uint   slice     = texel.x / kSkyAerialCellCount;
    const float2 cellUv    = ( float2( texel.x % kSkyAerialCellCount, texel.y ) + 0.5f ) / (float)kSkyAerialCellCount;
    const float2 clipXy    = float2( cellUv.x * 2.0f - 1.0f, 1.0f - cellUv.y * 2.0f );
    const float4 nearPoint = mul( float4( clipXy, 0.0f, 1.0f ), g_InvViewProj );
    const float4 farPoint  = mul( float4( clipXy, 1.0f, 1.0f ), g_InvViewProj );
    const float3 direction = normalize( farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w );
    float3       transmittance;
    const float3 inscatter = integrateView( direction, computeToSun(), ( (float)slice + 1.0f ) * kSkyAerialSliceKm, 2u * ( slice + 1u ), false, transmittance );
    return float4( inscatter, dot( transmittance, float3( 1.0f, 1.0f, 1.0f ) / 3.0f ) );
}
#else
// ------------------------------------------------------------------------------
// 스카이 패스
// ------------------------------------------------------------------------------
float3 evaluateSky( float3 direction )
{
    const float  elevation     = clamp( direction.y, -1.0f, 1.0f );
    const float  horizonWeight = pow( max( 1.0f - abs( elevation ), 0.0f ), g_SkyZenith.w );
    const float3 poleColor     = ( elevation >= 0.0f ) ? g_SkyZenith.rgb : g_SkyGround.rgb;
    return lerp( poleColor, g_SkyHorizon.rgb, horizonWeight ) * g_SkyGround.w;
}

/** @brief 등장방형 HDR 텍스처의 텍셀 하나입니다. 가로는 감싸고 세로는 자른다. */
float3 loadHdriTexel( int2 texel, int2 size )
{
    // 텍셀은 -size 보다 크다(이웃 텍셀까지만 벗어난다) — 부호 없는 나머지가 싸다.
    const int2 wrapped = int2( uint( texel.x + size.x ) % uint( size.x ), clamp( texel.y, 0, size.y - 1 ) );
    return Bindless::loadEngineTexel( SW_ENGINE_ROLE( SourceColor ), wrapped ).rgb;
}

/** @brief 방향의 HDRI 복사휘도입니다. 행 0 이 +Y, u 0.5 가 +Z 다. 텍스처가 아직 없으면 검정입니다. */
float3 evaluateHdri( float3 direction )
{
    if ( g_SourceColorIndex == kInvalidIndex )
        return float3( 0.0f, 0.0f, 0.0f );
    const float  cosine  = cos( g_SkyHorizon.w );
    const float  sine    = sin( g_SkyHorizon.w );
    const float3 rotated = float3( direction.x * cosine - direction.z * sine, direction.y, direction.x * sine + direction.z * cosine );
    const float2 uv      = float2( atan2( rotated.x, rotated.z ) / ( 2.0f * kPi ) + 0.5f, acos( clamp( rotated.y, -1.0f, 1.0f ) ) / kPi );
    const int2   size    = int2( Bindless::getEngineTextureSize( SW_ENGINE_ROLE( SourceColor ) ) );
    const float2 texelUv = uv * float2( size ) - 0.5f;
    const int2   base    = int2( floor( texelUv ) );
    const float2 blend   = texelUv - floor( texelUv );
    const float3 top     = lerp( loadHdriTexel( base, size ), loadHdriTexel( base + int2( 1, 0 ), size ), blend.x );
    const float3 bottom  = lerp( loadHdriTexel( base + int2( 0, 1 ), size ), loadHdriTexel( base + int2( 1, 1 ), size ), blend.x );
    return lerp( top, bottom, blend.y ) * g_SkyGround.w;
}

/** @brief 해 원반의 복사휘도 배율입니다(해 복사휘도에 곱하기 전, 눈에서 해까지의 전달률 포함). 원반이 없거나 해가 행성에 가려지면 0 입니다. */
float3 computeSunDisc( float3 direction, float3 toSun )
{
    const float discAngle = g_SkyAtmosphereGeometry.w;
    const float cosAngle  = dot( direction, toSun );
    const float cosOuter  = cos( discAngle );
    const float cosInner  = cos( discAngle * 0.8f );
    const float edge      = discAngle > 0.0f ? smoothstep( cosOuter, cosInner, cosAngle ) : 0.0f;
    return sampleTransmittance( getObserverRadius(), toSun.y ) * ( edge * kSunDiscRadianceScale );
}

// ------------------------------------------------------------------------------
// 구름 — 평면 값 노이즈. 정수 해시라 백엔드마다 같은 무늬다.
// ------------------------------------------------------------------------------
float hashCloud( int2 cell )
{
    uint value = (uint)cell.x * 1597334673u ^ (uint)cell.y * 3812015801u;
    value      = ( value ^ ( value >> 16u ) ) * 0x7feb352du;
    value      = ( value ^ ( value >> 15u ) ) * 0x846ca68bu;
    value      = value ^ ( value >> 16u );
    return (float)( value >> 8u ) / 16777216.0f;
}

float valueNoise( float2 position )
{
    const float2 base     = floor( position );
    const float2 fraction = position - base;
    const float2 smoothed = fraction * fraction * ( 3.0f - 2.0f * fraction );
    const int2   cell     = int2( base );
    const float  bottom   = lerp( hashCloud( cell ), hashCloud( cell + int2( 1, 0 ) ), smoothed.x );
    const float  top      = lerp( hashCloud( cell + int2( 0, 1 ) ), hashCloud( cell + int2( 1, 1 ) ), smoothed.x );
    return lerp( bottom, top, smoothed.y );
}

float computeCloudNoise( float2 position )
{
    float  sum           = 0.0f;
    float  amplitude     = 0.5f;
    float2 noisePosition = position;
    SW_UNROLL for ( uint octave = 0u; octave < kCloudOctaveCount; ++octave )
    {
        sum += valueNoise( noisePosition ) * amplitude;
        noisePosition = noisePosition * 2.03f + float2( 17.3f, 9.1f );
        amplitude *= 0.5f;
    }
    return sum / 0.9375f; // 0.5 + 0.25 + 0.125 + 0.0625
}

float computeCloudDensity( float2 planePosition )
{
    const float threshold = 1.0f - g_SkyCloudShape.x;
    const float softness  = max( g_SkyCloudWind.w, 1.0e-3f );
    return smoothstep( threshold - softness, threshold + softness, computeCloudNoise( planePosition ) );
}

/**
 * @brief 구름 층의 색(rgb)과 불투명도(a)입니다. @p sunRadiance 는 해 복사휘도(전달률 곱함), @p skyBehind 는 이 방향의 하늘빛(앰비언트 근사)입니다.
 */
float4 evaluateClouds( float3 direction, float3 toSun, float3 sunRadiance, float3 skyBehind )
{
    const float  altitude         = g_SkyCloudShape.y;
    const float  planeDistance    = altitude / max( direction.y, 1.0e-3f );
    const float2 wind             = g_SkyCloudWind.xy * ( g_SkyCloudWind.z * g_SwMaterialTime );
    const float2 planePosition    = ( direction.xz * planeDistance + wind ) * g_SkyCloudShape.z;
    const float  density          = computeCloudDensity( planePosition );
    const float  densityTowardSun = computeCloudDensity( planePosition + toSun.xz * ( kCloudSunStepKm * g_SkyCloudShape.z ) );
    const float  horizonFade      = saturate( ( direction.y - kCloudHorizonFadeStart ) / kCloudHorizonFadeRange );
    const float  alpha            = density * g_SkyCloudShape.w * horizonFade;
    const float  lit              = lerp( 0.45f, 1.0f, saturate( 1.0f - densityTowardSun ) );
    const float3 sunLight         = sunRadiance * ( saturate( toSun.y ) * lit / kPi );
    const float3 color            = g_SkyCloudColor.rgb * ( sunLight + skyBehind * 0.5f );
    return float4( color, alpha );
}

float4 PSMain( PSInput input ) : SV_TARGET
{
    // 이 픽셀을 지나는 시선 — 가까운 면과 먼 면의 월드 점을 잇는다(행벡터 규약, lighting.hlsli Transform::computeWorldPositionFromDepth 와 같은 순서). 직교 카메라도 같다.
    const float4 nearPoint = mul( float4( input._clipXy, 0.0f, 1.0f ), g_InvViewProj );
    const float4 farPoint  = mul( float4( input._clipXy, 1.0f, 1.0f ), g_InvViewProj );
    const float3 direction = normalize( farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w );

    const bool   bHdri       = g_SkyAtmosphereRayleigh.w > 1.5f;
    const bool   bAtmosphere = g_SkyAtmosphereRayleigh.w > 0.5f && bHdri == false;
    const float3 toSun       = computeToSun();
    // 해 복사휘도: 대기 모드는 키 라이트 색 × 해 배율 × 세기(C++ SkyGradient::evaluateRadiance 와 같다). 그러데이션 모드는 키 라이트의 색 × 세기다(구름만 쓴다).
    const float3 atmosphereSun = g_KeyLightColor.rgb * ( g_SkyAtmosphereMie.w * g_SkyGround.w );
    const float3 gradientSun   = g_KeyLightColor.rgb * g_KeyLightDirIntensity.w;

    float3 sky = float3( 0.0f, 0.0f, 0.0f );
    float3 sun = gradientSun;
    SW_BRANCH if ( bAtmosphere )
    {
        sun                  = atmosphereSun;
        const float3 scatter = Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( SkyView ), computeSkyViewUV( direction, toSun ) ).rgb;
        sky                  = ( scatter + computeSunDisc( direction, toSun ) ) * atmosphereSun;
    }
    else if ( bHdri )
    {
        sky = evaluateHdri( direction );
    }
    else
    {
        sky = evaluateSky( direction );
    }

    const bool bCloudLayer = g_SkyCloudColor.w > 0.5f && g_SkyCloudColor.w < 1.5f;
    SW_BRANCH if ( bCloudLayer )
    {
        // 구름이 받는 해 빛은 구름 층 높이에서 해까지의 전달률이다(대기 모드만 — 그러데이션은 1).
        float3 sunTransmit = float3( 1.0f, 1.0f, 1.0f );
        SW_BRANCH if ( bAtmosphere )
        {
            sunTransmit = sampleTransmittance( getObserverRadius() + g_SkyCloudShape.y, toSun.y );
        }
        const float4 cloud = evaluateClouds( direction, toSun, sun * sunTransmit, sky );
        sky                = lerp( sky, cloud.rgb, cloud.a );
    }
    const bool bCloudVolume = g_SkyCloudColor.w > 1.5f;
    SW_BRANCH if ( bCloudVolume )
    {
        // 산란은 불투명도를 이미 곱했다. 걷지 않은 텍셀의 작은 음수는 0 으로 자른다.
        const float4 cloud = PassTexture::sampleSkyClouds( input._clipXy * float2( 0.5f, -0.5f ) + 0.5f );
        sky                = sky * ( 1.0f - saturate( cloud.a ) ) + cloud.rgb;
    }
    return float4( sky, 1.0f );
}
#endif

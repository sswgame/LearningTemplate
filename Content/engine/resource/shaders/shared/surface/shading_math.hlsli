/**
 * shading_math.hlsli — 셰이딩 모델의 스칼라 식(프레넬 · GGX · 시엔 · 박막 · 감싼 확산 · 머리결 · 선 덮임 · 눈동자) 한 벌. 셰이더와 C++ 단위 테스트가 **같은 파일**을 읽는다.
 *
 * 셰이더는 lighting.hlsli · shading_model.hlsli · appearance_*.hlsli 가 include 하고, C++ 도 이 파일을 include 해 값을 잰다
 * (두 벌로 두면 테스트가 셰이더가 아닌 사본을 잰다). 그래서 이 파일은 두 언어가 함께 받는 모양만 쓴다:
 *   - 인자와 반환은 스칼라(`float` · `uint`)와 스칼라 칸만 든 구조체뿐(벡터 · `out` 이 없다 — 벡터 식은 부르는 쪽이 채널마다 부른다).
 *   - 내장 함수는 ShaderInterop.h 가 같은 이름으로 둔 것만 쓴다(빠뜨리면 C++ 컴파일이 멈춘다).
 *   - 공유 헤더 함수는 구조체 멤버다(NamingCpp.md HLSL). 두 언어 갈래(`SW_SHADER_SHARED_DEFINITION` · 네임스페이스)는 shader_shared.hlsli 가 고른다.
 * 단위: 엔진의 확산 항은 π 로 나누지 않는다(lighting.hlsli) — 분포 함수는 `…TimesPi`(D·π)로 낸다.
 * 비교(기억에 의존): 언리얼 BRDF.ush 의 D_GGX · Vis_SmithJointApprox · D_Charlie · Vis_Ashikhmin(우리는 Neubelt) · F_Schlick, 박막은 Belcour · Barla 2017 의
 * 에어리 식을 파장 셋(R 650 · G 532 · B 450 nm)에서 잰 값싼 판이다.
 */

#ifndef SW_ENGINE_SHADINGMATH_HLSLI
#define SW_ENGINE_SHADINGMATH_HLSLI

#include "shared/common/shader_shared.hlsli"
#include "shared/surface/shading_model_ids.hlsli" // G버퍼 셰이딩 모델 칸의 비트 수 · 배율(숫자 #define 만이라 두 언어가 읽는다)

SW_SHADER_SHARED_BEGIN

// 분모의 하한 — 0 으로 나누지 않는다.
static const float kShadingMathEpsilon = 1e-5f;

// 눈동자 모양(머티리얼 칸 `_pupilShape` 의 값). 값을 바꾸면 라이브러리 프리셋이 다른 모양이 된다.
static const float kPupilShapeRound           = 0.0f; ///< 둥근 눈동자(사람 · 개 · 새 · 물고기)
static const float kPupilShapeVerticalSlit    = 1.0f; ///< 세로 틈(고양이 · 뱀 · 도마뱀)
static const float kPupilShapeHorizontalBar   = 2.0f; ///< 가로 막대(염소 · 말 · 양)
static const float kPupilShapeCephalopod      = 3.0f; ///< W · U 자(갑오징어 · 문어)
static const float kPupilShapeCount           = 4.0f;
static const float kPupilShapeSlitMinWidth    = 0.08f; ///< 틈 · 막대 · W 자가 가장 좁을 때의 반폭(긴 축 반지름 비)
static const float kPupilShapeCephalopodCurve = 1.6f;  ///< W 자 곡선의 굽음(x² 계수)

// 머리카락 흡수 색 거듭제곱의 0 바닥 · 가짜 노멀을 세울 평평한 시선 길이의 하한(hair_shading.hlsli 와 테스트 TestHairShading 이 함께 쓴다).
static const float kHairAbsorptionFloor = 1e-5f;
static const float kHairFlatViewEpsilon = 1e-4f;

/** @brief 머리카락 R · TT · TRT 갈래의 스칼라 몫(빛 하나). 색은 부르는 쪽이 흡수 색^거듭제곱 × 배율로 채널마다 만든다. */
struct HairLobes
{
    float _reflection    SW_SHADER_SHARED_VALUE_INIT; ///< R — 겉면 반사(무색)
    float _transmitScale SW_SHADER_SHARED_VALUE_INIT; ///< TT 배율
    float _transmitPower SW_SHADER_SHARED_VALUE_INIT; ///< TT 흡수 색의 거듭제곱
    float _innerScale    SW_SHADER_SHARED_VALUE_INIT; ///< TRT 배율
    float _innerPower    SW_SHADER_SHARED_VALUE_INIT; ///< TRT 흡수 색의 거듭제곱
};

struct ShadingMath
{
    // --- 프레넬 · 반사 ---
    static float computeSchlickWeight( float cosine );                    ///< (1 - cos)^5
    static float computeFresnelSchlick( float f0, float cosine );         ///< 슐릭 근사
    static float computeDielectricF0( float ior );                        ///< 공기에서 굴절률 ior 유전체로의 수직 반사율 ((n-1)/(n+1))²
    static float computeRefractedTangent( float sinIncident, float ior ); ///< 굴절된 빛의 tan θt(공기 → ior). 각막 아래 홍채 시차의 기울기다
    static float computeDistributionGGXTimesPi( float normalDotHalf, float alpha );
    static float computeVisibilitySmithGGX( float normalDotLight, float normalDotView, float alpha );
    static float computeAlphaTangent( float alpha, float anisotropy );                 ///< 비등방 GGX 의 탄젠트 쪽 α(Kulla · 이미지웍스 매핑)
    static float computeAlphaBitangent( float alpha, float anisotropy );               ///< 비등방 GGX 의 바이탄젠트 쪽 α
    static float computeAnisotropicNormalStretch( float anisotropy, float roughness ); ///< 비등방 반사 프로브의 굽힌 노멀 무게(언리얼 ModifyGGXAnisotropicNormalRoughness)
    static float computeDistributionAnisotropicGGXTimesPi( float normalDotHalf, float tangentDotHalf, float bitangentDotHalf, float alphaTangent, float alphaBitangent );
    static float computeVisibilityAnisotropicGGX( float normalDotLight, float normalDotView, float tangentDotView, float bitangentDotView, float tangentDotLight,
                                                  float bitangentDotLight, float alphaTangent, float alphaBitangent );
    static float computeMultipleScatteringCompensation( float f0, float roughness );                                                               ///< 단일 산란 GGX 가 잃는 에너지를 되돌리는 배율 1 + F0 (1/E − 1)
    static float computeSphericalCapOverlap( float cosCap1, float cosCap2, float cosDistance );                                                    ///< 두 구면 캡이 겹친 입체각 / 2π(Oat · Sander 2007 근사)
    static float computeSpecularOcclusion( float normalDotView, float occlusion, float alpha );                                                    ///< 방향 없는 AO 를 시선 · 거칠기로 고친 반사 가림(Lagarde 2014)
    static float computeBentNormalSpecularOcclusion( float bentOcclusion, float alpha, float bentNormalDotReflection, float normalDotReflection ); ///< 굽은 노멀 가시 원뿔과 반사 원뿔의 겹침(Jimenez 2016 GTSO)
    static float computeSpecularAntiAliasingRoughness( float roughness, float normalVariation );                                                   ///< 화면 안 노멀 분산만큼 올린 지각 거칠기(Tokuyoshi · Kaplanyan 2019)
    // --- 천 · 털 ---
    static float computeDistributionCharlieTimesPi( float normalDotHalf, float sheenAlpha ); ///< Estevez · Kulla 2017 시엔 분포(정규화됨)
    static float computeVisibilityNeubelt( float normalDotLight, float normalDotView );      ///< Neubelt · Pettineo 2013 천 가시성
    // --- 확산 ---
    static float computeWrappedDiffuse( float normalDotLight, float wrap );      ///< 에너지 보존 감싼 확산(N·L 이 -wrap 까지 빛을 받는다, 적분은 램버트와 같다)
    static float computeDiffuseTransmission( float normalDotLight, float wrap ); ///< 얇은 면의 뒤에서 오는 빛(커튼 · 잎 · 귀)
    // --- 박막 간섭 ---
    static float computeThinFilmReflectance( float cosine, float thicknessNm, float filmIor, float baseIor, float wavelengthNm );
    // --- 무늬 ---
    static float computeLinePrefilter( float position, float halfWidth );                 ///< 주기 1 의 선 펄스열의 원시 함수(상자 거르기의 바탕)
    static float computeLineCoverage( float position, float halfWidth, float footprint ); ///< 픽셀 발자국 상자로 거른 선 덮임(밉에 따라 밀도로 수렴)
    // --- 눈 ---
    static float computePupilRadius( float minRadius, float maxRadius, float dilation );                                  ///< 확장 0..1 → 동공 반지름(홍채 반지름 비)
    static float computeDilationFromLuminance( float luminance, float darkLuminance, float brightLuminance );             ///< 장면 밝기 → 확장(어두우면 1)
    static float computePupilDistance( float shape, float x, float y, float minRadius, float maxRadius, float dilation ); ///< 홍채 좌표(홍채 반지름 1)에서 동공 경계까지의 부호 거리(안이 음수)
    // --- 프로브 GI 가시성(DDGI 모양 — lighting.hlsli LightData::sampleProbeVolume 이 이웃 프로브 여덟에 곱한다) ---
    static float computeProbeBackfaceWeight( float normalDotToProbe, float backfaceFloor );                                                                                  ///< 표면 뒤 프로브 줄이기 — 노멀 쪽이면 1, 반대면 floor(코사인 감쇠)
    static float computeProbeChebyshevWeight( float distance, float meanDistance, float meanSquaredDistance, float exponent );                                               ///< 거리 모먼트의 체비쇼프 상한^지수(모름이면 1)
    static float computeProbeVisibilityWeight( float normalDotToProbe, float distance, float meanDistance, float meanSquaredDistance, float backfaceFloor, float exponent ); ///< 둘의 곱(0 이 되지 않는다)
    static float computeProbeMomentDistance( float hitDistance, float cellSize, float maxDistance );                                                                         ///< 닿은 광선 하나가 모먼트에 적을 거리(0 이면 적지 않는다 — 프로브가 칸 안)
    // --- 면광원(LTC — lighting.hlsli RectLight 가 사각형의 변마다 부른다) ---
    static float computeLTCEdgeWeight( float cosine );                       ///< 단위 구 위 변 하나의 벡터 폼 팩터 무게 θ / sin θ / 2π(cos θ = 두 끝점의 내적)
    static float computeLTCClippedSphereFormFactor( float length, float z ); ///< 벡터 폼 팩터(길이 · 노멀 성분)를 지평선에서 자른 폼 팩터의 근사
    static float computeAreaLightWindow( float distance, float radius );     ///< 감쇠 반경의 창 함수(1 - (d / r)⁴)². 반경 안은 거의 1 이라 역제곱 모양을 지킨다
    // --- 점 근사 빛(lighting.hlsli LightData::computeIncidence · probe_update.hlsl · volumetric_fog.hlsl · C++ LightProbeBakeInput 이 부른다) ---
    static float computeRadiusFalloff( float distance, float radius );                     ///< 반경에서 0 이 되는 거리 감쇠 saturate(1 - d / r)²(역제곱이 아니다)
    static float computeSpotConeFalloff( float cosAngle, float cosOuter, float cosInner ); ///< 스폿 원뿔 감쇠 — 안쪽 각 안은 1, 바깥 각 밖은 0, 사이는 제곱으로 떨어진다
    // --- 그림자 PCSS(lighting.hlsli Shadow::sampleCascade · LightData::sampleLocalShadow · C++ ShadowFilter) ---
    static float linearizePerspectiveDepth( float ndcDepth, float nearPlane, float farPlane ); ///< 원근 NDC 깊이(D3D 0 ~ 1)를 시선 깊이(m)로
    static float computeDirectionalShadowKernelRadius( float receiverDepth, float blockerDepth, float penumbraScale, float cascadeScale, float minRadius,
                                                       float maxRadius ); ///< 방향광 커널 반지름(텍셀) — NDC 깊이 차 × 기준 볼륨 배율 × 캐스케이드 배율 / 2
    static float computeLocalShadowKernelRadius( float receiverDistance, float blockerDistance, float sourceRadius, float texelAngle, float minRadius,
                                                 float maxRadius ); ///< 점광 · 스폿 커널 반지름(텍셀) — 닮은 삼각형의 반그림자 ÷ 받는 면 텍셀
    // --- 그림자 모멘트(shadow_moment.hlsl 이 굽고 lighting.hlsli Shadow::sampleMomentMap 가 읽는다 · C++ ShadowFilter) ---
    static float computeShadowMomentDepth( float ndcDepth, float depthRange );                                 ///< 평행광 NDC 깊이를 볼륨 가운데 기준 미터로(제곱의 자릿수를 아낀다)
    static float computeExponentialShadowVisibility( float storedDepth, float receiverDepth, float exponent ); ///< 지수 그림자 — 로그 공간 평균 깊이에서 빛 받는 몫
    static float computeVarianceShadowVisibility( float mean, float meanSquared, float receiverDepth, float minVariance,
                                                  float bleedReduction ); ///< 분산 그림자 — 체비쇼프 상한에서 번짐을 뺀 빛 받는 몫
    // --- G버퍼 셰이딩 모델 칸(binding_output.hlsli SurfaceOutput · C++ GBufferLayout) ---
    static float encodeShadingModel( uint shadingModel, uint lightingChannels ); ///< 번호(아래 비트)와 받는 쪽 조명 채널(위 비트)을 8 비트 UNORM 칸 값으로
    static uint  decodeShadingModel( float encoded );                            ///< 칸 값의 번호(위 채널 비트는 버린다)
    static uint  decodeLightingChannels( float encoded );                        ///< 칸 값의 받는 쪽 조명 채널 비트
    // --- 머리카락(hair_shading.hlsli HairShading — 언리얼 HairBxDF 근사, Karis 2016) ---
    static float     computeHairLongitudinal( float width, float offset );                                                         ///< 세로 갈래(넓이 1 인 가우스)
    static float     computeHairCosPhi( float perpendicularDot, float lightPerpendicularSquared, float viewPerpendicularSquared ); ///< 가닥에 수직인 평면에서 빛 · 시선 사이 각의 cos
    static HairLobes computeHairLobes( float sinThetaL, float sinThetaV, float cosPhi, float lightDotView, float roughness, float shift, float specular, float f0,
                                       float minRoughness );                                                    ///< R · TT · TRT 의 스칼라 몫
    static float     computeHairScatterScale( float fakeNormalDotLight, float tangentDotLight, float scatter ); ///< 다중 산란 확산 배율(감싼 확산과 Kajiya 확산을 섞는다)
};

// 점 근사 빛의 반경 · 원뿔 폭 하한 — 0 으로 나누지 않는다(반경이 0 인 빛은 모든 자리에서 0 이 되어 빠진다).
static const float kLightFalloffEpsilon = 1e-4f;

// 프로브 가중의 하한 — 여덟 모두가 가려져도 합이 0 이 되지 않게 한다(DDGI 와 같다. 그때는 가려진 프로브끼리의 평균이다).
static const float kProbeWeightFloor = 1e-6f;

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeSchlickWeight( float cosine )
{
    const float oneMinusCosine = 1.0f - saturate( cosine );
    const float squared        = oneMinusCosine * oneMinusCosine;
    return squared * squared * oneMinusCosine; // pow 는 DXC 가 log · exp 로 낸다
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeFresnelSchlick( float f0, float cosine )
{
    return f0 + ( 1.0f - f0 ) * ShadingMath::computeSchlickWeight( cosine );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeDielectricF0( float ior )
{
    const float ratio = ( ior - 1.0f ) / max( ior + 1.0f, kShadingMathEpsilon );
    return ratio * ratio;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeRefractedTangent( float sinIncident, float ior )
{
    // 스넬: sin θt = sin θi / n. 공기에서 더 짙은 매질로 가므로 전반사는 없다(n ≥ 1 을 부르는 쪽이 지킨다).
    const float sinRefracted = saturate( sinIncident / max( ior, 1.0f ) );
    const float cosRefracted = sqrt( max( 1.0f - sinRefracted * sinRefracted, kShadingMathEpsilon ) );
    return sinRefracted / cosRefracted;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeDistributionGGXTimesPi( float normalDotHalf, float alpha )
{
    // D · π — 분포의 1/π 와 엔진 단위의 π 가 지워진다(lighting.hlsli SurfacePBR::evaluateSpecular 가 이 식을 부른다).
    const float alphaSquared = alpha * alpha;
    const float denominator  = normalDotHalf * normalDotHalf * ( alphaSquared - 1.0f ) + 1.0f;
    return alphaSquared / max( denominator * denominator, 1e-8f );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeVisibilitySmithGGX( float normalDotLight, float normalDotView, float alpha )
{
    // 언리얼 Vis_SmithJointApprox — 높이 상관 스미스의 근사.
    return 0.5f / max( normalDotLight * ( normalDotView * ( 1.0f - alpha ) + alpha ) + normalDotView * ( normalDotLight * ( 1.0f - alpha ) + alpha ), kShadingMathEpsilon );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeAlphaTangent( float alpha, float anisotropy )
{
    return max( alpha * ( 1.0f + anisotropy ), 1e-3f );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeAlphaBitangent( float alpha, float anisotropy )
{
    return max( alpha * ( 1.0f - anisotropy ), 1e-3f );
}

/** @brief 굽힌 노멀 무게 — |비등방| × saturate( 5 × 거칠기 ). 매끈하면 늘어날 하이라이트가 없어 0, 거칠기 0.2 부터 비등방 그대로다. */
SW_SHADER_SHARED_DEFINITION float ShadingMath::computeAnisotropicNormalStretch( float anisotropy, float roughness )
{
    return abs( anisotropy ) * saturate( 5.0f * roughness );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeDistributionAnisotropicGGXTimesPi( float normalDotHalf, float tangentDotHalf, float bitangentDotHalf, float alphaTangent,
                                                                                         float alphaBitangent )
{
    // Burley 2012 비등방 GGX. α 가 같으면 등방 GGX 와 같다(테스트가 잰다).
    const float x           = tangentDotHalf / alphaTangent;
    const float y           = bitangentDotHalf / alphaBitangent;
    const float denominator = x * x + y * y + normalDotHalf * normalDotHalf;
    return 1.0f / max( alphaTangent * alphaBitangent * denominator * denominator, 1e-8f );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeVisibilityAnisotropicGGX( float normalDotLight, float normalDotView, float tangentDotView, float bitangentDotView,
                                                                                float tangentDotLight, float bitangentDotLight, float alphaTangent, float alphaBitangent )
{
    // Heitz 2014 높이 상관 비등방 스미스.
    const float lambdaView  = normalDotLight * sqrt( alphaTangent * alphaTangent * tangentDotView * tangentDotView +
                                                     alphaBitangent * alphaBitangent * bitangentDotView * bitangentDotView + normalDotView * normalDotView );
    const float lambdaLight = normalDotView * sqrt( alphaTangent * alphaTangent * tangentDotLight * tangentDotLight +
                                                    alphaBitangent * alphaBitangent * bitangentDotLight * bitangentDotLight + normalDotLight * normalDotLight );
    return 0.5f / max( lambdaView + lambdaLight, kShadingMathEpsilon );
}

/**
 * @brief 다중 산란 에너지 보상. Kulla · Conty 2017 과 Fdez-Agüera 2019 의 값싼 판이고 꼴은 필라멘트 energyCompensation 과 같다.
 * @details E 는 F0 = 1 인 GGX 의 단일 산란 반사율이다. 환경 반사 근사(lighting.hlsli 의 EnvBRDFApprox, Karis 2014)의 A + B 를 풀면 N·V 가 지워지고
 *          1 − 0.55 × 거칠기만 남아서 그 값을 쓴다. 그러면 환경 반사는 F0 = 1 에서 정확히 1(흰 화로)이고, 빛 반사는 거칠기 0.5 이상에서
 *          시선 평균 반사율과 ±0.09 안이다(ShadingMathTest). LUT 를 읽지 않으므로 모바일 · 웹도 같은 식이다.
 */
SW_SHADER_SHARED_DEFINITION float ShadingMath::computeMultipleScatteringCompensation( float f0, float roughness )
{
    const float singleScatteringAlbedo = 1.0f - 0.55f * saturate( roughness );
    return 1.0f + f0 * ( 1.0f / singleScatteringAlbedo - 1.0f );
}

/**
 * @brief 반각이 acos( @p cosCap1 ) · acos( @p cosCap2 ) 이고 가운데 사이 각이 acos( @p cosDistance ) 인 두 구면 캡의 겹친 넓이를 2π 로 나눈 값입니다.
 * @details Oat · Sander 2007(Ambient Aperture Lighting)의 근사이고 Jimenez 외 2016 이 GTSO 에 쓴 꼴이다. 한 캡이 다른 캡 안이면 작은 캡의 넓이(1 − cos),
 *          떨어져 있으면 0, 그 사이는 smoothstep 으로 잇는다. 세 경우를 분기 없이 saturate 하나로 낸다(GL 분기 문제는 아래 체비쇼프 주석).
 */
SW_SHADER_SHARED_DEFINITION float ShadingMath::computeSphericalCapOverlap( float cosCap1, float cosCap2, float cosDistance )
{
    const float radius1  = acos( clamp( cosCap1, -1.0f, 1.0f ) );
    const float radius2  = acos( clamp( cosCap2, -1.0f, 1.0f ) );
    const float distance = acos( clamp( cosDistance, -1.0f, 1.0f ) );
    const float delta    = abs( radius1 - radius2 );
    const float overlap  = 1.0f - saturate( ( distance - delta ) / max( radius1 + radius2 - delta, 1e-4f ) );
    return overlap * overlap * ( 3.0f - 2.0f * overlap ) * ( 1.0f - max( cosCap1, cosCap2 ) );
}

/**
 * @brief 반사 가림. Lagarde · de Rousiers 2014(Moving Frostbite to PBR)의 saturate( (N·V + AO)^(2^(−16α − 1)) − 1 + AO ) 이고 α 는 GGX α(지각 거칠기²)다.
 * @details 방향을 모르는 AO(머티리얼 가림 텍스처 · SSAO)에 쓴다. AO 는 코사인 가중 반구의 가림이라 좁은 반사 엽에 그대로 곱하면 반사 프로브 빛이 덜 가려지거나
 *          더 가려진다. 거칠면 AO 그대로이고, 매끈한 면은 정면에서 덜 가리고 스치는 각에서 더 가린다. AO 가 1 이면 정확히 1 이다.
 */
SW_SHADER_SHARED_DEFINITION float ShadingMath::computeSpecularOcclusion( float normalDotView, float occlusion, float alpha )
{
    return saturate( pow( max( normalDotView + occlusion, 0.0f ), exp2( -16.0f * alpha - 1.0f ) ) - 1.0f + occlusion );
}

/**
 * @brief 굽은 노멀 반사 가림. Jimenez 외 2016(Practical Realtime Strategies for Accurate Indirect Occlusion)의 원뿔 겹침이고 α 는 GGX α(지각 거칠기²)다.
 * @details 가시 원뿔은 굽은 노멀을 축으로 cos θv = √(1 − AO)(코사인 가중 원뿔의 AO 를 되푼 값), 반사 원뿔은 반사 방향을 축으로 cos θs = 2^(−3.32 α²)이다
 *          (필라멘트 specularAO_Cones 와 같은 반각). 겹친 넓이를 가림 없는 반구(AO 1, 굽은 노멀 = 노멀)와의 겹침으로 나눈다. 지평선 아래로 나간 엽 몫은
 *          환경 BRDF 가 이미 품고 있어서다. 그래서 AO 1 · 굽은 노멀 = 노멀이면 정확히 1 이다.
 *          GTAO 처럼 가림이 원뿔 꼴인 데이터에만 쓴다. 머티리얼 가림 텍스처 같은 고른 어두움을 원뿔로 보면 AO 0.9 에서도 스치는 반사가 모두 사라진다
 *          (그래서 그쪽은 위의 Lagarde 식이고 둘을 곱한다 — 언리얼이 DFAO 원뿔 겹침과 머티리얼 AO 의 반사 가림을 곱하는 자리, 기억에 의존한 비교).
 */
SW_SHADER_SHARED_DEFINITION float ShadingMath::computeBentNormalSpecularOcclusion( float bentOcclusion, float alpha, float bentNormalDotReflection, float normalDotReflection )
{
    const float cosVisibility = sqrt( saturate( 1.0f - bentOcclusion ) );
    const float cosSpecular   = exp2( -3.321928f * alpha * alpha );
    const float visible       = ShadingMath::computeSphericalCapOverlap( cosVisibility, cosSpecular, bentNormalDotReflection );
    const float unoccluded    = ShadingMath::computeSphericalCapOverlap( 0.0f, cosSpecular, normalDotReflection );
    // 반사 원뿔이 통째로 지평선 아래면(비등방이 굽힌 반사 방향) 가릴 몫이 없다 — 값 선택이다(GL — 아래 체비쇼프 주석).
    return unoccluded > 0.0f ? saturate( visible / unoccluded ) : 1.0f;
}

/**
 * @brief 스페큘러 AA. Tokuyoshi · Kaplanyan 2019(Improved Geometric Specular Antialiasing)대로 노멀의 화면 미분 제곱합 @p normalVariation 에
 *        픽셀 필터 분산 σ² = 0.25 를 곱해 α² 에 더하고 κ = 0.18 에서 자른다(논문 값). 노멀 맵 · 가는 기하의 하이라이트 반짝임을 TAA 앞에서 줄인다.
 * @details 언리얼 NormalCurvatureToRoughness, 유니티 HDRP Geometric Specular AA, Godot specular_anti_aliasing 과 같은 자리다. 분산이 0 이면 거칠기 그대로다.
 */
SW_SHADER_SHARED_DEFINITION float ShadingMath::computeSpecularAntiAliasingRoughness( float roughness, float normalVariation )
{
    const float alpha          = saturate( roughness ) * saturate( roughness );
    const float kernel         = min( 2.0f * 0.25f * max( normalVariation, 0.0f ), 0.18f );
    const float filteredAlpha2 = saturate( alpha * alpha + kernel );
    return sqrt( sqrt( filteredAlpha2 ) );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeDistributionCharlieTimesPi( float normalDotHalf, float sheenAlpha )
{
    // D = (2 + 1/α) sin^(1/α)θ / 2π. × π 하면 (2 + 1/α) sin^(1/α)θ / 2. ∫ D cosθ dω = 1 이다(테스트가 잰다).
    const float inverseAlpha = 1.0f / max( sheenAlpha, 1e-3f );
    const float sinSquared   = max( 1.0f - normalDotHalf * normalDotHalf, 0.0f );
    return ( 2.0f + inverseAlpha ) * pow( sinSquared, inverseAlpha * 0.5f ) * 0.5f;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeVisibilityNeubelt( float normalDotLight, float normalDotView )
{
    return 1.0f / max( 4.0f * ( normalDotLight + normalDotView - normalDotLight * normalDotView ), kShadingMathEpsilon );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeWrappedDiffuse( float normalDotLight, float wrap )
{
    // (N·L + w) / (1 + w)². 구 전체 적분이 π 로 램버트와 같다 — 빛을 둘레로 옮길 뿐 더하지 않는다.
    const float onePlusWrap = 1.0f + max( wrap, 0.0f );
    return max( normalDotLight + wrap, 0.0f ) / ( onePlusWrap * onePlusWrap );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeDiffuseTransmission( float normalDotLight, float wrap )
{
    // 뒤에서 오는 빛 — 면의 반대쪽에서 같은 감싼 확산이다(얇은 면은 앞뒤가 같은 매질이다).
    return ShadingMath::computeWrappedDiffuse( -normalDotLight, wrap );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeThinFilmReflectance( float cosine, float thicknessNm, float filmIor, float baseIor, float wavelengthNm )
{
    // 공기(1) / 막(filmIor) / 바탕(baseIor, 유전체) 세 층의 에어리 반사율. s · p 편광을 따로 재 평균한다.
    const float cos1        = saturate( cosine );
    const float sin1Squared = 1.0f - cos1 * cos1;
    const float cos2        = sqrt( max( 1.0f - sin1Squared / ( filmIor * filmIor ), 0.0f ) );
    const float cos3        = sqrt( max( 1.0f - sin1Squared / ( baseIor * baseIor ), 0.0f ) );
    const float r12s        = ( cos1 - filmIor * cos2 ) / max( cos1 + filmIor * cos2, kShadingMathEpsilon );
    const float r12p        = ( filmIor * cos1 - cos2 ) / max( filmIor * cos1 + cos2, kShadingMathEpsilon );
    const float r23s        = ( filmIor * cos2 - baseIor * cos3 ) / max( filmIor * cos2 + baseIor * cos3, kShadingMathEpsilon );
    const float r23p        = ( baseIor * cos2 - filmIor * cos3 ) / max( baseIor * cos2 + filmIor * cos3, kShadingMathEpsilon );
    // 막 안을 한 번 오가는 위상차 δ = 4π n₂ d cos θ₂ / λ.
    const float cosPhase = cos( 4.0f * kPi * filmIor * thicknessNm * cos2 / max( wavelengthNm, 1.0f ) );
    const float reflectS = ( r12s * r12s + r23s * r23s + 2.0f * r12s * r23s * cosPhase ) / max( 1.0f + r12s * r12s * r23s * r23s + 2.0f * r12s * r23s * cosPhase, kShadingMathEpsilon );
    const float reflectP = ( r12p * r12p + r23p * r23p + 2.0f * r12p * r23p * cosPhase ) / max( 1.0f + r12p * r12p * r23p * r23p + 2.0f * r12p * r23p * cosPhase, kShadingMathEpsilon );
    return saturate( 0.5f * ( reflectS + reflectP ) );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeLinePrefilter( float position, float halfWidth )
{
    // 정수마다 가운데를 둔 폭 2w 펄스열의 원시 함수 F(x) = k·2w + clamp(t, -w, w) + w (k = floor(x + ½), t = frac(x + ½) - ½). 이어져 있다.
    const float shifted = position + 0.5f;
    const float cell    = floor( shifted );
    const float local   = shifted - cell - 0.5f;
    return cell * 2.0f * halfWidth + clamp( local, -halfWidth, halfWidth ) + halfWidth;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeLineCoverage( float position, float halfWidth, float footprint )
{
    // 상자 거르기 = (F(x + f/2) - F(x - f/2)) / f. 발자국이 칸만큼 커지면 정확히 선 밀도 2w 가 된다 — 멀리서 그물이 깜박이거나 사라지지 않는다
    // (밉맵이 하는 일을 해석적으로 한다). 발자국이 아주 작으면 계단 함수에 가깝다.
    const float halfFootprint = max( footprint, 1e-4f ) * 0.5f;
    const float covered       = ShadingMath::computeLinePrefilter( position + halfFootprint, halfWidth ) - ShadingMath::computeLinePrefilter( position - halfFootprint, halfWidth );
    return saturate( covered / ( 2.0f * halfFootprint ) );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computePupilRadius( float minRadius, float maxRadius, float dilation )
{
    return lerp( minRadius, maxRadius, saturate( dilation ) );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeDilationFromLuminance( float luminance, float darkLuminance, float brightLuminance )
{
    // 동공은 밝기의 로그에 반응한다(Moon · Spencer 1944 의 모양). 어두운 끝에서 1(활짝), 밝은 끝에서 0(좁게).
    const float logDark   = log2( max( darkLuminance, 1e-6f ) );
    const float logBright = log2( max( brightLuminance, darkLuminance * 1.001f + 1e-6f ) );
    const float t         = ( log2( max( luminance, 1e-6f ) ) - logDark ) / ( logBright - logDark );
    return 1.0f - saturate( t );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computePupilDistance( float shape, float x, float y, float minRadius, float maxRadius, float dilation )
{
    // 모양마다 확장이 여는 축이 다르다 — 틈 · 막대 · W 자는 짧은 축(두께)만 열리고 긴 축은 maxRadius 를 따른다(고양이 눈은 밝으면 세로 실이 된다).
    const float openness       = saturate( dilation );
    const float longRadius     = max( maxRadius, kShadingMathEpsilon );
    const float slitWidth      = kPupilShapeSlitMinWidth * longRadius;
    float       signedDistance = sqrt( x * x + y * y ) - ShadingMath::computePupilRadius( minRadius, maxRadius, openness );
    if ( abs( shape - kPupilShapeVerticalSlit ) < 0.5f )
    {
        // 세로 타원: 반높이는 긴 축, 반폭은 좁은 틈에서 원까지.
        const float halfHeight = longRadius;
        const float halfWidth  = lerp( slitWidth, halfHeight, openness * openness );
        const float scaled     = sqrt( ( x / halfWidth ) * ( x / halfWidth ) + ( y / halfHeight ) * ( y / halfHeight ) );
        signedDistance         = ( scaled - 1.0f ) * halfWidth;
    }
    else if ( abs( shape - kPupilShapeHorizontalBar ) < 0.5f )
    {
        // 가로 둥근 사각형: 반폭은 긴 축, 반높이가 열린다.
        const float halfWidth  = longRadius;
        const float halfHeight = lerp( slitWidth, longRadius * 0.6f, openness * openness );
        const float corner     = halfHeight * 0.8f;
        const float edgeX      = abs( x ) - ( halfWidth - corner );
        const float edgeY      = abs( y ) - ( halfHeight - corner );
        const float outsideX   = max( edgeX, 0.0f );
        const float outsideY   = max( edgeY, 0.0f );
        signedDistance         = sqrt( outsideX * outsideX + outsideY * outsideY ) + min( max( edgeX, edgeY ), 0.0f ) - corner;
    }
    else if ( abs( shape - kPupilShapeCephalopod ) < 0.5f )
    {
        // W 자 띠: 곡선 y = k(|x| - w/2)² - k(w/2)²/2 (가운데가 솟고 양쪽이 처진다)에서의 거리(기울기로 나눈 근사) - 두께. 가로 끝은 반폭에서 자른다.
        const float halfWidth  = longRadius;
        const float thickness  = lerp( slitWidth, 0.35f * longRadius, openness );
        const float fromValley = abs( x ) - 0.5f * halfWidth;
        const float curveY     = kPupilShapeCephalopodCurve * ( fromValley * fromValley - 0.125f * halfWidth * halfWidth );
        const float slope      = 2.0f * kPupilShapeCephalopodCurve * fromValley;
        const float band       = abs( y - curveY ) / sqrt( 1.0f + slope * slope ) - thickness;
        signedDistance         = max( band, abs( x ) - halfWidth );
    }
    return signedDistance;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeProbeBackfaceWeight( float normalDotToProbe, float backfaceFloor )
{
    // DDGI 의 감싼 코사인((cos + 1) / 2)² 을 [floor, 1] 로 펼친다 — 표면 뒤 프로브가 빛을 아주 잃지는 않는다(프로브가 모두 뒤에 있는 얇은 면).
    const float wrapped = ( clamp( normalDotToProbe, -1.0f, 1.0f ) + 1.0f ) * 0.5f;
    return lerp( saturate( backfaceFloor ), 1.0f, wrapped * wrapped );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeProbeChebyshevWeight( float distance, float meanDistance, float meanSquaredDistance, float exponent )
{
    // 단측 체비쇼프 상한 P(d ≥ t) ≤ σ² / (σ² + (t − μ)²) — 프로브가 그 방향에서 본 표면보다 멀면(벽 너머) 0 에 가깝다.
    const float variance   = abs( meanSquaredDistance - meanDistance * meanDistance );
    const float excess     = max( distance - meanDistance, 0.0f );
    const float visibility = variance / max( variance + excess * excess, kShadingMathEpsilon );
    const float occluded   = pow( max( visibility, 0.0f ), exponent );
    // 고르기는 early-return · `||` 분기가 아니라 값 선택 둘이다 — GL 드라이버가 early-return(OpSwitch) · `a || b` 분기 모양을 잘못 컴파일한다
    // (binding.hlsli MorphPool::computeElement · lighting.hlsli 그림자 칸 분기. 이 식이 그 모양일 때 realtime_gi_extras 가 GL 에서만 발광을 잃었다).
    // 표면보다 가까우면 보이고, 거리²의 평균이 0 이면 그 방향으로 아직 광선이 닿지 않았다(베이크 볼륨 · 갓 생긴 기록 · 칸 안 프로브) — 모르므로 가리지 않는다.
    const float inFront = distance <= meanDistance ? 1.0f : occluded;
    return meanSquaredDistance > 0.0f ? inFront : 1.0f;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeProbeVisibilityWeight( float normalDotToProbe, float distance, float meanDistance, float meanSquaredDistance, float backfaceFloor,
                                                                             float exponent )
{
    const float backface  = ShadingMath::computeProbeBackfaceWeight( normalDotToProbe, backfaceFloor );
    const float chebyshev = ShadingMath::computeProbeChebyshevWeight( distance, meanDistance, meanSquaredDistance, exponent );
    return max( backface * chebyshev, kProbeWeightFloor );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeProbeMomentDistance( float hitDistance, float cellSize, float maxDistance )
{
    // 거리 0 은 광선이 처음부터 켜진 칸 안(또는 그 면 위)에서 떠났다는 뜻이다 — 프로브가 바닥 · 발광 물체 같은 복셀에 박혀 있다. 그 방향은 모르는 것으로 둔다
    // (적으면 박힌 프로브가 모든 표면에서 가려져, 박힌 칸의 빛 — 발광 큐브 안 프로브가 나르던 발광 — 이 사라진다).
    // 복셀 광선은 칸의 들어가는 면에서 멈추고 실제 표면은 그 칸 안 어딘가다 — 한 칸 너머까지를 표면으로 친다. 그러지 않으면 칸 크기만큼 들뜬 바닥이
    // 바로 위 바닥 점을 "벽 너머" 로 가린다(칸 0.5 m, 바이어스 0.1 m). 한 칸보다 두꺼운 벽 뒤는 그대로 가려진다. 고르기는 값 선택이다(GL — 위 체비쇼프 주석).
    return hitDistance > 0.0f ? min( hitDistance + cellSize, maxDistance ) : 0.0f;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeLTCEdgeWeight( float cosine )
{
    // 변 하나의 적분은 cross( v1, v2 ) · θ / sin θ / 2π 다(Arvo 1995 · Heitz 외 2016 식 11). cross 의 길이가 sin θ 라 곱은 θ ≤ π 로 묶인다.
    // θ → 0 에서 acos 의 정밀도가 무너지므로 테일러 1 + θ² / 6 (θ² ≈ 2(1 - cos θ))으로 잇는다. 고르기는 값 선택이다(GL — 위 체비쇼프 주석).
    const float clamped = clamp( cosine, -1.0f, 1.0f );
    const float sine    = sqrt( max( 1.0f - clamped * clamped, 0.0f ) );
    const float exact   = acos( clamped ) / max( sine, 1e-6f );
    const float series  = 1.0f + ( 1.0f - clamped ) / 3.0f;
    const float ratio   = ( clamped > 0.0f && sine < 1e-3f ) ? series : exact;
    return ratio / ( 2.0f * kPi );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeLTCClippedSphereFormFactor( float length, float z )
{
    // 벡터 폼 팩터가 같은 구 광원을 지평선에서 자른 폼 팩터(Hill · Heitz 2016 SIGGRAPH 코스 "Real-Time Area Lighting: a Journey from Research to Production").
    // 다각형을 지평선에서 자르는 것보다 싸고, 지평선 위 다각형에서는 몇 % 안쪽으로 맞는다(python 맞추기 검증 — make_ltc_table.py 머리 주석).
    return max( ( length * length + z ) / ( length + 1.0f ), 0.0f );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeAreaLightWindow( float distance, float radius )
{
    // 언리얼 역제곱 감쇠의 창(Karis 2013) — 면광원의 거리 감쇠는 입체각이 이미 하므로 이 함수는 반경에서 끊기만 한다.
    const float ratio   = distance / max( radius, kShadingMathEpsilon );
    const float squared = ratio * ratio;
    const float window  = saturate( 1.0f - squared * squared );
    return window * window;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeRadiusFalloff( float distance, float radius )
{
    // (1 - d / r)² 창이다. 역제곱(언리얼 InverseSquaredFalloff 는 1 / d² 에 반경 창을 곱한다)이 아니라 반경 안이 완만하고 반경에서 끊긴다 — 타일 컬링이 그 반경을 쓴다.
    const float normalized = saturate( 1.0f - distance / max( radius, kLightFalloffEpsilon ) );
    return normalized * normalized;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeSpotConeFalloff( float cosAngle, float cosOuter, float cosInner )
{
    // 안쪽과 바깥쪽이 같으면 폭 하한으로 나눠 경계가 칼같이 끊긴다.
    const float cone = saturate( ( cosAngle - cosOuter ) / max( cosInner - cosOuter, kLightFalloffEpsilon ) );
    return cone * cone;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::linearizePerspectiveDepth( float ndcDepth, float nearPlane, float farPlane )
{
    // D3D 원근: ndc = f / (f − n) · (1 − n / z) — 거꾸로 풀면 z = n f / (f − ndc (f − n)).
    return nearPlane * farPlane / max( farPlane - ndcDepth * ( farPlane - nearPlane ), 1e-6f );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeDirectionalShadowKernelRadius( float receiverDepth, float blockerDepth, float penumbraScale, float cascadeScale, float minRadius,
                                                                                     float maxRadius )
{
    // 평행광의 반그림자 폭은 가리개와 받는 점의 깊이 차에 비례한다. 캐스케이드는 텍셀이 배율만큼 작아 배율을 곱한다. 반지름은 폭의 절반이다.
    return clamp( 0.5f * max( receiverDepth - blockerDepth, 0.0f ) * penumbraScale * cascadeScale, minRadius, maxRadius );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeLocalShadowKernelRadius( float receiverDistance, float blockerDistance, float sourceRadius, float texelAngle, float minRadius,
                                                                               float maxRadius )
{
    // 닮은 삼각형: 반그림자 반폭 = 원천 반지름 · (받는 깊이 − 가리개 깊이) / 가리개 깊이, 받는 면의 텍셀 하나는 texelAngle · 받는 깊이다.
    const float blocker = max( blockerDistance, 1e-4f );
    return clamp( sourceRadius * max( receiverDistance - blocker, 0.0f ) / blocker / max( texelAngle * receiverDistance, 1e-6f ), minRadius, maxRadius );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeShadowMomentDepth( float ndcDepth, float depthRange )
{
    return ( ndcDepth - 0.5f ) * depthRange;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeExponentialShadowVisibility( float storedDepth, float receiverDepth, float exponent )
{
    // Annen 외 2008(Exponential Shadow Maps). 저장값이 이미 로그라 지수를 곱한 큰 수를 텍스처에 담지 않는다.
    return exp( min( exponent * ( storedDepth - receiverDepth ), 0.0f ) );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeVarianceShadowVisibility( float mean, float meanSquared, float receiverDepth, float minVariance, float bleedReduction )
{
    // Donnelly · Lauritzen 2006(Variance Shadow Maps), 번짐 줄이기는 Lauritzen 2007(GPU Gems 3, 8 장)의 선형 구간 자르기다.
    const float variance = max( meanSquared - mean * mean, minVariance );
    const float distance = receiverDepth - mean;
    const float bound    = variance / ( variance + distance * distance );
    return distance <= 0.0f ? 1.0f : saturate( ( bound - bleedReduction ) / ( 1.0f - bleedReduction ) );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::encodeShadingModel( uint shadingModel, uint lightingChannels )
{
    // 채널 수 밖의 비트는 버린다 — 인스턴스 · 빛의 채널도 같은 수라 버린 비트가 판정을 바꾸지 않는다.
    const uint channelBits = lightingChannels & ( ( 1u << SW_LIGHTING_CHANNEL_COUNT ) - 1u );
    return (float)( shadingModel | ( channelBits << SW_SHADING_MODEL_ID_BITS ) ) / SW_SHADING_MODEL_ID_SCALE;
}

SW_SHADER_SHARED_DEFINITION uint ShadingMath::decodeShadingModel( float encoded )
{
    return (uint)( saturate( encoded ) * SW_SHADING_MODEL_ID_SCALE + 0.5f ) & ( ( 1u << SW_SHADING_MODEL_ID_BITS ) - 1u );
}

SW_SHADER_SHARED_DEFINITION uint ShadingMath::decodeLightingChannels( float encoded )
{
    return (uint)( saturate( encoded ) * SW_SHADING_MODEL_ID_SCALE + 0.5f ) >> SW_SHADING_MODEL_ID_BITS;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeHairLongitudinal( float width, float offset )
{
    // 정규화 1 / sqrt( 2π ) — 넓이가 1 이다.
    return exp( -0.5f * offset * offset / ( width * width ) ) / ( 2.50662827f * width );
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeHairCosPhi( float perpendicularDot, float lightPerpendicularSquared, float viewPerpendicularSquared )
{
    return perpendicularDot / sqrt( lightPerpendicularSquared * viewPerpendicularSquared + 1e-4f );
}

SW_SHADER_SHARED_DEFINITION HairLobes ShadingMath::computeHairLobes( float sinThetaL, float sinThetaV, float cosPhi, float lightDotView, float roughness, float shift, float specular,
                                                                     float f0, float minRoughness )
{
    const float cosThetaD        = cos( 0.5f * abs( asin( sinThetaL ) - asin( sinThetaV ) ) );
    const float cosHalfPhi       = sqrt( saturate( 0.5f + 0.5f * cosPhi ) );
    const float clampedRoughness = max( roughness, minRoughness );
    const float width            = clampedRoughness * clampedRoughness;
    const float sumSin           = sinThetaL + sinThetaV;
    HairLobes   lobes;

    // R — 겉면 반사. 큐티클이 뿌리 쪽으로 −2α 옮긴다.
    const float reflectFresnel = ShadingMath::computeFresnelSchlick( f0, sqrt( saturate( 0.5f + 0.5f * lightDotView ) ) );
    lobes._reflection          = ShadingMath::computeHairLongitudinal( width, sumSin + 2.0f * shift ) * 0.25f * cosHalfPhi * reflectFresnel * specular;

    // TT — 두 번 통과(역광). 굴절률은 기울어진 입사의 유효값(Bravais).
    const float inverseIndex    = 1.0f / ( 1.19f / cosThetaD + 0.36f * cosThetaD );
    const float height          = cosHalfPhi * ( 1.0f + inverseIndex * ( 0.6f - 0.8f * cosPhi ) );
    const float transmitFresnel = ShadingMath::computeFresnelSchlick( f0, cosThetaD * sqrt( saturate( 1.0f - height * height ) ) );
    lobes._transmitPower        = 0.5f * sqrt( saturate( 1.0f - height * height * inverseIndex * inverseIndex ) ) / cosThetaD;
    lobes._transmitScale        = ShadingMath::computeHairLongitudinal( width * 0.5f, sumSin - shift ) * exp( -3.65f * cosPhi - 3.98f ) * ( 1.0f - transmitFresnel ) * ( 1.0f - transmitFresnel );

    // TRT — 안쪽에서 한 번 반사(색 있는 2 차 하이라이트).
    const float innerFresnel = ShadingMath::computeFresnelSchlick( f0, cosThetaD * 0.5f );
    lobes._innerPower        = 0.8f / cosThetaD;
    lobes._innerScale        = ShadingMath::computeHairLongitudinal( width * 2.0f, sumSin - 4.0f * shift ) * exp( 17.0f * cosPhi - 16.78f ) * ( 1.0f - innerFresnel ) *
                               ( 1.0f - innerFresnel ) * innerFresnel;
    return lobes;
}

SW_SHADER_SHARED_DEFINITION float ShadingMath::computeHairScatterScale( float fakeNormalDotLight, float tangentDotLight, float scatter )
{
    // 노멀은 눈 쪽으로 편 가짜 노멀이고(카드 앞뒤가 같은 밝기) 감싸기 1 이라 빛 반대쪽도 조금 밝다.
    const float wrapped = saturate( ( fakeNormalDotLight + 1.0f ) * 0.25f );
    const float kajiya  = 1.0f - abs( tangentDotLight );
    return kInvPi * lerp( wrapped, kajiya, 0.33f ) * scatter;
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_SHADINGMATH_HLSLI

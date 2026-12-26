// ShadingMathTest — 셰이딩 모델 스칼라 식(shading_math.hlsli, C++ 와 같은 파일)의 물리 성질과 경계 · 극한값을 잰다(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "shared/surface/shading_math.hlsli"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestShadingMath )

using namespace sw;
using shadermath::ShadingMath;

namespace
{
    struct ShadingMathTestUtil
    {
        static constexpr int32 kThetaSteps = 512;

        /** @brief 반구 위의 ∫ f(cosθ) dω 를 중점 규칙으로 잽니다(f 가 방위각에 무관할 때). */
        template <typename TFunction>
        [[nodiscard]] static float64 integrateHemisphere( TFunction pfnValue )
        {
            float64 sum = 0.0;
            for ( int32 step = 0; step < kThetaSteps; ++step )
            {
                const float64 theta = ( step + 0.5 ) / kThetaSteps * MathUtil::kHalfPi;
                sum += pfnValue( static_cast<float32>( MathUtil::cos( theta ) ) ) * MathUtil::sin( theta ) * ( MathUtil::kHalfPi / kThetaSteps );
            }
            return sum * 2.0 * MathUtil::kPi;
        }

        /** @brief 구 전체의 ∫ f(cosθ) dω 입니다. */
        template <typename TFunction>
        [[nodiscard]] static float64 integrateSphere( TFunction pfnValue )
        {
            float64 sum = 0.0;
            for ( int32 step = 0; step < kThetaSteps * 2; ++step )
            {
                const float64 theta = ( step + 0.5 ) / ( kThetaSteps * 2 ) * MathUtil::kPi;
                sum += pfnValue( static_cast<float32>( MathUtil::cos( theta ) ) ) * MathUtil::sin( theta ) * ( MathUtil::kPi / ( kThetaSteps * 2 ) );
            }
            return sum * 2.0 * MathUtil::kPi;
        }

        /** @brief 한 주기(주기 1)를 고르게 나눈 표본의 평균입니다. */
        [[nodiscard]] static float64 computeAverageCoverage( float32 halfWidth, float32 footprint )
        {
            constexpr int32 kSamples = 4096;
            float64         sum      = 0.0;
            for ( int32 sample = 0; sample < kSamples; ++sample )
            {
                sum += ShadingMath::computeLineCoverage( ( sample + 0.5f ) / kSamples, halfWidth, footprint );
            }
            return sum / kSamples;
        }

        /**
         * @brief F0 = 1 인 GGX(엔진의 D · Vis)의 시선 평균 반사율 E_avg = 2 ∫ E(μ) μ dμ 를 잽니다. E(μ) 는 빛 방향 반구 위 ∫ D · Vis · N·L dω 다.
         * @details 거칠기 0.5 이상에서 64 × 64 표본으로 수렴한다(256 × 128 과 0.001 안).
         */
        [[nodiscard]] static float64 integrateAverageSpecularAlbedo( float32 alpha )
        {
            constexpr int32 kViewSteps  = 16;
            constexpr int32 kLightSteps = 64;
            float64         average     = 0.0;
            for ( int32 viewStep = 0; viewStep < kViewSteps; ++viewStep )
            {
                const float64 normalDotView = ( viewStep + 0.5 ) / kViewSteps;
                const float64 viewX         = MathUtil::sqrt( 1.0 - normalDotView * normalDotView );
                float64       albedo        = 0.0;
                for ( int32 thetaStep = 0; thetaStep < kLightSteps; ++thetaStep )
                {
                    const float64 theta = ( thetaStep + 0.5 ) / kLightSteps * MathUtil::kHalfPi;
                    for ( int32 phiStep = 0; phiStep < kLightSteps; ++phiStep )
                    {
                        const float64 phi           = ( phiStep + 0.5 ) / kLightSteps * 2.0 * MathUtil::kPi;
                        const float64 lightX        = MathUtil::sin( theta ) * MathUtil::cos( phi );
                        const float64 lightY        = MathUtil::sin( theta ) * MathUtil::sin( phi );
                        const float64 lightZ        = MathUtil::cos( theta );
                        const float64 halfX         = viewX + lightX;
                        const float64 halfZ         = normalDotView + lightZ;
                        const float64 normalDotHalf = halfZ / MathUtil::sqrt( halfX * halfX + lightY * lightY + halfZ * halfZ );
                        const float64 distribution  = ShadingMath::computeDistributionGGXTimesPi( static_cast<float32>( normalDotHalf ), alpha ) / MathUtil::kPi;
                        const float64 visibility    = ShadingMath::computeVisibilitySmithGGX( static_cast<float32>( lightZ ), static_cast<float32>( normalDotView ), alpha );
                        albedo += distribution * visibility * lightZ * MathUtil::sin( theta ) * ( MathUtil::kHalfPi / kLightSteps ) * ( 2.0 * MathUtil::kPi / kLightSteps );
                    }
                }
                average += 2.0 * albedo * normalDotView / kViewSteps;
            }
            return average;
        }
    };
} // namespace

/** @brief [ShadingMathTest] GGX · 시엔(Charlie) 분포가 정규화되어 있다 — ∫ D cosθh dω = 1(엔진 단위 D·π 를 되돌려 잰다) */
SW_TEST_CASE( ShadingMathTest, DistributionsAreNormalized )
{
    for ( const float32 alpha : { 0.2f, 0.5f, 0.9f } )
    {
        const float64 ggx = ShadingMathTestUtil::integrateHemisphere( [alpha]( float32 cosine )
        { return ShadingMath::computeDistributionGGXTimesPi( cosine, alpha ) / MathUtil::kPi * cosine; } );
        SW_EXPECT_NEAR( 1.0, ggx, 0.02 );
    }
    for ( const float32 sheenAlpha : { 0.1f, 0.4f, 1.0f } )
    {
        const float64 charlie = ShadingMathTestUtil::integrateHemisphere( [sheenAlpha]( float32 cosine )
        { return ShadingMath::computeDistributionCharlieTimesPi( cosine, sheenAlpha ) / MathUtil::kPi * cosine; } );
        SW_EXPECT_NEAR( 1.0, charlie, 0.02 );
    }
}

/** @brief [ShadingMathTest] α 가 같은 비등방 GGX 는 등방 GGX 와 같다(비단 · 헤어라인 금속의 시작값) */
SW_TEST_CASE( ShadingMathTest, AnisotropicGGXMatchesIsotropicAtZeroAnisotropy )
{
    const float32 alpha          = 0.3f;
    const float32 alphaTangent   = ShadingMath::computeAlphaTangent( alpha, 0.0f );
    const float32 alphaBitangent = ShadingMath::computeAlphaBitangent( alpha, 0.0f );
    SW_EXPECT_NEAR( alpha, alphaTangent, 1e-6 );
    // 반각 벡터 (sin θ cos φ, sin θ sin φ, cos θ) 에서 같은 값
    const float32 normalDotHalf = 0.9f;
    const float32 sinHalf       = MathUtil::sqrt( 1.0f - normalDotHalf * normalDotHalf );
    const float32 anisotropic   = ShadingMath::computeDistributionAnisotropicGGXTimesPi( normalDotHalf, sinHalf * 0.6f, sinHalf * 0.8f, alphaTangent, alphaBitangent );
    SW_EXPECT_NEAR( ShadingMath::computeDistributionGGXTimesPi( normalDotHalf, alpha ), anisotropic, 1e-3 );
    // 비등방이 켜지면 탄젠트 쪽으로 늘어난다 — 탄젠트 방향 반각에서 값이 커진다
    const float32 stretched = ShadingMath::computeDistributionAnisotropicGGXTimesPi( normalDotHalf, sinHalf, 0.0f, ShadingMath::computeAlphaTangent( alpha, 0.8f ),
                                                                                     ShadingMath::computeAlphaBitangent( alpha, 0.8f ) );
    SW_EXPECT_TRUE( stretched > anisotropic );
}

/** @brief [ShadingMathTest] 비등방 반사 프로브의 굽힌 노멀 무게 — 비등방 0 · 거울면은 굽히지 않고, 거칠기 0.2 부터 |비등방| 그대로다(부호는 축만 고른다) */
SW_TEST_CASE( ShadingMathTest, AnisotropicNormalStretchFollowsUnreal )
{
    SW_EXPECT_NEAR( 0.0, ShadingMath::computeAnisotropicNormalStretch( 0.0f, 0.5f ), 1e-6 );
    SW_EXPECT_NEAR( 0.0, ShadingMath::computeAnisotropicNormalStretch( 0.8f, 0.0f ), 1e-6 );
    SW_EXPECT_NEAR( 0.8, ShadingMath::computeAnisotropicNormalStretch( 0.8f, 0.5f ), 1e-6 );
    SW_EXPECT_NEAR( 0.8, ShadingMath::computeAnisotropicNormalStretch( -0.8f, 0.5f ), 1e-6 );
    SW_EXPECT_NEAR( 0.4, ShadingMath::computeAnisotropicNormalStretch( 0.8f, 0.1f ), 1e-6 );
}

/** @brief [ShadingMathTest] 다중 산란 배율 — 유전체 F0 0 은 1, 거칠수록 커지고, 1 / 배율(F0 = 1)이 수치 적분한 GGX 시선 평균 반사율과 0.1 안이다 */
SW_TEST_CASE( ShadingMathTest, MultipleScatteringCompensationRestoresGGXEnergy )
{
    SW_EXPECT_NEAR( 1.0, ShadingMath::computeMultipleScatteringCompensation( 0.0f, 1.0f ), 1e-6 );
    SW_EXPECT_NEAR( 1.0, ShadingMath::computeMultipleScatteringCompensation( 1.0f, 0.0f ), 1e-6 );
    SW_EXPECT_TRUE( ShadingMath::computeMultipleScatteringCompensation( 1.0f, 1.0f ) > ShadingMath::computeMultipleScatteringCompensation( 1.0f, 0.5f ) );
    SW_EXPECT_TRUE( ShadingMath::computeMultipleScatteringCompensation( 1.0f, 0.5f ) > ShadingMath::computeMultipleScatteringCompensation( 0.04f, 0.5f ) );
    for ( const float32 roughness : { 0.5f, 0.7f, 1.0f } )
    {
        const float64 averageAlbedo = ShadingMathTestUtil::integrateAverageSpecularAlbedo( roughness * roughness );
        const float64 fitted        = 1.0 / ShadingMath::computeMultipleScatteringCompensation( 1.0f, roughness );
        SW_EXPECT_NEAR( averageAlbedo, fitted, 0.1 );
    }
}

/** @brief [ShadingMathTest] 스페큘러 오클루전 — AO 1 은 가리지 않고 AO 0 은 다 가리며, 거친 면은 AO 그대로이고 매끈한 면을 정면에서 보면 AO 보다 덜 가린다 */
SW_TEST_CASE( ShadingMathTest, SpecularOcclusionFollowsLagarde )
{
    for ( const float32 normalDotView : { 0.05f, 0.5f, 1.0f } )
    {
        for ( const float32 alpha : { 0.002f, 0.25f, 1.0f } )
        {
            SW_EXPECT_NEAR( 1.0, ShadingMath::computeSpecularOcclusion( normalDotView, 1.0f, alpha ), 1e-6 );
            SW_EXPECT_NEAR( 0.0, ShadingMath::computeSpecularOcclusion( normalDotView, 0.0f, alpha ), 1e-6 );
        }
    }
    SW_EXPECT_NEAR( 0.5, ShadingMath::computeSpecularOcclusion( 0.7f, 0.5f, 1.0f ), 1e-4 );
    SW_EXPECT_TRUE( ShadingMath::computeSpecularOcclusion( 1.0f, 0.5f, 0.002f ) > 0.5f );
    SW_EXPECT_TRUE( ShadingMath::computeSpecularOcclusion( 0.05f, 0.5f, 0.002f ) < ShadingMath::computeSpecularOcclusion( 1.0f, 0.5f, 0.002f ) );
}

namespace
{
    struct SphericalCapTestUtil
    {
        /** @brief z 축 캡(반각 @p radius1)과 xz 평면에서 @p distance 만큼 기운 캡(반각 @p radius2)이 겹친 넓이 / 2π 를 구 격자 적분으로 잽니다. */
        [[nodiscard]] static float64 integrateOverlap( float64 radius1, float64 radius2, float64 distance )
        {
            constexpr int32 kSteps = 400;
            const float64   axisX  = MathUtil::sin( distance );
            const float64   axisZ  = MathUtil::cos( distance );
            float64         sum    = 0.0;
            for ( int32 thetaStep = 0; thetaStep < kSteps; ++thetaStep )
            {
                const float64 theta = ( thetaStep + 0.5 ) / kSteps * MathUtil::kPi;
                if ( MathUtil::cos( theta ) < MathUtil::cos( radius1 ) )
                    continue;
                for ( int32 phiStep = 0; phiStep < kSteps; ++phiStep )
                {
                    const float64 phi = ( phiStep + 0.5 ) / kSteps * 2.0 * MathUtil::kPi;
                    if ( MathUtil::sin( theta ) * MathUtil::cos( phi ) * axisX + MathUtil::cos( theta ) * axisZ >= MathUtil::cos( radius2 ) )
                        sum += MathUtil::sin( theta );
                }
            }
            return sum * ( MathUtil::kPi / kSteps ) * ( 2.0 * MathUtil::kPi / kSteps ) / ( 2.0 * MathUtil::kPi );
        }
    };
} // namespace

/** @brief [ShadingMathTest] 구면 캡 겹침(Oat · Sander 2007 근사) — 포함이면 작은 캡, 떨어지면 0, 그 사이는 격자 적분과 0.03 안이다 */
SW_TEST_CASE( ShadingMathTest, SphericalCapOverlapMatchesIntegral )
{
    SW_EXPECT_NEAR( 1.0 - MathUtil::cos( 0.3 ), ShadingMath::computeSphericalCapOverlap( MathUtil::cos( 1.2f ), MathUtil::cos( 0.3f ), MathUtil::cos( 0.5f ) ), 1e-5 );
    SW_EXPECT_NEAR( 0.0, ShadingMath::computeSphericalCapOverlap( MathUtil::cos( 0.4f ), MathUtil::cos( 0.3f ), MathUtil::cos( 1.0f ) ), 1e-6 );
    const float32 arrCase[][3] = {
        {      1.0f, 0.5f, 0.8f},
        {1.5707963f, 0.6f, 1.2f},
        {      0.8f, 0.8f, 0.8f},
        {      1.2f, 0.3f, 1.1f}
    };
    for ( const auto& testCase : arrCase )
    {
        const float64 integral = SphericalCapTestUtil::integrateOverlap( testCase[0], testCase[1], testCase[2] );
        SW_EXPECT_NEAR( integral, ShadingMath::computeSphericalCapOverlap( MathUtil::cos( testCase[0] ), MathUtil::cos( testCase[1] ), MathUtil::cos( testCase[2] ) ), 0.03 );
    }
}

/**
 * @brief [ShadingMathTest] 굽은 노멀 반사 가림(Jimenez 2016) — 가림 없음 · 굽은 노멀 = 노멀이면 정확히 1, AO 0 이면 0,
 *        굽은 노멀이 반사 방향에서 멀어질수록 더 가리고, 거친 엽은 매끈한 엽보다 덜 갈린다
 */
SW_TEST_CASE( ShadingMathTest, BentNormalSpecularOcclusionFollowsConeOverlap )
{
    for ( const float32 normalDotReflection : { 0.05f, 0.5f, 1.0f } )
    {
        for ( const float32 alpha : { 0.002f, 0.25f, 1.0f } )
        {
            SW_EXPECT_NEAR( 1.0, ShadingMath::computeBentNormalSpecularOcclusion( 1.0f, alpha, normalDotReflection, normalDotReflection ), 1e-6 );
            SW_EXPECT_NEAR( 0.0, ShadingMath::computeBentNormalSpecularOcclusion( 0.0f, alpha, normalDotReflection, normalDotReflection ), 1e-6 );
        }
    }
    // AO 0.6 이면 가시 원뿔 반각 ≈ 50.8°. 반사가 그 축 위면 매끈한 엽은 다 보이고, 축에서 70° 벗어나면 다 가려진다.
    SW_EXPECT_NEAR( 1.0, ShadingMath::computeBentNormalSpecularOcclusion( 0.6f, 0.05f, 1.0f, 1.0f ), 1e-5 );
    SW_EXPECT_NEAR( 0.0, ShadingMath::computeBentNormalSpecularOcclusion( 0.6f, 0.05f, MathUtil::cos( 1.22f ), 1.0f ), 1e-5 );
    const float32 onAxis  = ShadingMath::computeBentNormalSpecularOcclusion( 0.6f, 0.5f, 1.0f, 1.0f );
    const float32 offAxis = ShadingMath::computeBentNormalSpecularOcclusion( 0.6f, 0.5f, MathUtil::cos( 0.8f ), 1.0f );
    SW_EXPECT_TRUE( offAxis < onAxis );
    SW_EXPECT_TRUE( offAxis > 0.0f );
    // 원뿔이 통째로 지평선 아래인 반사(비등방이 굽힌 방향)는 가릴 몫이 없다.
    SW_EXPECT_NEAR( 1.0, ShadingMath::computeBentNormalSpecularOcclusion( 0.5f, 0.05f, -0.9f, -0.9f ), 1e-6 );
}

/** @brief [ShadingMathTest] 스페큘러 AA — 노멀 분산 0 은 거칠기 그대로, 분산이 크면 α² 에 κ = 0.18 까지만 더하고, 거칠기를 내리지 않는다 */
SW_TEST_CASE( ShadingMathTest, SpecularAntiAliasingWidensRoughness )
{
    for ( const float32 roughness : { 0.1f, 0.5f, 1.0f } )
    {
        SW_EXPECT_NEAR( roughness, ShadingMath::computeSpecularAntiAliasingRoughness( roughness, 0.0f ), 1e-5 );
        SW_EXPECT_TRUE( ShadingMath::computeSpecularAntiAliasingRoughness( roughness, 0.05f ) >= roughness );
    }
    const float32 capped = ShadingMath::computeSpecularAntiAliasingRoughness( 0.0f, 100.0f );
    SW_EXPECT_NEAR( 0.18, static_cast<float64>( capped ) * capped * capped * capped, 1e-5 );
    SW_EXPECT_TRUE( ShadingMath::computeSpecularAntiAliasingRoughness( 0.1f, 0.05f ) > ShadingMath::computeSpecularAntiAliasingRoughness( 0.1f, 0.01f ) );
}

/** @brief [ShadingMathTest] 감싼 확산은 빛을 늘리거나 줄이지 않는다 — 구 전체 적분이 램버트(π)와 같다 */
SW_TEST_CASE( ShadingMathTest, WrappedDiffuseConservesEnergy )
{
    for ( const float32 wrap : { 0.0f, 0.3f, 0.8f } )
    {
        const float64 integral = ShadingMathTestUtil::integrateSphere( [wrap]( float32 cosine )
        { return ShadingMath::computeWrappedDiffuse( cosine, wrap ); } );
        SW_EXPECT_NEAR( MathUtil::kPi, integral, 0.01 );
    }
    SW_EXPECT_NEAR( 0.5, ShadingMath::computeWrappedDiffuse( 0.5f, 0.0f ), 1e-6 );
    SW_EXPECT_NEAR( 0.0, ShadingMath::computeWrappedDiffuse( -0.2f, 0.0f ), 1e-6 );
    SW_EXPECT_TRUE( ShadingMath::computeWrappedDiffuse( -0.2f, 0.5f ) > 0.0f ); // 감쌈: 그늘 쪽으로 빛이 번진다
    // 투과는 뒤에서 오는 빛만 받는다
    SW_EXPECT_NEAR( 0.0, ShadingMath::computeDiffuseTransmission( 1.0f, 0.0f ), 1e-6 );
    SW_EXPECT_NEAR( 1.0, ShadingMath::computeDiffuseTransmission( -1.0f, 0.0f ), 1e-6 );
}

/** @brief [ShadingMathTest] 슐릭 프레넬과 굴절률 F0 — 수직은 F0, 스치면 1, 유리(1.5)는 0.04 */
SW_TEST_CASE( ShadingMathTest, FresnelEndpoints )
{
    SW_EXPECT_NEAR( 0.04, ShadingMath::computeDielectricF0( 1.5f ), 1e-4 );
    SW_EXPECT_NEAR( 0.04, ShadingMath::computeFresnelSchlick( 0.04f, 1.0f ), 1e-6 );
    SW_EXPECT_NEAR( 1.0, ShadingMath::computeFresnelSchlick( 0.04f, 0.0f ), 1e-6 );
    SW_EXPECT_NEAR( 0.0, ShadingMath::computeDielectricF0( 1.0f ), 1e-6 );
}

/** @brief [ShadingMathTest] 박막 두께 0 은 막 없는 바탕의 프레넬이고, 반사율은 0..1 이며 두께에 따라 색이 바뀐다 */
SW_TEST_CASE( ShadingMathTest, ThinFilmReducesToBaseFresnelAndIridesces )
{
    const float32 baseIor = 1.68f; // 진주층(아라고나이트)
    SW_EXPECT_NEAR( ShadingMath::computeDielectricF0( baseIor ), ShadingMath::computeThinFilmReflectance( 1.0f, 0.0f, 1.33f, baseIor, 550.0f ), 1e-4 );
    for ( int32 thicknessIndex = 0; static_cast<float32>( thicknessIndex ) * 50.0f <= 1000.0f; ++thicknessIndex )
    {
        const float32 thickness = static_cast<float32>( thicknessIndex ) * 50.0f;
        for ( const float32 cosine : { 1.0f, 0.5f, 0.1f } )
        {
            const float32 reflectance = ShadingMath::computeThinFilmReflectance( cosine, thickness, 1.33f, baseIor, 532.0f );
            SW_EXPECT_TRUE( 0.0f <= reflectance && reflectance <= 1.0f );
        }
    }
    const float32 red  = ShadingMath::computeThinFilmReflectance( 1.0f, 250.0f, 1.33f, baseIor, 650.0f );
    const float32 blue = ShadingMath::computeThinFilmReflectance( 1.0f, 250.0f, 1.33f, baseIor, 450.0f );
    SW_EXPECT_TRUE( MathUtil::abs( red - blue ) > 0.005f );
}

/** @brief [ShadingMathTest] 상자로 거른 선 덮임 — 발자국이 칸 이상이면 덮임 비율 2w, 작으면 계단, 그 사이는 이어진다 */
SW_TEST_CASE( ShadingMathTest, LineCoverageIsStableAcrossFootprints )
{
    const float32 halfWidth = 0.05f;
    SW_EXPECT_NEAR( 2.0f * halfWidth, ShadingMath::computeLineCoverage( 0.37f, halfWidth, 1.0f ), 1e-4 );
    SW_EXPECT_NEAR( 2.0f * halfWidth, ShadingMath::computeLineCoverage( 0.81f, halfWidth, 3.0f ), 1e-4 );
    SW_EXPECT_NEAR( 1.0, ShadingMath::computeLineCoverage( 0.0f, halfWidth, 0.001f ), 1e-4 );
    SW_EXPECT_NEAR( 0.0, ShadingMath::computeLineCoverage( 0.5f, halfWidth, 0.001f ), 1e-4 );
    for ( const float32 footprint : { 0.002f, 0.03f, 0.2f, 0.7f } )
    {
        SW_EXPECT_NEAR( 2.0f * halfWidth, ShadingMathTestUtil::computeAverageCoverage( halfWidth, footprint ), 2e-3 );
    }
}

/** @brief [ShadingMathTest] 시엔 가시성은 양수이고 유한하다(털의 머리결 엽은 Marschner — TestHairShading 이 본다) */
SW_TEST_CASE( ShadingMathTest, SheenVisibilityIsPositive )
{
    SW_EXPECT_TRUE( ShadingMath::computeVisibilityNeubelt( 0.0f, 0.0f ) > 0.0f );
}

/** @brief [ShadingMathTest] 홍채 시차 — 각막 굴절은 기울기를 줄이고 굴절률 1 이면 그대로다 */
SW_TEST_CASE( ShadingMathTest, IrisParallaxFollowsSnell )
{
    const float32 sinIncident = 0.5f;
    const float32 tanIncident = sinIncident / MathUtil::sqrt( 1.0f - sinIncident * sinIncident );
    SW_EXPECT_NEAR( tanIncident, ShadingMath::computeRefractedTangent( sinIncident, 1.0f ), 1e-4 );
    SW_EXPECT_TRUE( ShadingMath::computeRefractedTangent( sinIncident, 1.376f ) < tanIncident );
    SW_EXPECT_NEAR( 0.0, ShadingMath::computeRefractedTangent( 0.0f, 1.376f ), 1e-6 );
}

/** @brief [ShadingMathTest] 동공 — 확장은 반지름을 정하고, 밝을수록 좁으며, 모양마다 가운데 · 가장자리가 안 · 밖이다 */
SW_TEST_CASE( ShadingMathTest, PupilShapesAndDilation )
{
    SW_EXPECT_NEAR( 0.2, ShadingMath::computePupilRadius( 0.2f, 0.6f, 0.0f ), 1e-6 );
    SW_EXPECT_NEAR( 0.6, ShadingMath::computePupilRadius( 0.2f, 0.6f, 1.0f ), 1e-6 );
    SW_EXPECT_NEAR( 1.0, ShadingMath::computeDilationFromLuminance( 0.001f, 0.01f, 1000.0f ), 1e-6 );
    SW_EXPECT_NEAR( 0.0, ShadingMath::computeDilationFromLuminance( 5000.0f, 0.01f, 1000.0f ), 1e-6 );
    SW_EXPECT_TRUE( ShadingMath::computeDilationFromLuminance( 1.0f, 0.01f, 1000.0f ) > ShadingMath::computeDilationFromLuminance( 100.0f, 0.01f, 1000.0f ) );

    for ( int32 shapeIndex = 0; static_cast<float32>( shapeIndex ) < shadermath::kPupilShapeCount; ++shapeIndex )
    {
        const float32 shape = static_cast<float32>( shapeIndex );
        // 반지름 0.95 의 열린 동공: 홍채 가장자리 근처는 밖이다
        SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shape, 0.95f, 0.0f, 0.2f, 0.6f, 0.5f ) > 0.0f );
        SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shape, 0.0f, 0.95f, 0.2f, 0.6f, 0.5f ) > 0.0f );
    }
    // 둥근 · 틈 · 막대는 가운데가 안이고, W 는 가운데가 홍채(혀) 쪽이라 가운데 위가 안이다.
    SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shadermath::kPupilShapeRound, 0.0f, 0.0f, 0.2f, 0.6f, 0.5f ) < 0.0f );
    SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shadermath::kPupilShapeVerticalSlit, 0.0f, 0.0f, 0.2f, 0.6f, 0.0f ) < 0.0f );
    SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shadermath::kPupilShapeHorizontalBar, 0.0f, 0.0f, 0.2f, 0.6f, 0.0f ) < 0.0f );
    // 세로 틈: 좁으면 옆은 밖, 위아래는 안 — 넓게 열리면 옆도 안
    SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shadermath::kPupilShapeVerticalSlit, 0.2f, 0.0f, 0.2f, 0.6f, 0.0f ) > 0.0f );
    SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shadermath::kPupilShapeVerticalSlit, 0.0f, 0.5f, 0.2f, 0.6f, 0.0f ) < 0.0f );
    SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shadermath::kPupilShapeVerticalSlit, 0.2f, 0.0f, 0.2f, 0.6f, 1.0f ) < 0.0f );
    // 가로 막대: 좁으면 위는 밖, 옆은 안
    SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shadermath::kPupilShapeHorizontalBar, 0.0f, 0.2f, 0.2f, 0.6f, 0.0f ) > 0.0f );
    SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shadermath::kPupilShapeHorizontalBar, 0.5f, 0.0f, 0.2f, 0.6f, 0.0f ) < 0.0f );
    // W 자: 골짜기(x = ±0.3, 곡선 아래)는 안이고 위쪽 끝은 밖
    const float32 valleyY = shadermath::kPupilShapeCephalopodCurve * ( 0.0f - 0.125f * 0.36f );
    SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shadermath::kPupilShapeCephalopod, 0.3f, valleyY, 0.2f, 0.6f, 0.5f ) < 0.0f );
    SW_EXPECT_TRUE( ShadingMath::computePupilDistance( shadermath::kPupilShapeCephalopod, 0.3f, 0.6f, 0.2f, 0.6f, 0.5f ) > 0.0f );
}

namespace
{
    /** @brief 프로브 가시성 테스트의 계수 — Config/Engine/EngineConfig.json `_render._probeVisibility` 와 같은 값이다(셰이더는 쿠킹 define 으로 받는다). */
    struct ProbeVisibilityTestUtil
    {
        static constexpr float32 kBackfaceFloor     = 0.2f;
        static constexpr float32 kChebyshevExponent = 3.0f;
    };
} // namespace

/**
 * @brief [ShadingMathTest] 벽 너머 프로브(프로브가 그 방향에서 0.5 m 앞의 벽을 보았는데 표면은 2 m 밖)의 가중은 0 에 가깝고, 벽 없이 보이는 프로브는 1 이다
 * @details 프로브와 표면 사이 벽은 앞뒤가 모두 프로브를 향할 수 있어 뒷면 가중만으로는 못 막는다 — 체비쇼프 가시성이 막는다(DDGI).
 */
SW_TEST_CASE( ShadingMathTest, ProbeBehindWallWeighsNearZeroVisibleProbeNearOne )
{
    using Util                    = ProbeVisibilityTestUtil;
    const float32 wallMean        = 0.5f;
    const float32 wallMeanSquared = wallMean * wallMean + 0.01f; // 분산 0.01 — 벽면의 거리 흔들림
    const float32 behindWall      = ShadingMath::computeProbeVisibilityWeight( 1.0f, 2.0f, wallMean, wallMeanSquared, Util::kBackfaceFloor, Util::kChebyshevExponent );
    SW_EXPECT_TRUE( behindWall < 1.0e-4f );
    SW_EXPECT_TRUE( behindWall > 0.0f ); // 합이 0 이 되지 않는 하한

    // 그 방향의 표면이 3 m 밖이라 2 m 의 표면은 보인다.
    const float32 visible = ShadingMath::computeProbeVisibilityWeight( 1.0f, 2.0f, 3.0f, 9.1f, Util::kBackfaceFloor, Util::kChebyshevExponent );
    SW_EXPECT_NEAR( 1.0f, visible, 1.0e-6f );

    // 벽 바로 뒤에서 멀어질수록 줄어든다(같은 모먼트).
    const float32 nearWall = ShadingMath::computeProbeChebyshevWeight( 0.55f, wallMean, wallMeanSquared, Util::kChebyshevExponent );
    const float32 farWall  = ShadingMath::computeProbeChebyshevWeight( 1.0f, wallMean, wallMeanSquared, Util::kChebyshevExponent );
    SW_EXPECT_TRUE( nearWall > farWall );
    SW_EXPECT_TRUE( nearWall < 1.0f );
}

/** @brief [ShadingMathTest] 모먼트가 없으면(베이크 볼륨 · 광선이 아직 닿지 않은 방향) 체비쇼프는 가리지 않는다 */
SW_TEST_CASE( ShadingMathTest, ProbeWithoutMomentsIsNotOccluded )
{
    SW_EXPECT_NEAR( 1.0f, ShadingMath::computeProbeChebyshevWeight( 5.0f, 0.0f, 0.0f, ProbeVisibilityTestUtil::kChebyshevExponent ), 0.0f );
    SW_EXPECT_NEAR( 1.0f, ShadingMath::computeProbeVisibilityWeight( 1.0f, 5.0f, 0.0f, 0.0f, ProbeVisibilityTestUtil::kBackfaceFloor, ProbeVisibilityTestUtil::kChebyshevExponent ), 0.0f );
}

/** @brief [ShadingMathTest] 뒷면 가중은 프로브가 노멀 쪽이면 1, 정반대면 하한이고 그 사이에서 커지기만 한다 */
SW_TEST_CASE( ShadingMathTest, ProbeBackfaceWeightFollowsCosine )
{
    const float32 floorValue = ProbeVisibilityTestUtil::kBackfaceFloor;
    SW_EXPECT_NEAR( 1.0f, ShadingMath::computeProbeBackfaceWeight( 1.0f, floorValue ), 1.0e-6f );
    SW_EXPECT_NEAR( floorValue, ShadingMath::computeProbeBackfaceWeight( -1.0f, floorValue ), 1.0e-6f );
    float32 previous = 0.0f;
    for ( int32 step = 0; step <= 8; ++step )
    {
        const float32 weight = ShadingMath::computeProbeBackfaceWeight( -1.0f + 0.25f * static_cast<float32>( step ), floorValue );
        SW_EXPECT_TRUE( weight >= previous );
        previous = weight;
    }
}

/**
 * @brief [ShadingMathTest] 바로 옆 발광 표면 · 바닥을 본 프로브는 그 쪽 바닥 점에서 가려지지 않고, 한 칸보다 두꺼운 벽 너머 점은 여전히 가려진다
 * @details 회귀(realtime_gi_extras): 복셀 광선은 칸의 들어가는 면에서 멈춰 바닥이 칸 크기만큼 들떠 보였고, 발광 큐브 · 바닥 칸 안에 박힌 프로브(거리 0)는
 *          모든 방향에서 가려져 발광 빛이 바닥에 닿지 않았다. 모먼트 거리는 칸 하나 너머까지 늘리고, 칸 안에서 떠난 광선은 적지 않는다(모름 — 가리지 않는다).
 */
SW_TEST_CASE( ShadingMathTest, ProbeNextToEmissiveSurfaceStaysVisibleToNearbyFloor )
{
    using Util                   = ProbeVisibilityTestUtil;
    constexpr float32 kCellSize  = 0.5f;   // 실시간 볼륨의 복셀 칸(realtime_gi_extras 의 _voxelSize)
    constexpr float32 kMaxMoment = 1.732f; // 간격 1 m 셀의 대각선

    // 1 m 위 프로브가 아래를 쏘면 들뜬 바닥 칸의 윗면(0.5 m)에서 멈춘다. 바이어스로 띄운 바닥 점은 0.9 m 밖이다.
    const float32 floorMean = ShadingMath::computeProbeMomentDistance( 0.5f, kCellSize, kMaxMoment );
    const float32 floorSeen = ShadingMath::computeProbeVisibilityWeight( 1.0f, 0.9f, floorMean, floorMean * floorMean + 0.001f, Util::kBackfaceFloor, Util::kChebyshevExponent );
    SW_EXPECT_NEAR( 1.0f, floorSeen, 1.0e-6f );

    // 발광 큐브 안에 박힌 프로브 — 광선이 거리 0 에서 닿는다. 적지 않으므로 모먼트가 0(모름)으로 남아 바닥 점에서 가려지지 않는다.
    SW_EXPECT_NEAR( 0.0f, ShadingMath::computeProbeMomentDistance( 0.0f, kCellSize, kMaxMoment ), 0.0f );
    SW_EXPECT_NEAR( 1.0f, ShadingMath::computeProbeChebyshevWeight( 0.6f, 0.0f, 0.0f, Util::kChebyshevExponent ), 0.0f );

    // 0.3 m 앞 발광 면을 본 방향(면은 칸 안에 있다)의 그 면 바로 앞 바닥 점(0.6 m)도 보인다.
    const float32 emitterMean = ShadingMath::computeProbeMomentDistance( 0.3f, kCellSize, kMaxMoment );
    SW_EXPECT_NEAR( 1.0f, ShadingMath::computeProbeChebyshevWeight( 0.6f, emitterMean, emitterMean * emitterMean + 0.001f, Util::kChebyshevExponent ), 1.0e-6f );

    // 빛샘 막기는 그대로다 — 0.5 m 앞 벽(한 칸 너머 1.0 m 까지 표면)의 너머 2 m 점은 0 에 가깝다.
    const float32 wallMean = ShadingMath::computeProbeMomentDistance( 0.5f, kCellSize, kMaxMoment );
    const float32 behind   = ShadingMath::computeProbeVisibilityWeight( 1.0f, 2.0f, wallMean, wallMean * wallMean + 0.01f, Util::kBackfaceFloor, Util::kChebyshevExponent );
    SW_EXPECT_TRUE( behind < 1.0e-3f );

    // 거리는 셀 대각선을 넘지 않는다(닿지 않은 광선과 같은 상한).
    SW_EXPECT_NEAR( kMaxMoment, ShadingMath::computeProbeMomentDistance( 1.6f, kCellSize, kMaxMoment ), 0.0f );
}

SW_TEST_FILE_END()

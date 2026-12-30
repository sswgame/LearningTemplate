#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "shared/surface/shading_math.hlsli"
#include "Engine/Rendering/Renderer/Lighting/ShadowFilter.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestShadowFilter )

// PCSS 커널 크기 식(셰이더 lighting.hlsli 의 Shadow::sampleCascade · LightData::sampleLocalShadow)을 셰이더와 같은 글(shading_math.hlsli `ShadingMath`)로 본다. 픽셀은 시나리오 game.lighting.shadow_pcss 가 본다.

namespace
{
    /** @brief PCSS 커널 식을 셰이더와 같은 글로 부르고, 하한 · 상한은 셰이더 상수와 같은 `ShadowFilter` 의 값을 넣습니다. */
    struct ShadowKernel
    {
        static constexpr float32 kMinKernelRadiusTexels = sw::ShadowFilter::kMinKernelRadiusTexels;
        static constexpr float32 kMaxKernelRadiusTexels = sw::ShadowFilter::kMaxKernelRadiusTexels;

        /** @brief 방향광 커널 반지름(텍셀)입니다(`Shadow::sampleCascade`). 깊이는 NDC, @p cascadeScale 은 기준 볼륨 폭 / 캐스케이드 폭이다. */
        static float32 computeDirectionalKernelRadius( float32 receiverDepth, float32 blockerDepth, float32 penumbraScale, float32 cascadeScale )
        {
            return sw::shadermath::ShadingMath::computeDirectionalShadowKernelRadius( receiverDepth, blockerDepth, penumbraScale, cascadeScale, kMinKernelRadiusTexels, kMaxKernelRadiusTexels );
        }

        /** @brief 점광 · 스폿 커널 반지름(텍셀)입니다(`LightData::sampleLocalShadow`). */
        static float32 computeLocalKernelRadius( float32 receiverDistance, float32 blockerDistance, float32 sourceRadius, float32 texelAngle )
        {
            return sw::shadermath::ShadingMath::computeLocalShadowKernelRadius( receiverDistance, blockerDistance, sourceRadius, texelAngle, kMinKernelRadiusTexels, kMaxKernelRadiusTexels );
        }
    };
} // namespace

/**
 * @brief [ShadowFilterTest] 필터 변수는 `ShadowFilterMode` 밖의 값을 거절하고 지금 값을 둔다 — 읽는 쪽(FrameGraphExecutor)은 검사 없이 형 변환한다
 * @details 변이: 변수를 범위 없는 정의로 되돌리면 7 이 들어간다.
 */
SW_TEST_CASE( ShadowFilterTest, VariableRejectsOutOfRangeMode )
{
    sw::GlobalVariableInfo* pVariable = sw::engine::EngineScopeUtil::getSubsystem<sw::GlobalVariableManager>().findVariable( "gv_shadowFilter" );
    SW_REQUIRE_NOT_NULL( pVariable );
    const int32 before = pVariable->getValue<int32>();
    SW_EXPECT_FALSE( pVariable->setValue<int32>( static_cast<int32>( sw::ShadowFilterMode::Count ) ) );
    SW_EXPECT_FALSE( pVariable->setValue<int32>( -1 ) );
    SW_EXPECT_EQUAL( before, pVariable->getValue<int32>() );
}

/**
 * @brief [ShadowFilterTest] 방향광 반그림자 배율은 깊이 구간 × 2 tan(시직경 / 2) ÷ 텍셀 길이다 — 원천이 없으면 0 이다
 */
SW_TEST_CASE( ShadowFilterTest, DirectionalPenumbraScaleFollowsSourceAngle )
{
    const float32 angle = sw::MathUtil::toRadian( 0.5357f );
    const float32 scale = sw::ShadowFilter::computeDirectionalPenumbraScale( 40.0f, angle, 0.02f );
    SW_EXPECT_NEAR( scale, 40.0f * 2.0f * sw::MathUtil::tan( angle * 0.5f ) / 0.02f, 1e-3f );
    SW_EXPECT_NEAR( sw::ShadowFilter::computeDirectionalPenumbraScale( 40.0f, 0.0f, 0.02f ), 0.0f, 1e-9f );
    // 텍셀 길이 0(볼륨이 무너진 투영)은 0 으로 나누지 않는다.
    SW_EXPECT_NEAR( sw::ShadowFilter::computeDirectionalPenumbraScale( 40.0f, angle, 0.0f ), 0.0f, 1e-9f );
}

/**
 * @brief [ShadowFilterTest] 방향광 커널은 가리개에서 멀수록 넓고, 캐스케이드 배율만큼 넓어지며, 하한 · 상한 텍셀 안이다
 */
SW_TEST_CASE( ShadowFilterTest, DirectionalKernelGrowsWithBlockerDistanceAndClamps )
{
    using Filter           = ShadowKernel;
    const float32 touching = Filter::computeDirectionalKernelRadius( 0.50f, 0.49f, 200.0f, 1.0f );
    const float32 distant  = Filter::computeDirectionalKernelRadius( 0.50f, 0.45f, 200.0f, 1.0f );
    const float32 zoomed   = Filter::computeDirectionalKernelRadius( 0.50f, 0.49f, 200.0f, 2.0f );
    SW_EXPECT_NEAR( touching, 0.5f * 0.01f * 200.0f, 1e-4f );
    SW_EXPECT_TRUE( distant > touching );
    SW_EXPECT_NEAR( zoomed, touching * 2.0f, 1e-4f );
    // 접한 가리개(차 0)는 하한, 아주 먼 가리개는 상한이다. 받는 점 뒤의 깊이(음수 차)도 하한이다.
    SW_EXPECT_NEAR( Filter::computeDirectionalKernelRadius( 0.5f, 0.5f, 200.0f, 1.0f ), Filter::kMinKernelRadiusTexels, 1e-6f );
    SW_EXPECT_NEAR( Filter::computeDirectionalKernelRadius( 0.9f, 0.0f, 200.0f, 4.0f ), Filter::kMaxKernelRadiusTexels, 1e-6f );
    SW_EXPECT_NEAR( Filter::computeDirectionalKernelRadius( 0.4f, 0.5f, 200.0f, 1.0f ), Filter::kMinKernelRadiusTexels, 1e-6f );
}

/**
 * @brief [ShadowFilterTest] 점광 · 스폿 커널은 닮은 삼각형이다 — 가리개가 받는 면의 절반 거리면 반그림자 반폭이 원천 반지름과 같다
 */
SW_TEST_CASE( ShadowFilterTest, LocalKernelFollowsSimilarTriangles )
{
    using Filter               = ShadowKernel;
    const float32 texelAngle   = 0.002f; // 거리 1 m 에서 텍셀 2 mm
    const float32 sourceRadius = 0.01f;
    // 받는 면 4 m, 가리개 2 m: 반폭 = 0.01 · (4 − 2) / 2 = 0.01 m, 받는 면 텍셀 = 0.008 m → 1.25 텍셀.
    SW_EXPECT_NEAR( Filter::computeLocalKernelRadius( 4.0f, 2.0f, sourceRadius, texelAngle ), 1.25f, 1e-4f );
    // 원천이 클수록 넓고 상한에서 멈춘다.
    SW_EXPECT_NEAR( Filter::computeLocalKernelRadius( 4.0f, 2.0f, 1.0f, texelAngle ), Filter::kMaxKernelRadiusTexels, 1e-6f );
    // 원천 0 은 하한(딱딱한 그림자도 텍셀 계단은 거른다).
    SW_EXPECT_NEAR( Filter::computeLocalKernelRadius( 4.0f, 2.0f, 0.0f, texelAngle ), Filter::kMinKernelRadiusTexels, 1e-6f );
}

/**
 * @brief [ShadowFilterTest] 원근 NDC 깊이를 되돌리면 시선 깊이다 — 가까운 면은 0, 먼 면은 1 이다
 */
SW_TEST_CASE( ShadowFilterTest, LinearizePerspectiveDepthInvertsProjection )
{
    const float32 nearPlane = 0.05f;
    const float32 farPlane  = 6.0f;
    SW_EXPECT_NEAR( sw::shadermath::ShadingMath::linearizePerspectiveDepth( 0.0f, nearPlane, farPlane ), nearPlane, 1e-5f );
    SW_EXPECT_NEAR( sw::shadermath::ShadingMath::linearizePerspectiveDepth( 1.0f, nearPlane, farPlane ), farPlane, 1e-3f );
    const float32 viewDepth = 2.5f;
    const float32 ndc       = farPlane / ( farPlane - nearPlane ) * ( 1.0f - nearPlane / viewDepth );
    SW_EXPECT_NEAR( sw::shadermath::ShadingMath::linearizePerspectiveDepth( ndc, nearPlane, farPlane ), viewDepth, 1e-3f );
}

/**
 * @brief [ShadowFilterTest] 셰이더 상수는 (품질, 방향광 배율, 상한, 하한) 순서다 — PCF 는 0 이라 셰이더가 3x3 PCF 를 고른다
 */
SW_TEST_CASE( ShadowFilterTest, ShaderParamsCarryModeAndKernelBounds )
{
    const sw::float4 pcf  = sw::ShadowFilter::makeShaderParams( sw::ShadowFilterMode::Pcf3x3, 12.0f, 40.0f );
    const sw::float4 pcss = sw::ShadowFilter::makeShaderParams( sw::ShadowFilterMode::Pcss, 12.0f, 40.0f );
    SW_EXPECT_NEAR( pcf._x, 0.0f, 1e-9f );
    SW_EXPECT_NEAR( pcss._x, 1.0f, 1e-9f );
    SW_EXPECT_NEAR( pcss._y, 12.0f, 1e-9f );
    SW_EXPECT_NEAR( pcss._z, sw::ShadowFilter::kMaxKernelRadiusTexels, 1e-9f );
    SW_EXPECT_NEAR( pcss._w, sw::ShadowFilter::kMinKernelRadiusTexels, 1e-9f );
}

/** @brief [ShadowFilterTest] 지수 · 분산의 셰이더 상수는 깊이 구간(m)과 제 값을 싣는다 — PCSS 배율이 그 칸에 남지 않는다 */
SW_TEST_CASE( ShadowFilterTest, MomentParamsCarryDepthRange )
{
    const sw::float4 exponential = sw::ShadowFilter::makeShaderParams( sw::ShadowFilterMode::Exponential, 12.0f, 40.0f );
    const sw::float4 variance    = sw::ShadowFilter::makeShaderParams( sw::ShadowFilterMode::Variance, 12.0f, 40.0f );
    SW_EXPECT_NEAR( exponential._x, 2.0f, 1e-9f );
    SW_EXPECT_NEAR( exponential._y, 40.0f, 1e-9f );
    SW_EXPECT_NEAR( exponential._z, sw::ShadowFilter::kExponentialShadowExponent, 1e-9f );
    SW_EXPECT_NEAR( variance._x, 3.0f, 1e-9f );
    SW_EXPECT_NEAR( variance._y, 40.0f, 1e-9f );
    SW_EXPECT_NEAR( variance._z, sw::ShadowFilter::kVarianceShadowMinVariance, 1e-9f );
    SW_EXPECT_NEAR( variance._w, sw::ShadowFilter::kVarianceShadowBleedReduction, 1e-9f );
    SW_EXPECT_FALSE( sw::ShadowFilter::usesMomentMap( sw::ShadowFilterMode::Pcf3x3 ) || sw::ShadowFilter::usesMomentMap( sw::ShadowFilterMode::Pcss ) );
    SW_EXPECT_TRUE( sw::ShadowFilter::usesMomentMap( sw::ShadowFilterMode::Exponential ) && sw::ShadowFilter::usesMomentMap( sw::ShadowFilterMode::Variance ) );
}

/**
 * @brief [ShadowFilterTest] 깊이 구간은 빛 행렬로 옮긴 두 점의 월드 거리 ÷ NDC 깊이 차다 — 빛이 어느 쪽을 보든 같다
 * @details 변이: 행과 열을 바꿔 읽으면(_31 · _32 · _33) 돌린 행렬에서 값이 달라진다.
 */
SW_TEST_CASE( ShadowFilterTest, DepthRangeReadsTheDepthAxis )
{
    // 깊이 40 m 볼륨: 빛 축은 (0.6, -0.8, 0). NDC 깊이 = dot( 점, 축 ) / 40 이고 xy 는 폭 10 m 다.
    const sw::float4x4 lightViewProj{ 0.16f, 0.0f, 0.6f / 40.0f, 0.0f, 0.12f, 0.0f, -0.8f / 40.0f, 0.0f, 0.0f, 0.2f, 0.0f, 0.0f, 0.0f, 0.0f, 0.5f, 1.0f };
    SW_EXPECT_NEAR( sw::ShadowFilter::computeDepthRange( lightViewProj ), 40.0f, 1e-3f );
    // 볼륨이 무너진 행렬은 0 으로 나누지 않는다.
    SW_EXPECT_NEAR( sw::ShadowFilter::computeDepthRange( sw::float4x4{ 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f } ), 0.0f, 1e-9f );
}

/**
 * @brief [ShadowFilterTest] 지수 그림자는 가리개 앞에서 1 이고 뒤로 갈수록 0 에 가까워진다 — 로그로 담은 평균은 가려진 텍셀 몫만큼 어둡다
 * @details 변이: min( …, 0 ) 을 빼면 가리개 앞의 점이 1 을 넘는다.
 */
SW_TEST_CASE( ShadowFilterTest, ExponentialVisibilityFallsBehindOccluder )
{
    using Math             = sw::shadermath::ShadingMath;
    const float32 exponent = sw::ShadowFilter::kExponentialShadowExponent;
    SW_EXPECT_NEAR( Math::computeExponentialShadowVisibility( 2.0f, 1.0f, exponent ), 1.0f, 1e-9f );
    SW_EXPECT_NEAR( Math::computeExponentialShadowVisibility( 2.0f, 2.0f, exponent ), 1.0f, 1e-6f );
    SW_EXPECT_NEAR( Math::computeExponentialShadowVisibility( 2.0f, 2.0f + 1.0f / exponent, exponent ), 0.3679f, 1e-3f );
    SW_EXPECT_TRUE( Math::computeExponentialShadowVisibility( 2.0f, 3.0f, exponent ) < 1e-6f );
    // 텍셀 넷 중 하나만 받는 면(3 m)이고 셋은 가리개(1 m)다: 로그 평균 = 3 + ln( 0.25 ) / k → 4 분의 1 이 빛난다.
    const float32 average = 3.0f + sw::MathUtil::log2( 0.25f ) * 0.693147f / exponent;
    SW_EXPECT_NEAR( Math::computeExponentialShadowVisibility( average, 3.0f, exponent ), 0.25f, 1e-3f );
}

/** @brief [ShadowFilterTest] 분산 그림자는 체비쇼프 상한에서 번짐을 뺀 값이다 — 반쯤 가려진 자리는 그 몫에 맞고, 가리개 뒤 깊은 곳은 0 이다 */
SW_TEST_CASE( ShadowFilterTest, VarianceVisibilityFollowsChebyshev )
{
    using Math                = sw::shadermath::ShadingMath;
    const float32 minVariance = sw::ShadowFilter::kVarianceShadowMinVariance;
    const float32 reduction   = sw::ShadowFilter::kVarianceShadowBleedReduction;
    SW_EXPECT_NEAR( Math::computeVarianceShadowVisibility( 2.0f, 4.0f, 1.0f, minVariance, reduction ), 1.0f, 1e-9f ); // 가리개 앞
    SW_EXPECT_NEAR( Math::computeVarianceShadowVisibility( 2.0f, 4.0f, 3.0f, minVariance, reduction ), 0.0f, 1e-9f ); // 가리개 1 m 뒤
    // 가리개 1 m 와 받는 면 3 m 가 반반: 평균 2, 제곱 평균 5, 분산 1 → 상한 1 / ( 1 + 1 ) = 0.5
    SW_EXPECT_NEAR( Math::computeVarianceShadowVisibility( 2.0f, 5.0f, 3.0f, minVariance, 0.0f ), 0.5f, 1e-5f );
    SW_EXPECT_NEAR( Math::computeVarianceShadowVisibility( 2.0f, 5.0f, 3.0f, minVariance, reduction ), ( 0.5f - reduction ) / ( 1.0f - reduction ), 1e-5f );
    SW_EXPECT_NEAR( Math::computeShadowMomentDepth( 0.75f, 40.0f ), 10.0f, 1e-5f );
}

SW_TEST_FILE_END()

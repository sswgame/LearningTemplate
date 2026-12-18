#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Renderer/Lighting/ShadowFilter.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestShadowFilter )

// PCSS 커널 크기 식(셰이더 lighting.hlsli 의 Shadow::sampleCascade · LightData::sampleLocalShadow)을 CPU 기준 구현으로 본다. 픽셀은 시나리오 game.testbed.shadow_pcss 가 본다.

namespace
{
    /** @brief PCSS 커널 식의 CPU 기준 구현입니다. 제품 코드는 부르지 않는다. 셰이더 식을 고치면 여기도 고친다. */
    struct ShadowFilterReference
    {
        /** @brief 방향광 커널 반지름(텍셀)입니다(`Shadow::sampleCascade`). 깊이는 NDC, @p cascadeScale 은 기준 볼륨 폭 / 캐스케이드 폭이다. */
        static sw::float32 computeDirectionalKernelRadius( sw::float32 receiverDepth, sw::float32 blockerDepth, sw::float32 penumbraScale, sw::float32 cascadeScale )
        {
            const sw::float32 penumbraWidth = sw::MathUtil::max( receiverDepth - blockerDepth, 0.0f ) * penumbraScale * cascadeScale;
            return sw::MathUtil::clamp( penumbraWidth * 0.5f, sw::ShadowFilter::kMinKernelRadiusTexels, sw::ShadowFilter::kMaxKernelRadiusTexels );
        }

        /** @brief 점광 · 스폿 커널 반지름(텍셀)입니다(`LightData::sampleLocalShadow`). 닮은 삼각형의 반그림자 반폭을 받는 면의 텍셀 길이(texelAngle · 받는 깊이)로 나눈다. */
        static sw::float32 computeLocalKernelRadius( sw::float32 receiverDistance, sw::float32 blockerDistance, sw::float32 sourceRadius, sw::float32 texelAngle )
        {
            const sw::float32 penumbraHalfWidth = sourceRadius * sw::MathUtil::max( receiverDistance - blockerDistance, 0.0f ) / sw::MathUtil::max( blockerDistance, sw::MathUtil::kEpsilon );
            const sw::float32 receiverTexel     = sw::MathUtil::max( texelAngle * receiverDistance, sw::MathUtil::kEpsilon );
            return sw::MathUtil::clamp( penumbraHalfWidth / receiverTexel, sw::ShadowFilter::kMinKernelRadiusTexels, sw::ShadowFilter::kMaxKernelRadiusTexels );
        }

        /** @brief 원근 NDC 깊이(D3D 0 ~ 1)를 시선 깊이로 되돌립니다(`Shadow::linearizePerspectiveDepth`). ndc = f / (f − n) · (1 − n / z) 를 거꾸로 푼 z = n f / (f − ndc (f − n)) 이다. */
        static sw::float32 linearizePerspectiveDepth( sw::float32 ndcDepth, sw::float32 nearPlane, sw::float32 farPlane )
        {
            const sw::float32 denominator = sw::MathUtil::max( farPlane - ndcDepth * ( farPlane - nearPlane ), sw::MathUtil::kEpsilon );
            return nearPlane * farPlane / denominator;
        }
    };
} // namespace

/**
 * @brief [ShadowFilterTest] 필터 변수는 `ShadowFilterMode` 밖의 값을 거절하고 지금 값을 둔다 — 읽는 쪽(FrameRecorder)은 검사 없이 형 변환한다
 * @details 변이: 변수를 범위 없는 정의로 되돌리면 7 이 들어간다.
 */
SW_TEST_CASE( ShadowFilterTest, VariableRejectsOutOfRangeMode )
{
    sw::GlobalVariableInfo* pVariable = sw::engine::getSubsystem<sw::GlobalVariableManager>().findVariable( "gv_shadowFilter" );
    SW_REQUIRE_NOT_NULL( pVariable );
    const sw::int32 before = pVariable->getValue<sw::int32>();
    SW_EXPECT_FALSE( pVariable->setValue<sw::int32>( static_cast<sw::int32>( sw::ShadowFilterMode::Count ) ) );
    SW_EXPECT_FALSE( pVariable->setValue<sw::int32>( -1 ) );
    SW_EXPECT_EQUAL( before, pVariable->getValue<sw::int32>() );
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
    using Filter           = ShadowFilterReference;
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
    using Filter               = ShadowFilterReference;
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
    SW_EXPECT_NEAR( ShadowFilterReference::linearizePerspectiveDepth( 0.0f, nearPlane, farPlane ), nearPlane, 1e-5f );
    SW_EXPECT_NEAR( ShadowFilterReference::linearizePerspectiveDepth( 1.0f, nearPlane, farPlane ), farPlane, 1e-3f );
    const float32 viewDepth = 2.5f;
    const float32 ndc       = farPlane / ( farPlane - nearPlane ) * ( 1.0f - nearPlane / viewDepth );
    SW_EXPECT_NEAR( ShadowFilterReference::linearizePerspectiveDepth( ndc, nearPlane, farPlane ), viewDepth, 1e-3f );
}

/**
 * @brief [ShadowFilterTest] 셰이더 상수는 (품질, 방향광 배율, 상한, 하한) 순서다 — PCF 는 0 이라 셰이더가 3x3 PCF 를 고른다
 */
SW_TEST_CASE( ShadowFilterTest, ShaderParamsCarryModeAndKernelBounds )
{
    const sw::float4 pcf  = sw::ShadowFilter::makeShaderParams( sw::ShadowFilterMode::Pcf3x3, 12.0f );
    const sw::float4 pcss = sw::ShadowFilter::makeShaderParams( sw::ShadowFilterMode::Pcss, 12.0f );
    SW_EXPECT_NEAR( pcf._x, 0.0f, 1e-9f );
    SW_EXPECT_NEAR( pcss._x, 1.0f, 1e-9f );
    SW_EXPECT_NEAR( pcss._y, 12.0f, 1e-9f );
    SW_EXPECT_NEAR( pcss._z, sw::ShadowFilter::kMaxKernelRadiusTexels, 1e-9f );
    SW_EXPECT_NEAR( pcss._w, sw::ShadowFilter::kMinKernelRadiusTexels, 1e-9f );
}

SW_TEST_FILE_END()

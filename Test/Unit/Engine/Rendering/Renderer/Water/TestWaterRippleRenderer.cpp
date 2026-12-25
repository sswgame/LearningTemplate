// WaterRippleMathTest — 잔물결 층의 식(water_ripple_math.hlsli, 셰이더와 같은 파일)이 정해 둔 입력에서 기대값을 내고, 전파 계수 상한에서 격자가 터지지 않는다.
// WaterRippleRendererTest — 창 자리 · 원천 세기 · 걸음 정하기(장치 없음). 디스패치와 그림은 시나리오 testbed.water_wake 가 본다.
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Renderer/Water/WaterRippleRenderer.h"

#include "shared/water/water_ripple_math.hlsli"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWaterRippleRenderer )
using namespace sw;
using shadermath::WaterRippleMath;

namespace
{
    struct WaterRippleTestUtil
    {
        static constexpr int32   kGridSize = 16;
        static constexpr float32 kStep     = 1.0f / 60.0f;

        /** @brief 격자 밖은 0 인 높이입니다(셰이더의 loadPrevious 와 같다). */
        static float32 load( const vector<float32>& listHeight, int32 x, int32 z )
        {
            const bool bInside = x >= 0 && z >= 0 && x < kGridSize && z < kGridSize;
            return bInside ? listHeight[static_cast<size_t>( z * kGridSize + x )] : 0.0f;
        }

        /** @brief 항적 원천 하나입니다. */
        static WaterWakeDrawData makeSource( float32 x )
        {
            WaterWakeDrawData draw{};
            draw._key       = 7;
            draw._position  = float3{ x, 0.0f, 0.0f };
            draw._radius    = 1.5f;
            draw._depth     = 0.2f;
            draw._foam      = 0.8f;
            draw._fullSpeed = 4.0f;
            return draw;
        }
    };
    using Util = WaterRippleTestUtil;
} // namespace

/** @brief [WaterRippleMathTest] 전파 계수는 ( 파속 · 걸음 / 텍셀 )² 이고 상한에서 잘린다. 원천 세기는 가운데 1 · 반지름에서 0 이다 */
SW_TEST_CASE( WaterRippleMathTest, PropagationAndFalloffMatchTheFormula )
{
    const float32 ratio = 4.0f * Util::kStep / 0.25f;
    SW_EXPECT_NEAR( ratio * ratio, WaterRippleMath::computePropagation( 4.0f, Util::kStep, 0.25f ), 1.0e-6f );
    SW_EXPECT_NEAR( shadermath::kWaterRippleMaxPropagation, WaterRippleMath::computePropagation( 4.0f, 1.0f, 0.25f ), 1.0e-6f );

    SW_EXPECT_NEAR( 1.0f, WaterRippleMath::computeFalloff( 0.0f, 2.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.5f, WaterRippleMath::computeFalloff( 1.0f, 2.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, WaterRippleMath::computeFalloff( 2.0f, 2.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, WaterRippleMath::computeFalloff( 5.0f, 2.0f ), 1.0e-6f );

    // 누르기는 물을 내리기만 한다 — 이미 더 낮은 자리는 그대로다.
    SW_EXPECT_NEAR( -0.1f, WaterRippleMath::pressHeight( 0.0f, 0.2f, 0.5f ), 1.0e-6f );
    SW_EXPECT_NEAR( -0.3f, WaterRippleMath::pressHeight( -0.3f, 0.2f, 0.5f ), 1.0e-6f );

    // 가장자리 텍셀은 반 텍셀만큼만 남고 가운데는 그대로다.
    SW_EXPECT_NEAR( 0.5f / shadermath::kWaterRippleEdgeTexels, WaterRippleMath::computeEdgeFade( 0.0f, 100.0f, 256.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, WaterRippleMath::computeEdgeFade( 128.0f, 128.0f, 256.0f ), 1.0e-6f );
}

/** @brief [WaterRippleMathTest] 평평한 물은 평평하게 남고, 한 번 누른 물은 전파 계수 상한에서도 누른 깊이를 넘어 커지지 않는다(격자가 터지지 않는다) */
SW_TEST_CASE( WaterRippleMathTest, StepKeepsFlatWaterFlatAndStaysBounded )
{
    SW_EXPECT_NEAR( 0.0f, WaterRippleMath::stepHeight( 0.0f, 0.0f, 0.0f, shadermath::kWaterRippleMaxPropagation, 1.0f ), 1.0e-6f );
    // 높이 1 인 텍셀(이웃 0, 지난 높이도 1): 2 - 1 + 0.25 × ( 0 - 4 ) = 0.
    SW_EXPECT_NEAR( 0.0f, WaterRippleMath::stepHeight( 1.0f, 1.0f, 0.0f, 0.25f, 1.0f ), 1.0e-6f );

    const size_t    texelCount = static_cast<size_t>( Util::kGridSize * Util::kGridSize );
    vector<float32> listHeight( texelCount, 0.0f );
    vector<float32> listPrevious( texelCount, 0.0f );
    vector<float32> listNext( texelCount, 0.0f );
    const size_t    center  = static_cast<size_t>( ( Util::kGridSize / 2 ) * Util::kGridSize + Util::kGridSize / 2 );
    listHeight[center]      = -1.0f;
    listPrevious[center]    = -1.0f;
    float32 largestEver     = 0.0f;
    for ( int32 step = 0; step < 240; ++step )
    {
        for ( int32 z = 0; z < Util::kGridSize; ++z )
        {
            for ( int32 x = 0; x < Util::kGridSize; ++x )
            {
                const size_t  index       = static_cast<size_t>( z * Util::kGridSize + x );
                const float32 neighborSum = Util::load( listHeight, x + 1, z ) + Util::load( listHeight, x - 1, z ) + Util::load( listHeight, x, z + 1 ) + Util::load( listHeight, x, z - 1 );
                listNext[index]           = WaterRippleMath::stepHeight( listHeight[index], listPrevious[index], neighborSum, shadermath::kWaterRippleMaxPropagation, 0.99f );
                largestEver               = MathUtil::max( largestEver, MathUtil::abs( listNext[index] ) );
            }
        }
        listPrevious = listHeight;
        listHeight   = listNext;
    }
    SW_EXPECT_TRUE( largestEver <= 1.0f + 1.0e-4f );
    // 감쇠(걸음마다 0.99)로 가라앉는다.
    float32 largestLast = 0.0f;
    for ( const float32 height : listHeight )
    {
        largestLast = MathUtil::max( largestLast, MathUtil::abs( height ) );
    }
    SW_EXPECT_TRUE( largestLast < 0.5f );
}

/** @brief [WaterRippleRendererTest] 창은 텍셀 단위로만 옮기고 시점이 창 가운데에 온다 */
SW_TEST_CASE( WaterRippleRendererTest, WindowSnapsToTexels )
{
    const int32 half = static_cast<int32>( SW_WATER_RIPPLE_SIZE / 2u );
    SW_EXPECT_EQUAL( -half, WaterRippleRenderer::computeOriginCell( 0.0f ) );
    SW_EXPECT_EQUAL( 1 - half, WaterRippleRenderer::computeOriginCell( 0.3f ) );  // 0.3 / 0.25 = 1.2 → 텍셀 1
    SW_EXPECT_EQUAL( -1 - half, WaterRippleRenderer::computeOriginCell( -0.1f ) ); // 음수도 내림이다
    SW_EXPECT_EQUAL( WaterRippleRenderer::computeOriginCell( 0.26f ), WaterRippleRenderer::computeOriginCell( 0.49f ) );
}

/** @brief [WaterRippleRendererTest] 원천 세기는 속력 / 다 차는 속력이고, 멈춘 프레임과 순간이동은 0 이다 */
SW_TEST_CASE( WaterRippleRendererTest, SourceStrengthFollowsSpeed )
{
    const WaterWakeDrawData draw = Util::makeSource( 0.5f );
    SW_EXPECT_NEAR( 0.5f, WaterRippleRenderer::computeSourceStrength( draw, float3{ 0.0f, 0.0f, 0.0f }, 0.25f ), 1.0e-5f ); // 2 m/s ÷ 4 m/s
    SW_EXPECT_NEAR( 1.0f, WaterRippleRenderer::computeSourceStrength( draw, float3{ 0.0f, 0.0f, 0.0f }, 0.05f ), 1.0e-5f ); // 10 m/s 는 1 에서 멈춘다
    SW_EXPECT_NEAR( 0.0f, WaterRippleRenderer::computeSourceStrength( draw, float3{ 0.0f, 0.0f, 0.0f }, 0.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, WaterRippleRenderer::computeSourceStrength( draw, float3{ 100.0f, 0.0f, 0.0f }, 0.25f ), 1.0e-6f );
    // 높이 차는 속력에 들지 않는다(파도에 오르내리는 배).
    SW_EXPECT_NEAR( 0.5f, WaterRippleRenderer::computeSourceStrength( draw, float3{ 0.0f, 3.0f, 0.0f }, 0.25f ), 1.0e-5f );
}

/** @brief [WaterRippleRendererTest] 처음 본 원천은 누르지 않고 움직인 프레임부터 누른다. 디스패치 전에는 층을 내지 않고, 지원하지 않는 장치는 걸음을 정하지 않는다 */
SW_TEST_CASE( WaterRippleRendererTest, StepIsPlannedOnlyForMovingSources )
{
    WaterRippleRenderer       renderer;
    vector<WaterWakeDrawData> listSource{ Util::makeSource( 0.0f ) };
    renderer.beginFrame( listSource, float3{}, Util::kStep, true );
    SW_EXPECT_EQUAL( 0u, renderer.getSourceCount() ); // 지난 자리가 없다

    listSource[0] = Util::makeSource( 0.05f ); // 한 걸음에 0.05 m = 3 m/s
    renderer.beginFrame( listSource, float3{}, 2.0f * Util::kStep, true );
    SW_EXPECT_EQUAL( 1u, renderer.getSourceCount() );
    // 텍스처에 아직 값이 없다 — 물 셰이더가 읽지 않게 창이 0 이다.
    SW_EXPECT_NEAR( 0.0f, renderer.makeShaderParams()._w, 1.0e-6f );
    SW_EXPECT_EQUAL( 0u, renderer.getStepCount() );

    listSource[0] = Util::makeSource( 0.1f );
    renderer.beginFrame( listSource, float3{}, 3.0f * Util::kStep, false );
    SW_EXPECT_EQUAL( 0u, renderer.getSourceCount() );
}

SW_TEST_FILE_END()

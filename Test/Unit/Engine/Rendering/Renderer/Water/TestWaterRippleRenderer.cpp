// WaterRippleMathTest — 잔물결 층의 식(water_ripple_math.hlsli, 셰이더와 같은 파일)이 정해 둔 입력에서 기대값을 내고, 전파 계수 상한에서 격자가 터지지 않는다.
// WaterRippleRendererTest — 창 자리 · 원천 세기 · 걸음 정하기 · 쉬기 · 씬 바꾸기(가짜 장치). 그림은 시나리오 testbed.water_wake 가 본다.
#include "pch.h"

#include "Core/Container/IdentityToken.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Renderer/Water/WaterRippleRenderer.h"

#include "shared/water/water_ripple_math.hlsli"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestWaterRippleRenderer )
using namespace sw;

namespace
{
    /** @struct WaterRippleRendererTestAccess @brief `WaterRippleRenderer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WaterRippleRendererTestAccess
    {
        static constexpr const utf8* kComputeOriginCell = "computeOriginCell";
        static constexpr const utf8* kComputeSourceStrength = "computeSourceStrength";

        static int32   computeOriginCell( float32 viewCoordinate ) { return test::ReflectedMethod<int32( float32 )>::callStatic<WaterRippleRenderer>( kComputeOriginCell, viewCoordinate ); }
        static float32 computeSourceStrength( const WaterWakeDrawData& draw, const float3& lastPosition, float32 deltaTime ) { return test::ReflectedMethod<float32( const WaterWakeDrawData&, const float3&, float32 )>::callStatic<WaterRippleRenderer>( kComputeSourceStrength, draw, lastPosition, deltaTime ); }
    };
} // namespace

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

        /** @brief 누르기를 재는 격자 한 변(텍셀 0.25 m 로 16 m)입니다. */
        static constexpr int32 kPressGridSize = 64;

        /** @brief 원천을 4 m/s 로 1 초 끌고 0.5 초 놓아둔 결과입니다. */
        struct PressResult
        {
            float32 _lowest{ 0.0f };   ///< 그동안 가장 깊이 패인 높이
            float32 _leftover{ 0.0f }; ///< 끝에 남은 가장 큰 높이(부호 없이)
        };

        /** @brief 초당 @p rate 걸음으로 water_ripple_simulate.hlsl 의 CSMain 과 같은 차례를 돌립니다. 깊이는 0.2 m 다. */
        static PressResult runPress( float32 rate )
        {
            constexpr float32 kTexel      = WaterRippleRenderer::kTexelSize;
            constexpr float32 kSpeed      = 4.0f;
            const float32     deltaTime   = 1.0f / rate;
            const float32     propagation = WaterRippleMath::computePropagation( WaterRippleRenderer::kWaveSpeed, deltaTime, kTexel );
            const float32     keep        = MathUtil::exp( -WaterRippleRenderer::kHeightDamping * deltaTime );
            const int32       pressSteps  = static_cast<int32>( rate );
            const size_t      texelCount  = static_cast<size_t>( kPressGridSize * kPressGridSize );
            vector<float32>   listHeight( texelCount, 0.0f );
            vector<float32>   listVelocity( texelCount, 0.0f );
            vector<float32>   listNext( texelCount, 0.0f );
            const auto        loadHeight = [&listHeight]( int32 x, int32 z )
            { return x >= 0 && z >= 0 && x < kPressGridSize && z < kPressGridSize ? listHeight[static_cast<size_t>( z * kPressGridSize + x )] : 0.0f; };
            PressResult result;
            for ( int32 step = 1; step <= pressSteps + pressSteps / 2; ++step )
            {
                const float32 sourceX = kSpeed * ( static_cast<float32>( step ) * deltaTime - 0.5f );
                for ( int32 z = 0; z < kPressGridSize; ++z )
                {
                    for ( int32 x = 0; x < kPressGridSize; ++x )
                    {
                        const size_t  index       = static_cast<size_t>( z * kPressGridSize + x );
                        const float32 neighborSum = loadHeight( x + 1, z ) + loadHeight( x - 1, z ) + loadHeight( x, z + 1 ) + loadHeight( x, z - 1 );
                        float32       velocity    = WaterRippleMath::stepVelocity( listVelocity[index], listHeight[index], neighborSum, propagation, deltaTime, keep );
                        float32       height      = WaterRippleMath::stepHeight( listHeight[index], velocity, deltaTime, keep );
                        if ( step <= pressSteps )
                        {
                            const float32 offsetX       = ( static_cast<float32>( x - kPressGridSize / 2 ) + 0.5f ) * kTexel - sourceX;
                            const float32 offsetZ       = ( static_cast<float32>( z - kPressGridSize / 2 ) + 0.5f ) * kTexel;
                            const float32 falloff       = WaterRippleMath::computeFalloff( MathUtil::sqrt( offsetX * offsetX + offsetZ * offsetZ ), 1.5f );
                            const float32 pressedHeight = WaterRippleMath::pressHeight( height, 0.2f, falloff );
                            velocity                    = WaterRippleMath::pressVelocity( velocity, height, pressedHeight );
                            height                      = pressedHeight;
                        }
                        const float32 edgeFade = WaterRippleMath::computeEdgeFade( static_cast<float32>( x ), static_cast<float32>( z ), static_cast<float32>( kPressGridSize ) );
                        const float32 edgeKeep = MathUtil::pow( edgeFade, deltaTime * shadermath::kWaterRippleEdgeReferenceRate );
                        listNext[index]        = height * edgeKeep;
                        listVelocity[index]    = velocity * edgeKeep; // 이웃은 높이만 읽으므로 속도는 제자리에 쓴다
                        result._lowest         = MathUtil::min( result._lowest, listNext[index] );
                    }
                }
                listHeight = listNext;
            }
            for ( const float32 height : listHeight )
            {
                result._leftover = MathUtil::max( result._leftover, MathUtil::abs( height ) );
            }
            return result;
        }

        /** @brief 매개변수 표를 푼 컴퓨트 PSO 입니다(가짜 장치라 셰이더는 없다). */
        static ComputePipeline makePipeline()
        {
            ComputePipeline pipeline{};
            pipeline._pso = RHIPipelineStateHandle{ 40 };
            SW_EXPECT_TRUE( ComputeShaderBindings::tryResolve( ShaderBindingLayout::make( {} ), ComputeShaderParameterTable::ofType<WaterRippleSimulateShader>(), "test.hlsl", pipeline._bindings ) );
            return pipeline;
        }

        /** @brief 렌더러의 한 프레임(걸음 정하기 → 올리기 → 디스패치)입니다. 무효 @p pipeline 은 PSO 준비 전이다. */
        static void runFrame( WaterRippleRenderer& renderer, test::FakeRHIDevice& device, const ComputePipeline& pipeline, const IdentityToken& scene, float32 sourceX, float32 time )
        {
            const vector<WaterWakeDrawData> listSource{ makeSource( sourceX ) };
            renderer.beginFrame( listSource, scene, float3{}, time, true );
            {
                const RHIUploadPhase phase = RHIUploadPhaseTestAccess::open( device );
                renderer.prepareFrame( phase );
            }
            test::FakeRHICommandList commands{ 0 };
            renderer.simulate( commands, pipeline );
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

    // 눌린 자리는 되올라오는 속도만 없앤다 — 내려가던 물과 누르지 않은 자리는 그대로다.
    SW_EXPECT_NEAR( 0.0f, WaterRippleMath::pressVelocity( 2.0f, 0.0f, -0.1f ), 1.0e-6f );
    SW_EXPECT_NEAR( -2.0f, WaterRippleMath::pressVelocity( -2.0f, 0.0f, -0.1f ), 1.0e-6f );
    SW_EXPECT_NEAR( 2.0f, WaterRippleMath::pressVelocity( 2.0f, -0.3f, -0.3f ), 1.0e-6f );

    // 가장자리 텍셀은 반 텍셀만큼만 남고 가운데는 그대로다.
    SW_EXPECT_NEAR( 0.5f / shadermath::kWaterRippleEdgeTexels, WaterRippleMath::computeEdgeFade( 0.0f, 100.0f, 256.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, WaterRippleMath::computeEdgeFade( 128.0f, 128.0f, 256.0f ), 1.0e-6f );
}

/** @brief [WaterRippleMathTest] 평평한 물은 평평하게 남고, 한 번 누른 물은 전파 계수 상한에서도 누른 깊이를 넘어 커지지 않는다(격자가 터지지 않는다) */
SW_TEST_CASE( WaterRippleMathTest, StepKeepsFlatWaterFlatAndStaysBounded )
{
    SW_EXPECT_NEAR( 0.0f, WaterRippleMath::stepVelocity( 0.0f, 0.0f, 0.0f, shadermath::kWaterRippleMaxPropagation, Util::kStep, 1.0f ), 1.0e-6f );
    // 높이 1 인 텍셀(이웃 0, 멈춘 물): 속도 = 0.25 / 걸음 × ( 0 - 4 ) = -1 / 걸음, 높이 = 1 - 1 = 0.
    const float32 fallVelocity = WaterRippleMath::stepVelocity( 0.0f, 1.0f, 0.0f, 0.25f, Util::kStep, 1.0f );
    SW_EXPECT_NEAR( -1.0f / Util::kStep, fallVelocity, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, WaterRippleMath::stepHeight( 1.0f, fallVelocity, Util::kStep, 1.0f ), 1.0e-5f );

    const size_t    texelCount = static_cast<size_t>( Util::kGridSize * Util::kGridSize );
    vector<float32> listHeight( texelCount, 0.0f );
    vector<float32> listVelocity( texelCount, 0.0f );
    vector<float32> listNext( texelCount, 0.0f );
    const size_t    center  = static_cast<size_t>( ( Util::kGridSize / 2 ) * Util::kGridSize + Util::kGridSize / 2 );
    listHeight[center]      = -1.0f;
    float32 largestEver     = 0.0f;
    for ( int32 step = 0; step < 240; ++step )
    {
        for ( int32 z = 0; z < Util::kGridSize; ++z )
        {
            for ( int32 x = 0; x < Util::kGridSize; ++x )
            {
                const size_t  index       = static_cast<size_t>( z * Util::kGridSize + x );
                const float32 neighborSum = Util::load( listHeight, x + 1, z ) + Util::load( listHeight, x - 1, z ) + Util::load( listHeight, x, z + 1 ) + Util::load( listHeight, x, z - 1 );
                listVelocity[index]       = WaterRippleMath::stepVelocity( listVelocity[index], listHeight[index], neighborSum, shadermath::kWaterRippleMaxPropagation, Util::kStep, 0.99f );
                listNext[index]           = WaterRippleMath::stepHeight( listHeight[index], listVelocity[index], Util::kStep, 0.99f );
                largestEver               = MathUtil::max( largestEver, MathUtil::abs( listNext[index] ) );
            }
        }
        listHeight = listNext;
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

/**
 * @brief [WaterRippleMathTest] 끌고 간 원천은 프레임률과 상관없이 정한 깊이만큼 누르고, 놓은 뒤 남는 물결도 같다
 * @details 상태가 지난 높이이던 식은 누른 만큼을 걸음마다 속도로 더해 깊이 0.2 m 가 30 Hz 에서 0.62 m, 144 Hz 에서 2.17 m 로 패였다(같은 격자로 셈한 값).
 */
SW_TEST_CASE( WaterRippleMathTest, PressDepthDoesNotDependOnFrameRate )
{
    const Util::PressResult slow = Util::runPress( 30.0f );
    const Util::PressResult fast = Util::runPress( 144.0f );
    SW_EXPECT_NEAR( -0.2f, slow._lowest, 0.02f );
    SW_EXPECT_NEAR( -0.2f, fast._lowest, 0.02f );
    SW_EXPECT_TRUE( slow._leftover > 0.04f ); // 항적이 남았다
    SW_EXPECT_NEAR( slow._leftover, fast._leftover, 0.01f );
}

/** @brief [WaterRippleRendererTest] 창은 텍셀 단위로만 옮기고 시점이 창 가운데에 온다 */
SW_TEST_CASE( WaterRippleRendererTest, WindowSnapsToTexels )
{
    const int32 half = static_cast<int32>( SW_WATER_RIPPLE_SIZE / 2u );
    SW_EXPECT_EQUAL( -half, WaterRippleRendererTestAccess::computeOriginCell( 0.0f ) );
    SW_EXPECT_EQUAL( 1 - half, WaterRippleRendererTestAccess::computeOriginCell( 0.3f ) );   // 0.3 / 0.25 = 1.2 → 텍셀 1
    SW_EXPECT_EQUAL( -1 - half, WaterRippleRendererTestAccess::computeOriginCell( -0.1f ) ); // 음수도 내림이다
    SW_EXPECT_EQUAL( WaterRippleRendererTestAccess::computeOriginCell( 0.26f ), WaterRippleRendererTestAccess::computeOriginCell( 0.49f ) );
}

/** @brief [WaterRippleRendererTest] 원천 세기는 속력 / 다 차는 속력이고, 멈춘 프레임과 순간이동은 0 이다 */
SW_TEST_CASE( WaterRippleRendererTest, SourceStrengthFollowsSpeed )
{
    const WaterWakeDrawData draw = Util::makeSource( 0.5f );
    SW_EXPECT_NEAR( 0.5f, WaterRippleRendererTestAccess::computeSourceStrength( draw, float3{ 0.0f, 0.0f, 0.0f }, 0.25f ), 1.0e-5f ); // 2 m/s ÷ 4 m/s
    SW_EXPECT_NEAR( 1.0f, WaterRippleRendererTestAccess::computeSourceStrength( draw, float3{ 0.0f, 0.0f, 0.0f }, 0.05f ), 1.0e-5f ); // 10 m/s 는 1 에서 멈춘다
    SW_EXPECT_NEAR( 0.0f, WaterRippleRendererTestAccess::computeSourceStrength( draw, float3{ 0.0f, 0.0f, 0.0f }, 0.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, WaterRippleRendererTestAccess::computeSourceStrength( draw, float3{ 100.0f, 0.0f, 0.0f }, 0.25f ), 1.0e-6f );
    // 높이 차는 속력에 들지 않는다(파도에 오르내리는 배).
    SW_EXPECT_NEAR( 0.5f, WaterRippleRendererTestAccess::computeSourceStrength( draw, float3{ 0.0f, 3.0f, 0.0f }, 0.25f ), 1.0e-5f );
}

/** @brief [WaterRippleRendererTest] 처음 본 원천은 누르지 않고 움직인 프레임부터 누른다. 디스패치 전에는 층을 내지 않고, 지원하지 않는 장치는 걸음을 정하지 않는다 */
SW_TEST_CASE( WaterRippleRendererTest, StepIsPlannedOnlyForMovingSources )
{
    WaterRippleRenderer       renderer;
    const IdentityToken       scene = IdentityToken::make();
    vector<WaterWakeDrawData> listSource{ Util::makeSource( 0.0f ) };
    renderer.beginFrame( listSource, scene, float3{}, Util::kStep, true );
    SW_EXPECT_EQUAL( 0u, renderer.getSourceCount() ); // 지난 자리가 없다

    listSource[0] = Util::makeSource( 0.05f ); // 한 걸음에 0.05 m = 3 m/s
    renderer.beginFrame( listSource, scene, float3{}, 2.0f * Util::kStep, true );
    SW_EXPECT_EQUAL( 1u, renderer.getSourceCount() );
    // 텍스처에 아직 값이 없다 — 물 셰이더가 읽지 않게 창이 0 이다.
    SW_EXPECT_NEAR( 0.0f, renderer.makeShaderParams()._w, 1.0e-6f );
    SW_EXPECT_NULL( renderer.findLayerTexture() );
    SW_EXPECT_EQUAL( uint64{ 0 }, renderer.getStepCount().get() );

    listSource[0] = Util::makeSource( 0.1f );
    renderer.beginFrame( listSource, scene, float3{}, 3.0f * Util::kStep, false );
    SW_EXPECT_EQUAL( 0u, renderer.getSourceCount() );
}

/**
 * @brief [WaterRippleRendererTest] 원천이 멈춘 뒤 정한 시간(걸음 수가 아니다) 동안 층이 남고, 그 뒤에 쉰다
 * @details 변이: 걸음 수 600 으로 재면 144 Hz 에서 4.2 초 만에 꺼져 아직 짙은 거품이 튀어 사라진다.
 */
SW_TEST_CASE( WaterRippleRendererTest, RestsAfterSecondsNotSteps )
{
    constexpr float32     kFastStep = 1.0f / 144.0f;
    test::FakeRHIDevice   device;
    WaterRippleRenderer   renderer;
    const ComputePipeline pipeline = Util::makePipeline();
    const IdentityToken   scene    = IdentityToken::make();
    int32                 frame    = 1;
    Util::runFrame( renderer, device, pipeline, scene, 0.0f, static_cast<float32>( frame++ ) * kFastStep );
    Util::runFrame( renderer, device, pipeline, scene, 0.02f, static_cast<float32>( frame++ ) * kFastStep );
    SW_REQUIRE_TRUE( renderer.makeShaderParams()._w == 1.0f );

    const int32 idleFrames = static_cast<int32>( WaterRippleRenderer::kIdleLimit.toSecondsFloat32() * 144.0f );
    for ( int32 step = 0; step < idleFrames - 144; ++step )
    {
        Util::runFrame( renderer, device, pipeline, scene, 0.02f, static_cast<float32>( frame++ ) * kFastStep );
    }
    SW_EXPECT_NEAR( 1.0f, renderer.makeShaderParams()._w, 1.0e-6f ); // 9 초 — 아직 걷는다
    for ( int32 step = 0; step < 288; ++step )
    {
        Util::runFrame( renderer, device, pipeline, scene, 0.02f, static_cast<float32>( frame++ ) * kFastStep );
    }
    SW_EXPECT_NEAR( 0.0f, renderer.makeShaderParams()._w, 1.0e-6f ); // 11 초 — 쉰다
    renderer.release( &device );
}

/** @brief [WaterRippleRendererTest] 씬이 바뀌면 환경 시간이 앞으로만 흘러도 지난 씬의 물결 · 원천 자리를 잇지 않는다 */
SW_TEST_CASE( WaterRippleRendererTest, SceneChangeStartsFromEmptyWater )
{
    test::FakeRHIDevice   device;
    WaterRippleRenderer   renderer;
    const ComputePipeline pipeline = Util::makePipeline();
    const IdentityToken   first    = IdentityToken::make();
    Util::runFrame( renderer, device, pipeline, first, 0.0f, Util::kStep );
    Util::runFrame( renderer, device, pipeline, first, 0.05f, 2.0f * Util::kStep );
    SW_REQUIRE_TRUE( renderer.makeShaderParams()._w == 1.0f );
    SW_EXPECT_EQUAL( uint64{ 1 }, renderer.getStepCount().get() );
    const RHITextureSlot* const pLayer = renderer.findLayerTexture();
    SW_REQUIRE_NOT_NULL( pLayer );
    SW_EXPECT_TRUE( pLayer->_srv != kInvalidDescriptorIndex ); // 물 픽셀이 역할 칸(모든 백엔드)으로 읽는다

    // 같은 키의 원천이 새 씬에서 조금 옮겨 있어도 처음 본 원천이다.
    const IdentityToken second = IdentityToken::make();
    Util::runFrame( renderer, device, pipeline, second, 0.1f, 3.0f * Util::kStep );
    SW_EXPECT_EQUAL( 0u, renderer.getSourceCount() );
    SW_EXPECT_NEAR( 0.0f, renderer.makeShaderParams()._w, 1.0e-6f );
    renderer.release( &device );
}

/** @brief [WaterRippleRendererTest] 디스패치하지 못한 걸음은 창만 옮긴 것이라 다음 프레임이 옛 상태를 잇지 않는다 */
SW_TEST_CASE( WaterRippleRendererTest, DroppedStepRestartsTheLayer )
{
    test::FakeRHIDevice   device;
    WaterRippleRenderer   renderer;
    const ComputePipeline pipeline = Util::makePipeline();
    const IdentityToken   scene    = IdentityToken::make();
    Util::runFrame( renderer, device, pipeline, scene, 0.0f, Util::kStep );
    Util::runFrame( renderer, device, pipeline, scene, 0.05f, 2.0f * Util::kStep );
    SW_REQUIRE_TRUE( renderer.makeShaderParams()._w == 1.0f );

    Util::runFrame( renderer, device, ComputePipeline{}, scene, 0.1f, 3.0f * Util::kStep );
    const vector<WaterWakeDrawData> listSource{ Util::makeSource( 0.15f ) };
    renderer.beginFrame( listSource, scene, float3{}, 4.0f * Util::kStep, true );
    SW_EXPECT_NEAR( 0.0f, renderer.makeShaderParams()._w, 1.0e-6f );
    renderer.release( &device );
}

SW_TEST_FILE_END()

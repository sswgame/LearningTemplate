// 표면 변형 층(nogpu) — 식(surface_deform_math.hlsli, 셰이더와 같은 파일: 도장 모양 · 겹침 · 메우기 · 젖음 · 물결 · 텍스처 인코딩), 층이 정하는 일(SurfaceDeformLayer: 타일 · 창 이동 · 보관 · 물결 걸음, 가짜 장치),
// 씬 서브시스템(SurfaceDeformSubsystem: 붙잡기 · 놓기 · 띠). GPU 가 푼 칸의 값은 시나리오(game.outdoor.surface_deform · surface_footprint · shooter_3d_rainyard)가 되읽어 본다.
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/World/Environment/Surface/SurfaceDeformLayer.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceStampDef.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "shared/surface/surface_deform_math.hlsli"
#include "shared/surface/surface_deform_params.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/World/Environment/Surface/SurfaceDeformLayerTestAccess.h"

SW_TEST_FILE_BEGIN( TestSurfaceDeform )

using namespace sw;
using shadermath::SurfaceDeformMath;
using shadermath::SurfaceDeformPacking;

namespace
{
    struct SurfaceDeformTestUtil
    {
        static constexpr float32 kTick = constant::time::kDefaultFixedStepSeconds;

        using DispatchList = vector<test::FakeRHICommandList::ComputeDispatch>;
        using StampCommand = SurfaceDeformLayer::StampCommand;

        /** @brief 발자국 하나(너비 0.2 · 길이 0.4 · 깊이 0.05 · 테두리 0.01 / 0.05 · 0.01 m/s 로 메워짐). */
        static SurfaceStampDef makePrint()
        {
            SurfaceStampDef def;
            def._shape     = SurfaceStampShape::Print;
            def._size      = float2{ 0.2f, 0.4f };
            def._depth     = 0.05f;
            def._rimHeight = 0.01f;
            def._rimWidth  = 0.05f;
            def._fillSpeed = 0.01f;
            return def;
        }

        /** @brief 지름 1 m · 깊이 0.3 m · 홈 셋 · 초당 2 라디안으로 도는 깔때기. */
        static SurfaceStampDef makeFunnel()
        {
            SurfaceStampDef def;
            def._shape     = SurfaceStampShape::Funnel;
            def._size      = float2{ 1.0f, 0.0f };
            def._depth     = 0.3f;
            def._fillSpeed = 0.5f;
            def._spinSpeed = 2.0f;
            def._armCount  = 3;
            return def;
        }

        /** @brief 도장 @p def 의 중심 기준 자리의 높이입니다. @p length 는 띠가 이번에 찍힌 길이(0 = 도장의 길이)다. */
        static float32 computeHeight( const SurfaceStampDef& def, float32 right, float32 forward, float32 length, float32 phase )
        {
            return SurfaceDeformMath::computeMarkHeight( static_cast<uint32>( def._shape ), right, forward, def._size._x, length > 0.0f ? length : def._size._y, def._depth, def._rimHeight, def._rimWidth,
                                                          static_cast<float32>( def._armCount ), phase );
        }

        /** @brief 칸 수 @p resolution · 한 변 @p extent m 인 층의 크기입니다(깊이 범위 0.1 m, 물결 1 m/s · 높이가 1 초마다 1/e, 보관 1 MB). */
        static SurfaceDeformLayer::Desc makeDesc( uint32 resolution, float32 extent )
        {
            SurfaceDeformLayer::Desc desc;
            desc._resolution      = resolution;
            desc._extent          = extent;
            desc._depthRange      = 0.1f;
            desc._storeByteBudget = 1u << 20;
            desc._rippleSpeed     = 1.0f;
            desc._rippleDamping   = 2.0f;
            return desc;
        }

        static StampCommand makeStamp( const SurfaceStampDef& def, float32 x, float32 z ) { return StampCommand{ def, float2{ x, z }, 0.0f, 0.0f, 0.0f }; }

        static SurfaceRippleDef makeRipple()
        {
            SurfaceRippleDef ripple;
            ripple._depth  = 0.05f;
            ripple._radius = 0.5f;
            return ripple;
        }

        /** @brief 매개변수 표를 푼 컴퓨트 PSO 입니다(가짜 장치라 셰이더는 없다). */
        static ComputePipeline makePipeline()
        {
            ComputePipeline pipeline{};
            pipeline._pso = RHIPipelineStateHandle{ 40 };
            SW_EXPECT_TRUE( ComputeShaderBindings::tryResolve( ShaderBindingLayout::make( {} ), ComputeShaderParameterTable::ofType<SurfaceDeformSimulateShader>(), "test.hlsl", pipeline._bindings ) );
            return pipeline;
        }

        /** @brief 게시한 프레임 @p frameSerial 을 렌더러의 차례(정하기 → 올리기 → 디스패치)로 그리고, 낸 디스패치를 돌려줍니다. */
        static DispatchList draw( SurfaceDeformLayer& layer, test::FakeRHIDevice& device, const ComputePipeline& pipeline, uint64 frameSerial )
        {
            layer.beginFrame( frameSerial, true );
            {
                const RHIUploadPhase phase = RHIUploadPhaseTestAccess::open( device );
                layer.updateRHI( phase );
            }
            test::FakeRHICommandList commands{ 0 };
            layer.simulate( commands, pipeline );
            return commands._listComputeDispatch;
        }

        /** @brief @p deltaTime 만큼 흘린 프레임 하나를 게시하고 그립니다. */
        static DispatchList runFrame( SurfaceDeformLayer& layer, test::FakeRHIDevice& device, const ComputePipeline& pipeline, float32 deltaTime )
        {
            return draw( layer, device, pipeline, layer.publishFrame( deltaTime, span<const StampCommand>{} ) );
        }

        static shadermath::SurfaceDeformRootConstants readConstants( const test::FakeRHICommandList::ComputeDispatch& dispatch )
        {
            shadermath::SurfaceDeformRootConstants constants;
            if ( dispatch._listRootConstant.size() * sizeof( uint32 ) == sizeof( constants ) )
                Memory::copy( &constants, dispatch._listRootConstant.data(), sizeof( constants ) );
            return constants;
        }

        /** @brief 모드 @p mode(SW_SURFACE_DEFORM_MODE_*)의 디스패치 수입니다. */
        static uint32 countDispatches( const DispatchList& listDispatch, uint32 mode )
        {
            uint32 count = 0;
            for ( const test::FakeRHICommandList::ComputeDispatch& dispatch : listDispatch )
            {
                count += readConstants( dispatch )._mode == mode ? 1u : 0u;
            }
            return count;
        }

        /** @brief 타일 디스패치가 푼 타일 수입니다. 타일 디스패치가 없으면 0 입니다. */
        static uint32 countSimulatedTiles( const DispatchList& listDispatch )
        {
            const bool bTiles = listDispatch.empty() == false && readConstants( listDispatch.back() )._mode == SW_SURFACE_DEFORM_MODE_TILES;
            return bTiles ? listDispatch.back()._threadCountZ : 0u;
        }

        /** @brief 셰이더의 물결 차례(누르기 → 걸음)를 같은 식으로 도는 정사각 격자입니다. */
        struct RippleGrid
        {
            static constexpr int32   kSize      = 128;
            static constexpr float32 kTexelSize = 0.125f; // 창 [-8, 8)
            static constexpr float32 kSpeed     = 1.0f;
            static constexpr float32 kDamping   = 2.0f;

            vector<float32> _listCurrent  = vector<float32>( static_cast<size_t>( kSize * kSize ), 0.0f );
            vector<float32> _listPrevious = vector<float32>( static_cast<size_t>( kSize * kSize ), 0.0f );

            static float32 computeCenter( int32 cell ) { return ( static_cast<float32>( cell - kSize / 2 ) + 0.5f ) * kTexelSize; }
            static int32   computeEdge( int32 x, int32 z ) { return MathUtil::min( MathUtil::min( x, z ), MathUtil::min( kSize - 1 - x, kSize - 1 - z ) ); }

            float32 load( int32 x, int32 z ) const { return _listCurrent[static_cast<size_t>( z * kSize + x )]; }
            /** @brief 가운데 줄에서 원점에서 @p distance m 떨어진 칸의 높이입니다. */
            float32 loadAt( float32 distance ) const { return load( kSize / 2 + static_cast<int32>( distance / kTexelSize ), kSize / 2 ); }

            void press( const SurfaceRippleDef& ripple )
            {
                for ( int32 z = 1; z < kSize - 1; ++z )
                {
                    for ( int32 x = 1; x < kSize - 1; ++x )
                    {
                        const size_t  index = static_cast<size_t>( z * kSize + x );
                        const float32 dent  = SurfaceDeformMath::computeRippleDent( computeCenter( x ), computeCenter( z ), ripple._radius, ripple._depth );
                        _listCurrent[index] -= dent;
                        _listPrevious[index] -= dent;
                    }
                }
            }

            /** @brief 고정 시간 하나를 걷고 가장 높은 칸(부호 없이)을 돌려줍니다. */
            float32 advance()
            {
                const float32 neighborScale = SurfaceDeformMath::computeRippleNeighborScale( kTexelSize, kSpeed, kDamping, kTick );
                const float32 previousScale = SurfaceDeformMath::computeRipplePreviousScale( kDamping, kTick );
                const float32 keepScale     = SurfaceDeformMath::computeRippleKeepScale( neighborScale, kDamping, kTick );
                float32       highest       = 0.0f;
                for ( int32 z = 1; z < kSize - 1; ++z )
                {
                    for ( int32 x = 1; x < kSize - 1; ++x )
                    {
                        float32&      previous    = _listPrevious[static_cast<size_t>( z * kSize + x )];
                        const float32 neighborSum = load( x + 1, z ) + load( x - 1, z ) + load( x, z + 1 ) + load( x, z - 1 );
                        previous                  = SurfaceDeformMath::stepRipple( load( x, z ), previous, neighborSum, keepScale, previousScale, neighborScale, static_cast<float32>( computeEdge( x, z ) ) );
                        highest                   = MathUtil::max( highest, MathUtil::abs( previous ) );
                    }
                }
                _listCurrent.swap( _listPrevious );
                return highest;
            }
        };
    };
    using Util   = SurfaceDeformTestUtil;
    using Access = test::SurfaceDeformLayerTestAccess;
} // namespace

/**
 * @brief [SurfaceDeformMathTest] 발자국은 가운데가 깊이만큼 꺼지고 가장자리 바깥에 테두리가 솟으며, 도장 밖은 0 이다 — 앞뒤(길이)가 좌우(너비)보다 길다
 */
SW_TEST_CASE( SurfaceDeformMathTest, PrintSinksInsideAndRaisesItsRim )
{
    const SurfaceStampDef def = Util::makePrint();
    SW_EXPECT_NEAR( -0.05f, Util::computeHeight( def, 0.0f, 0.0f, 0.0f, 0.0f ), 1.0e-6f );
    SW_EXPECT_TRUE( Util::computeHeight( def, 0.0f, 0.15f, 0.0f, 0.0f ) < 0.0f );           // 길이 안(반 길이 0.2)
    SW_EXPECT_TRUE( Util::computeHeight( def, 0.15f, 0.0f, 0.0f, 0.0f ) >= 0.0f );          // 너비 밖(반 너비 0.1)
    SW_EXPECT_NEAR( 0.01f, Util::computeHeight( def, 0.125f, 0.0f, 0.0f, 0.0f ), 1.0e-4f ); // 테두리 가운데(가장자리 + 폭 절반)
    SW_EXPECT_NEAR( 0.0f, Util::computeHeight( def, 1.0f, 1.0f, 0.0f, 0.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.2f + 0.05f, def.computeInfluenceRadius( 0.0f ), 1.0e-6f );
}

/**
 * @brief [SurfaceDeformMathTest] 띠는 두 점 사이 길이 전체를 같은 깊이로 꺼뜨리고, 깔때기는 가운데가 가장 깊고 홈이 회전(phase)에 따라 옮겨 간다
 */
SW_TEST_CASE( SurfaceDeformMathTest, TrailCoversItsLengthAndFunnelGroovesTurn )
{
    SurfaceStampDef trail;
    trail._shape     = SurfaceStampShape::Trail;
    trail._size      = float2{ 0.3f, 0.3f };
    trail._depth     = 0.04f;
    trail._fillSpeed = 0.01f;
    SW_EXPECT_NEAR( -0.04f, Util::computeHeight( trail, 0.0f, 0.9f, 2.0f, 0.0f ), 1.0e-6f ); // 길이 2 m 띠의 끝 가까이도 바닥이다
    SW_EXPECT_NEAR( 0.0f, Util::computeHeight( trail, 0.0f, 1.3f, 2.0f, 0.0f ), 1.0e-6f );   // 끝(1.0) + 반 너비(0.15) 밖

    const SurfaceStampDef funnel = Util::makeFunnel();
    const float32         center = Util::computeHeight( funnel, 0.0f, 0.0f, 0.0f, 0.0f );
    const float32         middle = Util::computeHeight( funnel, 0.25f, 0.0f, 0.0f, 0.0f );
    SW_EXPECT_NEAR( -0.3f, center, 1.0e-6f );
    SW_EXPECT_TRUE( center < middle && middle < 0.0f );
    SW_EXPECT_NEAR( 0.0f, Util::computeHeight( funnel, 0.6f, 0.0f, 0.0f, 0.0f ), 1.0e-6f );
    // 같은 자리라도 홈이 돌면 깊이가 바뀐다(돌지 않으면 같다).
    const float32 turned = Util::computeHeight( funnel, 0.25f, 0.0f, 0.0f, 0.5f );
    SW_EXPECT_TRUE( MathUtil::abs( turned - middle ) > 1.0e-3f );
}

/**
 * @brief [SurfaceDeformMathTest] 겹친 자국은 더 깊은 쪽만 남고 테두리는 꺼진 칸을 메우지 않는다. 메우기 · 마름은 시간을 나눠도 같고 0 에서 멈춘다
 */
SW_TEST_CASE( SurfaceDeformMathTest, DeeperMarksWinAndCellsRecoverToFlat )
{
    SW_EXPECT_TRUE( SurfaceDeformMath::isHeightReplaced( -0.03f, -0.05f ) );
    SW_EXPECT_FALSE( SurfaceDeformMath::isHeightReplaced( -0.05f, -0.03f ) );
    SW_EXPECT_FALSE( SurfaceDeformMath::isHeightReplaced( -0.05f, 0.01f ) ); // 옆 발자국의 테두리
    SW_EXPECT_TRUE( SurfaceDeformMath::isHeightReplaced( 0.0f, 0.01f ) );
    SW_EXPECT_FALSE( SurfaceDeformMath::isHeightReplaced( 0.02f, 0.01f ) );

    SW_EXPECT_NEAR( -0.03f, SurfaceDeformMath::recoverHeight( -0.05f, 0.01f, 2.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( SurfaceDeformMath::recoverHeight( -0.05f, 0.01f, 2.0f ), SurfaceDeformMath::recoverHeight( SurfaceDeformMath::recoverHeight( -0.05f, 0.01f, 0.5f ), 0.01f, 1.5f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, SurfaceDeformMath::recoverHeight( -0.05f, 0.01f, 6.0f ), 0.0f );
    SW_EXPECT_NEAR( 0.0f, SurfaceDeformMath::recoverHeight( 0.01f, 0.01f, 2.0f ), 0.0f );
    SW_EXPECT_NEAR( 0.5f, SurfaceDeformMath::dryWetness( 1.0f, 0.5f, 1.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, SurfaceDeformMath::dryWetness( 1.0f, 0.5f, 3.0f ), 0.0f );

    SW_EXPECT_NEAR( 0.8f, SurfaceDeformMath::computeWetPrint( 0.0f, 0.0f, 0.6f, 0.6f, 0.8f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, SurfaceDeformMath::computeWetPrint( 0.31f, 0.0f, 0.6f, 0.6f, 0.8f ), 1.0e-6f );
}

/**
 * @brief [SurfaceDeformMathTest] 텍스처 인코딩 — 평평하고 마른 땅은 흰색, 범위만큼 꺼지면 R = 0 · 솟으면 G = 0 · 젖으면 B = 0, 물결은 A = 0.5 가 잔잔한 수면이다. 범위를 넘으면 범위에 붙는다
 */
SW_TEST_CASE( SurfaceDeformMathTest, ChannelsEncodeFlatAsWhite )
{
    constexpr float32 kRange = 0.1f;
    SW_EXPECT_NEAR( 1.0f, SurfaceDeformPacking::encodeSink( 0.0f, kRange ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, SurfaceDeformPacking::encodeSink( -kRange, kRange ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, SurfaceDeformPacking::encodeSink( -0.2f, kRange ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, SurfaceDeformPacking::encodeSink( 0.05f, kRange ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, SurfaceDeformPacking::encodeRise( -0.05f, kRange ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, SurfaceDeformPacking::encodeRise( kRange, kRange ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, SurfaceDeformPacking::encodeWetness( 0.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, SurfaceDeformPacking::encodeWetness( 1.0f ), 1.0e-6f );
    SW_EXPECT_NEAR( 128.0f / 255.0f, SurfaceDeformPacking::encodeRipple( 0.0f, kRange ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, SurfaceDeformPacking::encodeRipple( -kRange, kRange ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, SurfaceDeformPacking::encodeRipple( kRange, kRange ), 1.0e-6f );
}

/**
 * @brief [SurfaceDeformMathTest] 수면을 누르면 가운데가 꺼지고 둘레가 솟으며, 그 자국이 물결 속도로 고리가 되어 퍼지고(고리가 닿지 않은 먼 칸은 0 그대로), 잦아들면 남는 칸이 없다
 * @details 변이: 잔값 문턱이 커 고리 앞머리가 오르기 전에 0 으로 붙으면 고리가 누른 자리에 서서 1 m 둘레가 0 으로 남는다.
 *          누르는 모양의 부피가 0 이 아니면 남는 부피가 확산으로 퍼져 10 초 뒤에도 수면이 꺼져 있다.
 */
SW_TEST_CASE( SurfaceDeformMathTest, RipplePressSpreadsAsARingAndDiesDown )
{
    SW_REQUIRE_TRUE( SurfaceDeformMath::computeRippleStepCount( Util::RippleGrid::kTexelSize, Util::RippleGrid::kSpeed, Util::kTick ) == 1.0f );
    Util::RippleGrid grid;
    grid.press( Util::makeRipple() );
    SW_EXPECT_TRUE( grid.loadAt( 0.0f ) < -0.03f );       // 가운데는 꺼진다
    SW_EXPECT_TRUE( grid.loadAt( 0.4f ) > 0.0f );         // 바깥 절반은 솟는다(부피 0)
    SW_EXPECT_NEAR( 0.0f, grid.loadAt( 1.0f ), 1.0e-6f ); // 반지름 밖은 그대로다

    // 1 초 뒤: 고리가 1 m 둘레에 와 있고 가운데는 거의 돌아왔다. 6 m 자리에는 아직 닿지 않았다.
    for ( uint32 tick = 0; tick < 60; ++tick )
    {
        (void)grid.advance();
    }
    float32 ringHeight = 0.0f;
    for ( const float32 distance : { 0.75f, 1.0f, 1.25f } )
    {
        ringHeight = MathUtil::max( ringHeight, MathUtil::abs( grid.loadAt( distance ) ) );
    }
    SW_EXPECT_TRUE( ringHeight > 5.0e-4f );
    SW_EXPECT_TRUE( MathUtil::abs( grid.loadAt( 0.0f ) ) < 0.01f );
    SW_EXPECT_NEAR( 0.0f, grid.loadAt( 6.0f ), 1.0e-6f );

    // 잦아듦: 10 초 안에 수면이 통째로 0 이 된다.
    float32 highest = 1.0f;
    for ( uint32 tick = 0; tick < 600 && highest > 0.0f; ++tick )
    {
        highest = grid.advance();
    }
    SW_EXPECT_NEAR( 0.0f, highest, 0.0f );
}

/**
 * @brief [SurfaceDeformMathTest] 칸 크기가 풀 수 없는 물결 속도는 걸음 수 상한을 넘는 수로 답한다(표가 읽기 오류로 거른다). 속도 0 은 끄는 값이라 0 이다
 */
SW_TEST_CASE( SurfaceDeformMathTest, RippleSpeedBeyondTheTexelSizeExceedsTheStepLimit )
{
    SW_EXPECT_NEAR( 1.0f, SurfaceDeformMath::computeRippleStepCount( 20.0f / 640.0f, 0.8f, Util::kTick ), 0.0f ); // 엔진 표의 값
    SW_EXPECT_NEAR( 0.0f, SurfaceDeformMath::computeRippleStepCount( 20.0f / 640.0f, 0.0f, Util::kTick ), 0.0f );
    SW_EXPECT_TRUE( SurfaceDeformMath::computeRippleStepCount( 1.0f / 2048.0f, 0.8f, Util::kTick ) > shadermath::kSurfaceRippleMaxStepCount );
}

/**
 * @brief [SurfaceDeformLayerTest] 처음에는 창 전체를 쓰고, 그 뒤로는 자국이 남은 타일만 푼다(사이 타일은 풀지 않는다). 다 메워지면 그 타일을 한 번 평평하게 쓰고 일이 없다
 * @details 변이: 자국을 감싸는 사각형 하나로 풀면 창 대각선의 자국 둘이 타일 16 개를 프레임마다 풀게 한다.
 */
SW_TEST_CASE( SurfaceDeformLayerTest, OnlyTilesWithMarksAreSimulated )
{
    test::FakeRHIDevice   device;
    const ComputePipeline pipeline = Util::makePipeline();
    SurfaceDeformLayer    layer{ Util::makeDesc( 128, 4.0f ), float2{} }; // 타일(32 칸) 1 m, 창 [-2, 2) — 4 × 4 타일
    SW_EXPECT_NULL( layer.findLayerTexture() );
    SW_EXPECT_NEAR( 0.0f, layer.makeShaderParams()._z, 0.0f ); // 푼 적이 없는 텍스처를 셰이더가 읽지 않는다

    // 타일 가운데에 찍는다(닿는 반경 0.25 m 가 타일 하나 안이다). 창 밖 도장은 타일을 잡지 않는다.
    const SurfaceStampDef def = Util::makePrint();
    layer.stamp( Util::makeStamp( def, -1.5f, -1.5f ) );
    layer.stamp( Util::makeStamp( def, 1.5f, 1.5f ) );
    layer.stamp( Util::makeStamp( def, 50.0f, 0.0f ) );
    SW_EXPECT_EQUAL( 16u, Util::countSimulatedTiles( Util::runFrame( layer, device, pipeline, 0.1f ) ) );
    SW_EXPECT_EQUAL( 2u, Access::countTiles( layer ) );
    SW_EXPECT_NOT_NULL( Access::findTile( layer, -2, -2 ) );
    SW_EXPECT_NOT_NULL( Access::findTile( layer, 1, 1 ) );
    SW_EXPECT_NOT_NULL( layer.findLayerTexture() );
    SW_EXPECT_NEAR( -2.0f, layer.makeShaderParams()._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.25f, layer.makeShaderParams()._z, 1.0e-6f );

    SW_EXPECT_EQUAL( 2u, Util::countSimulatedTiles( Util::runFrame( layer, device, pipeline, 1.0f ) ) ); // 깊이 0.05 m · 0.01 m/s — 아직 남는다
    SW_EXPECT_EQUAL( 2u, Access::countTiles( layer ) );
    SW_EXPECT_EQUAL( 2u, Util::countSimulatedTiles( Util::runFrame( layer, device, pipeline, 5.0f ) ) );
    SW_EXPECT_EQUAL( 0u, Access::countTiles( layer ) );
    SW_EXPECT_TRUE( Util::runFrame( layer, device, pipeline, 1.0f ).empty() );
    layer.releaseRHI( &device );
}

/**
 * @brief [SurfaceDeformLayerTest] 작업 버퍼는 셰이더가 읽는 차례다 — 타일마다 (창 칸, 풀 번호, 새 타일) · (흐른 시간, 첫 자국, 자국 수), 자국마다 자리 · 크기 · 종류 · 나이
 */
SW_TEST_CASE( SurfaceDeformLayerTest, JobElementsFollowTheShaderLayout )
{
    test::FakeRHIDevice   device;
    const ComputePipeline pipeline = Util::makePipeline();
    SurfaceDeformLayer    layer{ Util::makeDesc( 64, 8.0f ), float2{} }; // 칸 0.125 m, 창 [-4, 4) — 2 × 2 타일
    layer.stamp( Util::makeStamp( Util::makePrint(), 1.0f, 2.0f ) );
    SW_EXPECT_TRUE( layer.printWet( float2{ 1.5f, 2.5f }, 0.0f, float2{ 0.6f, 0.4f }, 2.0f, 0.5f ) );
    SW_EXPECT_FALSE( layer.printWet( float2{ 1.5f, 2.5f }, 0.0f, float2{ 0.6f, 0.4f }, 0.0f, 0.5f ) );
    SW_REQUIRE_EQUAL( 4u, Util::countSimulatedTiles( Util::runFrame( layer, device, pipeline, 0.5f ) ) );

    const vector<float4>& listElement   = Access::getJobElements( layer );
    const size_t          firstMark  = 4u * SW_SURFACE_JOB_TILE_ELEMENTS;
    const size_t          secondMark = firstMark + SW_SURFACE_JOB_MARK_ELEMENTS;
    SW_REQUIRE_EQUAL( secondMark + SW_SURFACE_JOB_MARK_ELEMENTS, listElement.size() );
    SW_EXPECT_NEAR( 32.0f, listElement[0]._x, 0.0f ); // 타일 (0, 0) 의 첫 칸은 창의 32 번째 칸이다
    SW_EXPECT_NEAR( 0.0f, listElement[0]._z, 0.0f );
    SW_EXPECT_NEAR( 1.0f, listElement[0]._w, 0.0f );
    SW_EXPECT_NEAR( 0.5f, listElement[1]._x, 1.0e-6f );
    SW_EXPECT_NEAR( static_cast<float32>( firstMark ), listElement[1]._y, 0.0f );
    SW_EXPECT_NEAR( 2.0f, listElement[1]._z, 0.0f );
    SW_EXPECT_NEAR( -1.0f, listElement[2]._z, 0.0f ); // 자국 없는 타일은 풀 번호가 없다

    SW_EXPECT_NEAR( 5.0f, listElement[firstMark]._x, 1.0e-5f ); // 창 최소(-4)에서 잰 자리
    SW_EXPECT_NEAR( 6.0f, listElement[firstMark]._y, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, listElement[firstMark]._w, 1.0e-6f ); // 요 0 은 +Z 앞
    SW_EXPECT_NEAR( 0.05f, listElement[firstMark + 1]._z, 1.0e-6f );
    SW_EXPECT_NEAR( static_cast<float32>( SW_SURFACE_MARK_PRINT ), listElement[firstMark + 3]._x, 0.0f );
    SW_EXPECT_NEAR( 0.5f, listElement[firstMark + 3]._y, 1.0e-6f ); // 게시하기 전에 찍혀 그 프레임만큼 나이를 먹었다
    SW_EXPECT_NEAR( 1.0f, listElement[secondMark + 1]._z, 1.0e-6f ); // 젖음은 1 에서 잘린다
    SW_EXPECT_NEAR( static_cast<float32>( SW_SURFACE_MARK_WET ), listElement[secondMark + 3]._x, 0.0f );
    layer.releaseRHI( &device );
}

/**
 * @brief [SurfaceDeformLayerTest] 창을 벗어난 자국은 풀에 남았다가 창이 돌아오면 그동안 흐른 시간만큼 메워지고, 예산이 0 이면 버린다. 월드 원점이 옮겨 가도 따라간다
 * @details 변이: 되살린 타일의 흐른 시간을 이번 프레임만으로 두면 밖에 있던 2 초가 메워지지 않는다.
 */
SW_TEST_CASE( SurfaceDeformLayerTest, MarksOutsideTheWindowComeBackWithinTheBudget )
{
    for ( const uint32 budget : { 1u << 20, 0u } )
    {
        test::FakeRHIDevice      device;
        const ComputePipeline    pipeline = Util::makePipeline();
        SurfaceDeformLayer::Desc desc     = Util::makeDesc( 64, 8.0f ); // 타일 4 m, 창 [-4, 4)
        desc._storeByteBudget             = budget;
        SurfaceDeformLayer layer{ desc, float2{} };
        layer.stamp( Util::makeStamp( Util::makePrint(), 1.0f, 1.0f ) );
        (void)Util::runFrame( layer, device, pipeline, 0.5f );
        SW_REQUIRE_EQUAL( 1u, Access::countTiles( layer ) );

        layer.moveWindow( float2{ 100.0f, 0.0f } );
        layer.applyWorldOffset( 16.0f, 0.0f );
        SW_EXPECT_EQUAL( 4u, Util::countSimulatedTiles( Util::runFrame( layer, device, pipeline, 2.0f ) ) ); // 옮긴 창을 통째로 쓴다 — 밖의 타일은 풀지 않는다
        SW_EXPECT_EQUAL( budget > 0 ? 1u : 0u, Access::countTiles( layer ) );

        layer.moveWindow( float2{ 16.0f, 0.0f } );
        SW_EXPECT_EQUAL( 4u, Util::countSimulatedTiles( Util::runFrame( layer, device, pipeline, 0.0f ) ) );
        SW_EXPECT_NEAR( 12.0f, layer.makeShaderParams()._x, 1.0e-5f );
        const vector<float4>& listElement = Access::getJobElements( layer );
        SW_REQUIRE_TRUE( listElement.size() >= SW_SURFACE_JOB_TILE_ELEMENTS );
        SW_EXPECT_NEAR( budget > 0 ? 0.0f : -1.0f, listElement[0]._z, 0.0f );
        SW_EXPECT_NEAR( 0.0f, listElement[0]._w, 0.0f );
        SW_EXPECT_NEAR( budget > 0 ? 2.0f : 0.0f, listElement[1]._x, 1.0e-5f );
        layer.releaseRHI( &device );
    }
}

/**
 * @brief [SurfaceDeformLayerTest] 보관 예산을 넘으면 가장 오래전에 벗어난 타일부터 버린다
 */
SW_TEST_CASE( SurfaceDeformLayerTest, StoreBudgetDropsTheOldestTiles )
{
    test::FakeRHIDevice      device;
    const ComputePipeline    pipeline = Util::makePipeline();
    SurfaceDeformLayer::Desc desc     = Util::makeDesc( 64, 8.0f );
    desc._storeByteBudget             = SW_SURFACE_TILE_SIZE * SW_SURFACE_TILE_SIZE * SW_SURFACE_TEXEL_FLOATS * static_cast<uint32>( sizeof( float32 ) ); // 타일 하나
    SurfaceDeformLayer layer{ desc, float2{} };
    layer.stamp( Util::makeStamp( Util::makePrint(), 1.0f, 1.0f ) ); // 타일 (0, 0)
    (void)Util::runFrame( layer, device, pipeline, 0.1f );
    layer.moveWindow( float2{ 40.0f, 0.0f } );
    layer.stamp( Util::makeStamp( Util::makePrint(), 41.0f, 1.0f ) ); // 타일 (10, 0)
    (void)Util::runFrame( layer, device, pipeline, 0.1f );
    SW_EXPECT_NOT_NULL( Access::findTile( layer, 0, 0 ) );
    SW_EXPECT_NOT_NULL( Access::findTile( layer, 10, 0 ) );
    layer.moveWindow( float2{ 80.0f, 0.0f } );
    (void)Util::runFrame( layer, device, pipeline, 0.1f );
    SW_EXPECT_NULL( Access::findTile( layer, 0, 0 ) );
    SW_EXPECT_NOT_NULL( Access::findTile( layer, 10, 0 ) );
    layer.releaseRHI( &device );
}

/**
 * @brief [SurfaceDeformLayerTest] 칸의 배수가 아닌 월드 원점 이동이 거듭돼도 창과 자국이 함께 따라간다
 * @details 칸은 0.125 m 이고 0.05 m(0.4 칸)씩 열 번 옮긴다. 변이: 이동을 칸으로 반올림하면 이동마다 0 칸이 되어 자국이 제자리에 남는다.
 */
SW_TEST_CASE( SurfaceDeformLayerTest, RepeatedSubTexelOriginShiftsDoNotDrift )
{
    test::FakeRHIDevice   device;
    const ComputePipeline pipeline = Util::makePipeline();
    SurfaceDeformLayer    layer{ Util::makeDesc( 64, 8.0f ), float2{} };
    layer.stamp( Util::makeStamp( Util::makePrint(), 1.0f, 1.0f ) );
    (void)Util::runFrame( layer, device, pipeline, 0.1f );
    SW_REQUIRE_EQUAL( size_t{ 1 }, Access::getMarks( layer ).size() );
    const float64 place = Access::getMarks( layer )[0]._centerX;
    for ( uint32 step = 0; step < 10; ++step )
    {
        layer.applyWorldOffset( 0.05f, 0.0f );
    }
    SW_EXPECT_NEAR( 0.5f, layer.getWindowCenter()._x, 1.0e-5f );
    layer.stamp( Util::makeStamp( Util::makePrint(), 1.5f, 1.0f ) ); // 옮겨 간 앞 자국의 월드 자리
    (void)Util::runFrame( layer, device, pipeline, 0.1f );
    SW_EXPECT_NEAR( -3.5f, layer.makeShaderParams()._x, 1.0e-5f );
    SW_REQUIRE_EQUAL( size_t{ 1 }, Access::getMarks( layer ).size() );
    SW_EXPECT_NEAR( static_cast<float32>( place ), static_cast<float32>( Access::getMarks( layer )[0]._centerX ), 1.0e-5f );
    SW_EXPECT_EQUAL( 1u, Access::countTiles( layer ) );
    layer.releaseRHI( &device );
}

/**
 * @brief [SurfaceDeformLayerTest] PSO 가 서기 전에 받은 자국은 버리지 않는다 — 정한 것은 남아 PSO 가 선 뒤 나가고, 그사이 새로 받은 것은 그다음 프레임에 한 번에 풀린다
 */
SW_TEST_CASE( SurfaceDeformLayerTest, MarksWaitForThePipeline )
{
    test::FakeRHIDevice   device;
    const ComputePipeline pipeline = Util::makePipeline();
    SurfaceDeformLayer    layer{ Util::makeDesc( 64, 8.0f ), float2{} };
    layer.stamp( Util::makeStamp( Util::makePrint(), 1.0f, 1.0f ) );
    SW_EXPECT_TRUE( Util::runFrame( layer, device, ComputePipeline{}, 0.1f ).empty() );
    SW_EXPECT_NULL( layer.findLayerTexture() );
    layer.stamp( Util::makeStamp( Util::makePrint(), -2.0f, -2.0f ) );
    SW_EXPECT_EQUAL( 4u, Util::countSimulatedTiles( Util::runFrame( layer, device, pipeline, 0.1f ) ) );
    SW_EXPECT_EQUAL( 1u, Access::countTiles( layer ) );
    SW_EXPECT_NOT_NULL( layer.findLayerTexture() );
    SW_EXPECT_EQUAL( 2u, Util::countSimulatedTiles( Util::runFrame( layer, device, pipeline, 0.1f ) ) );
    SW_EXPECT_EQUAL( 2u, Access::countTiles( layer ) );
    layer.releaseRHI( &device );
}

/**
 * @brief [SurfaceDeformLayerTest] 장치가 내려가면 층은 비고, 다음 프레임이 창 전체를 새로 쓴다
 */
SW_TEST_CASE( SurfaceDeformLayerTest, ReleasedDeviceStartsFromAnEmptyLayer )
{
    test::FakeRHIDevice   device;
    const ComputePipeline pipeline = Util::makePipeline();
    SurfaceDeformLayer    layer{ Util::makeDesc( 64, 8.0f ), float2{} };
    layer.stamp( Util::makeStamp( Util::makePrint(), 1.0f, 1.0f ) );
    (void)Util::runFrame( layer, device, pipeline, 0.1f );
    layer.releaseRHI( &device );
    SW_EXPECT_NULL( layer.findLayerTexture() );
    SW_EXPECT_EQUAL( 0u, Access::countTiles( layer ) );
    SW_EXPECT_EQUAL( 4u, Util::countSimulatedTiles( Util::runFrame( layer, device, pipeline, 0.1f ) ) );
    layer.releaseRHI( &device );
}

/**
 * @brief [SurfaceDeformLayerTest] 물결은 프레임을 어떻게 나눠도 같은 수의 고정 시간 걸음으로 풀고, 아주 긴 프레임은 상한(8 틱)까지만 걷는다
 */
SW_TEST_CASE( SurfaceDeformLayerTest, RippleStepsDoNotDependOnTheFrameLength )
{
    struct FrameSplit
    {
        uint32  _frameCount;
        float32 _deltaTime;
    };
    for ( const FrameSplit& split : { FrameSplit{ 8, Util::kTick }, FrameSplit{ 4, 2.0f * Util::kTick }, FrameSplit{ 1, 1.0f } } )
    {
        test::FakeRHIDevice   device;
        const ComputePipeline pipeline = Util::makePipeline();
        SurfaceDeformLayer    layer{ Util::makeDesc( 64, 8.0f ), float2{} };
        SW_REQUIRE_TRUE( layer.pressRipple( Util::makeRipple(), float2{} ) );
        uint32 prepareCount = 0;
        uint32 stepCount    = 0;
        for ( uint32 frame = 0; frame < split._frameCount; ++frame )
        {
            const Util::DispatchList listDispatch = Util::runFrame( layer, device, pipeline, split._deltaTime );
            prepareCount += Util::countDispatches( listDispatch, SW_SURFACE_DEFORM_MODE_RIPPLE_PREPARE );
            stepCount += Util::countDispatches( listDispatch, SW_SURFACE_DEFORM_MODE_RIPPLE_STEP );
            SW_EXPECT_EQUAL( 4u, Util::countSimulatedTiles( listDispatch ) ); // 물결이 이는 동안은 창 전체의 텍스처를 쓴다
        }
        SW_EXPECT_EQUAL( 1u, prepareCount );
        SW_EXPECT_EQUAL( 8u, stepCount );
        layer.releaseRHI( &device );
    }
}

/**
 * @brief [SurfaceDeformLayerTest] 물결은 새로 일 때만 앞 상태를 버리고, 창이 옮겨 가면 옮긴 칸 수를 넘기며, 보이지 않게 잦아들면 텍스처를 한 번 지우고 일하지 않는다
 */
SW_TEST_CASE( SurfaceDeformLayerTest, RippleFollowsTheWindowAndRestsWhenCalm )
{
    test::FakeRHIDevice   device;
    const ComputePipeline pipeline = Util::makePipeline();
    SurfaceDeformLayer    layer{ Util::makeDesc( 64, 8.0f ), float2{} };
    SW_EXPECT_FALSE( layer.pressRipple( Util::makeRipple(), float2{ 50.0f, 0.0f } ) ); // 창 밖
    SW_REQUIRE_TRUE( layer.pressRipple( Util::makeRipple(), float2{} ) );
    const Util::DispatchList listFirst = Util::runFrame( layer, device, pipeline, Util::kTick );
    SW_REQUIRE_FALSE( listFirst.empty() );
    SW_EXPECT_EQUAL( 1u, Util::readConstants( listFirst.front() )._reset );
    SW_EXPECT_EQUAL( 1u, Util::readConstants( listFirst.front() )._pressCount );

    layer.moveWindow( float2{ 2.0f, 0.0f } );
    const Util::DispatchList listMoved = Util::runFrame( layer, device, pipeline, Util::kTick );
    SW_REQUIRE_FALSE( listMoved.empty() );
    const shadermath::SurfaceDeformRootConstants moved = Util::readConstants( listMoved.front() );
    SW_EXPECT_EQUAL( SW_SURFACE_DEFORM_MODE_RIPPLE_PREPARE, moved._mode );
    SW_EXPECT_EQUAL( 0u, moved._reset );
    SW_EXPECT_EQUAL( 0u, moved._pressCount );
    SW_EXPECT_EQUAL( 16, moved._shiftX );
    SW_EXPECT_EQUAL( 0, moved._shiftZ );

    // 깊이 0.05 m 가 0.5 mm 까지 낮아지는 데 ln( 100 ) × 2 / 2 초(276.3 틱)가 든다.
    uint32 frameCount = 2;
    while ( Util::runFrame( layer, device, pipeline, Util::kTick ).empty() == false && frameCount < 600 )
    {
        ++frameCount;
    }
    SW_EXPECT_TRUE( 276 <= frameCount && frameCount <= 282 );

    // 잔잔해진 뒤 다시 누르면 새 물결이다.
    SW_REQUIRE_TRUE( layer.pressRipple( Util::makeRipple(), float2{ 2.0f, 0.0f } ) );
    const Util::DispatchList listAgain = Util::runFrame( layer, device, pipeline, 0.0f ); // 시간이 멈춰 있어도 눌린 자국은 보인다
    SW_REQUIRE_EQUAL( size_t{ 2 }, listAgain.size() );
    SW_EXPECT_EQUAL( 1u, Util::readConstants( listAgain.front() )._reset );
    SW_EXPECT_EQUAL( 1u, Util::readConstants( listAgain.back() )._rippleOn );
    layer.releaseRHI( &device );
}

/**
 * @brief [SurfaceDeformLayerTest] 물결을 끈 표(속도 0)는 물결을 받지 않는다
 */
SW_TEST_CASE( SurfaceDeformLayerTest, RippleIsOffAtZeroSpeed )
{
    SurfaceDeformLayer::Desc desc = Util::makeDesc( 64, 8.0f );
    desc._rippleSpeed             = 0.0f;
    SurfaceDeformLayer layer{ desc, float2{} };
    SW_EXPECT_FALSE( layer.pressRipple( Util::makeRipple(), float2{} ) );
}

/**
 * @brief [SurfaceDeformSystemTest] 붙잡은 도장은 프레임마다 다시 찍혀 메워지지 않고 홈이 돌며, 놓으면 자기 속도로 메워진다 — 씬을 비운 뒤 옛 핸들로 옮기기는 거짓이다
 */
SW_TEST_CASE( SurfaceDeformSystemTest, HeldStampStaysUntilReleased )
{
    GameObjectManager       manager;
    SurfaceDeformSubsystem& deform = manager.getSubsystem<SurfaceDeformSubsystem>();
    const SurfaceStampDef   funnel = Util::makeFunnel();
    if constexpr ( build::kWithClientCode == false )
    {
        // 변형은 보이는 것만이다 — 전용 서버는 층을 두지 않아 도장을 받지 않는다(SurfaceDeformSubsystem::ensureLayer).
        SW_EXPECT_FALSE( deform.addPersistentStamp( funnel, float3{ 3.0f, 0.0f, -2.0f }, 0.0f ).isValid() );
        SW_EXPECT_EQUAL( 0u, deform.getPersistentStampCount() );
        return;
    }
    test::FakeRHIDevice      device;
    const ComputePipeline    pipeline = Util::makePipeline();
    const SurfaceStampHandle handle   = deform.addPersistentStamp( funnel, float3{ 3.0f, 0.0f, -2.0f }, 0.0f );
    SW_REQUIRE_TRUE( handle.isValid() );
    SW_EXPECT_EQUAL( 1u, deform.getPersistentStampCount() );
    const auto runFrames = [&]( uint32 frameCount )
    {
        SurfaceDeformBinding binding;
        for ( uint32 frame = 0; frame < frameCount; ++frame )
        {
            binding = test::SurfaceDeformSubsystemTestAccess::advance( manager, Util::kTick );
            if ( binding._pLayer != nullptr )
                (void)Util::draw( *binding._pLayer, device, pipeline, binding._frameSerial );
        }
        return binding._pLayer;
    };
    // 2 초 지나도(메움 0.5 m/s 면 0.6 초에 평평) 붙잡은 깔때기는 다시 찍힌다. 홈은 2 라디안/초로 4 라디안 돌았다.
    const shared_ptr<SurfaceDeformLayer> pLayer = runFrames( 120 );
    SW_REQUIRE_NOT_NULL( pLayer );
    SW_REQUIRE_EQUAL( size_t{ 1 }, Access::getMarks( *pLayer ).size() );
    const SurfaceDeformLayer::Mark& held = Access::getMarks( *pLayer )[0];
    SW_EXPECT_EQUAL( SW_SURFACE_MARK_FUNNEL, held._type );
    SW_EXPECT_NEAR( 3.0f, static_cast<float32>( held._centerX ), 1.0e-5f );
    SW_EXPECT_NEAR( 4.0f, held._phase, 1.0e-2f );
    SW_EXPECT_TRUE( Access::countTiles( *pLayer ) > 0 );
    SW_EXPECT_TRUE( deform.movePersistentStamp( handle, float3{ 3.5f, 0.0f, -2.0f }, 0.0f ) );

    deform.removePersistentStamp( handle );
    SW_EXPECT_EQUAL( 0u, deform.getPersistentStampCount() );
    SW_EXPECT_FALSE( deform.movePersistentStamp( handle, float3{ 3.0f, 0.0f, -2.0f }, 0.0f ) );
    (void)runFrames( 60 );
    SW_EXPECT_EQUAL( 0u, Access::countTiles( *pLayer ) ); // 0.3 m · 0.5 m/s → 0.6 초

    const SurfaceStampHandle again = deform.addPersistentStamp( funnel, float3{ 3.0f, 0.0f, -2.0f }, 0.0f );
    deform.onSceneCleared();
    SW_EXPECT_FALSE( deform.movePersistentStamp( again, float3{ 3.0f, 0.0f, -2.0f }, 0.0f ) );
    SW_EXPECT_EQUAL( 0u, deform.getStampCount() );
    SW_EXPECT_NULL( test::SurfaceDeformSubsystemTestAccess::advance( manager, Util::kTick )._pLayer.get() );
    pLayer->releaseRHI( &device );
}

/**
 * @brief [SurfaceDeformSystemTest] 띠는 두 점 사이 땅 전체를 찍는다 — 가운데에 놓이고 길이가 두 점 사이 거리이며 앞이 나아간 쪽이다
 */
SW_TEST_CASE( SurfaceDeformSystemTest, SegmentStampsTheGroundBetweenItsEnds )
{
    GameObjectManager       manager;
    SurfaceDeformSubsystem& deform = manager.getSubsystem<SurfaceDeformSubsystem>();
    SurfaceStampDef         wheel;
    wheel._shape     = SurfaceStampShape::Trail;
    wheel._size      = float2{ 0.2f, 0.2f };
    wheel._depth     = 0.03f;
    wheel._fillSpeed = 0.01f;
    deform.applySegmentStamp( wheel, float3{ -1.0f, 0.0f, 0.0f }, float3{ 1.0f, 0.0f, 0.0f } );
    const vector<SurfaceDeformLayer::Mark> listMark = test::SurfaceDeformSubsystemTestAccess::takeMarks( manager );
    if constexpr ( build::kWithClientCode == false )
    {
        SW_EXPECT_TRUE( listMark.empty() ); // 전용 서버는 층을 두지 않는다 — 찍어도 쌓이지 않는다(SurfaceDeformSubsystem::ensureLayer)
        return;
    }
    SW_REQUIRE_EQUAL( size_t{ 1 }, listMark.size() );
    SW_EXPECT_EQUAL( SW_SURFACE_MARK_TRAIL, listMark[0]._type );
    SW_EXPECT_NEAR( 0.0f, static_cast<float32>( listMark[0]._centerX ), 1.0e-6f );
    SW_EXPECT_NEAR( 2.0f, listMark[0]._size._y, 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, listMark[0]._forward._x, 1.0e-6f );
    SW_EXPECT_TRUE( listMark[0]._reach > 1.09f ); // 반 길이 1 + 반 너비 0.1
}

SW_TEST_FILE_END()

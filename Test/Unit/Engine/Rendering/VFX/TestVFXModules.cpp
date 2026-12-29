// VFXModulesTest — 생성 모양 분포, 회전 · 각속도, 항력, 컬 노이즈 난류의 식(VFXSpawnShapeDef · VFXRotationDef · VFXForceDef). 디바이스 없음(nogpu).
// VFXModuleMathTest — CPU · GPU 가 함께 컴파일하는 모듈 식(vfx_module_math.hlsli · curve_math.hlsli)이 정해 둔 입력에서 기대값을 낸다.
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/VFX/GPUParticle.h"
#include "Engine/Rendering/VFX/VFXCPUSimulation.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"

#include "shared/common/curve_math.hlsli"
#include "shared/effects/vfx_module_math.hlsli"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/VFX/VFXCPUSimulationTestAccess.h"
#include "Unit/Engine/Rendering/VFX/VFXTestCurve.h"

SW_TEST_FILE_BEGIN( TestVFXModules )

using namespace sw;
using shadermath::VFXModuleMath;

namespace
{
    struct VFXModulesTestUtil
    {
        static constexpr float32 kStep        = 0.05f;
        static constexpr uint32  kSampleCount = 4096;

        /** @brief 한 번에 @p count 개를 터뜨리고 오래 사는 방출기입니다. */
        static VFXEmitterDef makeBurstEmitter( uint32 count )
        {
            VFXEmitterDef emitter;
            emitter._name         = "Burst";
            emitter._texturePath  = "game/spark.dds";
            emitter._maxParticles = count;
            emitter._duration     = Duration::fromSeconds( 1.0 );
            emitter._lifetimeMin  = Duration::fromSeconds( 100.0 );
            emitter._lifetimeMax  = Duration::fromSeconds( 100.0 );
            VFXBurstDef burst;
            burst._count = count;
            emitter._listBurst.push_back( burst );
            test::VFXTestCurve::setOverLife( emitter, test::VFXTestCurve::make( 1.0f ) );
            return emitter;
        }

        /** @brief 정해진 격자 난수(0..1)입니다 — 모양 분포를 난수 수열 없이 본다. */
        static float32 makeUnit( uint32 index, uint32 salt )
        {
            const float32 value = VFXModuleMath::hashLatticeValue( static_cast<int32>( index ), static_cast<int32>( salt ), 0, 7u );
            return ( value + 1.0f ) * 0.5f;
        }

        static vector<GPUParticle> runSteps( const VFXEmitterDef& emitter, uint32 stepCount )
        {
            VFXCPUSimulation simulation{ make_shared<const VFXEmitterDef>( emitter ), 11u, 1.0f };
            for ( uint32 step = 0; step < stepCount; ++step )
            {
                VFXCPUSimulationTestAccess::step( simulation, kStep, nullptr );
            }
            vector<GPUParticle> listParticle;
            simulation.writeParticles( listParticle );
            return listParticle;
        }

        /**
         * @brief 군집 격자의 칸 하나를 셰이더 패스(vfx_simulate.hlsl passGridLink · passGridOrder)와 같은 차례로 짓습니다.
         * @param listLinkOrder 임시 목록에 엮는 순서(입자 번호 + 1). 뒤에 엮은 것이 머리다(원자 교환).
         * @return 입자마다(번호 1 부터) 번호순 목록에서 자기 다음에 오는 번호 + 1 입니다. 없으면 0 입니다.
         */
        static vector<uint32> orderBoidCell( const vector<uint32>& listLinkOrder )
        {
            const uint32   count = static_cast<uint32>( listLinkOrder.size() );
            vector<uint32> listLinkNext( count + 1u, 0u );
            uint32         linkHead = 0u;
            for ( const uint32 self : listLinkOrder )
            {
                listLinkNext[self] = linkHead;
                linkHead           = self;
            }
            vector<uint32> listLower;
            for ( uint32 self = 1u; self <= count; ++self )
            {
                uint32 lower = 0u;
                for ( uint32 other = linkHead; other != 0u; other = listLinkNext[other] )
                {
                    lower = VFXModuleMath::pickBoidLower( lower, other, self );
                }
                listLower.push_back( lower );
            }
            return listLower;
        }
    };
    using Util = VFXModulesTestUtil;
} // namespace

/** @brief [VFXModulesTest] 구는 반지름 안을 부피로 고르게 채운다(평균 거리 비 3/4), 두께 0 이면 모두 겉면이다 */
SW_TEST_CASE( VFXModulesTest, SphereFillsItsVolumeOrSurface )
{
    VFXSpawnShapeDef shape;
    shape._type      = VFXSpawnShape::Sphere;
    shape._radius    = 2.0f;
    float32 sumRatio = 0.0f;
    float32 sumY     = 0.0f;
    for ( uint32 index = 0; index < Util::kSampleCount; ++index )
    {
        float3       direction{};
        const float3 offset = shape.computeOffset( Util::makeUnit( index, 1u ), Util::makeUnit( index, 2u ), Util::makeUnit( index, 3u ), direction );
        SW_EXPECT_NEAR( 1.0f, direction.getLength(), 1.0e-4f );
        SW_EXPECT_TRUE( offset.getLength() <= 2.0f + 1.0e-4f );
        sumRatio += offset.getLength() / 2.0f;
        sumY += direction._y;
    }
    // 부피가 고르면 거리 비의 평균은 ∫ 3r³ dr = 3/4 이고, 방향은 치우치지 않는다.
    SW_EXPECT_NEAR( 0.75f, sumRatio / static_cast<float32>( Util::kSampleCount ), 0.02f );
    SW_EXPECT_NEAR( 0.0f, sumY / static_cast<float32>( Util::kSampleCount ), 0.05f );

    shape._radiusThickness = 0.0f;
    for ( uint32 index = 0; index < 64; ++index )
    {
        float3       direction{};
        const float3 offset = shape.computeOffset( Util::makeUnit( index, 1u ), Util::makeUnit( index, 2u ), Util::makeUnit( index, 3u ), direction );
        SW_EXPECT_NEAR( 2.0f, offset.getLength(), 1.0e-4f );
    }
}

/** @brief [VFXModulesTest] 원뿔은 반각 안의 방향이고 원판은 XZ 평면의 반지름 안이다 */
SW_TEST_CASE( VFXModulesTest, ConeAndCircleStayInsideTheirShape )
{
    VFXSpawnShapeDef cone;
    cone._type      = VFXSpawnShape::Cone;
    cone._radius    = 1.0f;
    cone._coneAngle = 0.5f;
    VFXSpawnShapeDef circle;
    circle._type          = VFXSpawnShape::Circle;
    circle._radius        = 3.0f;
    float32 minimumCosine = 1.0f;
    float32 maximumRadius = 0.0f;
    for ( uint32 index = 0; index < Util::kSampleCount; ++index )
    {
        float3       coneDirection{};
        const float3 coneOffset = cone.computeOffset( Util::makeUnit( index, 1u ), Util::makeUnit( index, 2u ), Util::makeUnit( index, 3u ), coneDirection );
        SW_EXPECT_TRUE( coneDirection._y >= MathUtil::cos( 0.5f ) - 1.0e-5f );
        SW_EXPECT_TRUE( coneOffset.getLength() <= 1.0f + 1.0e-4f );
        minimumCosine = MathUtil::min( minimumCosine, coneDirection._y );

        float3       circleDirection{};
        const float3 circleOffset = circle.computeOffset( Util::makeUnit( index, 4u ), Util::makeUnit( index, 5u ), Util::makeUnit( index, 6u ), circleDirection );
        SW_EXPECT_EQUAL( 0.0f, circleOffset._y );
        SW_EXPECT_TRUE( circleOffset.getLength() <= 3.0f + 1.0e-4f );
        maximumRadius = MathUtil::max( maximumRadius, circleOffset.getLength() );
    }
    // 끝까지 퍼진다 — 한쪽에 몰리면(난수 하나를 잘못 쓰면) 가장자리에 닿지 않는다.
    SW_EXPECT_TRUE( minimumCosine < MathUtil::cos( 0.5f ) + 0.01f );
    SW_EXPECT_TRUE( maximumRadius > 2.9f );
}

/** @brief [VFXModulesTest] 바깥쪽 속도는 생성 자리에서 멀어지는 쪽이다 — 구에서 태어난 입자가 모두 중심에서 멀어진다 */
SW_TEST_CASE( VFXModulesTest, OutwardSpeedPushesAwayFromTheEmitter )
{
    VFXEmitterDef emitter        = Util::makeBurstEmitter( 64 );
    emitter._shape._type         = VFXSpawnShape::Sphere;
    emitter._shape._radius       = 1.0f;
    emitter._shape._outwardSpeed = 4.0f;
    SW_REQUIRE_TRUE( ValidationContext::validateAndReport( emitter, "test" ) );
    const vector<GPUParticle> listFirst  = Util::runSteps( emitter, 1 );
    const vector<GPUParticle> listSecond = Util::runSteps( emitter, 2 );
    SW_REQUIRE_TRUE( listFirst.size() == 64u && listSecond.size() == 64u );
    for ( size_t index = 0; index < listFirst.size(); ++index )
    {
        const float32 firstDistance  = float3{ listFirst[index]._positionSize._x, listFirst[index]._positionSize._y, listFirst[index]._positionSize._z }.getLength();
        const float32 secondDistance = float3{ listSecond[index]._positionSize._x, listSecond[index]._positionSize._y, listSecond[index]._positionSize._z }.getLength();
        SW_EXPECT_NEAR( 4.0f * Util::kStep, secondDistance - firstDistance, 1.0e-3f );
    }
}

/** @brief [VFXModulesTest] 그릴 때의 각은 태어날 때의 각 + 각속도 × 나이다 */
SW_TEST_CASE( VFXModulesTest, RotationAdvancesWithAngularVelocity )
{
    VFXEmitterDef emitter                 = Util::makeBurstEmitter( 8 );
    emitter._rotation._angleMin           = 0.25f;
    emitter._rotation._angleMax           = 0.25f;
    emitter._rotation._angularVelocityMin = 2.0f;
    emitter._rotation._angularVelocityMax = 2.0f;
    SW_REQUIRE_TRUE( ValidationContext::validateAndReport( emitter, "test" ) );
    const vector<GPUParticle> listParticle = Util::runSteps( emitter, 10 );
    SW_REQUIRE_FALSE( listParticle.empty() );
    for ( const GPUParticle& particle : listParticle )
    {
        SW_EXPECT_NEAR( 0.25f + 2.0f * Util::kStep * 10.0f, particle._rotationLife._x, 1.0e-4f );
    }

    emitter._rotation._angleMax = 0.0f; // 최대가 최소보다 작다
    {
        SW_EXPECT_LOG( "VFXEffectDef.VFXEmitter" );
        SW_EXPECT_FALSE( ValidationContext::validateAndReport( emitter, "test" ) );
    }
}

/** @brief [VFXModulesTest] 항력은 단계마다 속도를 (1 - 항력 × dt) 배로 줄인다 */
SW_TEST_CASE( VFXModulesTest, DragSlowsParticlesDown )
{
    VFXEmitterDef emitter                  = Util::makeBurstEmitter( 1 );
    emitter._velocityMin                   = float3{ 10.0f, 0.0f, 0.0f };
    emitter._velocityMax                   = float3{ 10.0f, 0.0f, 0.0f };
    emitter._force._drag                   = 2.0f;
    const vector<GPUParticle> listParticle = Util::runSteps( emitter, 3 );
    SW_REQUIRE_TRUE( listParticle.size() == 1u );
    const float32 factor   = 1.0f - 2.0f * Util::kStep;
    const float32 expected = 10.0f * Util::kStep * ( factor + factor * factor + factor * factor * factor );
    SW_EXPECT_NEAR( expected, listParticle[0]._positionSize._x, 1.0e-4f );
}

/** @brief [VFXModulesTest] 바람 · 힘장은 배율을 켠 방출기만 읽는다 — 배율 0 이면 입자가 비트까지 같고, 켜면 바람 · 필드 쪽으로 밀린다(로컬 공간 방향은 월드를 거쳐 돌아온다) */
SW_TEST_CASE( VFXModulesTest, EnvironmentPushesOnlyOptedInEmitters )
{
    VFXForceEnvironment environment;
    environment._windVelocity = float3{ 4.0f, 0.0f, 0.0f };
    shadermath::VFXForceField field{};
    field._direction    = SW_VFX_FIELD_DIRECTION_UNIFORM;
    field._shape        = SW_VFX_FIELD_SHAPE_BOX;
    field._halfExtents  = float3{ 100.0f, 100.0f, 100.0f };
    field._axis         = float3{ 0.0f, 1.0f, 0.0f };
    field._strength     = float3{ 6.0f, 6.0f, 6.0f };
    field._gravityScale = 1.0f;
    environment._listForce.push_back( field );

    const auto run = [&environment]( const VFXEmitterDef& emitter, const float4x4& simulationToWorld )
    {
        VFXCPUSimulation simulation{ make_shared<const VFXEmitterDef>( emitter ), 11u, 1.0f };
        simulation.setForceEnvironment( environment, simulationToWorld );
        VFXCPUSimulationTestAccess::step( simulation, Util::kStep, nullptr );
        vector<GPUParticle> listParticle;
        simulation.writeParticles( listParticle );
        return listParticle;
    };

    VFXEmitterDef emitter = Util::makeBurstEmitter( 1 );
    const vector<GPUParticle> listStill = run( emitter, float4x4{} );
    SW_REQUIRE_TRUE( listStill.size() == 1u );
    SW_EXPECT_EQUAL( 0.0f, listStill[0]._positionSize._x );
    SW_EXPECT_EQUAL( 0.0f, listStill[0]._positionSize._y );

    emitter._force._windResponse          = 1.0f / Util::kStep; // 한 단계에 바람 속도
    const vector<GPUParticle> listPushed = run( emitter, float4x4{} );
    SW_EXPECT_NEAR( 4.0f * Util::kStep, listPushed[0]._positionSize._x, 1.0e-5f );
    SW_EXPECT_EQUAL( 0.0f, listPushed[0]._positionSize._y );

    emitter._force._windResponse          = 0.0f;
    emitter._force._fieldScale            = 1.0f;
    const vector<GPUParticle> listLifted = run( emitter, float4x4{} );
    SW_EXPECT_NEAR( 6.0f * Util::kStep * Util::kStep, listLifted[0]._positionSize._y, 1.0e-5f );
}

/** @brief [VFXModulesTest] 바람만 받는 방출기는 환경을 읽되 힘장은 하나도 훑지 않는다 — 두 시뮬레이션이 이 수만큼만 입자마다 깊이를 구한다 */
SW_TEST_CASE( VFXModulesTest, WindOnlyEmitterSkipsForceFieldList )
{
    VFXForceDef force;
    force._windResponse = 1.0f;
    SW_EXPECT_TRUE( force.needsEnvironment() );
    SW_EXPECT_EQUAL( 0u, force.computeFieldCount( 8u ) );
    force._fieldScale = 0.5f;
    SW_EXPECT_EQUAL( 8u, force.computeFieldCount( 8u ) );
}

/** @brief [VFXModulesTest] 군집 식 — 이웃 반지름 밖 · 자기 자신은 세지 않고, 가까우면 밀고 멀면 모이며 속력은 상한을 넘지 않는다. 켜면 GPU 전용이다 */
SW_TEST_CASE( VFXModulesTest, BoidsSteerAndRunOnTheGPUOnly )
{
    shadermath::VFXBoidSum sum = VFXModuleMath::makeBoidSum();
    sum = VFXModuleMath::addBoidNeighbor( sum, float3{}, float3{}, float3{ 1.0f, 0.0f, 0.0f }, 2.0f, 0.5f );
    sum = VFXModuleMath::addBoidNeighbor( sum, float3{}, float3{ 5.0f, 0.0f, 0.0f }, float3{}, 2.0f, 0.5f );
    SW_EXPECT_EQUAL( 0.0f, sum._count );
    sum = VFXModuleMath::addBoidNeighbor( sum, float3{}, float3{ 0.25f, 0.0f, 0.0f }, float3{ 0.0f, 2.0f, 0.0f }, 2.0f, 0.5f );
    SW_EXPECT_EQUAL( 1.0f, sum._count );
    SW_EXPECT_TRUE( VFXModuleMath::computeBoidSteering( sum, float3{}, float3{}, 1.0f, 0.0f, 0.0f )._x < 0.0f ); // 분리
    SW_EXPECT_NEAR( 2.0f, VFXModuleMath::computeBoidSteering( sum, float3{}, float3{}, 0.0f, 1.0f, 0.0f )._y, 1.0e-6f ); // 정렬
    SW_EXPECT_NEAR( 0.25f, VFXModuleMath::computeBoidSteering( sum, float3{}, float3{}, 0.0f, 0.0f, 1.0f )._x, 1.0e-6f ); // 응집
    SW_EXPECT_TRUE( VFXModuleMath::computeAvoidance( float3{ 1.0f, 0.0f, 0.0f }, float3{}, 1.0f, 3.0f )._x > 0.0f );
    SW_EXPECT_NEAR( 2.0f, VFXModuleMath::clampSpeed( float3{ 10.0f, 0.0f, 0.0f }, 2.0f )._x, 1.0e-6f );

    VFXEmitterDef emitter               = Util::makeBurstEmitter( 8 );
    emitter._boids._neighborRadius      = 1.0f;
    emitter._boids._separationRadius    = 0.5f;
    SW_EXPECT_TRUE( ValidationContext::validateAndReport( emitter, "test" ) );
    SW_EXPECT_TRUE( emitter.computeSupportedTargets().has( ProcessorType::GPU ) );
    SW_EXPECT_FALSE( emitter.computeSupportedTargets().has( ProcessorType::CPU ) );
    emitter._boids._separationRadius = 2.0f;
    {
        SW_EXPECT_LOG( "VFXEffectDef.VFXEmitter" );
        SW_EXPECT_FALSE( ValidationContext::validateAndReport( emitter, "test" ) );
    }
}

/** @brief [VFXModulesTest] 군집 격자 — 임시 목록을 어느 순서로 엮어도 번호순 목록이 같고(실행마다 같은 이웃 순서), 상한까지의 풀만 읽힌다(한 칸에 몰린 무리의 비용이 제곱이다) */
SW_TEST_CASE( VFXModulesTest, BoidGridOrderIgnoresTheLinkOrder )
{
    constexpr uint32 kCount = 64;
    vector<uint32>   listAscending;
    vector<uint32>   listDescending;
    vector<uint32>   listMixed;
    for ( uint32 index = 0; index < kCount; ++index )
    {
        listAscending.push_back( index + 1u );
        listDescending.push_back( kCount - index );
        listMixed.push_back( ( index * 37u ) % kCount + 1u ); // 37 과 64 는 서로소라 모든 번호가 한 번씩 나온다
    }
    const vector<uint32> listFromAscending  = Util::orderBoidCell( listAscending );
    const vector<uint32> listFromDescending = Util::orderBoidCell( listDescending );
    const vector<uint32> listFromMixed  = Util::orderBoidCell( listMixed );
    for ( uint32 index = 0; index < kCount; ++index )
    {
        // 번호 index + 1 의 다음은 바로 앞 번호 index 다(첫 입자는 0 = 끝) — 한 스레드가 차례로 넣던 목록과 같다.
        SW_EXPECT_EQUAL( index, listFromAscending[index] );
        SW_EXPECT_EQUAL( index, listFromDescending[index] );
        SW_EXPECT_EQUAL( index, listFromMixed[index] );
    }
    // 자기 자신과 더 큰 번호는 앞 번호가 되지 못한다.
    SW_EXPECT_EQUAL( 3u, VFXModuleMath::pickBoidLower( 3u, 5u, 5u ) );
    SW_EXPECT_EQUAL( 3u, VFXModuleMath::pickBoidLower( 3u, 9u, 5u ) );
    SW_EXPECT_EQUAL( 4u, VFXModuleMath::pickBoidLower( 3u, 4u, 5u ) );

    constexpr uint32 kPool           = VFXEmitterDef::kMaxGPUBoidParticles;
    VFXEmitterDef    emitter         = Util::makeBurstEmitter( kPool );
    emitter._boids._neighborRadius   = 1.0f;
    emitter._boids._separationRadius = 0.5f;
    SW_EXPECT_TRUE( ValidationContext::validateAndReport( emitter, "test" ) );
    emitter._maxParticles = kPool + 1u;
    {
        SW_EXPECT_LOG( "VFXEffectDef.VFXEmitter" );
        SW_EXPECT_FALSE( ValidationContext::validateAndReport( emitter, "test" ) );
    }
    emitter._boids._neighborRadius = 0.0f; // 군집을 끄면 상한이 걸리지 않는다
    emitter._boids._separationRadius = 0.0f;
    SW_EXPECT_TRUE( ValidationContext::validateAndReport( emitter, "test" ) );
    // 격자 단어: 번호순 목록(칸 머리 + 다음 번호)과 같은 크기의 임시 목록.
    SW_EXPECT_EQUAL( ( SW_VFX_BOIDS_CELL_COUNT + kPool ) * 2u, SW_VFX_BOIDS_GRID_WORD_COUNT( kPool ) );
    SW_EXPECT_EQUAL( SW_VFX_ARGS_WORD_GRID_FIRST( kPool ) + SW_VFX_BOIDS_CELL_COUNT + kPool, SW_VFX_ARGS_WORD_GRID_LINK_FIRST( kPool ) );
}

/** @brief [VFXModulesTest] 컬 노이즈 난류는 발산이 0 이고(입자가 모이지 않는다) 세기에 비례하며, 격자 해시는 [-1, 1) 안이다 */
SW_TEST_CASE( VFXModulesTest, TurbulenceIsDivergenceFree )
{
    VFXForceDef force;
    force._turbulenceStrength  = 3.0f;
    force._turbulenceFrequency = 0.7f;
    const float32 delta        = 1.0e-3f;
    float32       sumLength    = 0.0f;
    for ( uint32 index = 0; index < 256; ++index )
    {
        const float3  point{ Util::makeUnit( index, 1u ) * 20.0f - 10.0f, Util::makeUnit( index, 2u ) * 20.0f - 10.0f, Util::makeUnit( index, 3u ) * 20.0f - 10.0f };
        const float32 divergence = ( force.computeTurbulence( point + float3{ delta, 0.0f, 0.0f } )._x - force.computeTurbulence( point - float3{ delta, 0.0f, 0.0f } )._x +
                                     force.computeTurbulence( point + float3{ 0.0f, delta, 0.0f } )._y - force.computeTurbulence( point - float3{ 0.0f, delta, 0.0f } )._y +
                                     force.computeTurbulence( point + float3{ 0.0f, 0.0f, delta } )._z - force.computeTurbulence( point - float3{ 0.0f, 0.0f, delta } )._z ) /
                                   ( 2.0f * delta );
        SW_EXPECT_NEAR( 0.0f, divergence, 0.05f );
        sumLength += force.computeTurbulence( point ).getLength();
    }
    SW_EXPECT_TRUE( sumLength / 256.0f > 0.1f ); // 0 이 아닌 흐름이다

    VFXForceDef doubled = force;
    doubled._turbulenceStrength *= 2.0f;
    const float3 point{ 1.3f, -2.7f, 0.4f };
    SW_EXPECT_NEAR( force.computeTurbulence( point )._x * 2.0f, doubled.computeTurbulence( point )._x, 1.0e-5f );
    for ( int32 cell = -40; cell < 40; ++cell )
    {
        const float32 value = VFXModuleMath::hashLatticeValue( cell, cell * 3, -cell, 1u );
        SW_EXPECT_TRUE( -1.0f <= value && value < 1.0f );
    }
    SW_EXPECT_TRUE( VFXModuleMath::hashLatticeValue( -5, 2, 9, 0u ) != VFXModuleMath::hashLatticeValue( -5, 2, 9, 1u ) ); // 채널이 다르면 다른 노이즈다
}

/**
 * @brief [VFXModuleMathTest] 격자 해시 · 난류는 정해 둔 입력에서 기대값을 낸다
 * @details 기대값은 같은 식을 파이썬 float32(numpy)로 따로 셈한 값이다. 해시는 정수 식이라 비트까지 같고, GPU 도 이 글을 컴파일하므로 셰이더 값도 같다.
 */
SW_TEST_CASE( VFXModuleMathTest, LatticeHashAndTurbulenceMatchReferenceValues )
{
    SW_EXPECT_EQUAL( -1.0f, VFXModuleMath::hashLatticeValue( 0, 0, 0, 0u ) );
    SW_EXPECT_EQUAL( -0.9723658561706543f, VFXModuleMath::hashLatticeValue( -5, 2, 9, 0u ) );
    SW_EXPECT_EQUAL( 0.4753267765045166f, VFXModuleMath::hashLatticeValue( 1, 2, 3, 1u ) );
    SW_EXPECT_EQUAL( 0.7464505434036255f, VFXModuleMath::hashLatticeValue( -1, -1, -1, 2u ) ); // 음수 칸은 비트 그대로(GPU asuint)
    const float3 turbulence = VFXModuleMath::computeTurbulence( float3{ 1.3f, -2.7f, 0.4f }, 3.0f, 0.7f );
    SW_EXPECT_NEAR( 0.8038542866706848f, turbulence._x, 1.0e-4f );
    SW_EXPECT_NEAR( 5.38972282409668f, turbulence._y, 1.0e-4f );
    SW_EXPECT_NEAR( 1.1218297481536865f, turbulence._z, 1.0e-4f );
}

static_assert( shadermath::kHashMixMultiplier0 == RandomMix::kLowBiasMultiplier0 && shadermath::kHashMixMultiplier1 == RandomMix::kLowBiasMultiplier1,
               "hash.hlsli 의 lowbias32 곱수가 RandomMix 와 다르다" );

/**
 * @brief [VFXModuleMathTest] 셰이더 해시(hash.hlsli HashMix)가 C++ 짝 RandomMix 와 비트까지 같은 값을 낸다
 * @details Core 는 셰이더 헤더를 보지 못해 두 벌을 합치지 못한다. 한쪽만 고치면 메시 변형 미리보기(GPU)와 굽기(CPU) 모양이 갈린다.
 */
SW_TEST_CASE( VFXModuleMathTest, HashMixMatchesRandomMix )
{
    for ( const uint32 value : { 0u, 1u, 2u, 0x7fffffffu, 0x80000000u, 0xffffffffu, 0x12345678u, 0x9e3779b9u } )
    {
        SW_EXPECT_EQUAL( RandomMix::mix32( value ), shadermath::HashMix::mix32( value ) );
        SW_EXPECT_EQUAL( RandomMix::toUnitFloatExclusive( value ), shadermath::HashMix::toUnitLow( value ) );
    }
}

/** @brief [VFXModuleMathTest] 생성 모양 · 회전 · 항력 · 튀기 · 커브 구간 식이 손으로 셈한 값을 낸다 */
SW_TEST_CASE( VFXModuleMathTest, ModuleFormulasMatchHandComputedValues )
{
    // 상자: 반 크기 (1, 2, 3), 난수 (0, 0.5, 1) → 모서리 쪽 (-1, 0, 3), 방향은 그 정규화.
    const shadermath::VFXSpawnSample box = VFXModuleMath::computeSpawnOffset( SW_VFX_SPAWN_SHAPE_BOX, float3{ 1.0f, 2.0f, 3.0f }, 0.0f, 1.0f, 0.0f, 0.0f, 0.5f, 1.0f );
    SW_EXPECT_NEAR( -1.0f, box._offset._x, 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, box._offset._y, 1.0e-6f );
    SW_EXPECT_NEAR( 3.0f, box._offset._z, 1.0e-6f );
    SW_EXPECT_NEAR( 3.0f / MathUtil::sqrt( 10.0f ), box._direction._z, 1.0e-6f );
    const shadermath::VFXSpawnSample emptyBox = VFXModuleMath::computeSpawnOffset( SW_VFX_SPAWN_SHAPE_BOX, float3{}, 0.0f, 1.0f, 0.0f, 0.3f, 0.6f, 0.9f );
    SW_EXPECT_EQUAL( 0.0f, emptyBox._direction.getLength() ); // 방출기 점은 방향이 없다(NaN 이 아니다)
    // 구: u0 = 0 이면 꼭대기(+Y), u2 = 1/8 이면 부피 거리 비 ∛(1/8) = 1/2.
    const shadermath::VFXSpawnSample sphere = VFXModuleMath::computeSpawnOffset( SW_VFX_SPAWN_SHAPE_SPHERE, float3{}, 2.0f, 1.0f, 0.0f, 0.0f, 0.3f, 0.125f );
    SW_EXPECT_NEAR( 1.0f, sphere._direction._y, 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, sphere._offset._y, 1.0e-5f );
    // 원판: u0 = 1/4 이면 각 π/2 라 +Z, 두께 0 이면 테두리.
    const shadermath::VFXSpawnSample circle = VFXModuleMath::computeSpawnOffset( SW_VFX_SPAWN_SHAPE_CIRCLE, float3{}, 3.0f, 0.0f, 0.0f, 0.25f, 0.7f, 0.0f );
    SW_EXPECT_NEAR( 3.0f, circle._offset._z, 1.0e-5f );
    SW_EXPECT_NEAR( 0.0f, circle._offset._x, 1.0e-5f );
    SW_EXPECT_EQUAL( 0.0f, circle._offset._y );
    // 원뿔: u0 = 1 이면 반각 끝(축과의 코사인 = cos 반각).
    const shadermath::VFXSpawnSample cone = VFXModuleMath::computeSpawnOffset( SW_VFX_SPAWN_SHAPE_CONE, float3{}, 1.0f, 1.0f, 0.5f, 1.0f, 0.0f, 1.0f );
    SW_EXPECT_NEAR( MathUtil::cos( 0.5f ), cone._direction._y, 1.0e-6f );

    SW_EXPECT_NEAR( 1.25f, VFXModuleMath::computeRotationAngle( 0.25f, 2.0f, 0.5f ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.9f, VFXModuleMath::computeDragFactor( 2.0f, 0.05f ), 1.0e-6f );
    SW_EXPECT_EQUAL( 0.0f, VFXModuleMath::computeDragFactor( 2.0f, 1.0f ) ); // 한 단계에 다 멈춰도 뒤로 가지 않는다

    // 튀기: (1, -2, 0) 이 +Y 면에 닿고 반발 0.5 · 마찰 0.25 → 접선 1 × 0.75, 법선 -2 → +1.
    const float3 bounced = VFXModuleMath::computeBounceVelocity( float3{ 1.0f, -2.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f }, 0.5f, 0.25f );
    SW_EXPECT_NEAR( 0.75f, bounced._x, 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, bounced._y, 1.0e-6f );
    SW_EXPECT_NEAR( 0.0f, bounced._z, 1.0e-6f );

    // 에르미트 구간: 0 → 1, 나가는 접선 2 · 들어오는 접선 0, 가운데 = h00·0 + h10·2 + h01·1 = 0.125 × 2 + 0.5.
    SW_EXPECT_NEAR( 0.75f, shadermath::CurveMath::evaluateHermite( 0.0f, 2.0f, 1.0f, 0.0f, 1.0f, 0.5f ), 1.0e-6f );
    SW_EXPECT_NEAR( 1.0f, shadermath::CurveMath::evaluateHermite( 0.0f, 2.0f, 1.0f, 0.0f, 1.0f, 1.0f ), 1.0e-6f );
}

/** @brief [VFXModulesTest] 모양이 쓰지 않는 칸에 값이 있거나 필요한 칸이 비면 로드를 멈춘다 */
SW_TEST_CASE( VFXModulesTest, ShapeValidationRejectsUnusedValues )
{
    VFXEmitterDef emitter  = Util::makeBurstEmitter( 4 );
    emitter._shape._radius = 1.0f; // 상자가 쓰지 않는 칸
    {
        SW_EXPECT_LOG( "VFXEffectDef.VFXEmitter" );
        SW_EXPECT_FALSE( ValidationContext::validateAndReport( emitter, "test" ) );
    }
    emitter._shape._type = VFXSpawnShape::Cone; // 원뿔인데 반각이 없다
    {
        SW_EXPECT_LOG( "VFXEffectDef.VFXEmitter" );
        SW_EXPECT_FALSE( ValidationContext::validateAndReport( emitter, "test" ) );
    }
    emitter._shape._coneAngle = 0.3f;
    SW_EXPECT_TRUE( ValidationContext::validateAndReport( emitter, "test" ) );
    SW_EXPECT_TRUE( emitter.computeSupportedTargets().has( ProcessorType::GPU ) );
    SW_EXPECT_TRUE( emitter.computeSupportedTargets().has( ProcessorType::CPU ) );
}

SW_TEST_FILE_END()

// VFXModulesTest — 생성 모양 분포, 회전 · 각속도, 항력, 컬 노이즈 난류의 식(VFXSpawnShapeDef · VFXRotationDef · VFXForceDef). GPU(vfx_simulate.hlsl)가 같은 식이다. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/VFX/GPUParticle.h"
#include "Engine/VFX/VFXCPUSimulation.h"
#include "Engine/VFX/VFXEffectDef.h"

using namespace sw;

namespace
{
    struct VFXModulesTestUtil
    {
        static constexpr float32 kStep        = 0.05f;
        static constexpr uint32  kSampleCount = 4096;

        static FloatCurve makeFlatCurve()
        {
            FloatCurve    curve;
            FloatCurveKey key;
            key._time  = 0.0f;
            key._value = 1.0f;
            curve._listKey.push_back( key );
            return curve;
        }

        /** @brief 한 번에 @p count 개를 터뜨리고 오래 사는 방출기입니다. */
        static VFXEmitterDef makeBurstEmitter( uint32 count )
        {
            VFXEmitterDef emitter;
            emitter._name         = "Burst";
            emitter._texturePath  = "game/spark.dds";
            emitter._maxParticles = count;
            emitter._duration     = 1.0f;
            emitter._lifetimeMin  = 100.0f;
            emitter._lifetimeMax  = 100.0f;
            VFXBurstDef burst;
            burst._count = count;
            emitter._listBurst.push_back( burst );
            emitter._sizeOverLife         = makeFlatCurve();
            emitter._colorOverLife._red   = makeFlatCurve();
            emitter._colorOverLife._green = makeFlatCurve();
            emitter._colorOverLife._blue  = makeFlatCurve();
            emitter._colorOverLife._alpha = makeFlatCurve();
            return emitter;
        }

        /** @brief 정해진 격자 난수(0..1)입니다 — 모양 분포를 난수 수열 없이 본다. */
        static float32 makeUnit( uint32 index, uint32 salt )
        {
            const float32 value = VFXForceDef::hashLatticeValue( static_cast<int32>( index ), static_cast<int32>( salt ), 0, 7u );
            return ( value + 1.0f ) * 0.5f;
        }

        static vector<GPUParticle> runSteps( const VFXEmitterDef& emitter, uint32 stepCount )
        {
            VFXCPUSimulation simulation{ make_shared<const VFXEmitterDef>( emitter ), 11u, 1.0f };
            for ( uint32 step = 0; step < stepCount; ++step )
                simulation.step( kStep, nullptr );
            vector<GPUParticle> listParticle;
            simulation.writeParticles( listParticle );
            return listParticle;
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
        SW_EXPECT_NEAR( 0.25f + 2.0f * Util::kStep * 10.0f, particle._rotationLife._x, 1.0e-4f );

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
    SW_EXPECT_EQUAL( 0.0f, emitter._force.computeDragFactor( 1.0f ) ); // 한 단계에 다 멈춰도 뒤로 가지 않는다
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
        const float32 value = VFXForceDef::hashLatticeValue( cell, cell * 3, -cell, 1u );
        SW_EXPECT_TRUE( value >= -1.0f && value < 1.0f );
    }
    SW_EXPECT_EQUAL( VFXForceDef::hashLatticeValue( -5, 2, 9, 0u ), VFXForceDef::hashLatticeValue( -5, 2, 9, 0u ) );
    SW_EXPECT_TRUE( VFXForceDef::hashLatticeValue( -5, 2, 9, 0u ) != VFXForceDef::hashLatticeValue( -5, 2, 9, 1u ) ); // 채널이 다르면 다른 노이즈다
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
    SW_EXPECT_TRUE( emitter.computeSupportedTargets().has( ProcessorKind::GPU ) );
    SW_EXPECT_TRUE( emitter.computeSupportedTargets().has( ProcessorKind::CPU ) );
}

#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Mesh/LatticeDeform.h"
#include "Engine/Rendering/Graphics/Mesh/MeshDeformProgram.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Lattice/LatticeDeformComponent.h"

#include "shared/binding/binding_slots.hlsli"
#include "shared/mesh/mesh_modifier_math.hlsli"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestLatticeDeform )
using namespace sw;

namespace
{
    /** @struct LatticeDeformComponentTestAccess @brief `LatticeDeformComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LatticeDeformComponentTestAccess
    {
        static constexpr const utf8* kPeakOffsetField = "_peakOffset";
        static constexpr const utf8* kStep = "step";
        static constexpr const utf8* kRebuildControlPoints = "rebuildControlPoints";
        static constexpr const utf8* kResetLattice = "resetLattice";
        static constexpr const utf8* kComputeMaxOffset = "computeMaxOffset";
        static constexpr const utf8* kIsAtRest = "isAtRest";
        static constexpr const utf8* kToBoxRatio = "toBoxRatio";
        static constexpr const utf8* kRebuildProgram = "rebuildProgram";

        static float32 getPeakOffset( const LatticeDeformComponent& self ) { return test::ReflectedFieldRead::read<float32>( self, kPeakOffsetField ); }
        static void    step( LatticeDeformComponent& self, float32 deltaSeconds, const vector<float3>& listAcceleration ) { test::ReflectedMethod<void( float32, const vector<float3>& )>::call( self, kStep, deltaSeconds, listAcceleration ); }
        static void    rebuildControlPoints( const LatticeDeformComponent& self, vector<float3>& outListPoint ) { test::ReflectedMethod<void( vector<float3>& )>::call( self, kRebuildControlPoints, outListPoint ); }
        static void    resetLattice( LatticeDeformComponent& self ) { test::ReflectedMethod<void()>::call( self, kResetLattice ); }
        static float32 computeMaxOffset( const LatticeDeformComponent& self ) { return test::ReflectedMethod<float32()>::call( self, kComputeMaxOffset ); }
        static bool    isAtRest( const LatticeDeformComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsAtRest ); }
        static float3  toBoxRatio( const float3& worldVector, const float4x4& world, const float3& boxSize ) { return test::ReflectedMethod<float3( const float3&, const float4x4&, const float3& )>::callStatic<LatticeDeformComponent>( kToBoxRatio, worldVector, world, boxSize ); }
        static void    rebuildProgram( const AABB& box, int32 countX, int32 countY, int32 countZ, const vector<float3>& listPoint, vector<float4>& outListProgram ) { test::ReflectedMethod<void( const AABB&, int32, int32, int32, const vector<float3>&, vector<float4>& )>::callStatic<LatticeDeformComponent>( kRebuildProgram, box, countX, countY, countZ, listPoint, outListProgram ); }
    };

    constexpr float32 kTolerance   = sw::MathUtil::kLooseEpsilon;
    constexpr float32 kStepSeconds = 1.0f / 60.0f;
} // namespace

SW_TEST_CASE( LatticeDeformTest, IdentityKeepsPointsInsideAndOutsideTheBox )
{
    sw::vector<sw::float3> listPoint;
    sw::LatticeDeform::populateIdentity( 3, 3, 3, listPoint );
    const sw::AABB   box{ sw::float3{ -1.0f, 0.0f, -1.0f }, sw::float3{ 1.0f, 2.0f, 1.0f } };
    const sw::float3 arrPosition[] = {
        sw::float3{ 0.3f, 0.5f, -0.2f },
        sw::float3{ 2.0f, 3.0f, -4.0f }
    };
    for ( const sw::float3& position : arrPosition )
    {
        const sw::float3 moved = sw::LatticeDeform::deformPoint( position, box, 3, 3, 3, listPoint );
        SW_EXPECT_NEAR( moved._x, position._x, kTolerance );
        SW_EXPECT_NEAR( moved._y, position._y, kTolerance );
        SW_EXPECT_NEAR( moved._z, position._z, kTolerance );
    }
}

SW_TEST_CASE( LatticeDeformTest, MovedCornerDragsByTheTrilinearWeight )
{
    sw::vector<sw::float3> listPoint;
    sw::LatticeDeform::populateIdentity( 2, 2, 2, listPoint );
    listPoint.back()._y += 1.0f; // 모서리 (1,1,1)
    const sw::AABB   box{ sw::float3{ 0.0f, 0.0f, 0.0f }, sw::float3{ 2.0f, 2.0f, 2.0f } };
    const sw::float3 moved = sw::LatticeDeform::deformPoint( sw::float3{ 1.0f, 1.0f, 1.0f }, box, 2, 2, 2, listPoint );
    SW_EXPECT_NEAR( moved._y, 1.25f, kTolerance ); // 가중치 1/8 × 상자 높이 2
}

SW_TEST_CASE( LatticeDeformTest, ProgramPutsEveryFieldAtTheShaderOffset )
{
    sw::vector<sw::float3> listPoint;
    sw::LatticeDeform::populateIdentity( 2, 3, 2, listPoint );
    const sw::AABB         box{ sw::float3{ -1.0f, -2.0f, -3.0f }, sw::float3{ 1.0f, 2.0f, 3.0f } };
    sw::vector<sw::float4> listProgram;
    LatticeDeformComponentTestAccess::rebuildProgram( box, 2, 3, 2, listPoint, listProgram );

    const size_t paramBase = 1 + SW_MODIFIER_RECORD_FLOAT4;
    const size_t pointBase = paramBase + 6;
    SW_REQUIRE_TRUE( listProgram.size() == pointBase + listPoint.size() );
    SW_EXPECT_NEAR( listProgram[0]._x, 1.0f, kTolerance );
    SW_EXPECT_NEAR( listProgram[1]._x, static_cast<float32>( SW_MODIFIER_LATTICE ), kTolerance );
    SW_EXPECT_NEAR( listProgram[1]._y, static_cast<float32>( listProgram.size() - paramBase ), kTolerance );
    SW_EXPECT_NEAR( listProgram[paramBase + 3]._y, 3.0f, kTolerance ); // 입력 블록의 해상도
    SW_EXPECT_NEAR( listProgram[paramBase + 4]._z, -3.0f, kTolerance );
    SW_EXPECT_NEAR( listProgram[paramBase + 5]._z, 3.0f, kTolerance );
    SW_EXPECT_NEAR( listProgram[pointBase + 1]._x, 1.0f, kTolerance ); // X 가 가장 빨리 돈다
}

SW_TEST_CASE( LatticeDeformTest, SpringReturnsToRestAndTheBaseStays )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Jelly" ) );
    SW_REQUIRE_TRUE( pObject != nullptr );
    sw::LatticeDeformComponent* pLattice = pObject->addComponent<sw::LatticeDeformComponent>();
    SW_REQUIRE_TRUE( pLattice != nullptr );

    LatticeDeformComponentTestAccess::resetLattice( *pLattice );
    const sw::vector<sw::float3> listPush( 27, sw::float3{ 10.0f, 0.0f, 0.0f } );
    LatticeDeformComponentTestAccess::step( *pLattice, kStepSeconds, listPush );
    SW_EXPECT_TRUE( LatticeDeformComponentTestAccess::computeMaxOffset( *pLattice ) > 0.0f );

    sw::vector<sw::float3> listPoint;
    LatticeDeformComponentTestAccess::rebuildControlPoints( *pLattice, listPoint );
    SW_EXPECT_NEAR( listPoint[0]._x, 0.0f, kTolerance ); // 맨 아래 층은 고정

    for ( uint32 frame = 0; frame < 600; ++frame )
    {
        LatticeDeformComponentTestAccess::step( *pLattice, kStepSeconds, {} );
    }
    SW_EXPECT_TRUE( LatticeDeformComponentTestAccess::isAtRest( *pLattice ) );
    SW_EXPECT_NEAR( LatticeDeformComponentTestAccess::computeMaxOffset( *pLattice ), 0.0f, kTolerance );
    SW_EXPECT_TRUE( LatticeDeformComponentTestAccess::getPeakOffset( *pLattice ) > 0.0f );
}

SW_TEST_CASE( LatticeDeformTest, WorldVectorBecomesBoxRatioThroughRotationAndScale )
{
    // 로컬 X 를 2 배 늘리고 Y 축으로 90 도 돌리면 로컬 +X 는 월드 -Z 다
    const sw::float4x4 world = sw::float4x4::makeScale( sw::float3{ 2.0f, 1.0f, 1.0f } ) * sw::float4x4::makeRotationY( sw::MathUtil::kHalfPi );
    const sw::float3   ratio = LatticeDeformComponentTestAccess::toBoxRatio( sw::float3{ 0.0f, 0.0f, -4.0f }, world, sw::float3{ 4.0f, 1.0f, 1.0f } );
    SW_EXPECT_NEAR( ratio._x, 0.5f, kTolerance );
    SW_EXPECT_NEAR( ratio._y, 0.0f, kTolerance );
    SW_EXPECT_NEAR( ratio._z, 0.0f, kTolerance );
}

SW_TEST_FILE_END()

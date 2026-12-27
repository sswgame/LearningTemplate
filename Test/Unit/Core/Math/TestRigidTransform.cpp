#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/RigidTransform.h"
#include "Core/Math/VectorMath.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRigidTransform )

// 스케일 없는 자세 — 상대 자세와 얹기가 서로 짝이고, 점 옮기기가 같은 자리 · 회전의 행렬과 같고, 행렬에서 뽑을 때 배율을 버린다.

using namespace sw;

namespace
{
    constexpr float32 kPositionTolerance = MathUtil::kLooseEpsilon;

    /** @brief 두 회전의 내적 크기입니다. 같은 회전이면 1 이다(쿼터니언은 부호가 달라도 같은 회전이다). */
    float32 computeAbsoluteDot( const quaternion& left, const quaternion& right )
    {
        return MathUtil::abs( left.dot( right ) );
    }
} // namespace

/** @brief [RigidTransformTest] makeRelative 로 본 상대 자세를 compose 로 얹으면 원래 자세이고, 자기 자신을 기준으로 본 상대 자세는 항등이다 */
SW_TEST_CASE( RigidTransformTest, ComposeUndoesMakeRelative )
{
    const RigidTransform parent{ float3( 3.0f, -2.0f, 5.0f ), quaternion::makeFromAxisAngle( float3( 0.0f, 1.0f, 0.0f ), 0.7f ) };
    const RigidTransform child{ float3( -1.0f, 4.0f, 2.0f ), quaternion::makeFromAxisAngle( float3( 1.0f, 0.0f, 0.0f ), -1.1f ) };

    const RigidTransform restored = parent.compose( parent.makeRelative( child ) );
    SW_EXPECT_TRUE( restored._position.isNearlyEqual( child._position, kPositionTolerance ) );
    SW_EXPECT_NEAR( 1.0f, computeAbsoluteDot( restored._rotation, child._rotation ), 1e-5 );

    const RigidTransform self = parent.makeRelative( parent );
    SW_EXPECT_TRUE( self._position.isNearlyEqual( float3::Zero, kPositionTolerance ) );
    SW_EXPECT_NEAR( 1.0f, computeAbsoluteDot( self._rotation, quaternion::Identity ), 1e-5 );
}

/** @brief [RigidTransformTest] transformPosition 은 같은 자리 · 회전(배율 1)으로 만든 행렬의 점 변환과 같다 */
SW_TEST_CASE( RigidTransformTest, TransformPositionMatchesTheMatrix )
{
    const RigidTransform pose{ float3( 3.0f, -2.0f, 5.0f ), quaternion::makeFromAxisAngle( float3( 0.0f, 1.0f, 0.0f ), 0.7f ) };
    const float4x4       matrix = float4x4::makeTrs( pose._position, pose._rotation, float3( 1.0f, 1.0f, 1.0f ) );
    const float3         local( 0.5f, 1.5f, -2.0f );
    SW_EXPECT_TRUE( pose.transformPosition( local ).isNearlyEqual( float3::transform( local, matrix ), kPositionTolerance ) );
    SW_EXPECT_TRUE( pose.transformPosition( float3::Zero ).isNearlyEqual( pose._position, kPositionTolerance ) );
}

/** @brief [RigidTransformTest] fromMatrix 는 배율을 버리고 자리 · 회전만 뽑고, 축 길이가 0 이라 회전을 풀 수 없으면 자리는 그대로 두고 회전만 항등이다 */
SW_TEST_CASE( RigidTransformTest, FromMatrixDropsScaleAndFallsBackToIdentityRotation )
{
    const float3     position( 3.0f, -2.0f, 5.0f );
    const quaternion rotation = quaternion::makeFromAxisAngle( float3( 0.0f, 0.0f, 1.0f ), 0.9f );

    const RigidTransform scaled = RigidTransform::fromMatrix( float4x4::makeTrs( position, rotation, float3( 2.0f, 3.0f, 0.5f ) ) );
    SW_EXPECT_TRUE( scaled._position.isNearlyEqual( position, kPositionTolerance ) );
    SW_EXPECT_NEAR( 1.0f, computeAbsoluteDot( scaled._rotation, rotation ), 1e-5 );
    SW_EXPECT_NEAR( 1.0f, scaled._rotation.norm(), 1e-5 );

    const RigidTransform flat = RigidTransform::fromMatrix( float4x4::makeTrs( position, rotation, float3( 0.0f, 1.0f, 1.0f ) ) );
    SW_EXPECT_TRUE( flat._position.isNearlyEqual( position, kPositionTolerance ) );
    SW_EXPECT_NEAR( 1.0f, computeAbsoluteDot( flat._rotation, quaternion::Identity ), 1e-5 );
}

SW_TEST_FILE_END()

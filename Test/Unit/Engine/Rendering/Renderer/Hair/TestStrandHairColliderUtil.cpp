#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Renderer/Hair/StrandHairColliderUtil.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStrandHairColliderUtil )

using namespace sw;

/** @brief [StrandHairColliderTest] 캡슐 셰이프는 바디 자세와 셰이프 회전(롤 90 도면 로컬 Y 축이 X 로)을 거친 월드 선분이 되고, 구는 두 점이 같고, 상자는 거절한다 */
SW_TEST_CASE( StrandHairColliderTest, ShapeBecomesWorldCapsule )
{
    PhysicsShapeDesc3D shape;
    shape._type          = PhysicsShapeType3D::Capsule;
    shape._radius        = 0.1f;
    shape._halfHeight    = 0.3f;
    shape._localPosition = float3{ 0.0f, 0.5f, 0.0f };
    shape._localRotation = float3{ 0.0f, 0.0f, MathUtil::toRadian( 90.0f ) };

    StrandHairCapsule capsule{};
    SW_REQUIRE_TRUE( StrandHairColliderUtil::tryMakeCapsule( shape, float3{ 1.0f, 2.0f, 3.0f }, quaternion{}, capsule ) );
    SW_EXPECT_NEAR( 0.1f, capsule._radius, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, ( capsule._start._x + capsule._end._x ) * 0.5f, 1.0e-4f );
    SW_EXPECT_NEAR( 0.6f, MathUtil::abs( capsule._end._x - capsule._start._x ), 1.0e-4f );
    SW_EXPECT_NEAR( 2.5f, capsule._start._y, 1.0e-4f );
    SW_EXPECT_NEAR( 2.5f, capsule._end._y, 1.0e-4f );

    shape._type = PhysicsShapeType3D::Sphere;
    SW_REQUIRE_TRUE( StrandHairColliderUtil::tryMakeCapsule( shape, float3{}, quaternion{}, capsule ) );
    SW_EXPECT_NEAR( 0.0f, ( capsule._end - capsule._start ).getLength(), 1.0e-5f );

    shape._type = PhysicsShapeType3D::Box;
    SW_EXPECT_FALSE( StrandHairColliderUtil::tryMakeCapsule( shape, float3{}, quaternion{}, capsule ) );
}

/**
 * @brief [StrandHairColliderTest] 몸 캡슐을 고르는 거리는 중심이 아니라 겉까지다 — 선분의 가장 가까운 점에서 반지름을 빼고, 안쪽은 음수다
 * @details 상한을 넘는 캡슐은 이 거리가 가까운 것부터 남는다. 변이: 중심 거리로 재면 굵은 몸통이 가는 손보다 뒤로 밀린다.
 */
SW_TEST_CASE( StrandHairColliderTest, SurfaceDistanceSubtractsTheRadius )
{
    const StrandHairCapsule largeCapsule{
        float3{ 2.0f, -1.0f, 0.0f },
        float3{ 2.0f,  1.0f, 0.0f },
        1.5f
    };
    const StrandHairCapsule smallSphere{
        float3{ 1.0f, 0.0f, 0.0f },
        float3{ 1.0f, 0.0f, 0.0f },
        0.1f
    };
    SW_EXPECT_NEAR( 0.5f, StrandHairColliderUtil::computeSurfaceDistance( float3{}, largeCapsule ), 1.0e-5f );
    SW_EXPECT_NEAR( 0.9f, StrandHairColliderUtil::computeSurfaceDistance( float3{}, smallSphere ), 1.0e-5f );
    SW_EXPECT_NEAR( -1.5f, StrandHairColliderUtil::computeSurfaceDistance( float3{ 2.0f, 0.5f, 0.0f }, largeCapsule ), 1.0e-5f );
}

/** @brief [StrandHairColliderTest] 상한을 넘으면 머리에 겉이 가까운 캡슐이 가까운 차례로 남고, 담은 수가 그리기 값에 적힌다. 변이: 중심 거리로 고르면 먼 중심의 굵은 몸통이 빠진다 */
SW_TEST_CASE( StrandHairColliderTest, PickerKeepsTheNearestSurfaces )
{
    const float3            head{ 0.0f, 10.0f, 0.0f };
    StrandHairCapsulePicker picker{ head };
    const auto              makeSphere = [&head]( float32 distance, float32 radius )
    { return StrandHairCapsule{ head + float3{ distance, 0.0f, 0.0f }, head + float3{ distance, 0.0f, 0.0f }, radius }; };
    picker.offer( makeSphere( 3.0f, 0.1f ) );
    StrandHairDrawData data;
    picker.writeTo( data );
    SW_EXPECT_EQUAL( 1u, data._capsuleCount );

    // 겉 거리 2.9 인 하나 뒤에 1.9, 1.8, ... 로 받아 상한을 채운다. 그다음 하나가 넘쳐 2.9 가 빠진다.
    for ( uint32 index = 0; index + 1u < SW_STRAND_HAIR_CAPSULE_CAPACITY; ++index )
    {
        picker.offer( makeSphere( 2.0f - 0.1f * static_cast<float32>( index ), 0.1f ) );
    }
    picker.offer( makeSphere( 50.0f, 49.9f ) ); // 중심은 가장 멀고 겉은 0.1 m 로 가장 가깝다
    picker.writeTo( data );
    SW_REQUIRE_EQUAL( static_cast<uint32>( SW_STRAND_HAIR_CAPSULE_CAPACITY ), data._capsuleCount );
    SW_EXPECT_EQUAL( 49.9f, data._arrCapsule[0]._radius );
    SW_EXPECT_NEAR( 2.0f, data._arrCapsule[data._capsuleCount - 1u]._start._x, 1.0e-5f );
    for ( uint32 index = 1; index < data._capsuleCount; ++index )
    {
        SW_EXPECT_TRUE( StrandHairColliderUtil::computeSurfaceDistance( head, data._arrCapsule[index - 1u] ) <= StrandHairColliderUtil::computeSurfaceDistance( head, data._arrCapsule[index] ) );
    }
}

SW_TEST_FILE_END()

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
 * @details 상한을 넘는 캡슐은 이 거리가 가까운 것부터 남는다(`NearestList` — 차례 · 상한은 TestNearestTracker 가 본다). 변이: 중심 거리로 재면 굵은 몸통이 가는 손보다 뒤로 밀린다.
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

SW_TEST_FILE_END()

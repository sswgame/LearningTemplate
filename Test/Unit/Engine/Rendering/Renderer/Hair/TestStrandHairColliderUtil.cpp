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

/** @brief [StrandHairColliderTest] 상한을 넘으면 머리에 겉이 가까운 캡슐부터 남긴다(먼 것이 빠진다) */
SW_TEST_CASE( StrandHairColliderTest, NearestCapsulesWinTheCapacity )
{
    vector<StrandHairCapsule> listCapsule;
    // 먼 것부터 넣는다. 거리 17 .. 1 m.
    for ( uint32 index = SW_STRAND_HAIR_CAPSULE_CAPACITY + 1; 0 < index; --index )
    {
        const float3 center{ static_cast<float32>( index ), 0.0f, 0.0f };
        listCapsule.push_back( StrandHairCapsule{ center, center, 0.1f } );
    }
    StrandHairDrawData data;
    StrandHairColliderUtil::assignNearest( float3{}, listCapsule, data );
    SW_REQUIRE_EQUAL( uint32( SW_STRAND_HAIR_CAPSULE_CAPACITY ), data._capsuleCount );
    SW_EXPECT_NEAR( 1.0f, data._arrCapsule[0]._start._x, 1.0e-5f );
    SW_EXPECT_NEAR( static_cast<float32>( SW_STRAND_HAIR_CAPSULE_CAPACITY ), data._arrCapsule[SW_STRAND_HAIR_CAPSULE_CAPACITY - 1]._start._x, 1.0e-5f );
}

SW_TEST_FILE_END()

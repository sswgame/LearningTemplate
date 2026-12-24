// ShooterArenaBoxTest — 요로 돌린 막는 상자: 광선이 돌린 면에 닿는 거리와 그 면의 법선, 몸 원이 돌린 면 밖으로 밀리는 자리. 축 정렬 상자는 전과 같다. nogpu · 씬 없음.
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Game/Samples/Hub/Shooter3D/ShooterBlockerComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestShooterArenaBox )

using namespace sw;

namespace
{
    constexpr float32 kHalfRoot2 = 0.70710678f;

    /** @brief 아레나의 45 도 벽과 같은 상자입니다(가운데 (0, 1, 0), 반 크기 1.5 × 1 × 0.15). */
    ShooterArenaBox makeRotatedWall()
    {
        ShooterArenaBox box;
        box._center   = float3{ 0.0f, 1.0f, 0.0f };
        box._halfSize = float3{ 1.5f, 1.0f, 0.15f };
        box._axisX    = float3{ kHalfRoot2, 0.0f, kHalfRoot2 };
        box._axisZ    = box._axisX.cross( float3{ 0.0f, 1.0f, 0.0f } );
        return box;
    }
} // namespace

SW_TEST_CASE( ShooterArenaBoxTest, RayOnATurnedBoxReturnsTheTurnedFaceNormal )
{
    const ShooterArenaBox box = makeRotatedWall();
    // 상자 +Z 쪽 3 m 에서 면을 똑바로 쏜다 — 면까지 3 - 0.15 m, 법선은 상자 +Z(월드 45 도). 축 상자로 보면 거리 · 법선이 둘 다 다르다.
    Ray ray;
    ray._origin      = box._center + box._axisZ * 3.0f;
    ray._direction   = box._axisZ * -1.0f;
    float32 distance = 0.0f;
    float3  normal{};
    SW_EXPECT_TRUE( box.intersectRay( ray, 10.0f, distance, normal ) );
    SW_EXPECT_NEAR( 2.85f, distance, 1.0e-4f );
    SW_EXPECT_NEAR( -kHalfRoot2, normal._x, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, normal._y, 1.0e-4f );
    SW_EXPECT_NEAR( kHalfRoot2, normal._z, 1.0e-4f );

    // 비스듬히 맞아도 맞은 면의 법선이다(면 위 다른 자리).
    ray._origin    = box._center + box._axisZ * 3.0f + box._axisX * 0.8f + float3{ 0.0f, 0.3f, 0.0f };
    ray._direction = ( box._axisZ * -1.0f + box._axisX * 0.2f ).normalize();
    SW_EXPECT_TRUE( box.intersectRay( ray, 10.0f, distance, normal ) );
    SW_EXPECT_NEAR( 1.0f, normal.dot( box._axisZ ), 1.0e-4f );

    // 사거리 안에 닿지 않으면 출력을 건드리지 않는다.
    float32 untouched = -1.0f;
    SW_EXPECT_TRUE( box.intersectRay( ray, 1.0f, untouched, normal ) == false );
    SW_EXPECT_NEAR( -1.0f, untouched, 0.0f );
}

SW_TEST_CASE( ShooterArenaBoxTest, AxisAlignedBoxKeepsTheWorldFaces )
{
    ShooterArenaBox box;
    box._center   = float3{ 0.0f, 1.0f, -12.0f };
    box._halfSize = float3{ 4.0f, 1.0f, 0.5f };
    Ray ray;
    ray._origin      = float3{ 1.0f, 1.0f, -16.0f };
    ray._direction   = float3{ 0.0f, 0.0f, 1.0f };
    float32 distance = 0.0f;
    float3  normal{};
    SW_EXPECT_TRUE( box.intersectRay( ray, 20.0f, distance, normal ) );
    SW_EXPECT_NEAR( 3.5f, distance, 1.0e-4f );
    SW_EXPECT_NEAR( -1.0f, normal._z, 1.0e-4f );
    SW_EXPECT_NEAR( 2.0f, box.getTop(), 1.0e-6f );
}

SW_TEST_CASE( ShooterArenaBoxTest, BodyCircleIsPushedOutOfTheTurnedFace )
{
    const vector<ShooterArenaBox> listBox{ makeRotatedWall() };
    const ShooterArenaBox&        box = listBox.front();
    // 반지름 0.5 원의 가운데가 돌린 면 0.2 m 앞 — 면에서 0.5 m 앞으로 밀리고 면을 따라서는 움직이지 않는다.
    const float3 position = box._center + box._axisZ * 0.35f + box._axisX * 0.4f + float3{ 0.0f, -0.5f, 0.0f };
    const float3 resolved = ShooterArenaMath::resolveCircle( listBox, position, 0.5f );
    const float3 offset   = resolved - box._center;
    SW_EXPECT_NEAR( 0.65f, offset.dot( box._axisZ ), 1.0e-4f );
    SW_EXPECT_NEAR( 0.4f, offset.dot( box._axisX ), 1.0e-4f );
    SW_EXPECT_NEAR( position._y, resolved._y, 0.0f );

    // 돌린 상자를 감싼 축 상자(±1.17 m) 안이지만 돌린 상자의 면에서 1.1 m 밖 — 밀리지 않는다(축 상자로 판정하면 밀린다).
    const float3 outside = float3{ 0.9f, 0.5f, -0.9f };
    const float3 kept    = ShooterArenaMath::resolveCircle( listBox, outside, 0.2f );
    SW_EXPECT_NEAR( outside._x, kept._x, 0.0f );
    SW_EXPECT_NEAR( outside._z, kept._z, 0.0f );
}

// 엄폐 붙기: 옆면 앞이면 몸 반지름만큼 떨어진 자리에 붙고, 낮은 상자 · 모서리 바깥 · 먼 자리는 받지 않는다.
SW_TEST_CASE( ShooterArenaBoxTest, CoverFaceSnapsBodyToTheSide )
{
    ShooterArenaBox box;
    box._center   = float3{ 0.0f, 0.5f, 0.0f };
    box._halfSize = float3{ 1.0f, 0.5f, 0.25f };
    float3 point{};
    float3 normal{};
    SW_REQUIRE_TRUE( box.tryFindCoverFace( float3{ 0.5f, 0.0f, -1.0f }, 0.35f, 1.2f, 0.6f, point, normal ) );
    SW_EXPECT_NEAR( 0.5f, point._x, 1.0e-4f );
    SW_EXPECT_NEAR( -0.6f, point._z, 1.0e-4f );
    SW_EXPECT_NEAR( -1.0f, normal._z, 1.0e-4f );
    SW_EXPECT_FALSE( box.tryFindCoverFace( float3{ 0.5f, 0.0f, -1.0f }, 0.35f, 1.2f, 1.5f, point, normal ) ); // 낮은 상자
    SW_EXPECT_FALSE( box.tryFindCoverFace( float3{ 1.5f, 0.0f, -1.0f }, 0.35f, 1.2f, 0.6f, point, normal ) ); // 모서리 바깥
    SW_EXPECT_FALSE( box.tryFindCoverFace( float3{ 0.5f, 0.0f, -3.0f }, 0.35f, 1.2f, 0.6f, point, normal ) ); // 멀다
}

SW_TEST_FILE_END()

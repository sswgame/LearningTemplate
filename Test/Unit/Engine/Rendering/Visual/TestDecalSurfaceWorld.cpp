// DecalSurfaceWorldTest — 면 위 데칼 상자(`DecalComponent::computeSurfaceWorld`): 위 축은 법선 × 깊이, 나머지 두 축은 법선에 수직인 크기 길이(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/Component/DecalComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestDecalSurfaceWorld )

using namespace sw;

namespace
{
    /** @brief 데칼 상자가 면 @p normal 에 붙었는지 봅니다 — 위 축 = 법선 × 깊이, 가로 · 세로는 법선 · 서로에 수직이고 길이가 크기다. */
    void expectBoxOnSurface( const float3& point, const float3& normal, float32 angle, float32 size, float32 depth )
    {
        const float3   unit  = float3{ normal }.normalized();
        const float4x4 world = DecalComponent::computeSurfaceWorld( point, normal, angle, size, depth );
        const float3   right{ world._11, world._12, world._13 };
        const float3   up{ world._21, world._22, world._23 };
        const float3   forward{ world._31, world._32, world._33 };
        SW_EXPECT_NEAR( depth, up.dot( unit ), 1.0e-4f ); // 투영 축이 면 법선과 나란하다(기울지 않는다)
        SW_EXPECT_NEAR( depth, up.getLength(), 1.0e-4f );
        SW_EXPECT_NEAR( size, right.getLength(), 1.0e-4f );
        SW_EXPECT_NEAR( size, forward.getLength(), 1.0e-4f );
        SW_EXPECT_NEAR( 0.0f, right.dot( unit ), 1.0e-4f );
        SW_EXPECT_NEAR( 0.0f, forward.dot( unit ), 1.0e-4f );
        SW_EXPECT_NEAR( 0.0f, right.dot( forward ), 1.0e-3f );
        SW_EXPECT_NEAR( point._x, world.getTranslation()._x, 1.0e-6f );
        SW_EXPECT_NEAR( point._y, world.getTranslation()._y, 1.0e-6f );
        SW_EXPECT_NEAR( point._z, world.getTranslation()._z, 1.0e-6f );
    }
} // namespace

/** @brief [DecalSurfaceWorldTest] 정면 벽 · 45 도 벽 · 바닥에서 데칼 상자의 위 축이 면 법선과 나란하고 가로 · 세로가 면 위에 눕는다 — 결함이면 비스듬한 벽의 탄흔이 기운다 */
SW_TEST_CASE( DecalSurfaceWorldTest, BoxStandsOnTheSurfaceNormal )
{
    expectBoxOnSurface( float3{ 1.0f, 2.0f, 3.0f }, float3{ 0.0f, 0.0f, -1.0f }, 0.7f, 2.0f, 0.5f );
    expectBoxOnSurface( float3{ -4.0f, 1.5f, 6.0f }, float3{ 1.0f, 0.0f, 1.0f }, 1.3f, 0.3f, 0.2f ); // 45 도 벽(법선은 단위가 아니어도 된다)
    expectBoxOnSurface( float3{ 0.0f, 0.0f, 0.0f }, float3{ 0.0f, 1.0f, 0.0f }, MathUtil::kTwoPi * 0.25f, 0.5f, 0.1f );
}

SW_TEST_FILE_END()

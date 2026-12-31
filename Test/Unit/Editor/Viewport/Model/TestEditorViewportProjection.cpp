/**
 * @file TestEditorViewportProjection.cpp
 * @brief 상자의 화면 사각형(`SceneViewQuery::projectBoxRect`)이 카메라 뒤로 넘어간 모서리를 근평면에서 잘라 모으는지 봅니다(감사 E-10 — 상자 선택).
 */
#include "pch.h"

#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Editor/Viewport/Model/EditorViewportProjection.h"

#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorViewportProjection )

namespace
{
    /** @brief 원점에서 +Z 를 보는 시야각 90° · 정사각 화면의 뷰-투영입니다. */
    sw::float4x4 makeTestViewProj()
    {
        const sw::float4x4 view = sw::float4x4::makeLookAt( sw::float3{ 0.0f, 0.0f, 0.0f }, sw::float3{ 0.0f, 0.0f, 1.0f }, sw::float3{ 0.0f, 1.0f, 0.0f } );
        const sw::float4x4 proj = sw::float4x4::makePerspectiveFieldOfView( sw::MathUtil::kPi * 0.5f, 1.0f, 0.1f, 1000.0f );
        return view * proj;
    }
} // namespace

/**
 * @brief [EditorViewportProjectionTest] 앞의 작은 상자는 캔버스 안 사각형이고, 카메라를 품은 큰 상자는 캔버스를 다 덮으며, 카메라 뒤 상자는 없다
 */
SW_TEST_CASE( EditorViewportProjectionTest, BoxRectClipsAtNearPlane )
{
    const sw::float4x4 viewProj = makeTestViewProj();
    const sw::float2   canvasPosition{ 0.0f, 0.0f };
    const sw::float2   canvasSize{ 100.0f, 100.0f };
    sw::float2         screenMin{};
    sw::float2         screenMax{};

    const sw::AABB ahead{
        sw::float3{-1.0f, -1.0f,  9.0f},
        sw::float3{ 1.0f,  1.0f, 11.0f}
    };
    SW_REQUIRE_TRUE( sw::SceneViewQuery::projectBoxRect( viewProj, ahead, canvasPosition, canvasSize, screenMin, screenMax ) );
    SW_EXPECT_TRUE( screenMin._x > 0.0f && screenMax._x < 100.0f );
    SW_EXPECT_TRUE( screenMin._y > 0.0f && screenMax._y < 100.0f );
    SW_EXPECT_NEAR( 50.0f, ( screenMin._x + screenMax._x ) * 0.5f, 1e-3f ); // 가운데

    // 카메라를 품은 상자 — 꼭짓점 넷이 뒤에 있다. 앞 꼭짓점만 모으면 캔버스 가운데의 작은 사각형이다.
    const sw::AABB around{
        sw::float3{-5.0f, -5.0f, -5.0f},
        sw::float3{ 5.0f,  5.0f,  5.0f}
    };
    SW_REQUIRE_TRUE( sw::SceneViewQuery::projectBoxRect( viewProj, around, canvasPosition, canvasSize, screenMin, screenMax ) );
    SW_EXPECT_TRUE( screenMin._x <= 0.0f && screenMax._x >= 100.0f );
    SW_EXPECT_TRUE( screenMin._y <= 0.0f && screenMax._y >= 100.0f );

    const sw::AABB behind{
        sw::float3{-1.0f, -1.0f, -11.0f},
        sw::float3{ 1.0f,  1.0f,  -9.0f}
    };
    SW_EXPECT_FALSE( sw::SceneViewQuery::projectBoxRect( viewProj, behind, canvasPosition, canvasSize, screenMin, screenMax ) );
}

/**
 * @brief [EditorViewportProjectionTest] 크기 0 인 손잡이는 축 시작점에서 화면 축 방향으로 가장 짧은 거리만큼 밀리고, 이미 먼 손잡이 · 축 없는 손잡이는 제자리다.
 *        결함이면 반경 0 인 활성자 볼륨의 손잡이 여섯이 원점에 겹쳐 변환 기즈모 가운데를 막는다
 */
SW_TEST_CASE( EditorViewportProjectionTest, ZeroSizeHandleIsPushedAlongItsScreenAxis )
{
    const sw::float4x4 viewProj = makeTestViewProj();
    const sw::float2   canvasPosition{ 0.0f, 0.0f };
    const sw::float2   canvasSize{ 100.0f, 100.0f };
    const sw::float3   center{ 0.0f, 0.0f, 10.0f };
    const sw::float3   axisX{ 1.0f, 0.0f, 0.0f };
    constexpr float32  kMinPixels = 16.0f;
    sw::float2         screen{};

    SW_REQUIRE_TRUE( sw::editor::EditorViewportProjection::projectHandle( viewProj, center, axisX, center, canvasPosition, canvasSize, kMinPixels, screen ) );
    // 시작점(가운데)에서 X 축의 화면 쪽으로 민다 — 화면 좌우의 손잡이 방향은 시점 규약이 정하므로 거리만 본다.
    SW_EXPECT_NEAR( kMinPixels, sw::MathUtil::abs( screen._x - 50.0f ), 1e-3f );
    SW_EXPECT_NEAR( 50.0f, screen._y, 1e-3f );

    const sw::float3 far = center + axisX * 5.0f; // 거리 10 에서 1 m 가 5 px — 25 px 라 밀지 않는다
    SW_REQUIRE_TRUE( sw::editor::EditorViewportProjection::projectHandle( viewProj, center, axisX, far, canvasPosition, canvasSize, kMinPixels, screen ) );
    SW_EXPECT_NEAR( 25.0f, sw::MathUtil::abs( screen._x - 50.0f ), 1e-3f );

    SW_REQUIRE_TRUE( sw::editor::EditorViewportProjection::projectHandle( viewProj, center, sw::float3{}, center, canvasPosition, canvasSize, kMinPixels, screen ) );
    SW_EXPECT_NEAR( 50.0f, screen._x, 1e-3f ); // 축이 없다(점 손잡이) — 제자리
}

/**
 * @brief [EditorViewportProjectionTest] 캔버스의 한 변 바깥에 있는 화면 선분만 거르고, 캔버스를 가로지르거나 굵기만큼 걸친 선분은 남긴다
 * @details 결함: 격자 · 와이어의 화면 밖 선도 정점을 만들어 씬 뷰 그리기가 보이는 선이 아니라 씬의 선 수를 따라갔다.
 */
SW_TEST_CASE( EditorViewportProjectionTest, SegmentsBeyondOneEdgeAreOffCanvas )
{
    using sw::float2;
    using Projection = sw::editor::EditorViewportProjection;
    const float2 canvasPosition{ 100.0f, 50.0f };
    const float2 canvasSize{ 200.0f, 100.0f }; // x 100 ~ 300, y 50 ~ 150

    SW_EXPECT_TRUE( Projection::isSegmentOffCanvas( float2{ 10.0f, 60.0f }, float2{ 90.0f, 140.0f }, canvasPosition, canvasSize, 1.0f ) );   // 왼쪽
    SW_EXPECT_TRUE( Projection::isSegmentOffCanvas( float2{ 310.0f, 60.0f }, float2{ 900.0f, 140.0f }, canvasPosition, canvasSize, 1.0f ) ); // 오른쪽
    SW_EXPECT_TRUE( Projection::isSegmentOffCanvas( float2{ 110.0f, 0.0f }, float2{ 290.0f, 40.0f }, canvasPosition, canvasSize, 1.0f ) );   // 위
    SW_EXPECT_TRUE( Projection::isSegmentOffCanvas( float2{ 110.0f, 160.0f }, float2{ 290.0f, 900.0f }, canvasPosition, canvasSize, 1.0f ) ); // 아래

    SW_EXPECT_FALSE( Projection::isSegmentOffCanvas( float2{ 10.0f, 100.0f }, float2{ 900.0f, 100.0f }, canvasPosition, canvasSize, 1.0f ) ); // 두 끝이 밖이어도 가로지른다
    SW_EXPECT_FALSE( Projection::isSegmentOffCanvas( float2{ 150.0f, 100.0f }, float2{ 900.0f, 900.0f }, canvasPosition, canvasSize, 1.0f ) );
    SW_EXPECT_FALSE( Projection::isSegmentOffCanvas( float2{ 99.0f, 60.0f }, float2{ 99.0f, 140.0f }, canvasPosition, canvasSize, 2.0f ) ); // 굵기만큼은 안에 걸친다
}

SW_TEST_FILE_END()

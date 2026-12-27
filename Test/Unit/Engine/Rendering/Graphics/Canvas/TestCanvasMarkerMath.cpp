// CanvasMarkerMathTest — 화면 마커 투영 식. CPU 투영(WidgetComponent)과 GPU 투영(canvas_marker.hlsl)이 같은 파일(canvas_quad.hlsli)을 컴파일한다.
#include "pch.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCanvasMarkerMath )

/** @brief [CanvasMarkerMathTest] 화면 안은 그대로, 밖은 끄면 숨기고 켜면 여백 안쪽 변에 붙인다. 카메라 뒤는 클립 방향을 쓴다 */
SW_TEST_CASE( CanvasMarkerMathTest, PlacesOnScreenOrEdge )
{
    using Math = sw::shadermath::CanvasMarkerMath;

    const sw::shadermath::CanvasMarkerScreen center = Math::placeOnScreen( 0.0f, 0.0f, 1.0f, 200.0f, 100.0f, 0.0f, 0.0f, 10.0f, 1e-5f, false );
    SW_EXPECT_EQUAL( 1u, center._bVisible );
    SW_EXPECT_EQUAL( 0u, center._bClamped );
    SW_EXPECT_NEAR( 100.0f, center._x, 1e-4f );
    SW_EXPECT_NEAR( 50.0f, center._y, 1e-4f );

    SW_EXPECT_EQUAL( 0u, Math::placeOnScreen( 4.0f, 0.0f, 1.0f, 200.0f, 100.0f, 0.0f, 0.0f, 10.0f, 1e-5f, false )._bVisible );

    const sw::shadermath::CanvasMarkerScreen right = Math::placeOnScreen( 4.0f, 0.0f, 1.0f, 200.0f, 100.0f, 0.0f, 0.0f, 10.0f, 1e-5f, true );
    SW_EXPECT_EQUAL( 1u, right._bClamped );
    SW_EXPECT_NEAR( 190.0f, right._x, 1e-3f );
    SW_EXPECT_NEAR( 50.0f, right._y, 1e-3f );

    // 카메라 뒤 — 클립 y 가 아래(-)면 화면 아래 변에 붙는다.
    const sw::shadermath::CanvasMarkerScreen behind = Math::placeOnScreen( 0.0f, -1.0f, -1.0f, 200.0f, 100.0f, 0.0f, 0.0f, 10.0f, 1e-5f, true );
    SW_EXPECT_NEAR( 100.0f, behind._x, 1e-3f );
    SW_EXPECT_NEAR( 90.0f, behind._y, 1e-3f );
}

/** @brief [CanvasMarkerMathTest] 거리 배율은 범위로 자르고 기준 거리가 0 이면 1 이다. 최대 거리 0 은 제한 없음이다 */
SW_TEST_CASE( CanvasMarkerMathTest, DistanceScaleAndCull )
{
    using Math = sw::shadermath::CanvasMarkerMath;

    SW_EXPECT_NEAR( 1.0f, Math::computeDistanceScale( 50.0f, 0.0f, 0.25f, 2.0f ), 1e-6f );
    SW_EXPECT_NEAR( 0.5f, Math::computeDistanceScale( 20.0f, 10.0f, 0.25f, 2.0f ), 1e-6f );
    SW_EXPECT_NEAR( 2.0f, Math::computeDistanceScale( 100.0f, 1000.0f, 0.25f, 2.0f ), 1e-6f );
    SW_EXPECT_NEAR( 0.25f, Math::computeDistanceScale( 100.0f, 10.0f, 0.25f, 2.0f ), 1e-6f );
    SW_EXPECT_FALSE( Math::isTooFar( 1000.0f, 0.0f ) );
    SW_EXPECT_TRUE( Math::isTooFar( 11.0f, 10.0f ) );
}

SW_TEST_FILE_END()

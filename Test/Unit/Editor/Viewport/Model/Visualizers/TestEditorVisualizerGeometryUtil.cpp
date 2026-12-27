// 시각화 월드 도형 — 수평 호의 각 기준(0 이 +Z) · 세 축의 색 역할 · 십자(감각 · 본 · 소켓 시각화가 쓴다).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerGeometryUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorVisualizerGeometryUtil )

SW_TEST_CASE( EditorVisualizerGeometryTest, ArcStartsForwardAndSweepsTowardPlusX )
{
    sw::vector<sw::editor::EditorVisualizerLine> lines;
    sw::editor::EditorVisualizerGeometryUtil::appendArc( lines, sw::float3{ 1.0f, 2.0f, 3.0f }, 2.0f, 0.0f, sw::MathUtil::kTwoPi * 0.25f, 4,
                                                         sw::editor::EditorVisualizerLine{} );

    SW_REQUIRE_EQUAL( size_t{ 4 }, lines.size() );
    SW_EXPECT_NEAR( 1.0f, lines.front()._from._x, 1.0e-4f );
    SW_EXPECT_NEAR( 2.0f, lines.front()._from._y, 1.0e-4f );
    SW_EXPECT_NEAR( 5.0f, lines.front()._from._z, 1.0e-4f );
    SW_EXPECT_NEAR( 3.0f, lines.back()._to._x, 1.0e-4f );
    SW_EXPECT_NEAR( 3.0f, lines.back()._to._z, 1.0e-4f );

    sw::editor::EditorVisualizerGeometryUtil::appendArc( lines, sw::float3{}, 0.0f, 0.0f, sw::MathUtil::kTwoPi, 8, sw::editor::EditorVisualizerLine{} ); // 반경 0 은 선이 없다
    SW_EXPECT_EQUAL( size_t{ 4 }, lines.size() );
}

SW_TEST_CASE( EditorVisualizerGeometryTest, AxesCarryAxisColorsAndCrossIsCentered )
{
    sw::vector<sw::editor::EditorVisualizerLine> lines;
    const sw::float3                             origin{ 1.0f, 1.0f, 1.0f };
    sw::editor::EditorVisualizerGeometryUtil::appendAxes( lines, origin, sw::quaternion::Identity, 0.5f, sw::editor::EditorVisualizerLine{} );

    SW_REQUIRE_EQUAL( size_t{ 3 }, lines.size() );
    SW_EXPECT_TRUE( lines[0]._colorRole == sw::editor::EditorVisualizerColorRole::AxisX );
    SW_EXPECT_TRUE( lines[2]._colorRole == sw::editor::EditorVisualizerColorRole::AxisZ );
    SW_EXPECT_NEAR( 1.5f, lines[0]._to._x, 1.0e-4f );
    SW_EXPECT_NEAR( 1.5f, lines[1]._to._y, 1.0e-4f );

    lines.clear();
    sw::editor::EditorVisualizerGeometryUtil::appendCross( lines, origin, 0.25f, sw::editor::EditorVisualizerLine{} );
    SW_REQUIRE_EQUAL( size_t{ 3 }, lines.size() );
    SW_EXPECT_NEAR( 0.75f, lines[0]._from._x, 1.0e-4f );
    SW_EXPECT_NEAR( 1.25f, lines[0]._to._x, 1.0e-4f );
}

SW_TEST_FILE_END()

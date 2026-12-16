#include "pch.h"

#include "Editor/Viewport/EditorViewportGuides.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorViewportGuides )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorViewportGuidesTest] 방향 큐브 손잡이는 그리기 전에 배치로 맞출 수 있다 — +Z 를 보는 카메라의 X 손잡이는 큐브 중심 오른쪽이고 누르면 X 축에서 본다. 큐브 밖은 손잡이가 없다.
 * @details 결함: 큐브는 그리기 목록이라 ImGui 항목이 아니고 손잡이 누름을 그리면서 받아, 같은 프레임의 클릭 선택이 먼저 돌아 선택을 비웠다.
 */
SW_TEST_CASE( EditorViewportGuidesTest, OrientationCubeHandleIsFoundBeforeDrawing )
{
    const float2                                     canvasPosition{ 0.0f, 0.0f };
    const float2                                     canvasSize{ 400.0f, 300.0f };
    const EditorViewportGuides::OrientationCubeLayout layout = EditorViewportGuides::computeOrientationCube( canvasPosition, canvasSize, 0.0f, float3{ 0.0f, 0.0f, 0.0f } );
    SW_EXPECT_NEAR( 355.0f, layout._center._x, 1e-3f );
    SW_EXPECT_NEAR( 45.0f, layout._center._y, 1e-3f );

    const float2           xHandle{ layout._center._x + EditorViewportGuides::kOrientationCubeRadius * 0.78f, layout._center._y };
    const optional<uint32> found = layout.findHandleAt( xHandle );
    SW_REQUIRE_TRUE( found.has_value() );
    const EditorViewportGuides::OrientationCubeHandle& handle = layout._arrHandle[*found];
    SW_EXPECT_EQUAL( 0u, handle._axisIndex );
    SW_EXPECT_NEAR( -90.0f, handle._targetRotation._y, 1e-4f );
    SW_EXPECT_FALSE( layout.findHandleAt( float2{ 10.0f, 10.0f } ).has_value() );
}

SW_TEST_FILE_END()

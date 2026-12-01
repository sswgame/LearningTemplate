#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Editor/Common/Widgets/Model/EditorCurveView.h"

#include "Engine/Curve/FloatCurve.h"

using namespace sw;
using namespace sw::editor;

namespace
{
    struct TestEditorCurveViewInternal
    {
        static constexpr float32 kTolerance = 1e-4f;
    };
} // namespace

/**
 * @brief [EditorCurveViewTest] 값 범위는 키 값에 곡선의 넘침까지 담고, 키가 없으면 false 다
 */
SW_TEST_CASE( EditorCurveViewTest, ValueRangeIncludesOvershoot )
{
    FloatCurve curve;
    curve.addKey( 0.0f, 0.0f, CurveInterpolation::Cubic );
    curve.addKey( 2.0f, 4.0f, CurveInterpolation::Cubic );
    curve._listKey[0]._bAutoTangent = false;
    curve._listKey[0]._leaveTangent = 20.0f; // 처음에 가파르게 올라 끝 값을 넘는다
    float32 minValue{ 0.0f };
    float32 maxValue{ 0.0f };
    SW_REQUIRE_TRUE( EditorCurveView::computeValueRange( curve, minValue, maxValue ) );
    SW_EXPECT_NEAR( 0.0f, minValue, TestEditorCurveViewInternal::kTolerance );
    SW_EXPECT_TRUE( maxValue > 4.0f );
    FloatCurve empty;
    SW_EXPECT_FALSE( EditorCurveView::computeValueRange( empty, minValue, maxValue ) );
}

// 키 시각은 이웃 키를 넘지 못한다.
SW_TEST_CASE( EditorCurveViewTest, KeyTimeStaysBetweenNeighbours )
{
    sw::FloatCurve curve;
    (void)curve.addKey( 0.0f, 0.0f );
    (void)curve.addKey( 1.0f, 0.0f );
    (void)curve.addKey( 2.0f, 0.0f );
    SW_EXPECT_TRUE( sw::editor::EditorCurveView::clampKeyTime( curve, 1, 5.0f ) < 2.0f );
    SW_EXPECT_TRUE( sw::editor::EditorCurveView::clampKeyTime( curve, 1, -5.0f ) > 0.0f );
    SW_EXPECT_EQUAL( 1.5f, sw::editor::EditorCurveView::clampKeyTime( curve, 1, 1.5f ) );
    SW_EXPECT_EQUAL( 9.0f, sw::editor::EditorCurveView::clampKeyTime( curve, 2, 9.0f ) );
}

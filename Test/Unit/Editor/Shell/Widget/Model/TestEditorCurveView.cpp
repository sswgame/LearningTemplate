#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Shell/Widget/Model/EditorCurveView.h"

#include "Engine/Data/Curve/FloatCurve.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorCurveView )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorCurveViewTestAccess @brief `EditorCurveView` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorCurveViewTestAccess
    {
        static constexpr const utf8* kTryComputeValueRange = "tryComputeValueRange";

        static bool tryComputeValueRange( const FloatCurve& curve, float32& outMin, float32& outMax ) { return test::ReflectedMethod<bool( const FloatCurve&, float32&, float32& )>::callStatic<EditorCurveView>( kTryComputeValueRange, curve, outMin, outMax ); }
    };

    struct EditorCurveViewTestInternal
    {
        static constexpr float32 kTolerance = MathUtil::kLooseEpsilon;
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
    SW_REQUIRE_TRUE( EditorCurveViewTestAccess::tryComputeValueRange( curve, minValue, maxValue ) );
    SW_EXPECT_NEAR( 0.0f, minValue, EditorCurveViewTestInternal::kTolerance );
    SW_EXPECT_TRUE( maxValue > 4.0f );
    FloatCurve empty;
    SW_EXPECT_FALSE( EditorCurveViewTestAccess::tryComputeValueRange( empty, minValue, maxValue ) );
}

/** @brief [EditorCurveViewTest] 이징 미리보기는 (0,0)→(1,1) 이고 사이 모양은 그 곡선이며, 넘치는 곡선은 화면 범위에 담긴다 */
SW_TEST_CASE( EditorCurveViewTest, EasingPreviewFollowsTheCurve )
{
    const FloatCurve easeIn = EditorCurveView::makeEasingPreview( BlendCurve::EaseIn );
    SW_EXPECT_NEAR( 0.0f, *easeIn.evaluate( 0.0f ), EditorCurveViewTestInternal::kTolerance );
    SW_EXPECT_NEAR( 1.0f, *easeIn.evaluate( 1.0f ), EditorCurveViewTestInternal::kTolerance );
    SW_EXPECT_TRUE( *easeIn.evaluate( 0.5f ) < 0.5f );

    float32 minValue{ 0.0f };
    float32 maxValue{ 0.0f };
    SW_REQUIRE_TRUE( EditorCurveViewTestAccess::tryComputeValueRange( EditorCurveView::makeEasingPreview( BlendCurve::BackOut ), minValue, maxValue ) );
    SW_EXPECT_TRUE( maxValue > 1.0f ); // BackOut 은 목표를 지나쳤다 돌아온다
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

/**
 * @brief [EditorCurveViewTest] 휠 확대 · 축소를 거듭해도 축 폭은 `[kMinSpan, kMaxSpan]` 안에 머물고 고정점은 제자리다
 */
SW_TEST_CASE( EditorCurveViewTest, ZoomKeepsTheSpanBounded )
{
    EditorCurveView view;
    view._frameSize    = float2{ 100.0f, 100.0f };
    const float2 pivot = view.toScreen( 0.5f, 0.5f );
    for ( uint32 step = 0; step < 200; ++step )
    {
        view.zoomAt( pivot, 2.0f );
    }
    SW_EXPECT_NEAR( EditorCurveView::kMinSpan, view._timeMax - view._timeMin, EditorCurveView::kMinSpan * 0.1f );
    SW_EXPECT_NEAR( 0.5f, ( view._timeMin + view._timeMax ) * 0.5f, EditorCurveViewTestInternal::kTolerance );
    for ( uint32 step = 0; step < 200; ++step )
    {
        view.zoomAt( pivot, 0.5f );
    }
    SW_EXPECT_TRUE( view._timeMax - view._timeMin <= EditorCurveView::kMaxSpan );
    SW_EXPECT_TRUE( view._valueMax - view._valueMin <= EditorCurveView::kMaxSpan );
}

/**
 * @brief [EditorCurveViewTest] 큰 시각에서 깊이 확대해도 눈금 번호가 넘치거나 반복이 멈추지 않고, 눈금 수는 상한을 넘지 않는다
 */
SW_TEST_CASE( EditorCurveViewTest, GridTicksSurviveLargeTimesAtDeepZoom )
{
    vector<float32> listTick;
    EditorCurveView::collectGridTicks( 0.0f, 1.0f, 0.25f, listTick );
    SW_REQUIRE_EQUAL( size_t{ 5 }, listTick.size() );
    SW_EXPECT_EQUAL( 0.75f, listTick[3] );

    // 시각 1e4 · 눈금 1e-6 이면 번호가 1e10 이라 int32 를 넘는다.
    EditorCurveView::collectGridTicks( 10000.0f, 10000.001f, 1e-6f, listTick );
    SW_EXPECT_TRUE( listTick.empty() == false );
    SW_EXPECT_TRUE( listTick.size() <= EditorCurveView::kMaxGridTickCount );
    SW_EXPECT_TRUE( listTick.front() >= 9999.99f );

    EditorCurveView::collectGridTicks( 0.0f, 1.0f, 0.0f, listTick );
    SW_EXPECT_TRUE( listTick.empty() );
}

SW_TEST_FILE_END()

// EditorDockLayoutTest — 기본 배치의 나눔 비율(ImGui 없음).
#include "pch.h"

#include "Core/Math/VectorMath.h"

#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorDockLayout )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorDockLayoutTestAccess @brief `EditorDockLayout` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorDockLayoutTestAccess
    {
        static constexpr const utf8* kComputeDefaultDockSplit = "computeDefaultDockSplit";

        static optional<EditorDefaultDockSplit> computeDefaultDockSplit( const float2& dockspaceSize, const float2& textCellSize ) { return test::ReflectedMethod<optional<EditorDefaultDockSplit>( const float2&, const float2& )>::callStatic<EditorDockLayout>( kComputeDefaultDockSplit, dockspaceSize, textCellSize ); }
    };

    const float2 kTextCell{ 7.0f, 17.0f };

    bool isUnitRatio( float32 ratio )
    {
        return 0.0f < ratio && ratio < 1.0f; // NaN 은 두 비교 모두 거짓이다
    }
} // namespace

/**
 * @brief [EditorDockLayoutTest] 최소화한 창(0×0)처럼 작은 도크스페이스는 나누지 않는다 — 나누면 0 / 0 비율이 NaN 으로 도크 트리에 굳었다
 */
SW_TEST_CASE( EditorDockLayoutTest, ATinyDockspaceIsNotSplit )
{
    SW_EXPECT_FALSE( EditorDockLayoutTestAccess::computeDefaultDockSplit( float2{ 0.0f, 0.0f }, kTextCell ).has_value() );
    SW_EXPECT_FALSE( EditorDockLayoutTestAccess::computeDefaultDockSplit( float2{ 1920.0f, 0.0f }, kTextCell ).has_value() );
    SW_EXPECT_FALSE( EditorDockLayoutTestAccess::computeDefaultDockSplit( float2{ 0.0f, 1080.0f }, kTextCell ).has_value() );
}

/**
 * @brief [EditorDockLayoutTest] 나눌 수 있는 도크스페이스는 모든 비율이 0 과 1 사이이고, 좌우 도크 합은 폭의 절반을 넘지 않는다
 */
SW_TEST_CASE( EditorDockLayoutTest, SplitRatiosStayInsideTheDockspace )
{
    for ( const float32 width : { 200.0f, 800.0f, 1920.0f, 3840.0f } )
    {
        const optional<EditorDefaultDockSplit> split = EditorDockLayoutTestAccess::computeDefaultDockSplit( float2{ width, 600.0f }, kTextCell );
        SW_REQUIRE_TRUE( split.has_value() );
        SW_EXPECT_TRUE( isUnitRatio( split->_leftRatio ) );
        SW_EXPECT_TRUE( isUnitRatio( split->_rightRatio ) );
        SW_EXPECT_TRUE( isUnitRatio( split->_bottomRatio ) );
        const float32 sideWidth = split->_leftRatio * width + split->_rightRatio * width * ( 1.0f - split->_leftRatio );
        SW_EXPECT_TRUE( sideWidth <= width * 0.5f + 0.01f );
    }
}

SW_TEST_FILE_END()

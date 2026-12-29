// 화면 배지 집기(`EditorViewportPickViewModel::findBillboardAt`) — 반지름 안의 가장 가까운 배지, 밖이면 없음, 겹치면 가까운 쪽.
#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportPickViewModel.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorViewportPickViewModel )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorViewportPickViewModelTestAccess @brief `EditorViewportPickViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorViewportPickViewModelTestAccess
    {
        static constexpr const utf8* kFindBillboardAt = "findBillboardAt";

        static uint32 findBillboardAt( const vector<EditorVisualizerScreenBillboard>& listBillboard, const float2& point ) { return test::ReflectedMethod<uint32( const vector<EditorVisualizerScreenBillboard>&, const float2& )>::callStatic<EditorViewportPickViewModel>( kFindBillboardAt, listBillboard, point ); }
    };

    sw::editor::EditorVisualizerScreenBillboard makeBillboard( uint64 objectID, float x, float y )
    {
        sw::editor::EditorVisualizerScreenBillboard billboard{};
        billboard._objectID    = objectID;
        billboard._componentID = objectID * 10;
        billboard._screen      = sw::float2{ x, y };
        billboard._radius      = 13.0f;
        return billboard;
    }
} // namespace

SW_TEST_CASE( EditorViewportPickViewModelTest, BillboardInsideRadiusIsFound )
{
    const sw::vector<sw::editor::EditorVisualizerScreenBillboard> listBillboard{ makeBillboard( 1, 100.0f, 100.0f ) };
    SW_EXPECT_EQUAL( uint32{ 0 }, EditorViewportPickViewModelTestAccess::findBillboardAt( listBillboard, sw::float2{ 110.0f, 105.0f } ) );
    SW_EXPECT_EQUAL( sw::constant::invalid_index::kUint32, EditorViewportPickViewModelTestAccess::findBillboardAt( listBillboard, sw::float2{ 120.0f, 100.0f } ) );
}

SW_TEST_CASE( EditorViewportPickViewModelTest, OverlappingBillboardPicksNearest )
{
    const sw::vector<sw::editor::EditorVisualizerScreenBillboard> listBillboard{ makeBillboard( 1, 100.0f, 100.0f ), makeBillboard( 2, 110.0f, 100.0f ) };
    SW_EXPECT_EQUAL( uint32{ 1 }, EditorViewportPickViewModelTestAccess::findBillboardAt( listBillboard, sw::float2{ 108.0f, 100.0f } ) );
    SW_EXPECT_EQUAL( uint32{ 0 }, EditorViewportPickViewModelTestAccess::findBillboardAt( listBillboard, sw::float2{ 101.0f, 100.0f } ) );
}

SW_TEST_CASE( EditorViewportPickViewModelTest, NoBillboardFindsNothing )
{
    const sw::vector<sw::editor::EditorVisualizerScreenBillboard> listBillboard;
    SW_EXPECT_EQUAL( sw::constant::invalid_index::kUint32, EditorViewportPickViewModelTestAccess::findBillboardAt( listBillboard, sw::float2{ 0.0f, 0.0f } ) );
}

SW_TEST_FILE_END()

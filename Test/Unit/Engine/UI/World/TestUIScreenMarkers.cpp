// UIScreenMarkersTest — 화면 마커 표의 위젯 · 앵커 번호 · 마커 화면 수명. 창 없는 입력 관리자 위의 UI 시스템이다(nogpu).
#include "pch.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/World/UIScreenMarkers.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/UI/UISubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestUIScreenMarkers )

using namespace sw;

/** @brief [UIScreenMarkersTest] 뗀 마커의 앵커 번호는 다음 마커가 다시 쓰고 GPU 기록도 내려간다. 마커 화면은 첫 마커가 올리고 마지막 마커가 닫는다 */
SW_TEST_CASE( UIScreenMarkersTest, RemovedMarkerReturnsItsAnchor )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        UISubsystem uiSystem;
        SW_REQUIRE_TRUE( UISubsystemTestAccess::initialize( uiSystem, input, nullptr, AssetID{} ) );
        UIScreenMarkers markers;
        markers.initialize( uiSystem );
        SW_EXPECT_NULL( markers.findScreen() );

        const WidgetID first  = markers.add( make_unique<BoxPanel>() );
        const WidgetID second = markers.add( make_unique<BoxPanel>() );
        SW_REQUIRE_NOT_NULL( markers.findScreen() );
        SW_REQUIRE_NOT_NULL( markers.find( first ) );
        SW_REQUIRE_NOT_NULL( markers.find( second ) );
        const uint32 firstAnchor = markers.find( first )->getPaintAnchor();
        SW_EXPECT_TRUE( firstAnchor != markers.find( second )->getPaintAnchor() );

        markers.setGPUMarker( firstAnchor, CanvasMarkerRecord{} );
        SW_EXPECT_EQUAL( 1u, markers.getGPUMarkerCount() );
        markers.remove( first );
        SW_EXPECT_NULL( markers.find( first ) );
        SW_EXPECT_EQUAL( 0u, markers.getGPUMarkerCount() );

        const WidgetID third = markers.add( make_unique<BoxPanel>() );
        SW_REQUIRE_NOT_NULL( markers.find( third ) );
        SW_EXPECT_EQUAL( firstAnchor, markers.find( third )->getPaintAnchor() );

        markers.remove( second );
        SW_EXPECT_NOT_NULL( markers.findScreen() );
        markers.remove( third );
        SW_EXPECT_NULL( markers.findScreen() );
        markers.shutdown();
        UISubsystemTestAccess::shutdown( uiSystem );
    }
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()

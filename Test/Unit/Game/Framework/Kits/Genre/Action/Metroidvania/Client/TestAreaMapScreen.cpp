// AreaMapScreenTest: 전체 지도의 방 고르기, 패널 배율, 방 · 표시 위젯 짓기(nogpu, 화면을 열지 않는다).
#include "pch.h"

#include "Core/Container/map.h"
#include "Core/Math/MathUtil.h"

#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/Client/AreaMapDesc.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAreaMapScreen )

using namespace sw;

namespace
{
    /** @struct AreaMapDescTestAccess @brief `AreaMapDesc` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AreaMapDescTestAccess
    {
        static constexpr const utf8* kPopulateMap = "populateMap";

        static bool populateMap( const AreaMapDesc& self, PanelWidget& map ) { return test::ReflectedMethod<bool( PanelWidget& )>::call( self, kPopulateMap, map ); }
    };

    /** @struct AreaGraphTestAccess @brief `AreaGraph` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AreaGraphTestAccess
    {
        static constexpr const utf8* kDiscoverArea = "discoverArea";

        static bool discoverArea( AreaGraph& self, const hashed_string& areaID ) { return test::ReflectedMethod<bool( const hashed_string& )>::call( self, kDiscoverArea, areaID ); }
    };

    constexpr float32 kTolerance = MathUtil::kCoarseEpsilon;

    struct AreaMapScreenTestInternal
    {
        static AreaDef makeArea( const utf8* pID, float32 x, float32 width, float32 height )
        {
            AreaDef area;
            area._id     = hashed_string( pID );
            area._x      = x;
            area._width  = width;
            area._height = height;
            return area;
        }

        static void setFixedSize( CanvasPanel& map, float32 width, float32 height )
        {
            WidgetLayoutSlot slot = map.getLayoutSlot();
            slot._widthOverride   = width;
            slot._heightOverride  = height;
            map.setLayoutSlot( slot );
        }
    };
} // namespace

/** @brief [AreaMapScreenTest] 가로로 긴 지도는 폭에 맞추고 비율을 지키며, 지도의 위(+y)는 패널의 위(-y)다 */
SW_TEST_CASE( AreaMapScreenTest, ProjectionKeepsAspectAndFlipsUp )
{
    AreaMapRoom room;
    room._min                                    = float2{ 10.0f, 0.0f };
    room._max                                    = float2{ 30.0f, 10.0f };
    const optional<AreaMapProjection> projection = AreaMapProjection::make( { room }, float2{ 200.0f, 200.0f } );
    SW_REQUIRE_TRUE( projection.has_value() );
    SW_EXPECT_NEAR( 10.0f, projection->_scale, kTolerance );
    const float2 topRight = projection->computePanelPosition( room._max );
    SW_EXPECT_NEAR( 100.0f, topRight._x, kTolerance );
    SW_EXPECT_NEAR( -50.0f, topRight._y, kTolerance );
}

/** @brief [AreaMapScreenTest] 방이 없거나 넓이가 없으면 배율이 없다 */
SW_TEST_CASE( AreaMapScreenTest, NothingToShowHasNoProjection )
{
    SW_EXPECT_FALSE( AreaMapProjection::make( {}, float2{ 200.0f, 200.0f } ).has_value() );
    SW_EXPECT_FALSE( AreaMapProjection::make( { AreaMapRoom{} }, float2{ 200.0f, 200.0f } ).has_value() );
}

/** @brief [AreaMapScreenTest] 발견하지 않은 방은 빼고, 발견 · 방문 · 지금 있는 방을 가른다 */
SW_TEST_CASE( AreaMapScreenTest, CollectsDiscoveredRoomsWithTheirState )
{
    using Internal = AreaMapScreenTestInternal;
    AreaGraph graph;
    SW_REQUIRE_TRUE( graph.addArea( Internal::makeArea( "hall", 0.0f, 10.0f, 8.0f ) ) );
    SW_REQUIRE_TRUE( graph.addArea( Internal::makeArea( "kitchen", 10.0f, 5.0f, 8.0f ) ) );
    SW_REQUIRE_TRUE( graph.addArea( Internal::makeArea( "cellar", 15.0f, 5.0f, 8.0f ) ) );
    SW_REQUIRE_TRUE( graph.addArea( Internal::makeArea( "secret", 20.0f, 5.0f, 8.0f ) ) );
    (void)graph.enterArea( hashed_string( "hall" ) );
    (void)graph.enterArea( hashed_string( "kitchen" ) );
    (void)AreaGraphTestAccess::discoverArea( graph, hashed_string( "cellar" ) );

    const vector<AreaMapRoom> listRoom = AreaMapRoom::collect(graph, hashed_string( "kitchen" ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listRoom.size() );
    SW_EXPECT_TRUE( listRoom[0]._state == AreaMapRoomState::Visited );
    SW_EXPECT_TRUE( listRoom[1]._state == AreaMapRoomState::Current );
    SW_EXPECT_TRUE( listRoom[2]._state == AreaMapRoomState::Discovered );
    SW_EXPECT_NEAR( 15.0f, listRoom[1]._max._x, kTolerance );
}

/** @brief [AreaMapScreenTest] 방은 스타일 클래스를 가진 칸으로 놓이고 표시는 그 위에 온다. 다시 지으면 쌓이지 않는다 */
SW_TEST_CASE( AreaMapScreenTest, PopulatePlacesRoomsThenMarkers )
{
    CanvasPanel map;
    AreaMapScreenTestInternal::setFixedSize( map, 400.0f, 200.0f );
    AreaMapDesc desc;
    AreaMapRoom room;
    room._max   = float2{ 20.0f, 10.0f };
    room._state = AreaMapRoomState::Current;
    desc._listRoom.push_back( room );
    AreaMapDesc::Marker marker;
    marker._position = float2{ 0.0f, 10.0f };
    marker._label    = "Shop";
    desc._listMarker.push_back( marker );

    SW_REQUIRE_TRUE( AreaMapDescTestAccess::populateMap( desc, map ) );
    SW_REQUIRE_TRUE( AreaMapDescTestAccess::populateMap( desc, map ) );
    SW_REQUIRE_EQUAL( 2u, map.getChildCount() );
    const Widget& cell = *map.getChild( 0 );
    SW_EXPECT_TRUE( cell.getStyleClass() == "area current" );
    SW_EXPECT_NEAR( -200.0f, cell.getLayoutSlot()._offsetMin._x, kTolerance );
    SW_EXPECT_NEAR( -100.0f, cell.getLayoutSlot()._offsetMin._y, kTolerance );
    SW_EXPECT_NEAR( 200.0f, cell.getLayoutSlot()._offsetMax._x, kTolerance );
    SW_EXPECT_NEAR( 100.0f, cell.getLayoutSlot()._offsetMax._y, kTolerance );
    const Widget& label = *map.getChild( 1 );
    SW_EXPECT_TRUE( label.getLayoutSlot()._bAutoSize );
    SW_EXPECT_NEAR( -200.0f, label.getLayoutSlot()._offsetMin._x, kTolerance );
    SW_EXPECT_NEAR( -100.0f, label.getLayoutSlot()._offsetMin._y, kTolerance );
}

/** @brief [AreaMapScreenTest] 크기를 고정하지 않은 패널은 배율을 정할 수 없어 오류다 */
SW_TEST_CASE( AreaMapScreenTest, PopulateRejectsAPanelWithoutFixedSize )
{
    SW_EXPECT_LOG( "AreaMap.NeedsFixedSize" );
    CanvasPanel map;
    SW_EXPECT_FALSE( AreaMapDescTestAccess::populateMap( AreaMapDesc{}, map ) );
}

SW_TEST_FILE_END()

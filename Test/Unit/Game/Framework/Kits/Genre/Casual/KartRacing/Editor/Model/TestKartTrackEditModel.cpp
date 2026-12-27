#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Editor/Model/KartTrackEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestKartTrackEditModel )

// KartTrackEditModelTest — 카트 코스 편집 모델: 조절점 옮기기 · 더하기 · 빼기와 코스 길이, 표지(체크포인트 · 코인 · 아이템 상자 · 부스트 패드) 놓기 · 옮기기 · 빼기, 노면 구간의 가장자리 끌기.
// 명령마다 실행 → 되돌리기 한 단계 → 다시 하기를 보고, 고친 원문을 런타임 로더(`KartTrackCatalog`)로 다시 읽어 같은 값인지 본다(데이터 왕복). 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 한 변 40 m 인 정사각형 조절점 넷의 트랙(체크포인트 하나 · 아이템 상자 하나 · 노면 구간 하나)과, 조절점이 없어 씬 스플라인을 달리는 트랙. */
    constexpr const utf8* kTrackXML = "<KartTrackCatalog>\n"
                                      "  <Track id=\"square\" name=\"Square\" width=\"10\" laps=\"1\" samples=\"8\" offroadScale=\"0.5\">\n"
                                      "    <!-- 한 변 40 m -->\n"
                                      "    <Point x=\"20\" z=\"20\"/>\n"
                                      "    <Point x=\"-20\" z=\"20\"/>\n"
                                      "    <Point x=\"-20\" z=\"-20\"/>\n"
                                      "    <Point x=\"20\" z=\"-20\"/>\n"
                                      "    <Checkpoint at=\"0.5\"/>\n"
                                      "    <ItemBox at=\"0.25\" offset=\"2\"/>\n"
                                      "    <Surface from=\"0.6\" to=\"0.7\" scale=\"0.6\"/>\n"
                                      "  </Track>\n"
                                      "  <Track id=\"scene_road\" name=\"Scene Road\" width=\"10\" laps=\"1\"/>\n"
                                      "</KartTrackCatalog>\n";

    constexpr float32 kTolerance     = MathUtil::kLooseEpsilon;
    constexpr float32 kPolygonLength = 160.0f; ///< 조절점을 곧게 이은 둘레 — 조절점을 지나는 중심선은 이보다 짧을 수 없다
    constexpr uint32  kSquare        = 0;
    constexpr uint32  kSceneRoad     = 1;

    /** @brief 반사 칸 줄 @p listRow 에서 속성 이름이 @p name 인 줄입니다. 없으면 nullptr 입니다. */
    const CatalogFieldRow* findFieldRow( const vector<CatalogFieldRow>& listRow, string_view name )
    {
        for ( const CatalogFieldRow& row : listRow )
        {
            if ( row._name == name )
                return &row;
        }
        return nullptr;
    }
} // namespace

// 조절점을 밖으로 옮기면 코스가 길어지고, 되돌리기 한 단계로 돌아오며, 고친 글을 런타임 로더가 같은 자리로 읽는다. 조절점은 더하고 빼되 셋 아래로는 빼지 않는다.
SW_TEST_CASE( KartTrackEditModelTest, PointEditsChangeTheLengthAndRoundTrip )
{
    CommandStack       modelStack{ kTestLimit };
    KartTrackEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kTrackXML ) );
    SW_REQUIRE_EQUAL( 2u, model.getTrackCount() );
    SW_REQUIRE_TRUE( model.findTrack( kSquare ) != nullptr );
    SW_EXPECT_EQUAL( size_t( 4 ), model.findTrack( kSquare )->_listPoint.size() );
    const float32 length = model.getTrackLength( kSquare );
    SW_EXPECT_TRUE( length >= kPolygonLength );
    SW_EXPECT_NEAR( 0.0f, model.getTrackLength( kSceneRoad ), kTolerance ); // 조절점이 없는 트랙은 세울 길이 없다
    SW_EXPECT_NEAR( 0.0f, model.getTrackLength( 9 ), kTolerance );          // 없는 트랙

    SW_REQUIRE_TRUE( model.setPointPosition( kSquare, 0, 35.0f, 35.0f ) );
    SW_EXPECT_NEAR( 35.0f, model.getCatalog().getAt( kSquare )._listControlPoint[0]._x, kTolerance );
    SW_EXPECT_NEAR( 35.0f, model.getCatalog().getAt( kSquare )._listControlPoint[0]._z, kTolerance );
    SW_EXPECT_TRUE( model.getTrackLength( kSquare ) > length );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 한 변 40 m -->" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().isUnsaved() );

    KartTrackCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "KartTrackEditModelTest" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), reloaded.getCount() );
    SW_EXPECT_NEAR( 35.0f, reloaded.getAt( kSquare )._listControlPoint[0]._x, kTolerance );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_NEAR( length, model.getTrackLength( kSquare ), kTolerance );
    SW_EXPECT_EQUAL( string( kTrackXML ), model.getDocument().getText() );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_NEAR( 35.0f, model.getCatalog().getAt( kSquare )._listControlPoint[0]._x, kTolerance );

    SW_REQUIRE_TRUE( model.addPoint( kSquare ) ); // 마지막 점 (20, -20) 과 첫 점 (35, 35) 의 가운데
    SW_REQUIRE_EQUAL( size_t( 5 ), model.getCatalog().getAt( kSquare )._listControlPoint.size() );
    SW_EXPECT_NEAR( 27.5f, model.getCatalog().getAt( kSquare )._listControlPoint[4]._x, kTolerance );
    SW_EXPECT_NEAR( 7.5f, model.getCatalog().getAt( kSquare )._listControlPoint[4]._z, kTolerance );
    SW_REQUIRE_TRUE( model.removePoint( kSquare, 4 ) );
    SW_REQUIRE_TRUE( model.removePoint( kSquare, 3 ) );
    SW_EXPECT_FALSE( model.removePoint( kSquare, 0 ) );  // 셋 아래로는 빼지 않는다
    SW_EXPECT_FALSE( model.addPoint( kSceneRoad ) );     // 씬 스플라인을 달리는 트랙
    SW_EXPECT_FALSE( model.setPointPosition( kSquare, 9, 0.0f, 0.0f ) ); // 없는 조절점
}

// 표지는 종류 순으로 줄을 서고 새 표지는 그 종류의 끝이다. 옮기면 한 바퀴(0..1) 안에 머물고, 체크포인트는 결승선에서 떨어진 자리까지만 간다.
SW_TEST_CASE( KartTrackEditModelTest, MarkersAreAddedMovedAndRemoved )
{
    CommandStack       modelStack{ kTestLimit };
    KartTrackEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kTrackXML ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.findTrack( kSquare )->_listMarker.size() );
    SW_EXPECT_TRUE( model.findTrack( kSquare )->_listMarker[0]._type == KartMarkerType::Checkpoint );
    SW_EXPECT_TRUE( model.findTrack( kSquare )->_listMarker[1]._type == KartMarkerType::ItemBox );
    SW_EXPECT_NEAR( 2.0f, model.findTrack( kSquare )->_listMarker[1]._offset, kTolerance );

    const optional<uint32> coin = model.addMarker( kSquare, KartMarkerType::Coin, 0.1234f );
    SW_REQUIRE_TRUE( coin.has_value() );
    SW_EXPECT_EQUAL( 1u, *coin ); // 체크포인트 다음, 아이템 상자 앞
    SW_REQUIRE_EQUAL( size_t( 3 ), model.findTrack( kSquare )->_listMarker.size() );
    SW_EXPECT_NEAR( 0.123f, model.findTrack( kSquare )->_listMarker[*coin]._at, kTolerance ); // 1/1000 단위
    SW_EXPECT_EQUAL( size_t( 1 ), model.getCatalog().getAt( kSquare )._listCoin.size() );

    SW_REQUIRE_TRUE( model.moveMarker( kSquare, *coin, 0.5f ) );
    SW_EXPECT_NEAR( 0.623f, model.findTrack( kSquare )->_listMarker[*coin]._at, kTolerance );
    SW_REQUIRE_TRUE( model.moveMarker( kSquare, *coin, 5.0f ) ); // 한 바퀴 끝에서 멈춘다
    SW_EXPECT_NEAR( 1.0f, model.findTrack( kSquare )->_listMarker[*coin]._at, kTolerance );
    SW_EXPECT_FALSE( model.moveMarker( kSquare, *coin, 1.0f ) ); // 더 갈 곳이 없다
    SW_REQUIRE_TRUE( model.moveMarker( kSquare, 0, 5.0f ) );     // 체크포인트는 결승선 앞에서 멈춘다
    SW_EXPECT_NEAR( 1.0f - KartTrackEditModel::kCheckpointMargin, model.findTrack( kSquare )->_listMarker[0]._at, kTolerance );
    SW_REQUIRE_TRUE( model.findTrack( kSquare )->_path.isValid() );
    SW_EXPECT_EQUAL( 1, model.findTrack( kSquare )->_path.getCheckpointCount() ); // 달리는 길에도 문이 그대로 선다

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_NEAR( 0.5f, model.findTrack( kSquare )->_listMarker[0]._at, kTolerance );
    SW_REQUIRE_TRUE( modelStack.redo() );

    SW_REQUIRE_TRUE( model.removeMarker( kSquare, *coin ) );
    SW_EXPECT_EQUAL( size_t( 2 ), model.findTrack( kSquare )->_listMarker.size() );
    SW_EXPECT_TRUE( model.getCatalog().getAt( kSquare )._listCoin.empty() );
    SW_EXPECT_FALSE( model.removeMarker( kSquare, 9 ) );                                 // 없는 표지
    SW_EXPECT_FALSE( model.addMarker( 9, KartMarkerType::Coin, 0.5f ).has_value() );     // 없는 트랙
    SW_EXPECT_TRUE( model.addMarker( kSceneRoad, KartMarkerType::ItemBox, 0.5f ).has_value() ); // 표지는 조절점이 없는 트랙에도 놓는다
}

// 노면 구간은 두 가장자리와 통째로 끈다 — 한 바퀴 안에서, 가장 짧은 길이를 지키며 움직이고 긴 소수를 남기지 않는다.
SW_TEST_CASE( KartTrackEditModelTest, SurfaceEdgesStayInsideTheLap )
{
    constexpr float32  kMinSpan = 0.005f;
    CommandStack       modelStack{ kTestLimit };
    KartTrackEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kTrackXML ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.findTrack( kSquare )->_listSurface.size() );

    SW_REQUIRE_TRUE( model.moveSurfaceEdge( kSquare, 0, EditorTimelineDragTarget::SectionEnd, 0.05f, kMinSpan ) );
    SW_EXPECT_NEAR( 0.75f, model.findTrack( kSquare )->_listSurface[0]._to, kTolerance );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "to=\"0.75\"" ) != string::npos );
    SW_REQUIRE_TRUE( model.moveSurfaceEdge( kSquare, 0, EditorTimelineDragTarget::SectionBegin, 1.0f, kMinSpan ) ); // 끝을 넘지 않는다
    SW_EXPECT_NEAR( 0.75f - kMinSpan, model.findTrack( kSquare )->_listSurface[0]._from, kTolerance );
    SW_REQUIRE_TRUE( model.moveSurfaceEdge( kSquare, 0, EditorTimelineDragTarget::Section, 1.0f, kMinSpan ) ); // 한 바퀴 끝에서 멈춘다
    SW_EXPECT_NEAR( 1.0f, model.findTrack( kSquare )->_listSurface[0]._to, kTolerance );
    SW_EXPECT_NEAR( 1.0f - kMinSpan, model.findTrack( kSquare )->_listSurface[0]._from, kTolerance );
    SW_EXPECT_FALSE( model.moveSurfaceEdge( kSquare, 0, EditorTimelineDragTarget::Section, 1.0f, kMinSpan ) );
    SW_EXPECT_FALSE( model.moveSurfaceEdge( kSquare, 3, EditorTimelineDragTarget::SectionEnd, 0.1f, kMinSpan ) ); // 없는 구간

    KartTrackCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "KartTrackEditModelTest" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), reloaded.getAt( kSquare )._listSurfaceZone.size() );
    SW_EXPECT_NEAR( 1.0f, reloaded.getAt( kSquare )._listSurfaceZone[0]._to, kTolerance );
}

// 손으로 적은 값이 도구의 한계 밖이어도(가장 짧은 길이보다 짧은 구간 · 결승선에 붙은 체크포인트) 끄는 방향과 반대로 튀지 않는다.
SW_TEST_CASE( KartTrackEditModelTest, DragsFromOutsideTheLimitsNeverJumpBack )
{
    constexpr const utf8* kTightXML = "<KartTrackCatalog>\n"
                                      "  <Track id=\"tight\" name=\"Tight\" width=\"10\" laps=\"1\">\n"
                                      "    <Checkpoint at=\"0.995\"/>\n"
                                      "    <Surface from=\"0.6\" to=\"0.602\" scale=\"0.6\"/>\n"
                                      "  </Track>\n"
                                      "</KartTrackCatalog>\n";
    constexpr float32  kMinSpan = 0.005f;
    CommandStack       modelStack{ kTestLimit };
    KartTrackEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kTightXML ) );

    SW_EXPECT_FALSE( model.moveSurfaceEdge( 0, 0, EditorTimelineDragTarget::SectionBegin, 0.01f, kMinSpan ) );
    SW_EXPECT_FALSE( model.moveSurfaceEdge( 0, 0, EditorTimelineDragTarget::SectionEnd, -0.01f, kMinSpan ) );
    SW_EXPECT_FALSE( model.moveMarker( 0, 0, 0.002f ) );
    SW_EXPECT_EQUAL( string( kTightXML ), model.getDocument().getText() );

    SW_REQUIRE_TRUE( model.moveSurfaceEdge( 0, 0, EditorTimelineDragTarget::SectionBegin, -0.01f, kMinSpan ) );
    SW_EXPECT_NEAR( 0.59f, model.findTrack( 0 )->_listSurface[0]._from, kTolerance );
    SW_REQUIRE_TRUE( model.moveMarker( 0, 0, -0.1f ) );
    SW_EXPECT_NEAR( 0.895f, model.findTrack( 0 )->_listMarker[0]._at, kTolerance );
}

// 표지 · 노면 구간 · 조절점의 나머지 칸(옆 비킴 · 패드 크기 · 노면 성질 · 높이)은 런타임 정의의 반사 칸 줄로 고친다. 줄이 읽는 런타임 값은 그 원소의 것이고, 범위 밖 값은 로더가 거절한다.
SW_TEST_CASE( KartTrackEditModelTest, FieldRowsEditOffsetPadSizeSurfacePropertiesAndPointHeight )
{
    CommandStack       modelStack{ kTestLimit };
    KartTrackEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kTrackXML ) );
    vector<CatalogFieldRow> listRow;

    // 아이템 상자(표지 1)의 옆 비킴
    const optional<CatalogFieldSource> box = model.findMarkerParams( kSquare, 1 );
    SW_REQUIRE_TRUE( box.has_value() );
    model.collectFieldRows( box->_element, *box->_pType, box->_pValue, listRow );
    const CatalogFieldRow* pOffset = findFieldRow( listRow, "offset" );
    SW_REQUIRE_TRUE( pOffset != nullptr );
    SW_EXPECT_EQUAL( string( "2" ), pOffset->_text );
    SW_REQUIRE_TRUE( model.commitField( box->_element, *pOffset, "-3.5" ) );
    SW_EXPECT_NEAR( -3.5f, model.getCatalog().getAt( kSquare )._listItemBox[0]._offset, kTolerance );
    SW_EXPECT_NEAR( -3.5f, model.findTrack( kSquare )->_listMarker[1]._offset, kTolerance );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_NEAR( 2.0f, model.getCatalog().getAt( kSquare )._listItemBox[0]._offset, kTolerance );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_FALSE( model.findMarkerParams( kSquare, 0 ).has_value() ); // 체크포인트는 칸이 `at` 하나라 줄이 없다
    SW_EXPECT_FALSE( model.findMarkerParams( kSquare, 9 ).has_value() ); // 없는 표지

    // 부스트 패드의 크기 — 적지 않은 칸은 정의의 기본값이 보이고, 음수 폭은 로더가 거절한다
    const optional<uint32> pad = model.addMarker( kSquare, KartMarkerType::BoostPad, 0.4f );
    SW_REQUIRE_TRUE( pad.has_value() );
    const optional<CatalogFieldSource> padParams = model.findMarkerParams( kSquare, *pad );
    SW_REQUIRE_TRUE( padParams.has_value() );
    model.collectFieldRows( padParams->_element, *padParams->_pType, padParams->_pValue, listRow );
    const CatalogFieldRow* pWidth = findFieldRow( listRow, "width" );
    SW_REQUIRE_TRUE( pWidth != nullptr );
    SW_EXPECT_FALSE( pWidth->_text.empty() );
    SW_EXPECT_NEAR( 4.0f, model.getCatalog().getAt( kSquare )._listBoostPad[0]._width, kTolerance );
    const CatalogFieldRow widthRow = *pWidth; // 명령이 행을 다시 지어도 줄은 남는다
    SW_REQUIRE_TRUE( model.commitField( padParams->_element, widthRow, "6" ) );
    SW_EXPECT_NEAR( 6.0f, model.getCatalog().getAt( kSquare )._listBoostPad[0]._width, kTolerance );
    // 틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_FALSE( model.commitField( padParams->_element, widthRow, "-1" ) );
    SW_EXPECT_NEAR( 6.0f, model.getCatalog().getAt( kSquare )._listBoostPad[0]._width, kTolerance );

    // 노면 구간의 성질 — 종류는 열거형 줄이다
    const optional<CatalogFieldSource> surface = model.findSurfaceParams( kSquare, 0 );
    SW_REQUIRE_TRUE( surface.has_value() );
    model.collectFieldRows( surface->_element, *surface->_pType, surface->_pValue, listRow );
    const CatalogFieldRow* pScale = findFieldRow( listRow, "scale" );
    const CatalogFieldRow* pType  = findFieldRow( listRow, "type" );
    SW_REQUIRE_TRUE( pScale != nullptr );
    SW_REQUIRE_TRUE( pType != nullptr );
    SW_EXPECT_EQUAL( string( "0.6" ), pScale->_text );
    SW_EXPECT_TRUE( pType->_type == CatalogFieldType::Enum );
    SW_EXPECT_EQUAL( static_cast<int64>( KartZoneType::Surface ), pType->_value );
    const CatalogFieldRow typeRow = *pType;
    SW_REQUIRE_TRUE( model.commitField( surface->_element, typeRow, "Water" ) );
    SW_EXPECT_TRUE( model.getCatalog().getAt( kSquare )._listSurfaceZone[0]._type == KartZoneType::Water );
    SW_EXPECT_FALSE( model.findSurfaceParams( kSquare, 9 ).has_value() ); // 없는 구간

    // 조절점의 높이 — 런타임 값은 float3 라 정의 꼴로 옮겨 줄을 모은다(창이 하는 그대로)
    const int32       pointElement = model.findTrack( kSquare )->_listPoint[0];
    KartTrackPointDef point;
    point._x = 20.0f;
    point._z = 20.0f;
    model.collectFieldRows( pointElement, *KartTrackPointDef::StaticType(), &point, listRow );
    const CatalogFieldRow* pHeight = findFieldRow( listRow, "y" );
    SW_REQUIRE_TRUE( pHeight != nullptr );
    const CatalogFieldRow heightRow = *pHeight;
    SW_REQUIRE_TRUE( model.commitField( pointElement, heightRow, "4" ) );
    SW_EXPECT_NEAR( 4.0f, model.getCatalog().getAt( kSquare )._listControlPoint[0]._y, kTolerance );
    SW_EXPECT_NEAR( 20.0f, model.getCatalog().getAt( kSquare )._listControlPoint[0]._x, kTolerance );

    KartTrackCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "KartTrackEditModelTest" ) );
    SW_EXPECT_NEAR( -3.5f, reloaded.getAt( kSquare )._listItemBox[0]._offset, kTolerance );
    SW_EXPECT_NEAR( 6.0f, reloaded.getAt( kSquare )._listBoostPad[0]._width, kTolerance );
    SW_EXPECT_NEAR( 4.0f, reloaded.getAt( kSquare )._listControlPoint[0]._y, kTolerance );
}

// 노면 구간을 더하고 뺀다. 새 구간은 한 바퀴 안에 놓이고(끝을 넘으면 앞으로 당긴다) 성질은 정의의 기본값이다. 행이 아닌 구간(씬 길 구간)이 앞에 있어도 칸 줄은 제 구간의 값을 읽는다.
SW_TEST_CASE( KartTrackEditModelTest, SurfacesAreAddedAndRemoved )
{
    constexpr const utf8* kZoneXML = "<KartTrackCatalog>\n"
                                     "  <Track id=\"zones\" name=\"Zones\" width=\"10\" laps=\"1\">\n"
                                     "    <Surface section=\"mud\" scale=\"0.3\"/>\n"
                                     "    <Surface from=\"0.6\" to=\"0.7\" scale=\"0.6\"/>\n"
                                     "  </Track>\n"
                                     "</KartTrackCatalog>\n";
    constexpr float32  kSpan = 0.05f;
    CommandStack       modelStack{ kTestLimit };
    KartTrackEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kZoneXML ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.findTrack( 0 )->_listSurface.size() ); // 씬 길 구간은 행이 아니다
    const optional<CatalogFieldSource> first = model.findSurfaceParams( 0, 0 );
    SW_REQUIRE_TRUE( first.has_value() );
    SW_EXPECT_NEAR( 0.6f, static_cast<const KartSurfaceZoneDef*>( first->_pValue )->_speedScale, kTolerance ); // 앞의 씬 길 구간(0.3)이 아니다

    const optional<uint32> added = model.addSurface( 0, 0.2f, kSpan );
    SW_REQUIRE_TRUE( added.has_value() );
    SW_EXPECT_EQUAL( 1u, *added );
    SW_EXPECT_NEAR( 0.2f, model.findTrack( 0 )->_listSurface[1]._from, kTolerance );
    SW_EXPECT_NEAR( 0.25f, model.findTrack( 0 )->_listSurface[1]._to, kTolerance );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getCatalog().getAt( 0 )._listSurfaceZone.size() );
    SW_EXPECT_NEAR( 1.0f, model.getCatalog().getAt( 0 )._listSurfaceZone[2]._speedScale, kTolerance ); // 성질은 기본값 — 바닥 그대로

    const optional<uint32> tail = model.addSurface( 0, 0.99f, kSpan ); // 한 바퀴 끝을 넘지 않게 앞으로 당긴다
    SW_REQUIRE_TRUE( tail.has_value() );
    SW_EXPECT_NEAR( 0.95f, model.findTrack( 0 )->_listSurface[*tail]._from, kTolerance );
    SW_EXPECT_NEAR( 1.0f, model.findTrack( 0 )->_listSurface[*tail]._to, kTolerance );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( size_t( 2 ), model.findTrack( 0 )->_listSurface.size() );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_EQUAL( size_t( 3 ), model.findTrack( 0 )->_listSurface.size() );

    SW_REQUIRE_TRUE( model.removeSurface( 0, 0 ) ); // 0.6..0.7 을 뺀다 — 남은 첫 행은 0.2..0.25 다
    SW_REQUIRE_EQUAL( size_t( 2 ), model.findTrack( 0 )->_listSurface.size() );
    SW_EXPECT_NEAR( 0.2f, model.findTrack( 0 )->_listSurface[0]._from, kTolerance );
    SW_EXPECT_EQUAL( size_t( 3 ), model.getCatalog().getAt( 0 )._listSurfaceZone.size() ); // 씬 길 구간은 남는다
    SW_EXPECT_FALSE( model.removeSurface( 0, 9 ) );                 // 없는 구간
    SW_EXPECT_FALSE( model.addSurface( 0, 0.5f, 0.0f ).has_value() ); // 길이 없는 구간은 로더가 거절하는 글이라 만들지 않는다
    SW_EXPECT_FALSE( model.addSurface( 9, 0.5f, kSpan ).has_value() ); // 없는 트랙
}

SW_TEST_FILE_END()

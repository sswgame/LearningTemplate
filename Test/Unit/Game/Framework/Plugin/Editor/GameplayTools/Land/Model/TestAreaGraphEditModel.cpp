#include "pch.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Land/Model/AreaGraphEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAreaGraphEditModel )

// AreaGraphEditModelTest — 지역 그래프 편집 모델: 방 옮기기 · 크기(걸음에 맞춤), 방 더하기, 닿은 연결까지 한 단계로 빼기, 잇기, 연결 칸(종류 · 조건 · 일방통행), 로더가 거절하는 조건.
// 명령마다 실행 → 되돌리기 한 단계를 보고, 고친 원문을 런타임(`AreaGraph`)으로 다시 읽어 같은 값인지 본다(데이터 왕복). 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 나란한 방 셋(vault 는 크기를 적지 않아 1 x 1)과 연결 둘. 방 사이에 연결이 섞여 있어 원소 번호와 방 번호가 다르다. */
    constexpr const utf8* kAreaXML = "<AreaGraph>\n"
                                     "  <!-- 현관 -->\n"
                                     "  <Area id=\"hall\" region=\"House\" x=\"0\" y=\"0\" w=\"10\" h=\"8\"/>\n"
                                     "  <Link from=\"hall\" to=\"kitchen\" kind=\"Door\"/>\n"
                                     "  <Area id=\"kitchen\" region=\"House\" x=\"10\" y=\"2\" w=\"6\" h=\"6\"/>\n"
                                     "  <Link from=\"kitchen\" to=\"vault\" kind=\"Ladder\" oneWay=\"true\"/>\n"
                                     "  <Area id=\"vault\" x=\"30\" y=\"0\"/>\n"
                                     "</AreaGraph>\n";

    constexpr float32 kTolerance = 1.0e-5f;

    constexpr uint32 kHall    = 0;
    constexpr uint32 kKitchen = 1;
    constexpr uint32 kVault   = 2;
} // namespace

// 방을 옮기면 걸음에 맞은 모서리만 바뀌고, 되돌리기 한 단계로 원문이 그대로 돌아오며, 고친 글을 런타임이 같은 값으로 읽는다. 제자리로 옮기면 단계를 남기지 않는다.
SW_TEST_CASE( AreaGraphEditModelTest, MoveSnapsAndRoundTrips )
{
    CommandStack       modelStack{ kTestLimit };
    AreaGraphEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kAreaXML ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getAreaRows().size() );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getLinkRows().size() );
    SW_EXPECT_NEAR( 31.0f, model.getAreaRows()[kVault]._max._x, kTolerance ); // 적지 않은 크기는 런타임의 기본값이다
    SW_EXPECT_TRUE( model.getLinkRows()[1]._bOneWay );

    SW_REQUIRE_TRUE( model.moveArea( kKitchen, float2{ 10.0f, 3.4f } ) );
    SW_EXPECT_NEAR( 10.0f, model.getAreaRows()[kKitchen]._min._x, kTolerance );
    SW_EXPECT_NEAR( 3.0f, model.getAreaRows()[kKitchen]._min._y, kTolerance );
    SW_EXPECT_NEAR( 9.0f, model.getAreaRows()[kKitchen]._max._y, kTolerance ); // 크기는 그대로다
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 현관 -->" ) != string::npos );
    SW_EXPECT_FALSE( model.moveArea( kKitchen, float2{ 10.0f, 3.0f } ) );
    SW_EXPECT_FALSE( model.moveArea( 9, float2{} ) ); // 없는 방

    AreaGraph reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "AreaGraphEditModelTest" ) );
    const AreaDef* pKitchen = reloaded.findArea( hashed_string( "kitchen" ) );
    SW_REQUIRE_NOT_NULL( pKitchen );
    SW_EXPECT_NEAR( 3.0f, pKitchen->_y, kTolerance );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kAreaXML ), model.getDocument().getText() );
    SW_EXPECT_NEAR( 2.0f, model.getAreaRows()[kKitchen]._min._y, kTolerance );
}

// 오른쪽 위 모서리는 맞은편 모서리를 둔 채 움직이고, 맞은편을 넘어 끌면 한 걸음 크기에서 멈춘다.
SW_TEST_CASE( AreaGraphEditModelTest, ResizeKeepsTheOppositeCorner )
{
    CommandStack       modelStack{ kTestLimit };
    AreaGraphEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kAreaXML ) );

    SW_REQUIRE_TRUE( model.resizeArea( kHall, float2{ 12.0f, 5.0f } ) );
    SW_EXPECT_NEAR( 0.0f, model.getAreaRows()[kHall]._min._x, kTolerance );
    SW_EXPECT_NEAR( 12.0f, model.getAreaRows()[kHall]._max._x, kTolerance );
    SW_EXPECT_NEAR( 5.0f, model.getAreaRows()[kHall]._max._y, kTolerance );

    SW_REQUIRE_TRUE( model.resizeArea( kHall, float2{ -20.0f, 5.0f } ) );
    SW_EXPECT_NEAR( AreaGraphEditModel::kSnapStep, model.getAreaRows()[kHall]._max._x, kTolerance );
}

// 방을 빼면 그 방에 닿은 연결이 함께 빠지고 되돌리기 한 단계로 모두 돌아온다. 음성 대조: 연결을 남기면 로더가 그 파일을 읽지 못해 편집이 거절된다.
SW_TEST_CASE( AreaGraphEditModelTest, RemovingAnAreaTakesItsLinksInOneStep )
{
    CommandStack       modelStack{ kTestLimit };
    AreaGraphEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kAreaXML ) );

    SW_REQUIRE_TRUE( model.removeArea( kKitchen ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getAreaRows().size() );
    SW_EXPECT_EQUAL( string( "hall" ), model.getAreaRows()[0]._id );
    SW_EXPECT_EQUAL( string( "vault" ), model.getAreaRows()[1]._id );
    SW_EXPECT_TRUE( model.getLinkRows().empty() );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<Link" ) == string::npos );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 현관 -->" ) != string::npos );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kAreaXML ), model.getDocument().getText() );
    SW_EXPECT_EQUAL( size_t( 2 ), model.getLinkRows().size() );
    SW_EXPECT_FALSE( modelStack.undo() );

    SW_EXPECT_LOG( "AreaGraph.LinkNeedsTwoDifferent" );
    constexpr string_view kKitchenLine = "  <Area id=\"kitchen\" region=\"House\" x=\"10\" y=\"2\" w=\"6\" h=\"6\"/>\n";
    string                linksLeft    = kAreaXML;
    const size_t          kitchenAt    = linksLeft.find( kKitchenLine );
    SW_REQUIRE_TRUE( kitchenAt != string::npos );
    linksLeft.erase( kitchenAt, kKitchenLine.size() );
    SW_EXPECT_FALSE( model.load( linksLeft ) );
}

// 새 방은 어느 방과도 겹치지 않는 오른쪽 끝에 이웃의 지역 · 아랫변으로 서고, 이으면 두 방이 한 번만 이어진다.
SW_TEST_CASE( AreaGraphEditModelTest, AddedAreaStandsApartAndLinksOnce )
{
    CommandStack       modelStack{ kTestLimit };
    AreaGraphEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kAreaXML ) );

    const optional<uint32> added = model.addArea( kKitchen );
    SW_REQUIRE_TRUE( added.has_value() );
    SW_REQUIRE_EQUAL( size_t( 4 ), model.getAreaRows().size() );
    SW_EXPECT_EQUAL( string( "House" ), model.getAreaRows()[*added]._region );
    SW_EXPECT_NEAR( 31.0f, model.getAreaRows()[*added]._min._x, kTolerance );
    SW_EXPECT_NEAR( 2.0f, model.getAreaRows()[*added]._min._y, kTolerance );

    SW_EXPECT_FALSE( model.addLink( *added, *added ) );
    SW_REQUIRE_TRUE( model.addLink( *added, kVault ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getLinkRows().size() );
    SW_EXPECT_EQUAL( *added, model.getLinkRows()[2]._from );
    SW_EXPECT_FALSE( model.addLink( kVault, *added ) ); // 방향만 바꾼 같은 두 방
    SW_REQUIRE_TRUE( model.removeLink( 2 ) );
    SW_EXPECT_EQUAL( size_t( 2 ), model.getLinkRows().size() );
}

// 마지막 방은 뺄 수 없다 — 방이 없는 그래프는 게임이 읽지 않는 파일이다. 원문과 행은 그대로 남는다.
SW_TEST_CASE( AreaGraphEditModelTest, LastAreaCannotBeRemoved )
{
    constexpr const utf8* kSingleAreaXML = "<AreaGraph>\n  <Area id=\"hall\" w=\"4\" h=\"4\"/>\n</AreaGraph>\n";
    CommandStack          modelStack{ kTestLimit };
    AreaGraphEditModel    model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kSingleAreaXML ) );
    SW_EXPECT_LOG( "XMLCatalog.NoEntries" ); // 빈 후보를 로더가 읽어 보며 내는 경고가 이 테스트가 보려는 판정이다
    SW_EXPECT_FALSE( model.removeArea( 0 ) );
    SW_EXPECT_EQUAL( string( kSingleAreaXML ), model.getDocument().getText() );
    SW_EXPECT_EQUAL( size_t( 1 ), model.getAreaRows().size() );
}

// 연결 칸을 고치고 비운다. 선언하지 않은 플래그를 읽는 조건은 로더가 거절해 원문이 그대로고 이유가 남는다.
SW_TEST_CASE( AreaGraphEditModelTest, LinkAttributesRoundTripAndBadConditionIsRefused )
{
    CommandStack       modelStack{ kTestLimit };
    AreaGraphEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kAreaXML ) );

    SW_REQUIRE_TRUE( model.setLinkKind( 0, "Vent" ) );
    SW_EXPECT_EQUAL( string( "Vent" ), model.getLinkRows()[0]._kind );
    SW_REQUIRE_TRUE( model.setLinkOneWay( 0, true ) );
    SW_EXPECT_TRUE( model.getLinkRows()[0]._bOneWay );
    SW_REQUIRE_TRUE( model.setLinkOneWay( 0, false ) );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "kind=\"Vent\"/>" ) != string::npos ); // 양방향이면 칸을 남기지 않는다
    SW_REQUIRE_TRUE( model.setAreaRegion( kHall, "" ) );
    SW_EXPECT_TRUE( model.getAreaRows()[kHall]._region.empty() );
    SW_EXPECT_FALSE( model.setAreaRegion( kHall, "" ) );

    SW_EXPECT_LOG( "AreaGraph.LinkConditionInvalid" ); // 틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    const string before = model.getDocument().getText();
    SW_EXPECT_FALSE( model.setLinkCondition( 0, "undeclared_flag_for_area_test" ) );
    SW_EXPECT_EQUAL( before, model.getDocument().getText() );
    SW_EXPECT_FALSE( model.getDocument().getError().empty() );
    SW_EXPECT_EQUAL( size_t( 3 ), model.getAreaRows().size() );
}

// 변을 맞댄 두 방만 걸어서 지날 수 있다. 떨어진 방과 모서리 점만 닿은 방은 아니다.
SW_TEST_CASE( AreaGraphEditModelTest, TouchingNeedsASharedEdge )
{
    CommandStack       modelStack{ kTestLimit };
    AreaGraphEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kAreaXML ) );
    SW_EXPECT_TRUE( model.isTouching( model.getLinkRows()[0] ) );  // hall 의 오른쪽 변 = kitchen 의 왼쪽 변
    SW_EXPECT_FALSE( model.isTouching( model.getLinkRows()[1] ) ); // vault 는 떨어져 있다
    SW_REQUIRE_TRUE( model.moveArea( kKitchen, float2{ 10.0f, 8.0f } ) );
    SW_EXPECT_FALSE( model.isTouching( model.getLinkRows()[0] ) ); // 모서리 점만 닿는다
}

SW_TEST_FILE_END()

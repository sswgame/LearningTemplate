#include "pch.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Schedule/Model/ScheduleEditModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Panels/Asset/Catalog/Model/CatalogFileSessionTestAccess.h"

SW_TEST_FILE_BEGIN( TestScheduleEditModel )

// ScheduleEditModelTest — NPC 일정 편집 모델: 칸의 두 끝 · 통째 끌기(하루 안 · 가장 짧은 길이에서 멈춤, 자정을 넘는 칸은 두 끝만), 겹치는 편집 거절, 장소 좌표 · 반경, 칸 더하기와 빼기.
// 명령마다 실행 → 되돌리기 한 단계 → 다시 하기를 보고, 고친 원문을 런타임 로더(`ScheduleCatalog`)로 다시 읽어 같은 값인지 본다(데이터 왕복). 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief NPC 하나(낮 칸 둘 · 자정을 넘는 잠)와 행사 하나, 장소 둘(가게는 높이 1.5 · 반경 2). */
    constexpr const utf8* kScheduleXML = "<Schedules>\n"
                                         "  <Calendar days=\"Mon,Tue,Wed,Thu,Fri,Sat,Sun\"/>\n"
                                         "  <!-- 가게 -->\n"
                                         "  <Place id=\"home\" position=\"0 0 0\"/>\n"
                                         "  <Place id=\"shop\" position=\"20 1.5 10\" radius=\"2\"/>\n"
                                         "  <NPC id=\"mira\" home=\"home\" speed=\"60\">\n"
                                         "    <Routine id=\"day\">\n"
                                         "      <Block start=\"9:00\" end=\"12:00\" activity=\"WorkAt\" place=\"shop\"/>\n"
                                         "      <Block start=\"14:00\" end=\"17:00\" activity=\"WorkAt\" place=\"shop\"/>\n"
                                         "      <Block start=\"22:00\" end=\"6:00\" overnight=\"true\" activity=\"Sleep\"/>\n"
                                         "    </Routine>\n"
                                         "  </NPC>\n"
                                         "  <Event id=\"fair\" priority=\"100\" npcs=\"mira\">\n"
                                         "    <Block start=\"18:00\" end=\"20:00\" activity=\"Attend\" place=\"shop\"/>\n"
                                         "  </Event>\n"
                                         "</Schedules>\n";

    constexpr float32 kTolerance = 1.0e-5f;

    constexpr ScheduleEditModel::BlockRef kMorningBlock{ 0, 0, 0 };   ///< mira 의 9:00–12:00
    constexpr ScheduleEditModel::BlockRef kOvernightBlock{ 0, 0, 2 }; ///< mira 의 22:00–6:00(자정을 넘는다)
} // namespace

// 주인은 문서 순서의 NPC · 행사이고 행사는 자신이 한 줄이다. 칸의 시작을 끌면 그 시각만 바뀌고, 되돌리기 한 단계로 돌아오며, 고친 글을 런타임 로더가 같은 값으로 읽는다.
SW_TEST_CASE( ScheduleEditModelTest, BlockStartDragRoundTrips )
{
    CommandStack      modelStack{ kTestLimit };
    ScheduleEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kScheduleXML ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getOwnerRows().size() );
    SW_EXPECT_TRUE( model.getOwnerRows()[0]._type == ScheduleOwnerType::NPC );
    SW_EXPECT_TRUE( model.getOwnerRows()[1]._type == ScheduleOwnerType::Event );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getOwnerRows()[1]._listRoutine.size() );
    SW_EXPECT_EQUAL( size_t( 1 ), model.getOwnerRows()[1]._listRoutine[0]._listBlock.size() );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getOwnerRows()[0]._listRoutine[0]._listBlock.size() );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getPlaceRows().size() );

    SW_REQUIRE_TRUE( model.moveBlockEdge( kMorningBlock, EditorTimelineDragTarget::SectionBegin, 90 ) );
    SW_REQUIRE_TRUE( model.findBlock( kMorningBlock ) != nullptr );
    SW_EXPECT_EQUAL( 630, model.findBlock( kMorningBlock )->_startMinute );
    SW_EXPECT_EQUAL( 720, model.findBlock( kMorningBlock )->_endMinute );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "start=\"10:30\"" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 가게 -->" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().isUnsaved() );

    ScheduleCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "ScheduleEditModelTest" ) );
    const NPCScheduleDef* pNPC = reloaded.findNPC( hashed_string( "mira" ) );
    SW_REQUIRE_TRUE( pNPC != nullptr );
    SW_REQUIRE_TRUE( pNPC->_listRoutine.empty() == false && pNPC->_listRoutine[0]._listBlock.empty() == false );
    SW_EXPECT_EQUAL( 630, pNPC->_listRoutine[0]._listBlock[0]._startMinute );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( 540, model.findBlock( kMorningBlock )->_startMinute );
    SW_EXPECT_EQUAL( string( kScheduleXML ), model.getDocument().getText() );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_EQUAL( 630, model.findBlock( kMorningBlock )->_startMinute );
}

// 끝은 가장 짧은 길이(맞춤 걸음)에서 멈추고, 움직일 것이 없으면 단계를 남기지 않는다. 자정을 넘는 칸은 두 끝만 끌리고 통째로는 옮기지 않는다.
SW_TEST_CASE( ScheduleEditModelTest, BlockEdgesStopAtTheShortestLength )
{
    CommandStack      modelStack{ kTestLimit };
    ScheduleEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kScheduleXML ) );

    SW_REQUIRE_TRUE( model.moveBlockEdge( kMorningBlock, EditorTimelineDragTarget::SectionEnd, -1000 ) );
    SW_EXPECT_EQUAL( 540 + ScheduleEditModel::kSnapMinutes, model.findBlock( kMorningBlock )->_endMinute );
    SW_EXPECT_FALSE( model.moveBlockEdge( kMorningBlock, EditorTimelineDragTarget::SectionEnd, -ScheduleEditModel::kSnapMinutes ) );

    SW_REQUIRE_TRUE( model.findBlock( kOvernightBlock )->_bOvernight );
    SW_EXPECT_FALSE( model.moveBlockEdge( kOvernightBlock, EditorTimelineDragTarget::Section, 60 ) );
    SW_REQUIRE_TRUE( model.moveBlockEdge( kOvernightBlock, EditorTimelineDragTarget::SectionBegin, 30 ) );
    SW_REQUIRE_TRUE( model.moveBlockEdge( kOvernightBlock, EditorTimelineDragTarget::SectionEnd, -60 ) );
    SW_EXPECT_EQUAL( 1350, model.findBlock( kOvernightBlock )->_startMinute );
    SW_EXPECT_EQUAL( 300, model.findBlock( kOvernightBlock )->_endMinute );
    SW_EXPECT_TRUE( model.findBlock( kOvernightBlock )->_bOvernight );
    SW_EXPECT_FALSE( model.moveBlockEdge( ScheduleEditModel::BlockRef{ 0, 0, 9 }, EditorTimelineDragTarget::SectionBegin, 15 ) ); // 없는 칸
}

// 맞춤 걸음보다 짧은 칸과 자정에 붙은 칸도 끄는 방향과 반대로 튀지 않는다.
SW_TEST_CASE( ScheduleEditModelTest, DragsFromOutsideTheLimitsNeverJumpBack )
{
    constexpr const utf8* kShortBlockXML = "<Schedules>\n"
                                           "  <Calendar days=\"Mon,Tue,Wed,Thu,Fri,Sat,Sun\"/>\n"
                                           "  <Place id=\"home\" position=\"0 0 0\"/>\n"
                                           "  <NPC id=\"mira\" home=\"home\" speed=\"60\">\n"
                                           "    <Routine id=\"day\">\n"
                                           "      <Block start=\"09:00\" end=\"09:05\" activity=\"StayHome\"/>\n"
                                           "      <Block start=\"23:50\" end=\"6:00\" overnight=\"true\" activity=\"Sleep\"/>\n"
                                           "    </Routine>\n"
                                           "  </NPC>\n"
                                           "</Schedules>\n";
    constexpr ScheduleEditModel::BlockRef kShortBlock{ 0, 0, 0 };
    constexpr ScheduleEditModel::BlockRef kLateBlock{ 0, 0, 1 };
    constexpr int32            kStep = ScheduleEditModel::kSnapMinutes;
    CommandStack               modelStack{ kTestLimit };
    ScheduleEditModel          model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kShortBlockXML ) );

    SW_EXPECT_FALSE( model.moveBlockEdge( kShortBlock, EditorTimelineDragTarget::SectionBegin, kStep ) );
    SW_EXPECT_FALSE( model.moveBlockEdge( kShortBlock, EditorTimelineDragTarget::SectionEnd, -kStep ) );
    SW_EXPECT_FALSE( model.moveBlockEdge( kLateBlock, EditorTimelineDragTarget::SectionBegin, kStep ) ); // 23:45 로 물러나지 않는다
    SW_EXPECT_EQUAL( string( kShortBlockXML ), model.getDocument().getText() );

    SW_REQUIRE_TRUE( model.moveBlockEdge( kShortBlock, EditorTimelineDragTarget::SectionBegin, -kStep ) );
    SW_EXPECT_EQUAL( 525, model.findBlock( kShortBlock )->_startMinute );
    SW_EXPECT_EQUAL( 545, model.findBlock( kShortBlock )->_endMinute );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "start=\"8:45\" end=\"09:05\"" ) != string::npos ); // 끌지 않은 끝의 표기는 그대로다
}

// 다른 칸과 겹치게 끄는 편집은 로더가 경고하므로 넣지 않는다 — 문서 · 행은 그대로이고 이유가 남는다.
SW_TEST_CASE( ScheduleEditModelTest, OverlappingEditIsRefused )
{
    SW_EXPECT_LOG( "Schedule.BlocksOverlap" ); // 겹치는 후보를 로더가 읽어 보며 내는 경고가 이 테스트가 보려는 판정이다
    CommandStack      modelStack{ kTestLimit };
    ScheduleEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kScheduleXML ) );

    SW_EXPECT_FALSE( model.moveBlockEdge( kMorningBlock, EditorTimelineDragTarget::SectionEnd, 180 ) ); // 15:00 까지 — 14:00 에 시작하는 칸과 겹친다
    SW_EXPECT_EQUAL( 720, model.findBlock( kMorningBlock )->_endMinute );
    SW_EXPECT_EQUAL( string( kScheduleXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( model.getDocument().getError().empty() );

    // 거절한 이유는 한 번만 보고한다 — 움직일 것이 없던 다음 명령이 낡은 이유를 다시 적지 않는다
    model.editSession().reportEdit( false );
    SW_EXPECT_FALSE( model.getSession().getStatus().empty() );
    CatalogFileSessionTestAccess::clearStatus( model.editSession() );
    SW_EXPECT_FALSE( model.moveBlockEdge( kMorningBlock, EditorTimelineDragTarget::SectionEnd, 0 ) );
    model.editSession().reportEdit( false );
    SW_EXPECT_TRUE( model.getSession().getStatus().empty() );

    // 거절한 뒤에도 겹치지 않는 편집은 들어간다
    SW_EXPECT_TRUE( model.moveBlockEdge( kMorningBlock, EditorTimelineDragTarget::SectionEnd, 60 ) );
    SW_EXPECT_EQUAL( 780, model.findBlock( kMorningBlock )->_endMinute );
}

// 장소를 옮기면 지면 좌표만 바뀌고 높이는 그대로다. 반경은 0 아래로 가지 않는다.
SW_TEST_CASE( ScheduleEditModelTest, PlaceEditsKeepTheHeight )
{
    CommandStack      modelStack{ kTestLimit };
    ScheduleEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kScheduleXML ) );

    SW_REQUIRE_TRUE( model.setPlacePosition( 1, 10.0f, 5.0f ) );
    SW_EXPECT_NEAR( 10.0f, model.getPlaceRows()[1]._position._x, kTolerance );
    SW_EXPECT_NEAR( 1.5f, model.getPlaceRows()[1]._position._y, kTolerance );
    SW_EXPECT_NEAR( 5.0f, model.getPlaceRows()[1]._position._z, kTolerance );

    ScheduleCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "ScheduleEditModelTest" ) );
    const SchedulePlaceDef* pPlace = reloaded.findPlace( hashed_string( "shop" ) );
    SW_REQUIRE_TRUE( pPlace != nullptr );
    SW_EXPECT_NEAR( 10.0f, pPlace->_position._x, kTolerance );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_NEAR( 20.0f, model.getPlaceRows()[1]._position._x, kTolerance );
    SW_REQUIRE_TRUE( modelStack.redo() );

    SW_REQUIRE_TRUE( model.setPlaceRadius( 1, -3.0f ) );
    SW_EXPECT_NEAR( 0.0f, model.getPlaceRows()[1]._radius, kTolerance );
    SW_REQUIRE_TRUE( model.setPlaceRadius( 0, 1.5f ) ); // 반경을 적지 않은 장소에는 칸을 더한다
    SW_EXPECT_NEAR( 1.5f, model.getPlaceRows()[0]._radius, kTolerance );
    SW_EXPECT_FALSE( model.setPlacePosition( 9, 0.0f, 0.0f ) ); // 없는 장소
}

// 새 칸은 루틴의 첫 빈 한 시간에 집 활동으로 들어간다(자정을 넘는 잠이 0:00–6:00 을 차지해 6:00 이 첫 자리다). 활동 · 장소를 고치고 칸을 뺀다.
SW_TEST_CASE( ScheduleEditModelTest, AddsAndRemovesBlocks )
{
    SW_EXPECT_LOG( "Schedule.BlockWithoutPlace" ); // 장소 없는 `GoTo` 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    CommandStack      modelStack{ kTestLimit };
    ScheduleEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kScheduleXML ) );

    SW_REQUIRE_TRUE( model.addBlock( 0, 0 ) );
    const ScheduleEditModel::BlockRef added{ 0, 0, 3 };
    SW_REQUIRE_TRUE( model.findBlock( added ) != nullptr );
    SW_EXPECT_EQUAL( 360, model.findBlock( added )->_startMinute );
    SW_EXPECT_EQUAL( 420, model.findBlock( added )->_endMinute );
    SW_EXPECT_EQUAL( string( "StayHome" ), model.findBlock( added )->_activity );

    SW_EXPECT_FALSE( model.setBlockActivity( added, "GoTo" ) ); // 장소가 필요한 활동인데 장소가 없다 — 로더가 거절한다
    SW_REQUIRE_TRUE( model.findBlock( added ) != nullptr );
    SW_EXPECT_EQUAL( string( "StayHome" ), model.findBlock( added )->_activity );
    SW_REQUIRE_TRUE( model.setBlockPlace( added, "shop" ) );
    SW_REQUIRE_TRUE( model.setBlockActivity( added, "GoTo" ) );
    SW_EXPECT_EQUAL( string( "shop" ), model.findBlock( added )->_place );
    SW_EXPECT_FALSE( model.setBlockPlace( added, "shop" ) ); // 같은 값

    SW_REQUIRE_TRUE( model.removeBlock( added ) );
    SW_EXPECT_TRUE( model.findBlock( added ) == nullptr );
    SW_EXPECT_EQUAL( size_t( 3 ), model.getOwnerRows()[0]._listRoutine[0]._listBlock.size() );
    SW_EXPECT_FALSE( model.addBlock( 0, 9 ) ); // 없는 루틴
}

SW_TEST_FILE_END()

#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/Editor/Model/RhythmChartEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRhythmChartEditModel )

// RhythmChartEditModelTest — 리듬 채보 편집 모델: 노트 놓기 · 지우기, 롱노트 바꾸기와 가장자리 끌기(가장 짧은 길이 · 박 0 에서 멈춤), 차지한 자리 · 레인 밖 · 겹치는 편집 거절, 보이는 범위의 확대 · 이동.
// 명령마다 실행 → 되돌리기 한 단계 → 다시 하기를 보고, 고친 원문을 런타임 로더(`RhythmChart`)로 다시 읽어 같은 값인지 본다(데이터 왕복). 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 레인 넷, 탭 노트 둘(레인 0 박 1 · 레인 1 박 2)과 롱노트 하나(레인 2 박 4–6). */
    constexpr const utf8* kChartXML = "<Chart title=\"Edit\" artist=\"SW\" level=\"1\" lanes=\"4\">\n"
                                      "  <Bpm beat=\"0\" bpm=\"120\"/>\n"
                                      "  <!-- 첫 마디 -->\n"
                                      "  <Note lane=\"0\" beat=\"1\"/>\n"
                                      "  <Note lane=\"1\" beat=\"2\"/>\n"
                                      "  <Note lane=\"2\" beat=\"4\" endBeat=\"6\"/>\n"
                                      "</Chart>\n";

    constexpr float32 kTolerance = MathUtil::kLooseEpsilon;
    constexpr float32 kSnapBeats = 0.25f; ///< 맞춤 걸음이자 롱노트의 가장 짧은 길이(16 분음표)
} // namespace

// 빈 자리에 노트를 놓으면 문서 끝에 `<Note>` 가 붙고 번호는 마지막이다. 되돌리기 한 단계로 돌아오고, 고친 글을 런타임 로더가 같은 노트 수로 읽는다.
SW_TEST_CASE( RhythmChartEditModelTest, AddsANoteAndRoundTrips )
{
    CommandStack         modelStack{ kTestLimit };
    RhythmChartEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kChartXML ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getNoteRows().size() );
    SW_EXPECT_EQUAL( 4, model.getLaneCount() );
    SW_EXPECT_EQUAL( 1u, model.getLongNoteCount() );
    SW_EXPECT_NEAR( 6.0f, model.getEndBeat(), kTolerance );

    const optional<uint32> added = model.addNote( 3, 8.25f );
    SW_REQUIRE_TRUE( added.has_value() );
    SW_EXPECT_EQUAL( 3u, *added );
    SW_REQUIRE_EQUAL( size_t( 4 ), model.getNoteRows().size() );
    SW_EXPECT_EQUAL( 3, model.getNoteRows()[3]._lane );
    SW_EXPECT_NEAR( 8.25f, model.getNoteRows()[3]._beat, kTolerance );
    SW_EXPECT_FALSE( model.getNoteRows()[3]._bLong );
    SW_EXPECT_EQUAL( size_t( 4 ), model.getChart().getNotes().size() );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 첫 마디 -->" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().isUnsaved() );

    RhythmChart reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "RhythmChartEditModelTest" ) );
    SW_REQUIRE_EQUAL( size_t( 4 ), reloaded.getNotes().size() );
    SW_EXPECT_NEAR( 8.25f, reloaded.getNotes()[3]._beat, kTolerance ); // 박 순서의 마지막

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( size_t( 3 ), model.getNoteRows().size() );
    SW_EXPECT_EQUAL( string( kChartXML ), model.getDocument().getText() );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_EQUAL( size_t( 4 ), model.getNoteRows().size() );

    SW_REQUIRE_TRUE( model.removeNote( 0 ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getNoteRows().size() );
    SW_EXPECT_EQUAL( 1, model.getNoteRows()[0]._lane ); // 번호가 하나씩 당겨진다
    SW_EXPECT_FALSE( model.removeNote( 9 ) );            // 없는 노트
}

// 탭 노트를 롱노트로 바꾸면 한 박 길이가 되고 판정이 하나 는다. 끝 · 시작 가장자리는 가장 짧은 길이에서, 통째 옮기기는 박 0 에서 멈춘다. 탭 노트는 가장자리가 없다.
SW_TEST_CASE( RhythmChartEditModelTest, LongNoteToggleAndEdgeDrags )
{
    CommandStack         modelStack{ kTestLimit };
    RhythmChartEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kChartXML ) );
    const int32 judgmentCount = model.getChart().getJudgmentCount();

    SW_EXPECT_FALSE( model.moveNoteEdge( 0, EditorTimelineDragTarget::SectionEnd, 1.0f, kSnapBeats ) ); // 탭 노트
    SW_REQUIRE_TRUE( model.setLongNote( 0, true ) );
    SW_EXPECT_FALSE( model.setLongNote( 0, true ) ); // 이미 롱노트
    SW_EXPECT_TRUE( model.getNoteRows()[0]._bLong );
    SW_EXPECT_NEAR( 1.0f + RhythmChartEditModel::kNewLongNoteBeats, model.getNoteRows()[0]._endBeat, kTolerance );
    SW_EXPECT_EQUAL( judgmentCount + 1, model.getChart().getJudgmentCount() );
    SW_EXPECT_EQUAL( 2u, model.getLongNoteCount() );

    SW_REQUIRE_TRUE( model.moveNoteEdge( 0, EditorTimelineDragTarget::SectionEnd, 2.0f, kSnapBeats ) );
    SW_EXPECT_NEAR( 4.0f, model.getNoteRows()[0]._endBeat, kTolerance );
    SW_REQUIRE_TRUE( model.moveNoteEdge( 0, EditorTimelineDragTarget::SectionBegin, 5.0f, kSnapBeats ) ); // 끝을 넘지 않는다
    SW_EXPECT_NEAR( 4.0f - kSnapBeats, model.getNoteRows()[0]._beat, kTolerance );
    SW_EXPECT_FALSE( model.moveNoteEdge( 0, EditorTimelineDragTarget::SectionEnd, -5.0f, kSnapBeats ) );   // 이미 가장 짧다
    SW_REQUIRE_TRUE( model.moveNoteEdge( 0, EditorTimelineDragTarget::Section, -10.0f, kSnapBeats ) ); // 박 0 에서 멈춘다
    SW_EXPECT_NEAR( 0.0f, model.getNoteRows()[0]._beat, kTolerance );
    SW_EXPECT_NEAR( kSnapBeats, model.getNoteRows()[0]._endBeat, kTolerance );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_NEAR( 4.0f - kSnapBeats, model.getNoteRows()[0]._beat, kTolerance );
    SW_REQUIRE_TRUE( modelStack.redo() );

    SW_REQUIRE_TRUE( model.setLongNote( 0, false ) );
    SW_EXPECT_FALSE( model.getNoteRows()[0]._bLong );
    SW_EXPECT_NEAR( 0.0f, model.getNoteRows()[0]._endBeat, kTolerance );
    SW_EXPECT_EQUAL( judgmentCount, model.getChart().getJudgmentCount() );

    SW_REQUIRE_TRUE( model.moveNoteEdge( 1, EditorTimelineDragTarget::Section, 1.5f, kSnapBeats ) ); // 탭 노트는 통째로 옮긴다
    SW_EXPECT_NEAR( 3.5f, model.getNoteRows()[1]._beat, kTolerance );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "beat=\"3.5\"/>" ) != string::npos ); // 탭 노트에 끝 박을 굳히지 않는다
}

// 맞춤 걸음을 키우면 가장 짧은 길이가 지금 길이보다 길 수 있다. 줄이는 쪽으로 끌면 제자리이고(반대로 튀지 않는다), 늘이는 쪽은 그대로 늘어난다.
SW_TEST_CASE( RhythmChartEditModelTest, EdgesOfANoteShorterThanTheSnapNeverJumpBack )
{
    constexpr const utf8* kShortNoteXML = "<Chart title=\"Short\" artist=\"SW\" level=\"1\" lanes=\"4\">\n"
                                          "  <Bpm beat=\"0\" bpm=\"120\"/>\n"
                                          "  <Note lane=\"0\" beat=\"0\" endBeat=\"0.125\"/>\n"
                                          "  <Note lane=\"1\" beat=\"2\" endBeat=\"2.125\"/>\n"
                                          "</Chart>\n";
    CommandStack         modelStack{ kTestLimit };
    RhythmChartEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kShortNoteXML ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getNoteRows().size() );

    for ( uint32 note = 0; note < 2; ++note )
    {
        SW_EXPECT_FALSE( model.moveNoteEdge( note, EditorTimelineDragTarget::SectionBegin, kSnapBeats, kSnapBeats ) );
        SW_EXPECT_FALSE( model.moveNoteEdge( note, EditorTimelineDragTarget::SectionEnd, -kSnapBeats, kSnapBeats ) );
    }
    SW_EXPECT_EQUAL( string( kShortNoteXML ), model.getDocument().getText() );

    SW_REQUIRE_TRUE( model.moveNoteEdge( 1, EditorTimelineDragTarget::SectionBegin, -kSnapBeats, kSnapBeats ) );
    SW_EXPECT_NEAR( 1.75f, model.getNoteRows()[1]._beat, kTolerance );
    SW_EXPECT_NEAR( 2.125f, model.getNoteRows()[1]._endBeat, kTolerance );
    SW_REQUIRE_TRUE( model.moveNoteEdge( 0, EditorTimelineDragTarget::SectionEnd, kSnapBeats, kSnapBeats ) );
    SW_EXPECT_NEAR( 0.0f, model.getNoteRows()[0]._beat, kTolerance );
    SW_EXPECT_NEAR( 0.375f, model.getNoteRows()[0]._endBeat, kTolerance );
}

// 끝 박을 시작 박과 같게 적어 둔 탭 노트는 통째로 옮길 때 두 칸이 함께 간다.
SW_TEST_CASE( RhythmChartEditModelTest, TapNoteWithAnEndBeatMovesWhole )
{
    CommandStack         modelStack{ kTestLimit };
    RhythmChartEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( "<Chart title=\"Tap\" artist=\"SW\" level=\"1\" lanes=\"4\">\n"
                                 "  <Bpm beat=\"0\" bpm=\"120\"/>\n"
                                 "  <Note lane=\"1\" beat=\"4\" endBeat=\"4\"/>\n"
                                 "</Chart>\n" ) );
    SW_REQUIRE_TRUE( model.moveNoteEdge( 0, EditorTimelineDragTarget::Section, 2.0f, kSnapBeats ) );
    SW_EXPECT_FALSE( model.getNoteRows()[0]._bLong );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "beat=\"6\" endBeat=\"6\"" ) != string::npos );
}

// 이미 차지한 자리 · 레인 밖 · 음수 박은 로더에 묻지 않고 놓지 않는다. 같은 레인의 롱노트 안으로 옮기는 편집은 로더가 거절해 문서가 그대로다.
SW_TEST_CASE( RhythmChartEditModelTest, OccupiedAndOverlappingEditsAreRefused )
{
    SW_EXPECT_LOG( "RhythmChart.NoteOverlap" ); // 겹치는 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    CommandStack         modelStack{ kTestLimit };
    RhythmChartEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kChartXML ) );

    SW_REQUIRE_TRUE( model.findNoteAt( 2, 5.0f ).has_value() ); // 롱노트의 가운데
    SW_EXPECT_EQUAL( 2u, *model.findNoteAt( 2, 5.0f ) );
    SW_EXPECT_TRUE( model.findNoteAt( 2, 6.0f ).has_value() ); // 끝 박까지 차지한다
    SW_EXPECT_FALSE( model.findNoteAt( 2, 6.25f ).has_value() );
    SW_EXPECT_FALSE( model.findNoteAt( 3, 5.0f ).has_value() );

    SW_EXPECT_FALSE( model.addNote( 0, 1.0f ).has_value() );  // 그 자리에 노트가 있다
    SW_EXPECT_FALSE( model.addNote( 2, 6.0f ).has_value() );  // 롱노트의 끝 박
    SW_EXPECT_FALSE( model.addNote( 4, 1.0f ).has_value() );  // 레인은 넷이다
    SW_EXPECT_FALSE( model.addNote( 0, -1.0f ).has_value() ); // 박 0 앞
    SW_EXPECT_EQUAL( string( kChartXML ), model.getDocument().getText() );

    const optional<uint32> added = model.addNote( 2, 7.0f );
    SW_REQUIRE_TRUE( added.has_value() );
    const string before = model.getDocument().getText();
    SW_EXPECT_FALSE( model.moveNoteEdge( *added, EditorTimelineDragTarget::Section, -2.0f, kSnapBeats ) ); // 박 5 — 롱노트(4–6) 안
    SW_EXPECT_EQUAL( before, model.getDocument().getText() );
    SW_EXPECT_NEAR( 7.0f, model.getNoteRows()[*added]._beat, kTolerance );
    SW_EXPECT_FALSE( model.getDocument().getError().empty() );
    SW_EXPECT_EQUAL( size_t( 4 ), model.getChart().getNotes().size() ); // 런타임 사본도 그대로다
}

// 보이는 범위: 확대는 기준 자리의 박을 제자리에 두고 가장 좁은 폭에서 멈추며, 이동은 채보 범위 밖으로 나가지 않는다.
SW_TEST_CASE( RhythmChartEditModelTest, ViewRangeZoomsAndScrollsInsideTheChart )
{
    constexpr float64 kTotalBeats = 64.0;
    RhythmChartViewRange view;
    SW_EXPECT_NEAR( 0.0, view._begin, kTolerance );
    SW_EXPECT_NEAR( RhythmChartViewRange::kDefaultBeats, view._end, kTolerance );

    view.scroll( 20.0, kTotalBeats );
    SW_EXPECT_NEAR( 20.0, view._begin, kTolerance );
    view.zoom( 0.5f, 0.5f, kTotalBeats ); // 가운데(박 28)를 두고 폭이 반이 된다
    SW_EXPECT_NEAR( 24.0, view._begin, kTolerance );
    SW_EXPECT_NEAR( 32.0, view._end, kTolerance );
    view.zoom( 0.01f, 0.0f, kTotalBeats ); // 가장 좁은 폭에서 멈춘다
    SW_EXPECT_NEAR( RhythmChartViewRange::kMinBeats, view._end - view._begin, kTolerance );
    view.scroll( 1000.0, kTotalBeats );
    SW_EXPECT_NEAR( kTotalBeats, view._end, kTolerance );
    view.zoom( 1000.0f, 0.5f, kTotalBeats ); // 채보 전체보다 넓어지지 않는다
    SW_EXPECT_NEAR( 0.0, view._begin, kTolerance );
    SW_EXPECT_NEAR( kTotalBeats, view._end, kTolerance );
}

SW_TEST_FILE_END()

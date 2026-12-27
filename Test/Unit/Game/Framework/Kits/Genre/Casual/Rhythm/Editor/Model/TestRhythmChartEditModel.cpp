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

    /** @brief 마디선 박 @p listBeat 에 @p beat 가 있으면 true 입니다. */
    bool containsBeat( const vector<float32>& listBeat, float32 beat )
    {
        for ( const float32 lineBeat : listBeat )
        {
            if ( MathUtil::abs( lineBeat - beat ) <= kTolerance )
                return true;
        }
        return false;
    }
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

// 빠르기 표지(변속 · 정지 · 변박)를 놓고 옮기고 뺀다. 놓는 것만으로는 곡이 그대로이고(변속은 그 박의 지금 빠르기), 값은 반사 칸 줄로 고친다 — 곡 길이 · 마디선이 런타임 채보에서 따라 바뀐다.
SW_TEST_CASE( RhythmChartEditModelTest, TimingMarkersAreAddedMovedEditedAndRemoved )
{
    CommandStack         modelStack{ kTestLimit };
    RhythmChartEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kChartXML ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getTimingRows().size() ); // 박 0 의 `<Bpm>`
    SW_EXPECT_TRUE( model.getTimingRows()[0]._type == RhythmTimingType::Bpm );
    SW_REQUIRE_EQUAL( 3u, RhythmChartEditModel::getTimingTypeCount() );
    SW_EXPECT_TRUE( RhythmChartEditModel::getTimingTypeAt( 2 ) == RhythmTimingType::Measure );
    SW_EXPECT_NEAR( 3.0f, model.getChart().getEndTime(), kTolerance ); // 120 BPM 의 박 6
    vector<CatalogFieldRow> listRow;

    // 변속: 박 4 에 놓으면 그 박의 지금 빠르기(120)라 곡 길이가 그대로다. 240 으로 고치면 박 4 ~ 6 이 반으로 준다.
    const optional<uint32> bpm = model.addTiming( RhythmTimingType::Bpm, 4.0f );
    SW_REQUIRE_TRUE( bpm.has_value() );
    SW_EXPECT_EQUAL( 1u, *bpm );
    SW_EXPECT_NEAR( 3.0f, model.getChart().getEndTime(), kTolerance );
    const optional<CatalogFieldSource> bpmParams = model.findTimingParams( *bpm );
    SW_REQUIRE_TRUE( bpmParams.has_value() );
    model.collectFieldRows( bpmParams->_element, *bpmParams->_pType, bpmParams->_pValue, listRow );
    const CatalogFieldRow* pBpmRow = findFieldRow( listRow, "bpm" );
    SW_REQUIRE_TRUE( pBpmRow != nullptr );
    SW_EXPECT_EQUAL( string( "120" ), pBpmRow->_text );
    const CatalogFieldRow bpmRow = *pBpmRow; // 명령이 행을 다시 지어도 줄은 남는다
    SW_REQUIRE_TRUE( model.commitField( bpmParams->_element, bpmRow, "240" ) );
    SW_EXPECT_NEAR( 240.0f, model.getChart().findBpmAt( 5.0f ), kTolerance );
    SW_EXPECT_NEAR( 2.5f, model.getChart().getEndTime(), kTolerance );

    SW_REQUIRE_TRUE( model.moveTiming( *bpm, 1.0f ) ); // 박 5 로 — 박 5 ~ 6 만 빠르다
    SW_EXPECT_NEAR( 5.0f, model.getTimingRows()[*bpm]._beat, kTolerance );
    SW_EXPECT_NEAR( 2.75f, model.getChart().getEndTime(), kTolerance );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_NEAR( 4.0f, model.getTimingRows()[*bpm]._beat, kTolerance );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_FALSE( model.moveTiming( 0, -1.0f ) ); // 박 0 앞으로는 가지 않는다
    SW_EXPECT_FALSE( model.moveTiming( 9, 1.0f ) );  // 없는 표지

    // 정지: 박 2 에 놓으면 그 박의 한 박 길이(0.5 초)만큼 뒤가 늦어진다
    const optional<uint32> stop = model.addTiming( RhythmTimingType::Stop, 2.0f );
    SW_REQUIRE_TRUE( stop.has_value() );
    SW_EXPECT_EQUAL( 2u, *stop ); // 변속 둘 다음
    SW_EXPECT_NEAR( 3.25f, model.getChart().getEndTime(), kTolerance );

    // 변박: 박 4 에서 세 박 마디가 시작한다(놓을 때는 정의의 기본 네 박이라 마디선이 그대로다)
    const optional<uint32> measure = model.addTiming( RhythmTimingType::Measure, 4.0f );
    SW_REQUIRE_TRUE( measure.has_value() );
    SW_EXPECT_EQUAL( 3u, *measure );
    const optional<CatalogFieldSource> measureParams = model.findTimingParams( *measure );
    SW_REQUIRE_TRUE( measureParams.has_value() );
    model.collectFieldRows( measureParams->_element, *measureParams->_pType, measureParams->_pValue, listRow );
    const CatalogFieldRow* pMeasureRow = findFieldRow( listRow, "beatsPerMeasure" );
    SW_REQUIRE_TRUE( pMeasureRow != nullptr );
    const CatalogFieldRow measureRow = *pMeasureRow;
    SW_REQUIRE_TRUE( model.commitField( measureParams->_element, measureRow, "3" ) );
    vector<float32> listMeasureBeat;
    model.getChart().fillMeasureLineBeats( 12.0f, listMeasureBeat );
    SW_EXPECT_TRUE( containsBeat( listMeasureBeat, 7.0f ) );
    SW_EXPECT_FALSE( containsBeat( listMeasureBeat, 8.0f ) );

    SW_REQUIRE_TRUE( model.removeTiming( *stop ) );
    SW_EXPECT_EQUAL( size_t( 3 ), model.getTimingRows().size() );
    SW_EXPECT_NEAR( 2.75f, model.getChart().getEndTime(), kTolerance );
    SW_EXPECT_FALSE( model.removeTiming( 9 ) );                                     // 없는 표지
    SW_EXPECT_FALSE( model.addTiming( RhythmTimingType::Stop, -1.0f ).has_value() ); // 박 0 앞
    SW_EXPECT_FALSE( model.findTimingParams( 9 ).has_value() );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 첫 마디 -->" ) != string::npos );

    RhythmChart reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "RhythmChartEditModelTest" ) );
    SW_EXPECT_NEAR( 240.0f, reloaded.findBpmAt( 5.5f ), kTolerance );
    SW_EXPECT_NEAR( 2.75f, reloaded.getEndTime(), kTolerance );

    // 1 BPM 아래는 로더가 거절한다(틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다)
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_FALSE( model.commitField( bpmParams->_element, bpmRow, "0.5" ) );
    SW_EXPECT_NEAR( 240.0f, model.getChart().findBpmAt( 5.5f ), kTolerance );
}

// 미리 듣기의 음악은 채보와 같은 줄기의 `*.music.xml` 이 처음 값이다. 듣지 않는 동안에는 재생 머리를 옮길 자리가 없고 멈춤은 아무 일도 하지 않는다(오디오 서비스를 찾지 않는다).
SW_TEST_CASE( RhythmChartEditModelTest, PreviewMusicIsTheSiblingOfTheChart )
{
    SW_EXPECT_EQUAL( string( "game/hub/resource/definitions/rhythm/stage1.music.xml" ), RhythmChartEditModel::makeSiblingMusicPath( "game/hub/resource/definitions/rhythm/stage1.chart.xml" ) );
    SW_EXPECT_TRUE( RhythmChartEditModel::makeSiblingMusicPath( "game/hub/resource/definitions/rhythm/stage1.music.xml" ).empty() ); // 채보가 아니다
    SW_EXPECT_TRUE( RhythmChartEditModel::makeSiblingMusicPath( "" ).empty() );

    CommandStack         modelStack{ kTestLimit };
    RhythmChartEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kChartXML ) );
    SW_EXPECT_FALSE( model.isPreviewActive() );
    SW_EXPECT_FALSE( model.updatePreview().has_value() );
    model.stopPreview();
    SW_EXPECT_FALSE( model.isPreviewActive() );
}

SW_TEST_FILE_END()

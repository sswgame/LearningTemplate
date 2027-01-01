// SequencerViewModelTest — 시퀀서 창의 문서 · 미리보기 재생기 · 지금 프레임(씬 없음, 임시 파일).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Panels/Asset/Animation/Model/SequencerViewModel.h"

#include "Engine/Base/EngineConstants.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Asset/EditorScratchDomain.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"

SW_TEST_FILE_BEGIN( TestSequencerViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct SequencerViewModelTestUtil
    {
        static constexpr string_view kSequence = R"(<SequenceAsset _frameMin="5" _frameMax="30" _note="shot one" _whenFinished="RestoreState" />)";

        /** @brief 5..30 프레임 시퀀스를 케이스 도메인에 쓰고 @p model 이 읽게 합니다. */
        static ReadResult open( const test::EditorScratchDomain& domain, SequencerViewModel& model )
        {
            model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "shot.seq.xml" ), kSequence ).has_value() );
            return model.loadDocument( test::EditorScratchDomain::makeID( "shot.seq.xml" ) );
        }
    };
} // namespace

/** @brief [SequencerViewModelTest] 읽으면 지금 프레임이 타임라인 처음이고, 되돌리기 글은 애셋과 메모 칸을 함께 되돌린다 */
SW_TEST_CASE( SequencerViewModelTest, UndoTextCarriesTheNoteAndTheAsset )
{
    const test::EditorScratchDomain domain;
    SequencerViewModel              model;
    SW_REQUIRE_TRUE( SequencerViewModelTestUtil::open( domain, model ) == ReadResult::Read );
    SW_EXPECT_EQUAL( 5, model.getCurrentFrame() );
    SW_EXPECT_EQUAL( string( "shot one" ), model.getDocument()._note );

    const string before          = model.captureText();
    model.editDocument()._note   = "changed";
    (void)model.editDocument().addBinding( "Hero" );
    const string after           = model.captureText();
    SW_REQUIRE_TRUE( model.applyText( before ) );
    SW_EXPECT_EQUAL( string( "shot one" ), model.getDocument()._note );
    SW_EXPECT_TRUE( model.getDocument()._asset._listBinding.empty() );
    SW_REQUIRE_TRUE( model.applyText( after ) );
    SW_EXPECT_EQUAL( string( "changed" ), model.getDocument()._note );
    SW_EXPECT_EQUAL( size_t{ 1 }, model.getDocument()._asset._listBinding.size() );
}

/** @brief [SequencerViewModelTest] 읽지 못한 되돌리기 글은 문서를 비우지 않는다 */
SW_TEST_CASE( SequencerViewModelTest, UnreadableUndoTextKeepsTheSequence )
{
    SW_EXPECT_LOG( "Xml.ParseError" );
    SW_EXPECT_LOG( "Serialization.NotRead" );
    SW_EXPECT_LOG( "SequencerPanel.SequenceUndoSnapshotCould" );
    const test::EditorScratchDomain domain;
    SequencerViewModel              model;
    SW_REQUIRE_TRUE( SequencerViewModelTestUtil::open( domain, model ) == ReadResult::Read );
    const string before = model.captureText();
    SW_EXPECT_FALSE( model.applyText( "<SequenceAsset _frameMin=\"0\" this is not xml" ) );
    SW_EXPECT_EQUAL( before, model.captureText() );
}

/** @brief [SequencerViewModelTest] 저장 검사가 거절할 편집 중 상태(범위 밖 화각 키 · 거꾸로 된 프레임 구간)도 되돌리기가 돌려준다 */
SW_TEST_CASE( SequencerViewModelTest, UndoTextRestoresAnUnfinishedSequence )
{
    const test::EditorScratchDomain domain;
    SequencerViewModel              model;
    SW_REQUIRE_TRUE( SequencerViewModelTestUtil::open( domain, model ) == ReadResult::Read );
    SequenceEditModel& document = model.editDocument();
    (void)document.addBinding( "Camera" );
    SW_REQUIRE_TRUE( document.addTrack( SequenceTrackType::CameraLens ) );
    SW_REQUIRE_TRUE( document.setChannelValue( document._asset._listTrack[0], 0, 10.0f, 500.0f ) ); // 화각 500 도
    document._asset._frameMax = 2;                                                                  // 시작(5)보다 앞이다
    const string unfinished   = model.captureText();

    document._asset._listTrack.clear();
    document._asset._frameMax = 30;
    SW_REQUIRE_TRUE( model.applyText( unfinished ) );
    SW_EXPECT_EQUAL( 2, model.getDocument()._asset._frameMax );
    SW_EXPECT_EQUAL( size_t{ 1 }, model.getDocument()._asset._listTrack.size() );
    SW_EXPECT_EQUAL( unfinished, model.captureText() );
}

/** @brief [SequencerViewModelTest] 일시정지한 재생 중에 옮긴 프레임이 다음 갱신에도 남는다(결함: 쇼트 줄 · 이전 · 다음 키는 재생기를 두고 가 다음 그리기에 옛 프레임으로 돌아왔다) */
SW_TEST_CASE( SequencerViewModelTest, SeekMovesThePausedPlayerToo )
{
    const test::EditorScratchDomain domain;
    SequencerViewModel              model;
    SW_REQUIRE_TRUE( SequencerViewModelTestUtil::open( domain, model ) == ReadResult::Read );
    model.playPreview( PlayDirection::Forward );
    SW_EXPECT_TRUE( model.isPreviewPlaying() );
    model.pausePreview();
    SW_EXPECT_FALSE( model.isPreviewPlaying() );
    model.seekFrame( 20 );
    model.updatePreview( 0.1f );
    SW_EXPECT_EQUAL( 20, model.getCurrentFrame() );
    model.stopPreview();
    SW_EXPECT_EQUAL( 5, model.getCurrentFrame() );
}

/** @brief [SequencerViewModelTest] 재생 중에 문서를 읽으면 재생이 끝난다(결함: 재생기가 앞 시퀀스의 사본을 새 문서 위에서 계속 돌렸다) */
SW_TEST_CASE( SequencerViewModelTest, LoadingEndsThePlaybackOfThePreviousSequence )
{
    const test::EditorScratchDomain domain;
    SequencerViewModel              model;
    SW_REQUIRE_TRUE( SequencerViewModelTestUtil::open( domain, model ) == ReadResult::Read );
    model.playPreview( PlayDirection::Reverse );
    SW_EXPECT_TRUE( model.isPreviewReversed() );
    SW_REQUIRE_TRUE( SequencerViewModelTestUtil::open( domain, model ) == ReadResult::Read );
    SW_EXPECT_FALSE( model.isPreviewPlaying() );
    model.updatePreview( 0.1f );
    SW_EXPECT_EQUAL( 5, model.getCurrentFrame() );
}

SW_TEST_FILE_END()

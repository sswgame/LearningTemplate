// ClipTrackEditModelTest — 클립 곁 데이터(알림 · 커브 · 반복 덮어쓰기) 편집: 편집마다 되돌리기 한 단계, 거절한 편집은 단계 없음, 끌기 한 번은 한 단계,
// 저장한 파일을 임포터의 읽기(`ModelImportAnimation::readClipData`)가 그대로 읽고 다른 클립의 줄을 지키는지(데이터 왕복).
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Asset/ModelImport/ModelImportAnimation.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"
#include "Editor/Panels/Asset/Animation/Model/ClipTrackEditModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestClipTrackEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct ClipTrackEditModelTestAccess @brief `ClipTrackEditModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ClipTrackEditModelTestAccess
    {
        static constexpr const utf8* kOpenSource = "openSource";
        static constexpr const utf8* kMakeClipDataText = "makeClipDataText";

        static expected<void>   openSource( ClipTrackEditModel& self, AssetWriter& writer, const AbsolutePath& sourcePath, string_view clipName, Duration clipLength ) { return test::ReflectedMethod<expected<void>( AssetWriter&, const AbsolutePath&, string_view, Duration )>::call( self, kOpenSource, writer, sourcePath, clipName, clipLength ); }
        static expected<string> makeClipDataText( const vector<ClipTrackEntry>& listEntry ) { return test::ReflectedMethod<expected<string>( const vector<ClipTrackEntry>& )>::callStatic<ClipTrackEditModel>( kMakeClipDataText, listEntry ); }
    };

    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 테스트 폴더 @p pFolderName 안의 원본 모델 자리입니다. 원본 파일은 없어도 된다 — 모델은 곁 데이터 자리만 쓴다. */
    AbsolutePath makeSourcePath( const utf8* pFolderName )
    {
        return test::TestRunner::makeScratchPath( pFolderName ).join( "hero.glb" );
    }
} // namespace

/**
 * @brief [ClipTrackEditModelTest] 알림 더하기 · 구간 고치기 · 곡선 · 키 더하기가 저마다 되돌리기 한 단계이고, 되돌리면 앞 내용 · 다시 하면 뒤 내용인지 검증
 * @details 고름은 번호라, 되돌리기로 범위를 벗어나면 없음으로 답해야 한다(지워진 곡선의 키를 값 칸이 가리키지 않게).
 */
SW_TEST_CASE( ClipTrackEditModelTest, EveryEditIsOneUndoStep )
{
    AssetWriter        writer{ AssetWriteBaseline::Captured };
    CommandStack       stack{ kTestLimit };
    ClipTrackEditModel model{ stack };
    SW_REQUIRE_TRUE( ClipTrackEditModelTestAccess::openSource( model, writer, makeSourcePath( "ClipTrackEditModelUndo" ), "walk", Duration::fromSeconds( 1 ) ).has_value() ); // 곁 데이터가 없는 원본은 빈 내용으로 열린다
    SW_EXPECT_TRUE( model.isEditable() );
    SW_EXPECT_FALSE( model.isUnsaved() );

    SW_REQUIRE_TRUE( model.addNotify( hashed_string( "Step" ), 0.25f ).has_value() );
    SW_EXPECT_EQUAL( 0, model.getSelectedNotify() );
    SW_REQUIRE_TRUE( model.setNotifySpan( 0, 0.5f, Duration::fromMilliseconds( 250 ) ).has_value() );
    SW_REQUIRE_TRUE( model.addCurve( hashed_string( "foot" ) ).has_value() );
    SW_REQUIRE_TRUE( model.addCurveKey( 0, 0.5f, 1.0f ).has_value() );
    SW_EXPECT_EQUAL( 0, model.getSelectedKey() );
    SW_EXPECT_EQUAL( size_t{ 4 }, stack.getCommandCount() );
    SW_EXPECT_TRUE( model.isUnsaved() );

    SW_REQUIRE_TRUE( stack.undo() ); // 키
    SW_REQUIRE_EQUAL( size_t{ 1 }, model.getContent()._listCurve.size() );
    SW_EXPECT_TRUE( model.getContent()._listCurve[0]._listKey.empty() );
    SW_EXPECT_EQUAL( ClipTrackEditModel::kNoSelection, model.getSelectedKey() );
    SW_REQUIRE_TRUE( stack.undo() ); // 곡선
    SW_EXPECT_TRUE( model.getContent()._listCurve.empty() );
    SW_EXPECT_EQUAL( ClipTrackEditModel::kNoSelection, model.getSelectedCurve() );
    SW_REQUIRE_TRUE( stack.undo() ); // 구간
    SW_REQUIRE_EQUAL( size_t{ 1 }, model.getContent()._listNotify.size() );
    SW_EXPECT_NEAR( 0.25f, model.getContent()._listNotify[0]._time, 1e-6f );
    SW_EXPECT_TRUE( model.getContent()._listNotify[0]._duration == Duration::zero() );
    SW_REQUIRE_TRUE( stack.undo() ); // 알림
    SW_EXPECT_TRUE( model.getContent()._listNotify.empty() );
    SW_EXPECT_FALSE( model.isUnsaved() );

    SW_REQUIRE_TRUE( stack.redo() );
    SW_REQUIRE_TRUE( stack.redo() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, model.getContent()._listNotify.size() );
    SW_EXPECT_NEAR( 0.5f, model.getContent()._listNotify[0]._time, 1e-6f );
    SW_EXPECT_TRUE( model.getContent()._listNotify[0]._duration == Duration::fromMilliseconds( 250 ) );
}

/**
 * @brief [ClipTrackEditModelTest] 범위 밖 · 순서를 깨는 편집과 열지 않은 문서의 편집이 이유를 돌려주고 내용 · 되돌리기 기록을 바꾸지 않는지 검증
 * @details 임포터는 순증가하는 곡선 시각과 `Once` · `Loop` 만 받는다 — 어긋난 값을 저장하면 그 원본의 임포트가 진다.
 */
SW_TEST_CASE( ClipTrackEditModelTest, RejectedEditsLeaveNoStep )
{
    AssetWriter        writer{ AssetWriteBaseline::Captured };
    CommandStack       stack{ kTestLimit };
    ClipTrackEditModel model{ stack };
    SW_EXPECT_FALSE( model.addNotify( hashed_string( "Step" ), 0.0f ).has_value() ); // 원본을 열지 않았다
    SW_REQUIRE_TRUE( ClipTrackEditModelTestAccess::openSource( model, writer, makeSourcePath( "ClipTrackEditModelReject" ), "walk", Duration::fromSeconds( 1 ) ).has_value() );

    SW_EXPECT_FALSE( model.addNotify( hashed_string{}, 0.5f ).has_value() ); // 빈 이름
    SW_EXPECT_FALSE( model.addNotify( hashed_string( "Late" ), 1.5f ).has_value() );
    SW_EXPECT_FALSE( model.setLoopMode( LoopMode::PingPong ).has_value() );
    SW_EXPECT_FALSE( model.addCurveKey( 0, 0.5f, 1.0f ).has_value() ); // 곡선이 없다
    SW_EXPECT_EQUAL( size_t{ 0 }, stack.getCommandCount() );

    SW_REQUIRE_TRUE( model.addNotify( hashed_string( "Swing" ), 0.5f ).has_value() );
    SW_EXPECT_FALSE( model.setNotifySpan( 0, 0.5f, Duration::fromSeconds( 1 ) ).has_value() ); // 끝이 클립 밖이다
    SW_EXPECT_FALSE( model.setNotifySpan( 0, -0.1f, Duration::zero() ).has_value() );
    SW_REQUIRE_TRUE( model.addCurve( hashed_string( "foot" ) ).has_value() );
    SW_EXPECT_FALSE( model.addCurve( hashed_string( "Foot" ) ).has_value() ); // 이름은 대소문자를 가리지 않는다
    SW_REQUIRE_TRUE( model.addCurveKey( 0, 0.25f, 0.0f ).has_value() );
    SW_REQUIRE_TRUE( model.addCurveKey( 0, 0.75f, 1.0f ).has_value() );
    SW_EXPECT_FALSE( model.addCurveKey( 0, 0.25f, 0.5f ).has_value() );    // 같은 시각
    SW_EXPECT_FALSE( model.setCurveKey( 0, 0, 0.75f, 0.0f ).has_value() ); // 뒤 키와 같은 시각
    SW_EXPECT_FALSE( model.setCurveKey( 0, 1, 0.1f, 1.0f ).has_value() );  // 앞 키를 넘는다
    SW_EXPECT_EQUAL( size_t{ 4 }, stack.getCommandCount() );
    SW_EXPECT_NEAR( 0.5f, model.getContent()._listNotify[0]._time, 1e-6f );
    SW_EXPECT_NEAR( 0.25f, model.getContent()._listCurve[0]._listKey[0]._time, 1e-6f );
}

/**
 * @brief [ClipTrackEditModelTest] 위젯을 끄는 동안의 편집(값 칸 끌기)이 놓을 때 되돌리기 한 단계로 오르는지 검증
 */
SW_TEST_CASE( ClipTrackEditModelTest, DragIsOneUndoStep )
{
    AssetWriter        writer{ AssetWriteBaseline::Captured };
    CommandStack       stack{ kTestLimit };
    EditInteraction    interaction{ EditInteraction::Commit }; // 창의 읽기 함수 자리
    ClipTrackEditModel model{ stack, SW_DELEGATE_LAMBDA( ClipTrackEditModel::InteractionDelegate, [&interaction]()
    { return interaction; } ) };
    SW_REQUIRE_TRUE( ClipTrackEditModelTestAccess::openSource( model, writer, makeSourcePath( "ClipTrackEditModelDrag" ), "walk", Duration::fromSeconds( 2 ) ).has_value() );
    SW_REQUIRE_TRUE( model.addNotify( hashed_string( "Step" ), 0.25f ).has_value() );
    model.flushEdit();
    SW_REQUIRE_EQUAL( size_t{ 1 }, stack.getCommandCount() );

    interaction = EditInteraction::Continuous; // 끄는 중이다
    for ( uint32 step = 1; step <= 4; ++step )
    {
        SW_REQUIRE_TRUE( model.setNotifySpan( 0, 0.25f + 0.25f * static_cast<float32>( step ), Duration::zero() ).has_value() );
        model.flushEdit();
    }
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCommandCount() );
    interaction = EditInteraction::Commit; // 놓았다
    model.flushEdit();
    SW_EXPECT_EQUAL( size_t{ 2 }, stack.getCommandCount() );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_NEAR( 0.25f, model.getContent()._listNotify[0]._time, 1e-6f );
}

/**
 * @brief [ClipTrackEditModelTest] 저장한 곁 데이터를 임포터의 읽기가 그대로 읽고(알림 · 구간 · 반복 · 곡선 키), 같은 파일의 다른 클립 줄이 남고, 다시 저장하면 같은 바이트인지 검증
 * @details 쓰기(이 모델)와 읽기(임포터)가 키 이름을 따로 적으므로 왕복이 어긋나면 저장한 알림이 임포트에서 말없이 빠지거나 임포트가 진다.
 */
SW_TEST_CASE( ClipTrackEditModelTest, SavedClipDataIsWhatTheImporterReads )
{
    const AbsolutePath sourcePath   = makeSourcePath( "ClipTrackEditModelSave" );
    const AbsolutePath clipDataPath = ModelImporter::makeClipDataPath( sourcePath );
    SW_REQUIRE_TRUE( FileUtil::writeFile( clipDataPath, string_view{ R"({ "clips": { "run": { "loopMode": "Loop", "notifies": [ { "name": "FootL", "time": 0.2 } ] } } })" } ).has_value() );

    AssetWriter        writer{ AssetWriteBaseline::Captured };
    CommandStack       stack{ kTestLimit };
    ClipTrackEditModel model{ stack };
    SW_REQUIRE_TRUE( ClipTrackEditModelTestAccess::openSource( model, writer, sourcePath, "walk", Duration::fromSeconds( 2 ) ).has_value() );
    SW_EXPECT_TRUE( model.getContent()._listNotify.empty() ); // 이 클립의 줄은 아직 없다
    SW_REQUIRE_TRUE( model.addNotify( hashed_string( "Step" ), 0.27f ).has_value() );
    SW_REQUIRE_TRUE( model.addNotify( hashed_string( "Swing" ), 0.5f ).has_value() );
    SW_REQUIRE_TRUE( model.setNotifySpan( 1, 0.5f, Duration::fromMilliseconds( 200 ) ).has_value() );
    SW_REQUIRE_TRUE( model.setLoopMode( LoopMode::Once ).has_value() );
    SW_REQUIRE_TRUE( model.addCurve( hashed_string( "foot" ) ).has_value() );
    SW_REQUIRE_TRUE( model.addCurveKey( 0, 0.5f, 0.0f ).has_value() );
    SW_REQUIRE_TRUE( model.addCurveKey( 0, 0.0f, 1.0f ).has_value() ); // 앞 시각의 키는 시각순 자리에 든다
    SW_REQUIRE_TRUE( model.save( writer ).has_value() );
    SW_EXPECT_FALSE( model.isUnsaved() );

    unordered_map<string, ModelImportAnimation::ClipExtra> mapExtra;
    SW_REQUIRE_TRUE( ModelImportAnimation::readClipData( sourcePath, mapExtra ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, mapExtra.size() );
    const auto itOther  = mapExtra.find( string( "run" ) );
    const auto itEdited = mapExtra.find( string( "walk" ) );
    SW_REQUIRE_TRUE( itOther != mapExtra.end() && itEdited != mapExtra.end() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, itOther->second._listNotify.size() );
    SW_EXPECT_TRUE( itOther->second._listNotify[0]._name == hashed_string( "FootL" ) );
    SW_REQUIRE_TRUE( itOther->second._loopMode.has_value() );
    SW_EXPECT_TRUE( *itOther->second._loopMode == LoopMode::Loop );

    const ModelImportAnimation::ClipExtra& edited = itEdited->second;
    SW_REQUIRE_TRUE( edited._loopMode.has_value() );
    SW_EXPECT_TRUE( *edited._loopMode == LoopMode::Once );
    SW_REQUIRE_EQUAL( size_t{ 2 }, edited._listNotify.size() );
    SW_EXPECT_TRUE( edited._listNotify[0]._name == hashed_string( "Step" ) );
    SW_EXPECT_NEAR( 0.27f, edited._listNotify[0]._time, 1e-6f );
    SW_EXPECT_TRUE( edited._listNotify[0]._duration == Duration::zero() );
    SW_EXPECT_TRUE( edited._listNotify[1]._name == hashed_string( "Swing" ) );
    SW_EXPECT_NEAR( 0.2f, edited._listNotify[1]._duration.toSecondsFloat32(), 1e-6f );
    SW_REQUIRE_EQUAL( size_t{ 1 }, edited._listCurve.size() );
    SW_EXPECT_TRUE( edited._listCurve[0]._name == hashed_string( "foot" ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, edited._listCurve[0]._listKey.size() );
    SW_EXPECT_NEAR( 0.0f, edited._listCurve[0]._listKey[0]._time, 1e-6f );
    SW_EXPECT_NEAR( 1.0f, edited._listCurve[0]._listKey[0]._value, 1e-6f );
    SW_EXPECT_NEAR( 0.5f, edited._listCurve[0]._listKey[1]._time, 1e-6f );

    // 고치지 않고 다시 열어 저장하면 같은 바이트다(저장 왕복).
    string firstText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( clipDataPath, firstText ).has_value() );
    CommandStack       reopenedStack{ kTestLimit };
    ClipTrackEditModel reopened{ reopenedStack };
    SW_REQUIRE_TRUE( ClipTrackEditModelTestAccess::openSource( reopened, writer, sourcePath, "walk", Duration::fromSeconds( 2 ) ).has_value() );
    SW_EXPECT_EQUAL( size_t{ 2 }, reopened.getContent()._listNotify.size() );
    SW_REQUIRE_TRUE( reopened.save( writer ).has_value() );
    string secondText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( clipDataPath, secondText ).has_value() );
    SW_EXPECT_EQUAL( firstText, secondText );

    // 내용이 빈 클립은 줄을 남기지 않는다 — 다른 클립의 줄은 그대로다.
    SW_REQUIRE_TRUE( reopened.removeNotify( 1 ).has_value() );
    SW_REQUIRE_TRUE( reopened.removeNotify( 0 ).has_value() );
    SW_REQUIRE_TRUE( reopened.removeCurve( 0 ).has_value() );
    SW_REQUIRE_TRUE( reopened.setLoopMode( nullopt ).has_value() );
    SW_REQUIRE_TRUE( reopened.save( writer ).has_value() );
    SW_REQUIRE_TRUE( ModelImportAnimation::readClipData( sourcePath, mapExtra ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, mapExtra.size() );
    SW_EXPECT_TRUE( ContainerUtil::contains( mapExtra, string( "run" ) ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( sourcePath.getParent() ).has_value() );
}

/**
 * @brief [ClipTrackEditModelTest] 곁 데이터를 연 뒤 바깥에서 바뀐 파일의 첫 저장이 거절되고 파일이 그대로이며, 다시 저장하면 쓰는지 검증
 * @details 원본은 참조 색인을 기다려 문서보다 늦게 열린다. 패널이 문서를 열 때 뜨는 기준에는 이 파일이 없으므로 읽기 자신이 기준을 뜬다.
 */
SW_TEST_CASE( ClipTrackEditModelTest, FileChangedAfterOpeningRefusesTheFirstSave )
{
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    constexpr string_view kOpened      = R"({ "clips": { "walk": { "notifies": [ { "name": "Step", "time": 0.2 } ] } } })";
    constexpr string_view kOutside     = R"({ "clips": { "walk": { "notifies": [ { "name": "Step", "time": 0.2 }, { "name": "Outside", "time": 0.4 } ] } } })";
    const AbsolutePath    sourcePath   = makeSourcePath( "ClipTrackEditModelOutside" );
    const AbsolutePath    clipDataPath = ModelImporter::makeClipDataPath( sourcePath );
    SW_REQUIRE_TRUE( FileUtil::writeFile( clipDataPath, kOpened ).has_value() );

    AssetWriter        writer{ AssetWriteBaseline::Captured };
    CommandStack       stack{ kTestLimit };
    ClipTrackEditModel model{ stack };
    SW_REQUIRE_TRUE( ClipTrackEditModelTestAccess::openSource( model, writer, sourcePath, "walk", Duration::fromSeconds( 1 ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( clipDataPath, kOutside ).has_value() );
    SW_REQUIRE_TRUE( model.addNotify( hashed_string( "Mine" ), 0.6f ).has_value() );
    SW_EXPECT_FALSE( model.save( writer ).has_value() );
    SW_EXPECT_TRUE( model.isUnsaved() );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( clipDataPath, text ).has_value() );
    SW_EXPECT_TRUE( string_view{ text } == kOutside );
    SW_EXPECT_TRUE( model.save( writer ).has_value() ); // 알고 다시 저장한다

    // 같은 쓰기 문으로 다시 열면 지금 파일이 기준이다 — 옛 기준으로 거짓 거절하지 않는다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( clipDataPath, kOutside ).has_value() );
    SW_REQUIRE_TRUE( ClipTrackEditModelTestAccess::openSource( model, writer, sourcePath, "walk", Duration::fromSeconds( 1 ) ).has_value() );
    SW_EXPECT_EQUAL( size_t{ 2 }, model.getContent()._listNotify.size() );
    SW_REQUIRE_TRUE( model.removeNotify( 0 ).has_value() );
    SW_EXPECT_TRUE( model.save( writer ).has_value() );
    SW_EXPECT_TRUE( FileUtil::removeFolder( sourcePath.getParent() ).has_value() );
}

/** @brief [ClipTrackEditModelTest] 곁 데이터가 없는 원본을 연 뒤 바깥에서 그 파일이 생기면 첫 저장이 거절되고, 다시 저장하면 쓰는지 검증 */
SW_TEST_CASE( ClipTrackEditModelTest, FileCreatedAfterOpeningRefusesTheFirstSave )
{
    constexpr string_view kOutside     = R"({ "clips": { "walk": { "notifies": [ { "name": "Outside", "time": 0.4 } ] } } })";
    const AbsolutePath    sourcePath   = makeSourcePath( "ClipTrackEditModelCreated" );
    const AbsolutePath    clipDataPath = ModelImporter::makeClipDataPath( sourcePath );
    AssetWriter           writer{ AssetWriteBaseline::Captured };
    CommandStack          stack{ kTestLimit };
    ClipTrackEditModel    model{ stack };
    SW_REQUIRE_TRUE( ClipTrackEditModelTestAccess::openSource( model, writer, sourcePath, "walk", Duration::fromSeconds( 1 ) ).has_value() );
    SW_REQUIRE_TRUE( model.addNotify( hashed_string( "Mine" ), 0.6f ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( clipDataPath, kOutside ).has_value() );
    SW_EXPECT_FALSE( model.save( writer ).has_value() );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( clipDataPath, text ).has_value() );
    SW_EXPECT_TRUE( string_view{ text } == kOutside );
    SW_EXPECT_TRUE( model.save( writer ).has_value() );
    SW_EXPECT_TRUE( FileUtil::removeFolder( sourcePath.getParent() ).has_value() );
}

/**
 * @brief [ClipTrackEditModelTest] 저장이 시각을 반올림하지 않아 이웃한 두 키가 파일에서도 다른 시각이고, 임포터가 그 파일을 읽는지 검증
 * @details 소수 여섯 자리로 줄이면 0.33333334 와 0.333333 이 같은 글이 되어 임포트의 순증가 검사가 지고 창도 파일을 다시 열지 못했다. 저장이 다시 적는 다른 클립의 줄도 같다.
 */
SW_TEST_CASE( ClipTrackEditModelTest, NearbyKeyTimesSurviveTheSave )
{
    const AbsolutePath sourcePath   = makeSourcePath( "ClipTrackEditModelNearby" );
    const AbsolutePath clipDataPath = ModelImporter::makeClipDataPath( sourcePath );
    SW_REQUIRE_TRUE( FileUtil::writeFile( clipDataPath, string_view{ R"({ "clips": { "run": { "curves": { "foot": { "keys": [ { "time": 0.5000001, "value": 0 }, { "time": 0.5000002, "value": 1 } ] } } } } })" } ).has_value() );

    AssetWriter        writer{ AssetWriteBaseline::Captured };
    CommandStack       stack{ kTestLimit };
    ClipTrackEditModel model{ stack };
    SW_REQUIRE_TRUE( ClipTrackEditModelTestAccess::openSource( model, writer, sourcePath, "walk", Duration::fromSeconds( 1 ) ).has_value() );
    SW_REQUIRE_TRUE( model.addCurve( hashed_string( "foot" ) ).has_value() );
    SW_REQUIRE_TRUE( model.addCurveKey( 0, 0.33333334f, 0.27f ).has_value() );
    SW_REQUIRE_TRUE( model.save( writer ).has_value() );

    SW_REQUIRE_TRUE( ClipTrackEditModelTestAccess::openSource( model, writer, sourcePath, "walk", Duration::fromSeconds( 1 ) ).has_value() );
    SW_EXPECT_FALSE( model.addCurveKey( 0, 0.33333334f, 1.0f ).has_value() ); // 다시 열어도 같은 시각이다
    SW_REQUIRE_TRUE( model.addCurveKey( 0, 0.333333f, 1.0f ).has_value() );
    SW_REQUIRE_TRUE( model.save( writer ).has_value() );

    unordered_map<string, ModelImportAnimation::ClipExtra> mapExtra;
    SW_REQUIRE_TRUE( ModelImportAnimation::readClipData( sourcePath, mapExtra ) );
    const auto itEdited = mapExtra.find( string( "walk" ) );
    const auto itOther  = mapExtra.find( string( "run" ) );
    SW_REQUIRE_TRUE( itEdited != mapExtra.end() && itOther != mapExtra.end() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, itEdited->second._listCurve.size() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, itEdited->second._listCurve[0]._listKey.size() );
    SW_EXPECT_TRUE( itEdited->second._listCurve[0]._listKey[0]._time == 0.333333f );
    SW_EXPECT_TRUE( itEdited->second._listCurve[0]._listKey[1]._time == 0.33333334f );
    SW_REQUIRE_EQUAL( size_t{ 1 }, itOther->second._listCurve.size() );
    SW_EXPECT_EQUAL( size_t{ 2 }, itOther->second._listCurve[0]._listKey.size() );

    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( clipDataPath, text ).has_value() );
    SW_EXPECT_FALSE( StringUtil::contains( text, "0.2700", TextCase::Exact ) ); // 적은 값은 손으로 쓴 꼴 그대로다(0.27)
    SW_EXPECT_TRUE( FileUtil::removeFolder( sourcePath.getParent() ).has_value() );
}

/** @brief [ClipTrackEditModelTest] 대소문자만 다른 이름의 클립 둘은 한 파일에 적지 못하므로, 저장이 실패하고 앞 클립의 줄이 파일에 남는지 검증 */
SW_TEST_CASE( ClipTrackEditModelTest, ClipNamesDifferingOnlyInCaseAreNotSaved )
{
    constexpr string_view kUpper       = R"({ "clips": { "Walk": { "loopMode": "Loop" } } })";
    const AbsolutePath    sourcePath   = makeSourcePath( "ClipTrackEditModelCase" );
    const AbsolutePath    clipDataPath = ModelImporter::makeClipDataPath( sourcePath );
    SW_REQUIRE_TRUE( FileUtil::writeFile( clipDataPath, kUpper ).has_value() );

    AssetWriter        writer{ AssetWriteBaseline::Captured };
    CommandStack       stack{ kTestLimit };
    ClipTrackEditModel model{ stack };
    SW_REQUIRE_TRUE( ClipTrackEditModelTestAccess::openSource( model, writer, sourcePath, "walk", Duration::fromSeconds( 1 ) ).has_value() );
    SW_REQUIRE_TRUE( model.addNotify( hashed_string( "Step" ), 0.25f ).has_value() );
    SW_EXPECT_FALSE( model.save( writer ).has_value() );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( clipDataPath, text ).has_value() );
    SW_EXPECT_TRUE( string_view{ text } == kUpper );

    vector<ClipTrackEntry> listEntry( 2 );
    listEntry[0]._name = "Run";
    listEntry[1]._name = "Walk";
    SW_EXPECT_TRUE( ClipTrackEditModelTestAccess::makeClipDataText( listEntry ).has_value() );
    listEntry[1]._name = "Run";
    SW_EXPECT_FALSE( ClipTrackEditModelTestAccess::makeClipDataText( listEntry ).has_value() );
    SW_EXPECT_TRUE( FileUtil::removeFolder( sourcePath.getParent() ).has_value() );
}

SW_TEST_FILE_END()

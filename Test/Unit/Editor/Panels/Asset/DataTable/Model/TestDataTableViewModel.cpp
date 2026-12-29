#include "pch.h"

#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Asset/EditorLocalizationCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Panels/Asset/DataTable/Model/DataTableViewModel.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/ScopedRefusedWrite.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)와 실행 중 현지화가 엔진 서비스를 직접 쓴다
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Text/Localization/LocalizationSubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestDataTableViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorLocalizationCommandsTestAccess @brief `EditorLocalizationCommands` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorLocalizationCommandsTestAccess
    {
        static constexpr const utf8* kCollectGameDataFiles = "collectGameDataFiles";

        static bool collectGameDataFiles( const GameDataFolder& dataFolder, vector<GameDataFileEntry>& outList ) { return test::ReflectedMethod<bool( const GameDataFolder&, vector<GameDataFileEntry>& )>::callStatic<EditorLocalizationCommands>( kCollectGameDataFiles, dataFolder, outList ); }
    };

    /** @struct DataTableViewModelTestAccess @brief `DataTableViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DataTableViewModelTestAccess
    {
        static constexpr const utf8* kSelectedGameDataRawTextField = "_selectedGameDataRawText";
        static constexpr const utf8* kSetLocalizationProjects = "setLocalizationProjects";
        static constexpr const utf8* kAcceptLoadedSheet = "acceptLoadedSheet";
        static constexpr const utf8* kComputeReloadResult = "computeReloadResult";
        static constexpr const utf8* kSetGameDataFiles = "setGameDataFiles";

        static const string& getGameDataRawText( const DataTableViewModel& self ) { return test::ReflectedFieldRead::readReference<string>( self, kSelectedGameDataRawTextField ); }

        static void replaceGameDataRawText( DataTableViewModel& self, string_view text )
        {
            test::ReflectedFieldRead::edit<string>( self, kSelectedGameDataRawTextField ) = text;
            self.commitGameDataRawEdit();
        }
        static void                                         setLocalizationProjects( DataTableViewModel& self, vector<string> listProject ) { test::ReflectedMethod<void( vector<string> )>::call( self, kSetLocalizationProjects, std::move( listProject ) ); }
        static bool                                         acceptLoadedSheet( DataTableViewModel& self, int32 requestedProjectIndex, LocalizationSheet&& sheet ) { return test::ReflectedMethod<bool( int32, LocalizationSheet&& )>::call( self, kAcceptLoadedSheet, requestedProjectIndex, std::move( sheet ) ); }
        static DataTableViewModel::LocalizationReloadResult computeReloadResult( DataTableViewModel::LocalizationTool tool, bool bDirty ) { return test::ReflectedMethod<DataTableViewModel::LocalizationReloadResult( DataTableViewModel::LocalizationTool, bool )>::callStatic<DataTableViewModel>( kComputeReloadResult, tool, bDirty ); }
        static void                                         setGameDataFiles( DataTableViewModel& self, vector<GameDataFileEntry> listFile ) { test::ReflectedMethod<void( vector<GameDataFileEntry> )>::call( self, kSetGameDataFiles, std::move( listFile ) ); }
    };

    /** @brief 임시 폴더의 표 파일 둘입니다. 끝나면 지웁니다. */
    struct DataTableTestFiles
    {
        GameDataFileEntry  _first;
        GameDataFileEntry  _second;
        const AbsolutePath _firstFile; ///< 쓰고 지울 자리다. 항목의 경로는 읽기 전용(`DiskPath`)이라 글로 되돌려 쓰기 경로를 다시 짓지 않게 따로 든다
        const AbsolutePath _secondFile;

        DataTableTestFiles()
            : _first{}
            , _second{}
            , _firstFile{ test::TestRunner::makeScratchPath( "SwDataTableFirst.xml" ) }
            , _secondFile{ test::TestRunner::makeScratchPath( "SwDataTableSecond.xml" ) }
        {
            _first._label         = "SwDataTableFirst.xml";
            _first._absolutePath  = _firstFile;
            _second._label        = "SwDataTableSecond.xml";
            _second._absolutePath = _secondFile;
            SW_REQUIRE_TRUE( FileUtil::writeFile( _firstFile, "<First a=\"1\"/>" ).has_value() );
            SW_REQUIRE_TRUE( FileUtil::writeFile( _secondFile, "<Second b=\"2\"/>" ).has_value() );
        }

        ~DataTableTestFiles()
        {
            (void)FileUtil::removeFile( _firstFile );
            (void)FileUtil::removeFile( _secondFile );
        }

        static string read( const GameDataFileEntry& entry )
        {
            string text;
            SW_EXPECT_TRUE( FileUtil::readTextFile( entry._absolutePath, text ).has_value() );
            return text;
        }
    };

    /** @brief 문화권 ko 하나에 키를 더합니다. */
    struct DataTableSheetTestUtil
    {
        static LocalizationRecord& addRecord( DataTableViewModel& model, string_view key, string_view translation, TranslationState state )
        {
            LocalizationSheet& sheet = model.editSheet();
            if ( sheet._listCulture.empty() )
            {
                sheet._listCulture.push_back( "ko" );
                sheet._listTablePath.push_back( test::TestRunner::makeScratchPath( "strings.xml" ) );
            }
            SW_EXPECT_TRUE( model.addKey( key ) );
            LocalizationRecord& record = sheet._listRecord.back();
            record._listTranslation[0]    = translation;
            record._listState[0]          = state;
            return record;
        }

        /** @brief 창의 `EditorWidgets::getEditInteraction` 자리입니다. 테스트가 정한 @p interaction 을 읽는다(치는 중은 Continuous). */
        static Delegate<EditInteraction()> readFrom( const EditInteraction& interaction )
        {
            return SW_DELEGATE_LAMBDA( Delegate<EditInteraction()>, [&interaction]()
            { return interaction; } );
        }
    };
    using SheetUtil = DataTableSheetTestUtil;

    /** @brief 위젯을 끌지 않는 창입니다(`SheetUtil::readFrom`). */
    constexpr EditInteraction kCommit = EditInteraction::Commit;

    /** @brief 엔진의 현지화 관리자에 올린 것(게임 범위 프로젝트 · 언어 · 폴백)을 소멸자에서 되돌립니다(케이스 순서는 섞인다). */
    struct ScopedGameLocalization
    {
        LocalizationSubsystem& _localization;
        const string           _previousLanguage;
        const string           _previousFallback;

        ScopedGameLocalization()
            : _localization{ engine::EngineScopeUtil::getSubsystem<LocalizationSubsystem>() }
            , _previousLanguage{ _localization.getCurrentLanguage() }
            , _previousFallback{ LocalizationSubsystemTestAccess::getFallbackLanguage( _localization ) }
        {
        }
        ~ScopedGameLocalization()
        {
            _localization.unmountProjects( LocalizationScope::Game );
            LocalizationSubsystemTestAccess::clearMissingKeys( _localization );
            LocalizationSubsystemTestAccess::setFallbackLanguage( _localization, _previousFallback );
            (void)_localization.setCurrentLanguage( _previousLanguage ); // 앞 언어는 이미 쓰던 것이다
        }
        ScopedGameLocalization( const ScopedGameLocalization& )            = delete;
        ScopedGameLocalization& operator=( const ScopedGameLocalization& ) = delete;
    };
} // namespace

// ---------------------------------------------------------------------- 게임 데이터 파일

SW_TEST_CASE( DataTableViewModelTest, OpeningLoadsTheFile )
{
    const DataTableTestFiles files;
    CommandStack             stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel       model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    SW_EXPECT_TRUE( model.getGameDataPath().empty() );
    SW_REQUIRE_TRUE( model.loadDocument( files._second._absolutePath.str() ) == ReadResult::Read );
    SW_EXPECT_TRUE( model.getGameDataPath() == files._second._absolutePath );
    SW_EXPECT_TRUE( DataTableViewModelTestAccess::getGameDataRawText( model ) == "<Second b=\"2\"/>" );
    SW_EXPECT_TRUE( model.getGameDataDocument().isParsed() );
    SW_EXPECT_FALSE( model.isGameDataDirty() );
}

// 연 파일은 경로로 연 그 파일이다 — 목록이 늘거나 줄거나 순서가 바뀌어도 저장은 그 파일에 쓴다(옛 번호를 들면 다른 파일을 덮어썼다).
SW_TEST_CASE( DataTableViewModelTest, ReloadedListKeepsTheOpenFile )
{
    AssetWriter              writer{ AssetWriteBaseline::Captured };
    const DataTableTestFiles files;
    CommandStack             stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel       model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    DataTableViewModelTestAccess::setGameDataFiles( model, { files._first, files._second } );
    SW_REQUIRE_TRUE( model.loadDocument( files._second._absolutePath.str() ) == ReadResult::Read );
    DataTableViewModelTestAccess::replaceGameDataRawText( model, "<Second b=\"9\"/>" );

    DataTableViewModelTestAccess::setGameDataFiles( model, { files._first } ); // 연 파일이 목록에서 빠졌다
    SW_EXPECT_TRUE( model.getGameDataPath() == files._second._absolutePath );
    SW_EXPECT_TRUE( model.isGameDataDirty() );
    SW_EXPECT_TRUE( model.saveDocument( writer ) );
    SW_EXPECT_TRUE( DataTableTestFiles::read( files._second ) == "<Second b=\"9\"/>" );
    SW_EXPECT_TRUE( DataTableTestFiles::read( files._first ) == "<First a=\"1\"/>" );
}

// 다시 열기(문서 패널의 다시 읽기 · "저장 안 함")는 디스크의 글로 간다. 저장은 dirty 와 무관하게 연 파일을 쓴다(저장 왕복).
SW_TEST_CASE( DataTableViewModelTest, SaveWritesAndReopenRestores )
{
    AssetWriter              writer{ AssetWriteBaseline::Captured };
    const DataTableTestFiles files;
    CommandStack             stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel       model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    SW_REQUIRE_TRUE( model.loadDocument( files._first._absolutePath.str() ) == ReadResult::Read );
    const uint32 loadCount = model.getGameDataLoadCount();

    DataTableViewModelTestAccess::replaceGameDataRawText( model, "<First a=\"5\"/>" );
    SW_REQUIRE_TRUE( model.loadDocument( files._first._absolutePath.str() ) == ReadResult::Read );
    SW_EXPECT_FALSE( model.isGameDataDirty() );
    SW_EXPECT_TRUE( DataTableViewModelTestAccess::getGameDataRawText( model ) == "<First a=\"1\"/>" );
    SW_EXPECT_TRUE( *model.getGameDataDocument().findCellValue( 0, "a" ) == "1" );
    SW_EXPECT_TRUE( model.getGameDataLoadCount() > loadCount ); // 패널이 표를 다시 읽는다

    DataTableViewModelTestAccess::replaceGameDataRawText( model, "<First a=\"6\"/>" );
    SW_EXPECT_TRUE( model.saveDocument( writer ) );
    SW_EXPECT_FALSE( model.isAnyDirty() );
    SW_EXPECT_FALSE( model.getGameDataDocument().isUnsaved() );
    SW_EXPECT_TRUE( DataTableTestFiles::read( files._first ) == "<First a=\"6\"/>" );

    SW_EXPECT_TRUE( model.saveDocument( writer ) ); // 고친 것이 없어도 쓴다 — 같은 글이다
    SW_EXPECT_TRUE( DataTableTestFiles::read( files._first ) == "<First a=\"6\"/>" );
}

SW_TEST_CASE( DataTableViewModelTest, TableEditUpdatesTheRawText )
{
    const DataTableTestFiles files;
    CommandStack             stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel       model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    SW_REQUIRE_TRUE( model.loadDocument( files._first._absolutePath.str() ) == ReadResult::Read );
    SW_REQUIRE_TRUE( model.editGameDataDocument().setCell( 0, "a", "3" ) );
    model.commitGameDataTableEdit();
    SW_EXPECT_TRUE( model.isGameDataDirty() );
    SW_EXPECT_TRUE( DataTableViewModelTestAccess::getGameDataRawText( model ) == "<First a=\"3\"/>" );
}

// 읽지 못한 파일은 열지 않고 앞 파일의 경로 · 글이 그대로다. 저장은 앞 파일에 쓰고 못 읽은 자리에는 파일을 만들지 않는다.
SW_TEST_CASE( DataTableViewModelTest, UnreadableFileKeepsTheOpenFile )
{
    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_LOG( "File.NotFound" );
    SW_EXPECT_LOG( "DataTablePanel.CouldNotReadGame" );
    const DataTableTestFiles files;
    const AbsolutePath       missingPath = test::TestRunner::makeScratchPath( "SwDataTableMissing.xml" );
    CommandStack             stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel       model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    SW_REQUIRE_TRUE( model.loadDocument( files._first._absolutePath.str() ) == ReadResult::Read );
    DataTableViewModelTestAccess::replaceGameDataRawText( model, "<First a=\"4\"/>" );
    SW_EXPECT_TRUE( model.loadDocument( missingPath.str() ) == ReadResult::Invalid );
    SW_EXPECT_TRUE( model.getGameDataPath() == files._first._absolutePath );
    SW_EXPECT_TRUE( DataTableViewModelTestAccess::getGameDataRawText( model ) == "<First a=\"4\"/>" );
    SW_EXPECT_TRUE( model.isGameDataDirty() );
    SW_EXPECT_TRUE( model.saveGameDataFile( writer ) );
    SW_EXPECT_FALSE( FileUtil::exists( missingPath ) );
    SW_EXPECT_TRUE( DataTableTestFiles::read( files._first ) == "<First a=\"4\"/>" );
}

// ---------------------------------------------------------------------- 현지화 표

SW_TEST_CASE( DataTableViewModelTest, KeysAreUniqueAndNeedATable )
{
    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    SW_EXPECT_FALSE( model.addKey( "hello" ) ); // 표가 없다
    SW_EXPECT_FALSE( model.isLocalizationDirty() );

    model.editSheet()._listTablePath.push_back( test::TestRunner::makeScratchPath( "strings.csv" ) );
    model.editSheet()._listCulture.push_back( "ko" );
    SW_EXPECT_FALSE( model.addKey( "" ) );
    SW_REQUIRE_TRUE( model.addKey( "hello" ) );
    SW_EXPECT_TRUE( model.isLocalizationDirty() );
    SW_EXPECT_FALSE( model.addKey( "hello" ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, model.getSheet()._listRecord.size() );
    const LocalizationRecord& record = model.getSheet()._listRecord[0];
    SW_EXPECT_TRUE( record._bModified );
    SW_EXPECT_EQUAL( size_t{ 1 }, record._listTranslation.size() ); // 문화권마다 한 칸
    SW_EXPECT_TRUE( record._listState[0] == TranslationState::Missing );
}

// 지우기 · 더하기 · 번역 편집은 Ctrl+Z 로 되돌아온다 — 끌기(글 치기) 하나가 한 단계이고, 지운 키는 제자리로 돌아오며 저장이 지우지 않는다.
SW_TEST_CASE( DataTableViewModelTest, LocalizationEditsUndoPerRecord )
{
    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    EditInteraction    interaction = EditInteraction::Commit;
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( interaction ) };
    (void)SheetUtil::addRecord( model, "a", "에이", TranslationState::Current );
    (void)SheetUtil::addRecord( model, "b", "비", TranslationState::Current );
    LocalizationSheet& sheet     = model.editSheet();
    const size_t       stepCount = stack.getCommandCount();

    model.beginRecordEdit( sheet._listRecord[0] );
    sheet._listRecord[0]._listTranslation[0] = "에";
    model.markTranslationEdited( sheet._listRecord[0], 0 );
    sheet._listRecord[0]._listTranslation[0] = "새 글";
    model.markTranslationEdited( sheet._listRecord[0], 0 );
    interaction = EditInteraction::Continuous; // 아직 치는 중이다
    model.flushRecordEdit();
    SW_EXPECT_EQUAL( stepCount, stack.getCommandCount() );
    interaction = EditInteraction::Commit; // 놓았다
    model.flushRecordEdit();
    SW_EXPECT_EQUAL( stepCount + 1, stack.getCommandCount() );

    model.deleteRecord( 0 );
    SW_REQUIRE_EQUAL( size_t{ 1 }, sheet._listRecord.size() );
    SW_EXPECT_TRUE( stack.undo() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, sheet._listRecord.size() );
    SW_EXPECT_TRUE( sheet._listRecord[0]._key == "a" );
    SW_EXPECT_TRUE( sheet._listRecord[0]._listTranslation[0] == "새 글" );
    SW_EXPECT_TRUE( sheet._listRemovedKey.empty() );
    SW_EXPECT_TRUE( stack.undo() );
    SW_EXPECT_TRUE( sheet._listRecord[0]._listTranslation[0] == "에이" );
    SW_EXPECT_TRUE( stack.redo() );
    SW_EXPECT_TRUE( sheet._listRecord[0]._listTranslation[0] == "새 글" );
    vector<LocalizationCultureProgress> listProgress;
    model.collectCultureProgress( listProgress );
    SW_EXPECT_EQUAL( 2u, listProgress[0]._arrStateCount[TranslationState::Current] );

    model.reloadLocalization(); // 다시 읽으면 단계가 가리키던 표가 없다
    SW_EXPECT_EQUAL( size_t{ 0 }, stack.getCommandCount() );
}

// 칸 A 를 고치고 바로 칸 B 를 누르면 그 프레임에 B 가 활성이다(Continuous). A 의 편집은 B 를 쥐기 전에 한 단계로 올라가 사라지지 않는다.
SW_TEST_CASE( DataTableViewModelTest, MovingFocusKeepsThePreviousCellsStep )
{
    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    EditInteraction    interaction = EditInteraction::Commit;
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( interaction ) };
    (void)SheetUtil::addRecord( model, "a", "에이", TranslationState::Current );
    (void)SheetUtil::addRecord( model, "b", "비", TranslationState::Current );
    LocalizationSheet& sheet     = model.editSheet();
    const size_t       stepCount = stack.getCommandCount();

    interaction = EditInteraction::Continuous;
    model.beginRecordEdit( sheet._listRecord[0] );
    sheet._listRecord[0]._listTranslation[0] = "새 에이";
    model.markTranslationEdited( sheet._listRecord[0], 0 );
    model.beginRecordEdit( sheet._listRecord[1] ); // 칸 B 가 활성이 됐다 — 위젯은 여전히 Continuous 다
    model.flushRecordEdit();
    SW_EXPECT_EQUAL( stepCount + 1, stack.getCommandCount() );

    sheet._listRecord[1]._listTranslation[0] = "새 비";
    model.markTranslationEdited( sheet._listRecord[1], 0 );
    interaction = EditInteraction::Commit;
    model.flushRecordEdit();
    SW_EXPECT_EQUAL( stepCount + 2, stack.getCommandCount() );

    SW_EXPECT_TRUE( stack.undo() );
    SW_EXPECT_TRUE( sheet._listRecord[1]._listTranslation[0] == "비" );
    SW_EXPECT_TRUE( sheet._listRecord[0]._listTranslation[0] == "새 에이" );
    SW_EXPECT_TRUE( stack.undo() );
    SW_EXPECT_TRUE( sheet._listRecord[0]._listTranslation[0] == "에이" );
}

SW_TEST_CASE( DataTableViewModelTest, DeletedKeyIsRememberedForTheSave )
{
    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    model.editSheet()._listTablePath.push_back( test::TestRunner::makeScratchPath( "strings.csv" ) );
    SW_REQUIRE_TRUE( model.addKey( "a" ) );
    SW_REQUIRE_TRUE( model.addKey( "b" ) );
    model.deleteRecord( 0 );
    model.deleteRecord( 9 ); // 범위 밖은 그대로 둔다
    SW_REQUIRE_EQUAL( size_t{ 1 }, model.getSheet()._listRecord.size() );
    SW_EXPECT_TRUE( model.getSheet()._listRecord[0]._key == "b" );
    SW_REQUIRE_EQUAL( size_t{ 1 }, model.getSheet()._listRemovedKey.size() );
    SW_EXPECT_TRUE( model.getSheet()._listRemovedKey[0] == "a" );
    SW_EXPECT_TRUE( model.addKey( "a" ) ); // 지운 키를 다시 쓸 수 있다
}

SW_TEST_CASE( DataTableViewModelTest, FilterLooksAtKeySourceAndTranslations )
{
    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    model.editSheet()._listTablePath.push_back( test::TestRunner::makeScratchPath( "strings.csv" ) );
    model.editSheet()._listCulture.push_back( "ko" );
    SW_REQUIRE_TRUE( model.addKey( "menu.start" ) );
    SW_REQUIRE_TRUE( model.addKey( "menu.quit" ) );
    SW_REQUIRE_TRUE( model.addKey( "other" ) );
    model.editSheet()._listRecord[1]._source          = "Leave game";
    model.editSheet()._listRecord[2]._listTranslation[0] = "시작";

    vector<size_t> listIndex;
    model.collectVisibleRecords( EditorListFilter{ string_view( "menu" ) }, listIndex );
    SW_EXPECT_EQUAL( size_t{ 2 }, listIndex.size() );
    model.collectVisibleRecords( EditorListFilter{ string_view( "leave" ) }, listIndex );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listIndex.size() );
    SW_EXPECT_EQUAL( size_t{ 1 }, listIndex[0] );
    model.collectVisibleRecords( EditorListFilter{ string_view( "시작" ) }, listIndex );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listIndex.size() );
    SW_EXPECT_EQUAL( size_t{ 2 }, listIndex[0] );
    model.collectVisibleRecords( EditorListFilter{ string_view( "" ) }, listIndex );
    SW_EXPECT_EQUAL( size_t{ 3 }, listIndex.size() );
}

// 패널은 표 판 번호가 같으면 진행도 · 보이는 줄을 다시 세지 않는다 — 표를 바꾸는 길마다 번호가 올라야 하고 읽기만 하는 길은 올리지 않는다.
SW_TEST_CASE( DataTableViewModelTest, SheetRevisionRisesOnEveryEdit )
{
    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    uint32             revision = model.getSheetRevision();
    SW_EXPECT_TRUE( revision != 0u ); // 0 은 패널 캐시의 "아직 안 셌다"
    (void)SheetUtil::addRecord( model, "a", "에이", TranslationState::Current );
    SW_EXPECT_TRUE( model.getSheetRevision() > revision );

    revision = model.getSheetRevision();
    model.markTranslationEdited( model.editSheet()._listRecord[0], 0 );
    SW_EXPECT_TRUE( model.getSheetRevision() > revision );
    revision = model.getSheetRevision();
    model.markSourceEdited( model.editSheet()._listRecord[0] );
    SW_EXPECT_TRUE( model.getSheetRevision() > revision );
    revision = model.getSheetRevision();
    model.deleteRecord( 0 );
    SW_EXPECT_TRUE( model.getSheetRevision() > revision );
    revision = model.getSheetRevision();
    SW_EXPECT_TRUE( stack.undo() ); // 되돌리기도 표를 바꾼다
    SW_EXPECT_TRUE( model.getSheetRevision() > revision );
    revision = model.getSheetRevision();

    vector<LocalizationCultureProgress> listProgress;
    vector<size_t>                      listIndex;
    model.collectCultureProgress( listProgress );
    model.collectVisibleRecords( EditorListFilter{ string_view( "" ) }, listIndex );
    SW_EXPECT_EQUAL( revision, model.getSheetRevision() );

    model.reloadLocalization();
    SW_EXPECT_TRUE( model.getSheetRevision() > revision );
}

// ---------------------------------------------------------------------- 게임 데이터 원문

// 결함: 깨진 XML 도 그대로 저장되어 게임이 다음에 그 파일을 읽지 못했다.
SW_TEST_CASE( DataTableViewModelTest, BrokenXMLIsNotSaved )
{
    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_LOG( "DataTablePanel.GameDataNotValidXML" );
    const DataTableTestFiles files;
    CommandStack             stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel       model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    SW_REQUIRE_TRUE( model.loadDocument( files._first._absolutePath.str() ) == ReadResult::Read );
    DataTableViewModelTestAccess::replaceGameDataRawText( model, "<First a=" );
    SW_EXPECT_FALSE( model.getGameDataDocument().isParsed() );
    SW_EXPECT_FALSE( model.saveDocument( writer ) );
    SW_EXPECT_TRUE( model.isGameDataDirty() ); // 고친 글은 남는다 — 글 상자에서 고쳐 다시 저장한다
    SW_EXPECT_TRUE( DataTableTestFiles::read( files._first ) == "<First a=\"1\"/>" );
    DataTableViewModelTestAccess::replaceGameDataRawText( model, "<First a=\"2\"/>" );
    SW_EXPECT_TRUE( model.saveDocument( writer ) );
    SW_EXPECT_TRUE( DataTableTestFiles::read( files._first ) == "<First a=\"2\"/>" );
}

// 글 상자는 모델의 글을 바로 고치고(길이 상한 없음) 알린다.
SW_TEST_CASE( DataTableViewModelTest, RawEditInPlaceUpdatesTheDocument )
{
    const DataTableTestFiles files;
    CommandStack             stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel       model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    SW_REQUIRE_TRUE( model.loadDocument( files._first._absolutePath.str() ) == ReadResult::Read );
    model.editGameDataRawText() = "<First a=\"8\"/>";
    model.commitGameDataRawEdit();
    SW_EXPECT_TRUE( model.isGameDataDirty() );
    SW_EXPECT_TRUE( *model.getGameDataDocument().findCellValue( 0, "a" ) == "8" );
}

// ---------------------------------------------------------------------- 현지화 상태

// 결함: 칸을 고쳐도 상태가 읽은 때 그대로라, 고친 번역이 저장한 뒤에도 "낡음" 색으로 남았다.
SW_TEST_CASE( DataTableViewModelTest, EditingUpdatesTheTranslationState )
{
    CommandStack        stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel  model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    LocalizationRecord& record = SheetUtil::addRecord( model, "a", "옛 글", TranslationState::Stale );

    record._listTranslation[0] = "새 글";
    model.markTranslationEdited( record, 0 );
    SW_EXPECT_TRUE( record._listState[0] == TranslationState::Current );
    SW_EXPECT_TRUE( record._bModified );

    model.markSourceEdited( record ); // 번역이 있던 원문을 고치면 낡은 것이 된다
    SW_EXPECT_TRUE( record._listState[0] == TranslationState::Stale );

    record._listTranslation[0].clear();
    model.markTranslationEdited( record, 0 );
    SW_EXPECT_TRUE( record._listState[0] == TranslationState::Missing );
    model.markSourceEdited( record ); // 없는 번역은 낡을 수 없다
    SW_EXPECT_TRUE( record._listState[0] == TranslationState::Missing );

    LocalizationRecord& review = SheetUtil::addRecord( model, "b", "글", TranslationState::Review );
    model.markSourceEdited( review ); // 검토 표시는 남는다
    SW_EXPECT_TRUE( review._listState[0] == TranslationState::Review );
}

SW_TEST_CASE( DataTableViewModelTest, ConfirmOnlyTouchesStaleAndReview )
{
    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    (void)SheetUtil::addRecord( model, "stale", "글", TranslationState::Stale );
    (void)SheetUtil::addRecord( model, "missing", "", TranslationState::Missing );
    LocalizationSheet& sheet     = model.editSheet();
    sheet._listRecord[1]._bModified = false;

    model.confirmTranslation( sheet._listRecord[1], 0 );
    SW_EXPECT_TRUE( sheet._listRecord[1]._listState[0] == TranslationState::Missing );
    SW_EXPECT_FALSE( sheet._listRecord[1]._bModified );

    model.confirmTranslation( sheet._listRecord[0], 0 );
    SW_EXPECT_TRUE( sheet._listRecord[0]._listState[0] == TranslationState::Current );
    vector<LocalizationCultureProgress> listProgress;
    model.collectCultureProgress( listProgress );
    SW_EXPECT_EQUAL( uint32{ 1 }, listProgress[0]._arrStateCount[TranslationState::Current] );
}

// 결함: 원문이 바뀐 뒤 번역이 그대로 맞아도 낡음 표시를 걷을 길이 없었다(글이 같으면 저장이 해시를 건드리지 않았다).
SW_TEST_CASE( DataTableViewModelTest, ConfirmedTranslationIsSavedAsCurrent )
{
    AssetWriter        writer{ AssetWriteBaseline::Captured };
    const AbsolutePath folder      = test::TestRunner::makeScratchPath( "SwDataTableConfirm" );
    const AbsolutePath projectPath = folder.join( "t.locproject.xml" );
    const string       oldHash     = HexUtil::encodeUint64( SourceTextEntry::computeSourceHash( "Older" ) );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( projectPath, "<LocalizationProject name=\"t\" sourceCulture=\"en\"><cultures><item>ko</item></cultures><stringTables><item>t.strings.xml</item></stringTables></LocalizationProject>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "t.strings.xml" ), "<SourceStringTable culture=\"en\"><entries><entry key=\"a\" source=\"Old\" /></entries></SourceStringTable>" ).has_value() );
    StringBuilder<constant::buffer::kMax256> translationText;
    translationText.appendFormat( "<TranslationTable culture=\"ko\"><entries><entry key=\"a\" text=\"글\" sourceHash=\"%#\" /></entries></TranslationTable>", oldHash );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "ko.translation.xml" ), translationText.view() ).has_value() );

    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    SW_REQUIRE_TRUE( EditorLocalizationCommands::loadLocalizationProject( projectPath.str(), model.editSheet() ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, model.getSheet()._listRecord.size() );
    SW_REQUIRE_TRUE( model.getSheet()._listRecord[0]._listState[0] == TranslationState::Stale );

    model.confirmTranslation( model.editSheet()._listRecord[0], 0 );
    SW_EXPECT_TRUE( model.isLocalizationDirty() );
    model.saveLocalization( writer );
    SW_EXPECT_FALSE( model.isLocalizationDirty() );

    LocalizationSheet saved;
    SW_REQUIRE_TRUE( EditorLocalizationCommands::loadLocalizationProject( projectPath.str(), saved ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, saved._listRecord.size() );
    SW_EXPECT_TRUE( saved._listRecord[0]._listState[0] == TranslationState::Current );
    SW_EXPECT_TRUE( saved._listRecord[0]._listTranslation[0] == "글" );
    (void)FileUtil::removeFolder( folder );
}

/**
 * @brief [DataTableViewModelTest] 저장한 원문 표를 실행 중인 현지화가 바로 다시 읽는다
 * @details 결함: 저장이 디스크 경로를 에셋 id 자리에 넘겨 늘 "올리지 않은 프로젝트"(NotTracked)였고, 실행 중 글은 감시가 돌 때까지 예전 것이었다.
 */
SW_TEST_CASE( DataTableViewModelTest, SavedProjectIsReloadedByTheRunningLocalization )
{
    const test::ScopedScratchDomain domain;
    const ScopedGameLocalization    localization;
    const AbsolutePath              projectPath = domain.makeDiskPath( "t.locproject.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( projectPath, "<LocalizationProject name=\"t\" sourceCulture=\"en\"><cultures><item>ko</item></cultures><stringTables><item>t.strings.xml</item></stringTables></LocalizationProject>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "t.strings.xml" ), "<SourceStringTable culture=\"en\"><entries><entry key=\"reload.probe\" source=\"Old\" /></entries></SourceStringTable>" ).has_value() );
    SW_REQUIRE_TRUE( localization._localization.mountProject( test::ScopedScratchDomain::toID( projectPath ), LocalizationScope::Game ) );
    SW_REQUIRE_TRUE( localization._localization.setCurrentLanguage( "en" ) );
    const hashed_string key{ "reload.probe" };
    const utf8*         pBefore = LocalizationSubsystemTestAccess::findString( localization._localization, key );
    SW_REQUIRE_NOT_NULL( pBefore );
    SW_REQUIRE_EQUAL( string( "Old" ), string( pBefore ) );

    LocalizationSheet sheet;
    SW_REQUIRE_TRUE( EditorLocalizationCommands::loadLocalizationProject( projectPath.str(), sheet ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, sheet._listRecord.size() );
    sheet._listRecord[0]._source    = "New";
    sheet._listRecord[0]._bModified = true;
    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_REQUIRE_TRUE( EditorLocalizationCommands::saveLocalizationProject( writer, sheet ) );
    const utf8* pAfter = LocalizationSubsystemTestAccess::findString( localization._localization, key );
    SW_REQUIRE_NOT_NULL( pAfter );
    SW_EXPECT_EQUAL( string( "New" ), string( pAfter ) );
}

// 결함: 번역 표는 디스크 기준이 없어, 읽은 뒤 바깥에서 고친 번역을 저장이 말없이 덮었다.
SW_TEST_CASE( DataTableViewModelTest, SaveRefusesATranslationChangedOutside )
{
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    AssetWriter        writer{ AssetWriteBaseline::Captured };
    const AbsolutePath folder          = test::TestRunner::makeScratchPath( "SwDataTableOutside" );
    const AbsolutePath projectPath     = folder.join( "t.locproject.xml" );
    const AbsolutePath translationPath = folder.join( "ko.translation.xml" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( projectPath, "<LocalizationProject name=\"t\" sourceCulture=\"en\"><cultures><item>ko</item></cultures><stringTables><item>t.strings.xml</item></stringTables></LocalizationProject>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "t.strings.xml" ), "<SourceStringTable culture=\"en\"><entries><entry key=\"a\" source=\"Old\" /></entries></SourceStringTable>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( translationPath, "<TranslationTable culture=\"ko\"><entries><entry key=\"a\" text=\"글\" /></entries></TranslationTable>" ).has_value() );

    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    SW_REQUIRE_TRUE( EditorLocalizationCommands::loadLocalizationProject( projectPath.str(), model.editSheet() ) );
    model.markSourceEdited( model.editSheet()._listRecord[0] );
    model.revertLocalization( writer ); // 디스크에서 읽으며 기준을 뜬다

    const string outsideText = "<TranslationTable culture=\"ko\"><entries><entry key=\"a\" text=\"바깥\" /></entries></TranslationTable>";
    SW_REQUIRE_TRUE( FileUtil::writeFile( translationPath, outsideText ).has_value() );
    model.editSheet()._listRecord[0]._source = "New";
    model.markSourceEdited( model.editSheet()._listRecord[0] );
    model.saveLocalization( writer );
    SW_EXPECT_TRUE( model.isLocalizationDirty() );
    string onDisk;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( translationPath, onDisk ).has_value() );
    SW_EXPECT_EQUAL( outsideText, onDisk );

    model.saveLocalization( writer ); // 알고 다시 저장하면 쓴다
    SW_EXPECT_FALSE( model.isLocalizationDirty() );
    (void)FileUtil::removeFolder( folder );
}

// 결함: 원문 표를 쓴 뒤 번역 표 쓰기가 지면 원문만 바뀐 프로젝트가 남았다. 지금은 저널이 원문 표도 되돌린다.
SW_TEST_CASE( DataTableViewModelTest, FailedTranslationWriteRollsBackTheSourceTable )
{
    AssetWriter        writer{ AssetWriteBaseline::Captured };
    const AbsolutePath folder      = test::TestRunner::makeScratchPath( "SwDataTableRollback" );
    const AbsolutePath projectPath = folder.join( "t.locproject.xml" );
    const AbsolutePath tablePath   = folder.join( "t.strings.xml" );
    const string       tableText   = "<SourceStringTable culture=\"en\"><entries><entry key=\"a\" source=\"Old\" /></entries></SourceStringTable>";
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( projectPath, "<LocalizationProject name=\"t\" sourceCulture=\"en\"><cultures><item>ko</item></cultures><stringTables><item>t.strings.xml</item></stringTables></LocalizationProject>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( tablePath, tableText ).has_value() );

    LocalizationSheet sheet;
    SW_REQUIRE_TRUE( EditorLocalizationCommands::loadLocalizationProject( projectPath.str(), sheet ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, sheet._listRecord.size() );
    sheet._listRecord[0]._source          = "New";
    sheet._listRecord[0]._listTranslation[0] = "글"; // 없던 번역 표를 새로 쓰게 한다
    sheet._listRecord[0]._bModified       = true;

    const test::ScopedRefusedWrite refused{ folder.join( "ko.translation.xml" ).str() };
    SW_EXPECT_LOG( "File.WriteRefused" );
    SW_EXPECT_LOG( "AssetIdentity.WriteFailed" );
    SW_EXPECT_LOG( "EditorFileTransaction.WriteFailed" );
    SW_EXPECT_LOG( "EditorLocalizationCommands.SaveRolledBack" );
    SW_EXPECT_FALSE( EditorLocalizationCommands::saveLocalizationProject( writer, sheet ) );
    SW_EXPECT_TRUE( sheet._listRecord[0]._bModified ); // 다시 저장할 수 있게 고친 표시가 남는다

    string afterText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( tablePath, afterText ).has_value() );
    SW_EXPECT_TRUE( afterText == tableText );
    SW_EXPECT_FALSE( FileUtil::exists( folder.join( "ko.translation.xml" ) ) );
    (void)FileUtil::removeFolder( folder );
}

// 결함: 표 번호가 범위 밖인 줄을 표 0 에 썼다. 지금은 아무 표도 쓰지 않고 멈춘다.
SW_TEST_CASE( DataTableViewModelTest, RecordWithUnknownTableIsNotSaved )
{
    AssetWriter       writer{ AssetWriteBaseline::Captured };
    LocalizationSheet sheet;
    sheet._listCulture.push_back( "ko" );
    sheet._listTablePath.push_back( test::TestRunner::makeScratchPath( "SwDataTableUnknownTable.strings.xml" ) );
    LocalizationRecord& record = sheet._listRecord.emplace_back();
    record._key                = "a";
    record._tableIndex         = 1;
    record._listTranslation.push_back( string{} );
    record._listState.push_back( TranslationState::Missing );
    record._bModified = true;

    SW_EXPECT_LOG( "EditorLocalizationCommands.RecordOutOfShape" );
    SW_EXPECT_FALSE( EditorLocalizationCommands::saveLocalizationProject( writer, sheet ) );
    SW_EXPECT_FALSE( FileUtil::exists( sheet._listTablePath[0] ) );
}

// 할 일만 보기: 없음 · 낡음 · 검토가 남은 행만 지난다. 검색과 함께 걸린다.
SW_TEST_CASE( DataTableViewModelTest, NeedsWorkFilterSkipsFinishedRows )
{
    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    (void)SheetUtil::addRecord( model, "menu.done", "끝", TranslationState::Current );
    (void)SheetUtil::addRecord( model, "menu.stale", "낡음", TranslationState::Stale );
    (void)SheetUtil::addRecord( model, "other.missing", "", TranslationState::Missing );

    vector<size_t> listIndex;
    model.collectVisibleRecords( EditorListFilter{ string_view( "" ) }, listIndex, LocalizationRowFilter::NeedsWork );
    SW_EXPECT_EQUAL( size_t{ 2 }, listIndex.size() );
    model.collectVisibleRecords( EditorListFilter{ string_view( "menu" ) }, listIndex, LocalizationRowFilter::NeedsWork );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listIndex.size() );
    SW_EXPECT_EQUAL( size_t{ 1 }, listIndex[0] );
}

// 결함: "할 일만 보기" 에서 빈 번역 칸에 첫 글자를 치면 줄이 목록에서 빠져 입력칸이 사라졌다.
SW_TEST_CASE( DataTableViewModelTest, RowBeingEditedStaysVisible )
{
    CommandStack        stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel  model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    LocalizationRecord& record = SheetUtil::addRecord( model, "a", "", TranslationState::Missing );

    model.beginRecordEdit( record );
    record._listTranslation[0] = "글";
    model.markTranslationEdited( record, 0 );
    vector<size_t> listIndex;
    model.collectVisibleRecords( EditorListFilter{ string_view( "" ) }, listIndex, LocalizationRowFilter::NeedsWork );
    SW_EXPECT_EQUAL( size_t{ 1 }, listIndex.size() );

    model.flushRecordEdit(); // 칸을 놓으면 다음 거르기에서 빠진다
    model.collectVisibleRecords( EditorListFilter{ string_view( "" ) }, listIndex, LocalizationRowFilter::NeedsWork );
    SW_EXPECT_TRUE( listIndex.empty() );
}

SW_TEST_CASE( DataTableViewModelTest, TranslationLengthCountsCharactersNotBytes )
{
    LocalizationRecord record;
    record._listTranslation.push_back( "가나다" ); // 9 바이트
    SW_EXPECT_EQUAL( uint32{ 3 }, record.measureTranslation( 0 ) );
    SW_EXPECT_FALSE( record.isTranslationTooLong( 0 ) ); // 최대 길이 0 은 제한 없음
    record._maxLength = 3;
    SW_EXPECT_FALSE( record.isTranslationTooLong( 0 ) );
    record._maxLength = 2;
    SW_EXPECT_TRUE( record.isTranslationTooLong( 0 ) );
}

// 표를 고치는 도구가 끝났는데 화면 표가 dirty 면 다시 읽기를 건너뛰고 아무 말이 없어, 다음 저장이 도구 결과를 덮었다.
SW_TEST_CASE( DataTableViewModelTest, ToolFinishWithUnsavedEditsIsAConflict )
{
    using Tool   = DataTableViewModel::LocalizationTool;
    using Finish = DataTableViewModel::LocalizationReloadResult;
    SW_EXPECT_TRUE( DataTableViewModelTestAccess::computeReloadResult( Tool::GatherText, false ) == Finish::Reload );
    SW_EXPECT_TRUE( DataTableViewModelTestAccess::computeReloadResult( Tool::ImportPo, false ) == Finish::Reload );
    SW_EXPECT_TRUE( DataTableViewModelTestAccess::computeReloadResult( Tool::GatherText, true ) == Finish::Conflict );
    SW_EXPECT_TRUE( DataTableViewModelTestAccess::computeReloadResult( Tool::ImportPo, true ) == Finish::Conflict );
    SW_EXPECT_TRUE( DataTableViewModelTestAccess::computeReloadResult( Tool::CheckText, true ) == Finish::Keep ); // 표를 고치지 않는 도구다
    SW_EXPECT_TRUE( DataTableViewModelTestAccess::computeReloadResult( Tool::ExportPo, false ) == Finish::Keep );
}

// 결함: 읽기가 도는 사이 다른 프로젝트를 고르면 앞 프로젝트의 표를 받아, 콤보와 표 · 저장 대상이 어긋났다.
SW_TEST_CASE( DataTableViewModelTest, SheetOfAnotherProjectIsDiscarded )
{
    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    DataTableViewModelTestAccess::setLocalizationProjects( model, { "a.locproject", "b.locproject" } );
    model.selectProject( 1 );
    SW_EXPECT_EQUAL( 1, model.getSelectedProjectIndex() );

    LocalizationSheet stale;
    stale._projectPath = test::TestRunner::makeScratchPath( "a.locproject" );
    SW_EXPECT_FALSE( DataTableViewModelTestAccess::acceptLoadedSheet( model, 0, std::move( stale ) ) );
    SW_EXPECT_FALSE( model.isLocalizationLoaded() );

    LocalizationSheet current;
    current._projectPath = test::TestRunner::makeScratchPath( "b.locproject" );
    SW_EXPECT_TRUE( DataTableViewModelTestAccess::acceptLoadedSheet( model, 1, std::move( current ) ) );
    SW_EXPECT_TRUE( model.isLocalizationLoaded() );
    SW_EXPECT_TRUE( model.getSheet()._projectPath == test::TestRunner::makeScratchPath( "b.locproject" ) );

    DataTableViewModelTestAccess::setLocalizationProjects( model, { "c.locproject" } ); // 고른 번호가 목록 밖이면 0 번이다
    SW_EXPECT_EQUAL( 0, model.getSelectedProjectIndex() );
}

// 결함: 읽는 동안 앞 표에 키를 더할 수 있었고, 그러면 dirty 라 읽은 결과를 버리기만 해 표가 영영 읽히지 않았다.
SW_TEST_CASE( DataTableViewModelTest, ReloadEmptiesTheSheetUntilItIsRead )
{
    CommandStack       stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel model{ test::EditorTestWorkspace::getIgnoredRecorder(), stack, SheetUtil::readFrom( kCommit ) };
    model.editSheet()._listTablePath.push_back( test::TestRunner::makeScratchPath( "strings.xml" ) );
    SW_REQUIRE_TRUE( model.addKey( "a" ) );
    model.reloadLocalization();
    SW_EXPECT_FALSE( model.isLocalizationDirty() );
    SW_EXPECT_TRUE( model.getSheet()._listRecord.empty() );
    SW_EXPECT_FALSE( model.addKey( "b" ) );
    SW_EXPECT_FALSE( model.isLocalizationDirty() );
}

// 게임 데이터 표 편집은 문서 패널의 창구로 알리고(되돌리기 한 단계), 되돌리기가 준 글을 적용하면 저장한 글과 같을 때 dirty 가 풀린다(감사 E-13).
SW_TEST_CASE( DataTableViewModelTest, GameDataEditNotifiesAndUndoTextRoundTrips )
{
    const DataTableTestFiles   files;
    uint32                     notifyCount{ 0 };
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&notifyCount]( string_view )
    { ++notifyCount; } ) };
    CommandStack               stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel         model{ recorder, stack, SheetUtil::readFrom( kCommit ) };
    SW_EXPECT_TRUE( model.captureGameDataText().empty() ); // 열린 표가 없으면 되돌릴 글이 없다
    SW_REQUIRE_TRUE( model.loadDocument( files._first._absolutePath.str() ) == ReadResult::Read );
    const string before = model.captureGameDataText();

    DataTableViewModelTestAccess::replaceGameDataRawText( model, "<First a=\"7\"/>" );
    SW_EXPECT_EQUAL( notifyCount, 1u );
    SW_EXPECT_TRUE( model.isGameDataDirty() );

    SW_REQUIRE_TRUE( model.applyGameDataText( before ) );
    SW_EXPECT_TRUE( model.captureGameDataText() == before );
    SW_EXPECT_FALSE( model.isGameDataDirty() );
    SW_EXPECT_TRUE( *model.getGameDataDocument().findCellValue( 0, "a" ) == "1" );
}

// 결함: 목록이 파일 이름만 보여 두 팩의 같은 이름 표(flags.xml)를 가를 수 없었다. 이름은 `<팩 뿌리>/<데이터 폴더 아래 경로>` 다.
// 결함: 폴더 바로 아래만 훑어 묶음 폴더(`hub/`)로 나뉜 표가 목록에서 빠졌다.
SW_TEST_CASE( DataTableViewModelTest, GameDataListNamesThePackOfEachTable )
{
    const AbsolutePath root = test::TestRunner::makeScratchPath( "SwDataTablePacks" );
    vector<string>     listLabel;
    for ( const string_view pack : { "packa", "packb" } )
    {
        const AbsolutePath dataFolder = root.join( pack ).join( "resource" ).join( "definitions" );
        SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( dataFolder.join( "hub" ) ).has_value() );
        SW_REQUIRE_TRUE( FileUtil::writeFile( dataFolder.join( "hub/flags.xml" ), "<Flags/>" ).has_value() );
        vector<GameDataFileEntry> listEntry;
        SW_REQUIRE_TRUE( EditorLocalizationCommandsTestAccess::collectGameDataFiles( GameDataFolder{ string{ pack }, dataFolder }, listEntry ) );
        SW_REQUIRE_EQUAL( size_t{ 1 }, listEntry.size() );
        listLabel.push_back( listEntry.front()._label );
    }
    SW_EXPECT_TRUE( ( listLabel == vector<string>{ "packa/hub/flags.xml", "packb/hub/flags.xml" } ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

SW_TEST_FILE_END()

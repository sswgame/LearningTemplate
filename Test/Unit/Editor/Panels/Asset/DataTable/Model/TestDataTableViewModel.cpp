#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Asset/EditorLocalizationCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Panels/Asset/DataTable/Model/DataTableViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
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
        static constexpr const utf8* kSetGameDataFiles = "setGameDataFiles";

        static const string& getGameDataRawText( DataTableViewModel& self ) { return self.editGameDataRawText(); }

        static void replaceGameDataRawText( DataTableViewModel& self, string_view text )
        {
            self.editGameDataRawText() = text;
            self.commitGameDataRawEdit();
        }
        static void setGameDataFiles( DataTableViewModel& self, vector<GameDataFileEntry> listFile ) { test::ReflectedMethod<void( vector<GameDataFileEntry> )>::call( self, kSetGameDataFiles, std::move( listFile ) ); }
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

    /** @brief 위젯을 끌지 않는 창의 `EditorWidgets::getEditInteraction` 자리입니다. */
    Delegate<EditInteraction()> readCommit()
    {
        return SW_DELEGATE_LAMBDA( Delegate<EditInteraction()>, []()
        { return EditInteraction::Commit; } );
    }
} // namespace

// ---------------------------------------------------------------------- 게임 데이터 파일

SW_TEST_CASE( DataTableViewModelTest, OpeningLoadsTheFile )
{
    const DataTableTestFiles files;
    CommandStack             stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel       model{ stack, readCommit() };
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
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
    DataTableViewModel       model{ stack, readCommit() };
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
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
    DataTableViewModel       model{ stack, readCommit() };
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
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
    DataTableViewModel       model{ stack, readCommit() };
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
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
    DataTableViewModel       model{ stack, readCommit() };
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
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

// ---------------------------------------------------------------------- 게임 데이터 원문

// 결함: 깨진 XML 도 그대로 저장되어 게임이 다음에 그 파일을 읽지 못했다.
SW_TEST_CASE( DataTableViewModelTest, BrokenXMLIsNotSaved )
{
    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_LOG( "DataTablePanel.GameDataNotValidXML" );
    const DataTableTestFiles files;
    CommandStack             stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel       model{ stack, readCommit() };
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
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
    DataTableViewModel       model{ stack, readCommit() };
    model.setDocumentEditRecorder( test::EditorTestWorkspace::getIgnoredRecorder() );
    SW_REQUIRE_TRUE( model.loadDocument( files._first._absolutePath.str() ) == ReadResult::Read );
    model.editGameDataRawText() = "<First a=\"8\"/>";
    model.commitGameDataRawEdit();
    SW_EXPECT_TRUE( model.isGameDataDirty() );
    SW_EXPECT_TRUE( *model.getGameDataDocument().findCellValue( 0, "a" ) == "8" );
}

// 게임 데이터 표 편집은 문서 패널의 창구로 알리고(되돌리기 한 단계), 되돌리기가 준 글을 적용하면 저장한 글과 같을 때 dirty 가 풀린다(감사 E-13).
SW_TEST_CASE( DataTableViewModelTest, GameDataEditNotifiesAndUndoTextRoundTrips )
{
    const DataTableTestFiles   files;
    uint32                     notifyCount{ 0 };
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&notifyCount]( string_view )
    { ++notifyCount; } ) };
    CommandStack               stack{ test::EditorTestWorkspace::makeUndoLimit() };
    DataTableViewModel         model{ stack, readCommit() };
    model.setDocumentEditRecorder( recorder );
    SW_EXPECT_TRUE( model.captureText().empty() ); // 열린 표가 없으면 되돌릴 글이 없다
    SW_REQUIRE_TRUE( model.loadDocument( files._first._absolutePath.str() ) == ReadResult::Read );
    const string before = model.captureText();

    DataTableViewModelTestAccess::replaceGameDataRawText( model, "<First a=\"7\"/>" );
    SW_EXPECT_EQUAL( notifyCount, 1u );
    SW_EXPECT_TRUE( model.isGameDataDirty() );

    SW_REQUIRE_TRUE( model.applyText( before ) );
    SW_EXPECT_TRUE( model.captureText() == before );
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

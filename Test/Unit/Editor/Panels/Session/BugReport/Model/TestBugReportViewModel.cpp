// BugReportViewModelTest: 지난 BugReport 폴더 줄: 최근 것 먼저, 메모는 info.txt 에서, 다시 읽으라고 할 때만 다시 읽는다(케이스 폴더만 쓴다, nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Dev/Tools/Client/Capture/BugReport.h"

#include "Editor/Panels/Session/BugReport/Model/BugReportViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Client/Capture/BugReportTestAccess.h"

SW_TEST_FILE_BEGIN( TestBugReportViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct BugReportViewModelTestUtil
    {
        static void writeReport( const AbsolutePath& root, string_view name, string_view note )
        {
            const AbsolutePath folder = root.join( name );
            SW_EXPECT_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
            BugReport report;
            report._note = string( note );
            SW_EXPECT_TRUE( BugReportTestAccess::writeInfo( report, folder ) );
        }
    };
} // namespace

/** @brief [BugReportViewModelTest] 폴더 이름 역순으로 줄을 세우고 메모를 읽으며, info.txt 없는 폴더는 메모가 빈 줄이다 */
SW_TEST_CASE( BugReportViewModelTest, RowsAreNewestFirst )
{
    const AbsolutePath root = sw::test::TestRunner::makeScratchPath( "BugReports" );
    BugReportViewModelTestUtil::writeReport( root, "20260101-100000", "old" );
    BugReportViewModelTestUtil::writeReport( root, "20260301-090000", "new" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "20260201-120000" ) ).has_value() );

    BugReportViewModel model{ root };
    BugReportViewModel::State state;
    model.gather( state );
    SW_REQUIRE_EQUAL( size_t{ 3 }, state._listRow.size() );
    SW_EXPECT_EQUAL( string( "20260301-090000" ), state._listRow[0]._name );
    SW_EXPECT_EQUAL( string( "new" ), state._listRow[0]._note );
    SW_EXPECT_EQUAL( string( "20260201-120000" ), state._listRow[1]._name );
    SW_EXPECT_TRUE( state._listRow[1]._note.empty() );
    SW_EXPECT_EQUAL( string( "old" ), state._listRow[2]._note );

    BugReportViewModelTestUtil::writeReport( root, "20260401-080000", "later" );
    model.gather( state );
    SW_EXPECT_EQUAL( size_t{ 3 }, state._listRow.size() ); // 다시 읽으라고 하기 전이다
    model.requestRefresh();
    model.gather( state );
    SW_REQUIRE_EQUAL( size_t{ 4 }, state._listRow.size() );
    SW_EXPECT_EQUAL( string( "later" ), state._listRow[0]._note );
}

/** @brief [BugReportViewModelTest] 아직 한 번도 모으지 않은 루트(폴더 없음)는 빈 목록이다 */
SW_TEST_CASE( BugReportViewModelTest, EmptyRootHasNoRows )
{
    const AbsolutePath root = sw::test::TestRunner::makeScratchPath( "NoBugReports" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    BugReportViewModel model{ root };
    BugReportViewModel::State state;
    state._listRow.emplace_back(); // 지난 값은 비운다
    model.gather( state );
    SW_EXPECT_TRUE( state._listRow.empty() );
}

/** @brief [BugReportViewModelTest] 다시 읽으라고 하면 모으기 세대가 올라 패널이 건너뛰지 않고, 그 전에는 같다 */
SW_TEST_CASE( BugReportViewModelTest, RefreshRaisesGatherGeneration )
{
    BugReportViewModel model{ sw::test::TestRunner::makeScratchPath( "BugReportGeneration" ) };
    BugReportViewModel::State state;
    model.gather( state );
    const uint64 gathered = model.getGatherGeneration();
    model.gather( state );
    SW_EXPECT_EQUAL( gathered, model.getGatherGeneration() );
    model.requestRefresh();
    SW_EXPECT_TRUE( model.getGatherGeneration() != gathered );
}

SW_TEST_FILE_END()

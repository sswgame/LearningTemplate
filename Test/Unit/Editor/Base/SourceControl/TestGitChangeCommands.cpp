// git 작업 트리 질의 — porcelain 출력 해석(고침 · 더하기 · 지움 · 이름 바꾸기 · 추적 밖 · 충돌 · 따옴표 경로)과 되돌릴 수 있는 변경.
#include "pch.h"

#include "Core/Process/Process.h"

#include "Editor/Base/SourceControl/ISourceControlProvider.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGitChangeCommands )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [GitChangeCommandsTest] porcelain 줄마다 종류 · 경로 · 색인 여부를 읽는다. 이름 바꾸기는 옛 경로를, 따옴표 경로는 벗긴다
 */
SW_TEST_CASE( GitChangeCommandsTest, ParsesPorcelainStatus )
{
    const vector<string> listLine = {
        " M Content/game/hub/resource/maps/hub/editortest.scene.xml",
        "M  Source/Editor/a.cpp",
        "A  Source/Editor/new.h",
        " D Content/old.material",
        "R  Content/a.material -> Content/b.material",
        "?? \"Content/with space.txt\"",
        "UU Source/conflict.cpp",
        "",
    };
    vector<SourceControlChange> listChange;
    SW_REQUIRE_TRUE( GitChangeCommands::parseStatusOutput( listLine, listChange ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 7 ), listChange.size() );
    SW_EXPECT_TRUE( listChange[0]._type == SourceControlChangeType::Modified );
    SW_EXPECT_FALSE( listChange[0]._bStaged );
    SW_EXPECT_EQUAL( string( "Content/game/hub/resource/maps/hub/editortest.scene.xml" ), listChange[0]._path );
    SW_EXPECT_TRUE( listChange[1]._bStaged );
    SW_EXPECT_TRUE( listChange[2]._type == SourceControlChangeType::Added );
    SW_EXPECT_TRUE( listChange[3]._type == SourceControlChangeType::Deleted );
    SW_EXPECT_TRUE( listChange[4]._type == SourceControlChangeType::Renamed );
    SW_EXPECT_EQUAL( string( "Content/a.material" ), listChange[4]._originalPath );
    SW_EXPECT_EQUAL( string( "Content/b.material" ), listChange[4]._path );
    SW_EXPECT_TRUE( listChange[5]._type == SourceControlChangeType::Untracked );
    SW_EXPECT_EQUAL( string( "Content/with space.txt" ), listChange[5]._path );
    SW_EXPECT_TRUE( listChange[6]._type == SourceControlChangeType::Conflicted );
}

/**
 * @brief [GitChangeCommandsTest] porcelain 꼴인데 모르는 상태 조합이 하나라도 있으면 틀린 목록을 내지 않는다
 */
SW_TEST_CASE( GitChangeCommandsTest, RejectsUnknownStatusPairs )
{
    vector<SourceControlChange> listChange;
    SW_EXPECT_FALSE( GitChangeCommands::parseStatusOutput( { " M ok.txt", "   blank.txt" }, listChange ) );
    SW_EXPECT_TRUE( listChange.empty() );
}

/**
 * @brief [GitChangeCommandsTest] 합쳐 받은 stderr 의 경고 줄은 건너뛰고 나머지 변경을 읽는다 — 경고 한 줄에 변경 목록 전체가 사라졌다
 */
SW_TEST_CASE( GitChangeCommandsTest, SkipsWarningLinesAmongStatusLines )
{
    vector<SourceControlChange> listChange;
    const vector<string>        listLine = { "warning: could not open directory 'locked/': Permission denied", " M ok.txt", "hint: use --no-optional-locks", "?? new.txt" };
    SW_REQUIRE_TRUE( GitChangeCommands::parseStatusOutput( listLine, listChange ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listChange.size() );
    SW_EXPECT_EQUAL( string( "ok.txt" ), listChange[0]._path );
    SW_EXPECT_TRUE( listChange[1]._type == SourceControlChangeType::Untracked );
}

/**
 * @brief [GitChangeCommandsTest] 되돌리기는 추적 파일만 — 추적 밖(되돌리면 지워진다) · 충돌은 하지 않는다
 */
SW_TEST_CASE( GitChangeCommandsTest, RevertOnlyTrackedChanges )
{
    SW_EXPECT_TRUE( GitChangeCommands::canRevert( SourceControlChange{ "a.txt", "", SourceControlChangeType::Modified, false } ) );
    SW_EXPECT_TRUE( GitChangeCommands::canRevert( SourceControlChange{ "a.txt", "", SourceControlChangeType::Added, true } ) );
    SW_EXPECT_FALSE( GitChangeCommands::canRevert( SourceControlChange{ "a.txt", "", SourceControlChangeType::Untracked, false } ) );
    SW_EXPECT_FALSE( GitChangeCommands::canRevert( SourceControlChange{ "a.txt", "", SourceControlChangeType::Conflicted, false } ) );
    const Process::Command revert = GitChangeCommands::makeRevertCommand( "Content/a.material" );
    SW_EXPECT_EQUAL( string( "Content/a.material" ), revert._listArgument.back() );
}

/**
 * @brief [GitChangeCommandsTest] 경로를 받는 git 명령은 모두 경로 바로 앞에 `--` 를 둔다 — `-` 로 시작하는 파일 이름이 옵션(`--force`)으로 읽히지 않는다
 */
SW_TEST_CASE( GitChangeCommandsTest, PathArgumentsFollowTheOptionTerminator )
{
    const GitLfsSourceControlProvider lfs{};
    const string_view                 path = "--force";
    for ( const Process::Command& command : { lfs.makeLockCommand( path ), lfs.makeUnlockCommand( path ), GitChangeCommands::makeDiffCommand( path ),
                                            GitChangeCommands::makeHistoryCommand( path ), GitChangeCommands::makeRevertCommand( path ) } )
    {
        SW_REQUIRE_TRUE( command._listArgument.size() >= 2 );
        SW_EXPECT_EQUAL( string( path ), command._listArgument.back() );
        SW_EXPECT_EQUAL( string( "--" ), command._listArgument[command._listArgument.size() - 2] );
    }
}

SW_TEST_FILE_END()

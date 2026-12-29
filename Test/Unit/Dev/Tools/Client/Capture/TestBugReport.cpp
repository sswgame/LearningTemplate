#include "pch.h"

#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Client/Capture/BugReport.h"
#include "Dev/Tools/Console/DevConsoleHost.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Client/Capture/BugReportTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestBugReport )

using namespace sw;

namespace
{
    /** @struct DevConsoleHostTestAccess @brief `DevConsoleHost` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DevConsoleHostTestAccess
    {
        static constexpr const utf8* kSplitStartupCommands = "splitStartupCommands";

        static vector<string_view> splitStartupCommands( string_view commandText ) { return test::ReflectedMethod<vector<string_view>( string_view )>::callStatic<DevConsoleHost>( kSplitStartupCommands, commandText ); }
    };
} // namespace

// 다른 프로세스의 보관 개수 정리가 목록을 읽는 사이에 폴더를 지울 수 있다. 사라진 리포트는 오류 로그 없이 "없음" 이다(로그가 나면 이 테스트가 진다).
SW_TEST_CASE( BugReportTest, ReportThatVanishedIsNotAnError )
{
    BugReport report;
    SW_EXPECT_FALSE( BugReport::readInfo( test::TestRunner::makeScratchPath( "SwNoSuchBugReport" ), report ) );
}

/** @brief [BugReportTest] 재현 환경(플랫폼 · 타깃 · 씬 · 설정 해시)과 입력 기록 길이가 info.txt 를 돌아 그대로 온다 */
SW_TEST_CASE( BugReportTest, EnvironmentAndInputPropertiesRoundTrip )
{
    const AbsolutePath folder = test::TestRunner::makeScratchPath( "SwBugReportEnvironment" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    BugReport written;
    written._note            = "env";
    written._platform        = "Windows";
    written._target          = "App";
    written._sceneHash       = HexUtil::encodeUint64( 0x0123456789abcdefull );
    written._configHash      = HexUtil::encodeUint64( 42 );
    written._inputFrameCount = 120;
    written._inputSeconds    = 2.0f;
    SW_REQUIRE_TRUE( BugReportTestAccess::writeInfo( written, folder ) );

    BugReport read;
    SW_REQUIRE_TRUE( BugReport::readInfo( folder, read ) );
    SW_EXPECT_EQUAL( string( "Windows" ), read._platform );
    SW_EXPECT_EQUAL( string( "App" ), read._target );
    SW_EXPECT_EQUAL( string( "0123456789abcdef" ), read._sceneHash );
    SW_EXPECT_EQUAL( string( "000000000000002a" ), read._configHash );
    SW_EXPECT_EQUAL( uint32( 120 ), read._inputFrameCount );
    SW_EXPECT_NEAR( 2.0f, read._inputSeconds, 1.0e-3f );
}

/**
 * @brief [BugReportTest] 여러 줄 메모는 info.txt 에 한 줄로 남는다 — 줄 바꿈은 공백이 되고, 메모 안의 `scene = …` 줄이 씬 칸을 덮지 않는다.
 *        결함이면 둘째 줄부터 잃고 읽은 씬이 메모 글이 된다
 */
SW_TEST_CASE( BugReportTest, MultiLineNoteStaysOneProperty )
{
    const AbsolutePath folder = test::TestRunner::makeScratchPath( "SwBugReportMultiLineNote" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    BugReport written;
    written._note      = "first\r\nscene = fake";
    written._scenePath = "maps/real.scene";
    SW_REQUIRE_TRUE( BugReportTestAccess::writeInfo( written, folder ) );

    BugReport read;
    SW_REQUIRE_TRUE( BugReport::readInfo( folder, read ) );
    SW_EXPECT_EQUAL( string( "maps/real.scene" ), read._scenePath );
    SW_EXPECT_TRUE( StringUtil::contains( read._note, "first" ) );
    SW_EXPECT_TRUE( StringUtil::contains( read._note, "scene = fake" ) );
}

/** @brief [BugReportTest] 환경 대조는 다른 칸만 `칸: 기록 -> 지금` 으로 낸다. 기록하지 못한 빈 칸은 대조하지 않는다 */
SW_TEST_CASE( BugReportTest, EnvironmentMismatchListsOnlyDifferingProperties )
{
    BugReport recorded;
    recorded._platform   = "Windows";
    recorded._sceneHash  = "aaaa";
    recorded._configHash = ""; // 기록하지 못했다
    BugReport current    = recorded;
    SW_EXPECT_TRUE( BugReport::findEnvironmentMismatches( recorded, current ).empty() );

    current._sceneHash            = "bbbb";
    current._configHash           = "cccc";
    const vector<string> listLine = BugReport::findEnvironmentMismatches( recorded, current );
    SW_REQUIRE_EQUAL( size_t( 1 ), listLine.size() );
    SW_EXPECT_EQUAL( string( "scene_hash: aaaa -> bbbb" ), listLine[0] );
}

/**
 * @brief [BugReportTest] 재현 명령을 셸 · 시작 명령 나누기 · 콘솔 낱말 나누기 차례로 풀면 goto 의 인자가 폴더 하나다(공백 · `;` 가 든 폴더, 공백 든 실행 파일 이름)
 * @details 변이: 폴더를 따옴표로 묶지 않으면 낱말이 셋 이상이 되고, 시작 명령을 따옴표 없이 `;` 로 나누면 명령이 둘로 갈린다. 실행 파일 이름을 `App.exe` 로 박으면 첫 낱말이 진다.
 */
SW_TEST_CASE( BugReportTest, ReproCommandPassesTheFolderAsOneWord )
{
    BugReport::Inputs inputs;
    inputs._root           = test::TestRunner::makeScratchPath( "Sw Bug Report; Space" );
    inputs._executableName = "Test App.exe";
    AbsolutePath folder;
    SW_REQUIRE_TRUE( BugReport::capture( inputs, folder ) );
    string repro;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( folder.join( BugReport::kReproFileName ), repro ).has_value() );
    SW_EXPECT_TRUE( StringUtil::startsWith( repro, "\"Test App.exe\"" ) );

    // 셸이 하는 일: 바깥 따옴표 안의 값을 꺼내 `\"` 를 푼다.
    constexpr string_view kPrefix = "-gv_devConsoleExec=\"";
    const string_view     text    = repro;
    const size_t          begin   = text.find( kPrefix );
    const size_t          end     = text.rfind( '"' );
    SW_REQUIRE_TRUE( begin != string_view::npos && end > begin + kPrefix.size() );
    const string value = StringUtil::replace( text.substr( begin + kPrefix.size(), end - begin - kPrefix.size() ), "\\\"", "\"" );

    const vector<string_view> listCommand = DevConsoleHostTestAccess::splitStartupCommands( value );
    SW_REQUIRE_EQUAL( size_t( 1 ), listCommand.size() );
    const vector<string> listWord = StringUtil::splitQuotedTokens( listCommand[0] );
    SW_REQUIRE_EQUAL( size_t( 2 ), listWord.size() );
    SW_EXPECT_EQUAL( string( "bugreport.goto" ), listWord[0] );
    SW_EXPECT_EQUAL( folder.str(), listWord[1] );
}

/** @brief [BugReportTest] 폴더 해시는 바이트와 상대 경로를 모두 접고, 같은 내용이면 같다(열거 순서와 무관) */
SW_TEST_CASE( BugReportTest, FolderHashFollowsBytesAndNames )
{
    const AbsolutePath folder = test::TestRunner::makeScratchPath( "SwBugReportFolderHash" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "a.json" ), "{}" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "b.json" ), "[1]" ).has_value() );
    uint64 first = 0;
    SW_REQUIRE_TRUE( BugReport::tryComputeFolderHash( folder, first ) );
    uint64 again = 0;
    SW_REQUIRE_TRUE( BugReport::tryComputeFolderHash( folder, again ) );
    SW_EXPECT_EQUAL( first, again );

    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "b.json" ), "[2]" ).has_value() );
    uint64 changedBytes = 0;
    SW_REQUIRE_TRUE( BugReport::tryComputeFolderHash( folder, changedBytes ) );
    SW_EXPECT_TRUE( changedBytes != first );

    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "b.json" ), "[1]" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::renamePath( folder.join( "b.json" ), folder.join( "c.json" ) ).has_value() );
    uint64 renamed = 0;
    SW_REQUIRE_TRUE( BugReport::tryComputeFolderHash( folder, renamed ) );
    SW_EXPECT_TRUE( renamed != first );
}

SW_TEST_FILE_END()

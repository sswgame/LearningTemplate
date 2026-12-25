#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/UserDataPath.h"
#include "Core/Process/Process.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestUserDataPath )

// 사용자 데이터 경로 — 게임 이름은 소문자 폴더. 로컬 저장 자리(`LocalStoreLocation`)는 종류를 만드는 쪽이 고르고, 데이터 폴더 아래 자리는 상대 경로만 받는다.

using namespace sw;

SW_TEST_CASE( UserDataPathTest, GameFolderIsLowercaseAndRelativePathsResolveUnderData )
{
    const string dataFolder   = UserDataPath::getDataFolder( "Hub" ).str();
    const string configFolder = UserDataPath::getConfigFolder( "Hub" ).str();
    SW_EXPECT_TRUE( PathUtil::getFileNamePart( dataFolder ) == "hub" );
    SW_EXPECT_TRUE( PathUtil::getFileNamePart( configFolder ) == "hub" );
    SW_EXPECT_TRUE( PathUtil::getFileNamePart( UserDataPath::getDataFolder( "" ).str() ) == "default" );
}

/**
 * @brief [UserDataPathTest] 데이터 폴더 아래 자리는 상대 경로만 받고(절대 꼴 · 드라이브 상대 · `..` · 빈 글은 거절), 절대 자리는 그대로, 메모리 자리는 디스크가 없다
 * @details 변이: 거절 검사를 `AbsolutePath::isStrictAbsolute` 로 바꾸면 `C:foo` 가 통과해 진다. `..` 마디 검사를 지우면 `../escape` 가 통과해 진다.
 */
SW_TEST_CASE( UserDataPathTest, LocalStoreLocationKeepsTheChosenKind )
{
    const optional<LocalStoreLocation> saves = LocalStoreLocation::tryUnderUserData( "SaveGames" );
    SW_REQUIRE_TRUE( saves.has_value() );
    SW_EXPECT_TRUE( saves->getKind() == LocalStoreLocation::Kind::UnderUserData );
    SW_EXPECT_TRUE( saves->resolveDiskPath( "Hub" ) == UserDataPath::getDataFolder( "Hub" ).join( "SaveGames" ) );

    SW_EXPECT_FALSE( LocalStoreLocation::tryUnderUserData( "" ).has_value() );
    SW_EXPECT_FALSE( LocalStoreLocation::tryUnderUserData( "C:foo" ).has_value() );
    SW_EXPECT_FALSE( LocalStoreLocation::tryUnderUserData( "../escape" ).has_value() );
    SW_EXPECT_FALSE( LocalStoreLocation::tryUnderUserData( "SaveGames/../../escape" ).has_value() );
    SW_EXPECT_FALSE( LocalStoreLocation::tryUnderUserData( FileUtil::getCurrentPath().str() ).has_value() );
    SW_EXPECT_TRUE( LocalStoreLocation::tryUnderUserData( "SaveGames/..hidden" ).has_value() ); // `..` 로 시작할 뿐인 이름은 마디 `..` 가 아니다

    const AbsolutePath       absolutePath = test::makeScratchPath( "elsewhere/SaveGames" );
    const LocalStoreLocation absolute     = LocalStoreLocation::absolute( absolutePath );
    SW_EXPECT_TRUE( absolute.getKind() == LocalStoreLocation::Kind::Absolute );
    SW_EXPECT_TRUE( absolute.resolveDiskPath( "Hub" ) == absolutePath );
    SW_EXPECT_TRUE( LocalStoreLocation::memory().getKind() == LocalStoreLocation::Kind::Memory );
}

/**
 * @brief [UserDataPathTest] 환경 변수 `SW_USER_DATA_ROOT` 가 있으면 데이터 · 설정 폴더가 모두 그 아래 `<game>` 으로 옮겨가고, 지우면 OS 규칙으로 돌아온다
 * @details 변이: 덮어쓰기를 설정 폴더에만 걸면 데이터 단언이 지고, 지운 뒤에도 남기면 마지막 단언이 진다.
 */
SW_TEST_CASE( UserDataPathTest, RootOverrideVariableMovesDataAndConfigTogether )
{
    string     previous;
    const bool bHadValue = Process::tryReadEnvironment( kUserDataRootVariable, previous );
    SW_REQUIRE_TRUE( Process::tryUnsetEnvironment( kUserDataRootVariable ) );
    const string osRuleFolder = UserDataPath::getConfigFolder( "Hub" ).str();

    const AbsolutePath overrideRoot = test::makeScratchPath( "sw_override_root" );
    SW_REQUIRE_TRUE( Process::trySetEnvironment( kUserDataRootVariable, overrideRoot.str() ) );
    const AbsolutePath expected = overrideRoot.join( "hub" );
    SW_EXPECT_TRUE( UserDataPath::getDataFolder( "Hub" ) == expected );
    SW_EXPECT_TRUE( UserDataPath::getConfigFolder( "Hub" ) == expected );

    SW_REQUIRE_TRUE( Process::tryUnsetEnvironment( kUserDataRootVariable ) );
    SW_EXPECT_TRUE( UserDataPath::getConfigFolder( "Hub" ).str() == osRuleFolder );
    if ( bHadValue )
        SW_EXPECT_TRUE( Process::trySetEnvironment( kUserDataRootVariable, previous ) );
}

/**
 * @brief [UserDataPathTest] OS 사용자 폴더 변수(`LOCALAPPDATA` · `XDG_DATA_HOME`)가 상대 경로면 없는 값처럼 본다(XDG 규약), 로그 없이
 * @details `ProcessRoots` 가 로그보다 먼저 이 길을 불러 상대 값이 `File.RelativePath` 로그를 남기면 로그가 `ProcessRoots::get` 을 다시 불렀다.
 *          변이: 다시 `FileUtil::toDiskPath` 로 읽으면 오류 로그가 테스트를 지운다.
 */
SW_TEST_CASE( UserDataPathTest, RelativeOSFolderVariableIsTreatedAsUnset )
{
#if defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX )
    #if defined( SW_PLATFORM_WINDOWS )
    const utf8* pName = "LOCALAPPDATA";
    #elif defined( SW_PLATFORM_LINUX )
    const utf8* pName = "XDG_DATA_HOME";
    #else
        #error "Unsupported platform"
    #endif
    string     previous;
    const bool bHadValue = Process::tryReadEnvironment( pName, previous );
    SW_REQUIRE_TRUE( Process::tryUnsetEnvironment( pName ) );
    const AbsolutePath unsetFolder = UserDataPath::findPlatformDataFolder( "Hub" );

    SW_REQUIRE_TRUE( Process::trySetEnvironment( pName, "relative/folder" ) );
    SW_EXPECT_TRUE( UserDataPath::findPlatformDataFolder( "Hub" ) == unsetFolder );
    if ( bHadValue )
        SW_EXPECT_TRUE( Process::trySetEnvironment( pName, previous ) );
    else
        SW_EXPECT_TRUE( Process::tryUnsetEnvironment( pName ) );
#endif
}

/**
 * @brief [UserDataPathTest] `findEnvironmentFolder` 는 절대 값만 쓰고 상대 값은 없는 값처럼 본다(XDG 규약). 휴지통 자리(`XDG_DATA_HOME/Trash`)도 이 길을 쓴다
 * @details 휴지통은 따로 환경 변수를 읽어 상대 `XDG_DATA_HOME` 을 그대로 이었다. 변이: 상대 값을 받아들이면 둘째 단언이 진다.
 */
SW_TEST_CASE( UserDataPathTest, EnvironmentFolderTakesOnlyAnAbsoluteValue )
{
    const utf8* const  pName        = "SW_TEST_ENVIRONMENT_FOLDER";
    const AbsolutePath absoluteRoot = test::makeScratchPath( "environment_folder" );
    SW_REQUIRE_TRUE( Process::trySetEnvironment( pName, absoluteRoot.str() ) );
    SW_EXPECT_TRUE( UserDataPath::findEnvironmentFolder( pName, nullptr ) == absoluteRoot );

    SW_REQUIRE_TRUE( Process::trySetEnvironment( pName, "relative/folder" ) );
    SW_EXPECT_TRUE( UserDataPath::findEnvironmentFolder( pName, nullptr ).empty() );
    SW_EXPECT_TRUE( Process::tryUnsetEnvironment( pName ) );
}

SW_TEST_FILE_END()

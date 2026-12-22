#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/File/ProcessRoots.h"
#include "Core/File/UserDataPath.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"

#include "Framework/TestCaseRegistration.h"
#include "sw/config/ConfigConstants.h"

SW_TEST_FILE_BEGIN( TestProcessRoots )

using namespace sw;

/**
 * @brief [ProcessRootsTest] 소스 트리는 configure 가 바이너리 폴더에 쓴 파일(`config::kFileSourceTree`)이 정한다. 위쪽 폴더에 `Content` 와 빌드 파일이 있어도 그 파일이 없으면 배포본이다
 * @details 변이: 예전처럼 위쪽 폴더를 훑어 `Content` · `CMakeLists.txt` 로 짐작하면 첫 단언이 진다(남의 소스 트리 아래 둔 배포본이 그 트리를 읽는다).
 *          파일의 앞뒤 공백 · 줄바꿈을 떼지 않으면 둘째 단언이 진다.
 */
SW_TEST_CASE( ProcessRootsTest, SourceTreeComesFromTheBuildFile )
{
    const AbsolutePath outer  = test::makeScratchPath( "fakeRoot" );
    const AbsolutePath binary = outer.join( "Game/Bin" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( binary ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( outer.join( constant::path::kContentFolder ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( outer.join( "CMakeLists.txt" ), string_view( "project(Fake)\n" ) ).has_value() );
    SW_EXPECT_TRUE( ProcessRoots::findSourceTreeRoot( binary ).empty() );

    StringBuilder<constant::buffer::kMax256> line;
    line.appendFormat( "%#\n", outer.str() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( binary.join( config::kFileSourceTree ), line.view() ).has_value() );
    SW_EXPECT_EQUAL( outer.str(), ProcessRoots::findSourceTreeRoot( binary ).str() );
}

/**
 * @brief [ProcessRootsTest] 데스크톱 배포본의 쓰기 폴더(`Saved` · `DerivedData` · `LocalState` 의 부모)는 바이너리 옆이 아니라 그 게임의 사용자 데이터 폴더(`SW_USER_DATA_ROOT/<게임>`)다
 * @details 변이: 배포본도 `<바이너리>` 옆을 쓰면 읽기 전용 설치(Program Files)에서 로그 · 파이프라인 캐시 · 스크린샷 쓰기가 진다.
 *          게임 이름을 버리고 뿌리 옆 폴더 하나로 모으면 두 게임의 로그 · 캐시가 섞여 두 번째 단언이 진다.
 */
SW_TEST_CASE( ProcessRootsTest, InstalledDataFolderIsUnderTheUserDataFolder )
{
    const AbsolutePath binary = test::makeScratchPath( "install/Bin" );
    string             previous;
    const bool         bHadValue = Process::tryReadEnvironment( kUserDataRootVariable, previous );
    const AbsolutePath userRoot  = test::makeScratchPath( "userdata" );
    SW_REQUIRE_TRUE( Process::trySetEnvironment( kUserDataRootVariable, userRoot.str() ) );
#if defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX )
    SW_EXPECT_TRUE( ProcessRoots::findInstalledDataFolder( binary, "Hub" ) == userRoot.join( "hub" ) );
    SW_EXPECT_FALSE( ProcessRoots::findInstalledDataFolder( binary, "Hub" ) == ProcessRoots::findInstalledDataFolder( binary, "Other" ) );
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
    SW_EXPECT_TRUE( ProcessRoots::findInstalledDataFolder( binary, "Hub" ) == binary );
#else
    #error "Unsupported platform"
#endif
    if ( bHadValue )
        SW_EXPECT_TRUE( Process::trySetEnvironment( kUserDataRootVariable, previous ) );
    else
        SW_EXPECT_TRUE( Process::tryUnsetEnvironment( kUserDataRootVariable ) );
}

/**
 * @brief [ProcessRootsTest] 쓰는 뿌리 셋(`Saved` · `DerivedData` · `LocalState`)은 서로 다르고 어느 것도 다른 것을 품지 않는다
 * @details 변이: 파생물 뿌리를 `Saved` 아래에 두거나 이름이 같으면 `SavedCleanup` 의 `Saved` 정리가 파생물 · 상태에 닿는다.
 */
SW_TEST_CASE( ProcessRootsTest, WriteRootsAreSeparate )
{
    const ProcessRoots&  roots     = ProcessRoots::get();
    const AbsolutePath   arrRoot[] = { roots._saved, roots._derivedData, roots._localState };
    constexpr size_t     kRootCount = SW_COUNT_OF( arrRoot );
    for ( size_t outer = 0; outer < kRootCount; ++outer )
    {
        for ( size_t inner = 0; inner < kRootCount; ++inner )
        {
            if ( outer != inner )
                SW_EXPECT_FALSE( PathText::isPathUnderRoot( arrRoot[outer].str(), arrRoot[inner].str(), RootInclusion::IncludeRoot ) );
        }
    }
}

/**
 * @brief [ProcessRootsTest] 소스 트리의 `DerivedData` · `LocalState` 는 빌드 폴더(`<프로젝트>/build`) 아래이고 구성의 `Bin` 밖이며(구성이 함께 쓴다) 서로를 품지 않는다
 * @details 변이: 최상위에 두면 첫 단언, 구성별 `Bin` 아래에 두면 둘째, `LocalState` 를 `DerivedData` 아래에 두면(파생물 정리가 상태를 지운다) 셋째가 진다.
 */
SW_TEST_CASE( ProcessRootsTest, SourceTreeSharedRootsAreUnderTheBuildFolder )
{
    const ProcessRoots& roots = ProcessRoots::get();
    if ( roots._bSourceTree == SW_FALSE )
        return;
    const AbsolutePath build = roots._project.join( "build" );
    for ( const AbsolutePath* pRoot : { &roots._derivedData, &roots._localState } )
    {
        SW_EXPECT_TRUE( PathText::isPathUnderRoot( build.str(), pRoot->str(), RootInclusion::ExcludeRoot ) );
        SW_EXPECT_FALSE( PathText::isPathUnderRoot( roots._binary.str(), pRoot->str(), RootInclusion::IncludeRoot ) );
    }
    SW_EXPECT_FALSE( PathText::isPathUnderRoot( roots._derivedData.str(), roots._localState.str(), RootInclusion::IncludeRoot ) );
    SW_EXPECT_FALSE( PathText::isPathUnderRoot( roots._localState.str(), roots._derivedData.str(), RootInclusion::IncludeRoot ) );
}

/**
 * @brief [ProcessRootsTest] 빌드의 게임 이름은 모듈 곁 활성 게임 파일의 공백을 뗀 글이고(동적 구성), 없으면 빈 글이다. 이름 꼴은 영문 · 숫자 · `_` · `-` 만이다
 * @details 배포본 `Saved` 자리와 기동의 게임 고르기(`GameSelection`)가 이 둘을 함께 쓴다. 변이: 경로 글자(`/` · `.`)를 받으면 이름 꼴 단언이 진다.
 */
SW_TEST_CASE( ProcessRootsTest, BuildGameNameComesFromTheActiveGameFile )
{
    SW_EXPECT_TRUE( ProcessRoots::isGameNameText( "Hub_2-a" ) );
    SW_EXPECT_FALSE( ProcessRoots::isGameNameText( "" ) );
    SW_EXPECT_FALSE( ProcessRoots::isGameNameText( "../hub" ) );
    SW_EXPECT_FALSE( ProcessRoots::isGameNameText( "a/b" ) );

    const AbsolutePath binary = test::makeScratchPath( "gamename/Bin" );
    if constexpr ( build::kStaticModules )
    {
        SW_EXPECT_TRUE( ProcessRoots::readBuildGameName( binary ) == config::kShippingGameName );
        return;
    }
    SW_EXPECT_TRUE( ProcessRoots::readBuildGameName( binary ).empty() );
    const AbsolutePath modules = binary.join( DynamicLibrary::kModuleFolder );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( modules ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( modules.join( config::kFileActiveGame ), string_view( "  Hub\n" ) ).has_value() );
    SW_EXPECT_TRUE( ProcessRoots::readBuildGameName( binary ) == "Hub" );
}

SW_TEST_FILE_END()

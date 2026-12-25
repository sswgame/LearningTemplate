#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/File/UserDataPath.h"
#include "Core/Process/Process.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestProcessRoots )

using namespace sw;

/**
 * @brief [ProcessRootsTest] 소스 트리는 빌드의 `Bin` 에서 뜬 실행만 읽는다. 다른 폴더(빌드 폴더 아래 스테이징한 패키지 포함)와 값이 빈 배포 빌드는 패키지다
 * @details 변이: 폴더를 접두로 비교하면 둘째 단언, 빈 값을 무시하지 않으면 셋째가 진다.
 */
SW_TEST_CASE( ProcessRootsTest, SourceTreeIsReadOnlyFromTheBuildBinaryFolder )
{
    const AbsolutePath source = test::makeScratchPath( "fakeRoot" );
    const AbsolutePath binary = source.join( "build/Ninja/Bin" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( source.join( constant::path::kContentFolder ) ).has_value() );

    SW_EXPECT_EQUAL( source.str(), ProcessRoots::findSourceTreeRoot( binary, binary.str(), source.str() ).str() );
    SW_EXPECT_TRUE( ProcessRoots::findSourceTreeRoot( binary.join( "Package" ), binary.str(), source.str() ).empty() );
    SW_EXPECT_TRUE( ProcessRoots::findSourceTreeRoot( binary, "", "" ).empty() );
}

/**
 * @brief [ProcessRootsTest] 데스크톱 배포본의 쓰기 폴더(실행 산출물 · `Cache` · `State` 의 부모)는 바이너리 옆이 아니라 그 게임의 사용자 데이터 폴더(`SW_USER_DATA_ROOT/<게임>`)다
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
 * @brief [ProcessRootsTest] 쓰는 뿌리 셋(실행 산출물 · `Cache` · `State`)은 소스 트리에서 서로 다르고 어느 것도 다른 것을 품지 않는다(배포본은 산출물 뿌리가 데이터 폴더라 `Cache` · `State` 를 품는다)
 * @details 변이: 파생물 뿌리를 산출물 폴더 아래에 두거나 이름이 같으면 `OutputCleanup` 의 정리가 파생물 · 상태에 닿는다.
 */
SW_TEST_CASE( ProcessRootsTest, WriteRootsAreSeparate )
{
    const ProcessRoots&  roots     = ProcessRoots::get();
    if ( roots._bSourceTree == SW_FALSE )
        return;
    const AbsolutePath   arrRoot[] = { roots._output, roots._cache, roots._state };
    constexpr size_t     kRootCount = SW_COUNT_OF( arrRoot );
    for ( size_t outer = 0; outer < kRootCount; ++outer )
    {
        for ( size_t inner = 0; inner < kRootCount; ++inner )
        {
            if ( outer != inner )
                SW_EXPECT_FALSE( PathUtil::isPathUnderRoot( arrRoot[outer].str(), arrRoot[inner].str(), RootInclusion::IncludeRoot ) );
        }
    }
}

/**
 * @brief [ProcessRootsTest] 소스 트리의 `Cache` · `State` 는 빌드 폴더(`<프로젝트>/build`) 아래이고 구성의 `Bin` 밖이며(구성이 함께 쓴다) 서로를 품지 않는다
 * @details 변이: 최상위에 두면 첫 단언, 구성별 `Bin` 아래에 두면 둘째, `State` 를 `Cache` 아래에 두면(파생물 정리가 상태를 지운다) 셋째가 진다.
 */
SW_TEST_CASE( ProcessRootsTest, SourceTreeSharedRootsAreUnderTheBuildFolder )
{
    const ProcessRoots& roots = ProcessRoots::get();
    if ( roots._bSourceTree == SW_FALSE )
        return;
    const AbsolutePath build = roots._project.join( "build" );
    for ( const AbsolutePath* pRoot : { &roots._cache, &roots._state } )
    {
        SW_EXPECT_TRUE( PathUtil::isPathUnderRoot( build.str(), pRoot->str(), RootInclusion::ExcludeRoot ) );
        SW_EXPECT_FALSE( PathUtil::isPathUnderRoot( roots._binary.str(), pRoot->str(), RootInclusion::IncludeRoot ) );
    }
    SW_EXPECT_FALSE( PathUtil::isPathUnderRoot( roots._cache.str(), roots._state.str(), RootInclusion::IncludeRoot ) );
    SW_EXPECT_FALSE( PathUtil::isPathUnderRoot( roots._state.str(), roots._cache.str(), RootInclusion::IncludeRoot ) );
}

SW_TEST_FILE_END()

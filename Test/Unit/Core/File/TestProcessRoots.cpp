#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/File/UserDataPath.h"
#include "Core/Process/Process.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

/**
 * @brief [ProcessRootsTest] 위쪽 폴더에 `Content` 만 우연히 있으면 소스 트리가 아니고, 빌드 파일(`CMakeLists.txt`)이 함께 있어야 소스 트리 루트다
 * @details 배포본을 `D:/Games/Content/…` 아래 두면 `Content` 하나로는 소스 트리로 읽어 개발 정책 파일을 읽었다.
 */
SW_TEST_CASE( ProcessRootsTest, ContentAloneIsNotASourceTree )
{
    const AbsolutePath outer  = test::makeScratchPath( "fakeRoot" );
    const AbsolutePath binary = outer.join( "Game/Bin" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( binary ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( outer.join( constant::path::kContentFolder ) ).has_value() );
    // 스크래치 폴더는 저장소 안이라 더 위에서 진짜 소스 트리를 찾을 수 있다. 가짜 루트에서 멈추지만 않으면 된다.
    SW_EXPECT_TRUE( ProcessRoots::findSourceTreeRoot( binary ).str() != outer.str() );

    SW_REQUIRE_TRUE( FileUtil::writeFile( outer.join( "CMakeLists.txt" ), string_view( "project(Fake)\n" ) ).has_value() );
    SW_EXPECT_EQUAL( outer.str(), ProcessRoots::findSourceTreeRoot( binary ).str() );
}

/**
 * @brief [ProcessRootsTest] 데스크톱 배포본의 쓰기 뿌리는 바이너리 옆이 아니라 사용자 데이터 폴더(`SW_USER_DATA_ROOT`)의 게임 폴더들 옆 `Saved` 다
 * @details 변이: 배포본도 `<바이너리>/Saved` 를 쓰면 읽기 전용 설치(Program Files)에서 로그 · 파이프라인 캐시 · 스크린샷 쓰기가 진다.
 */
SW_TEST_CASE( ProcessRootsTest, InstalledSavedFolderIsUnderTheUserDataFolder )
{
    const AbsolutePath binary = test::makeScratchPath( "install/Bin" );
    string             previous;
    const bool         bHadValue = Process::tryReadEnvironment( kUserDataRootVariable, previous );
    const AbsolutePath userRoot  = test::makeScratchPath( "userdata" );
    SW_REQUIRE_TRUE( Process::trySetEnvironment( kUserDataRootVariable, userRoot.str() ) );
#if defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX )
    SW_EXPECT_TRUE( ProcessRoots::findInstalledSavedFolder( binary ) == userRoot.join( constant::path::kSavedFolder ) );
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
    SW_EXPECT_TRUE( ProcessRoots::findInstalledSavedFolder( binary ) == binary.join( constant::path::kSavedFolder ) );
#else
    #error "Unsupported platform"
#endif
    if ( bHadValue )
        SW_EXPECT_TRUE( Process::trySetEnvironment( kUserDataRootVariable, previous ) );
    else
        SW_EXPECT_TRUE( Process::tryUnsetEnvironment( kUserDataRootVariable ) );
}

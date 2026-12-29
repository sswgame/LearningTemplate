// FileUtil 의 비밀 파일 쓰기 — 소유자 전용 파일은 만들 때부터 0600 이고, 넓은 권한으로 남은 임시 파일을 그대로 쓰지 않는다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Framework/TestCaseRegistration.h"

#if defined( SW_PLATFORM_POSIX )
    #include <sys/stat.h>
#endif

SW_TEST_FILE_BEGIN( TestFileUtilOwnerOnly )

using namespace sw;

/**
 * @brief [FileUtilOwnerOnlyTest] 소유자 전용 쓰기는 새 파일 · 덮어쓴 파일 모두 0600 이고 내용은 그대로다. 기존 0644 파일을 덮어써도 권한이 넓어지지 않는다
 * @details 변이: 장치 키를 `FileUtil::WriteParams::CreateAccess::Default`(0666 & ~umask)로 쓴 뒤 `chmod` 하던 모양이다. 그 사이 다른 사용자가 키 파일을 열어 둘 수 있었다.
 */
SW_TEST_CASE( FileUtilOwnerOnlyTest, OwnerOnlyFileIsCreatedPrivate )
{
    const AbsolutePath  path  = test::TestRunner::makeScratchPath( "owner_only.key" );
    const vector<uint8> bytes = { 1, 2, 3, 4 };
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, bytes ).has_value() ); // 넓은 권한의 옛 파일
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, bytes, FileUtil::WriteParams{ FileUtil::WriteParams::SyncMode::Durable, FileUtil::WriteParams::CreateAccess::OwnerOnly } ).has_value() );
    vector<uint8> readBack;
    SW_REQUIRE_TRUE( FileUtil::readFile( path, readBack ).has_value() );
    SW_EXPECT_TRUE( readBack == bytes );
#if defined( SW_PLATFORM_POSIX )
    struct stat status{};
    SW_REQUIRE_TRUE( ::stat( path.c_str(), &status ) == 0 );
    SW_EXPECT_EQUAL( 0600, static_cast<int32>( status.st_mode & 0777 ) );
#endif
    (void)FileUtil::removeFile( path );
}

SW_TEST_FILE_END()

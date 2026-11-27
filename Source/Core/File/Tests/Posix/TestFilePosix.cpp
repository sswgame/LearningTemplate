#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Foundation/PlatformOSHeaders.h"
#include "Core/TestFramework/TestCaseRegistration.h"

// POSIX 전용 파일 케이스 — 플랫폼 폴더(`Posix/`)라 Windows 가 아닌 곳에서만 짓는다. Windows 짝(정션 · 심볼릭 링크)은 `Windows/TestFileWindows.cpp` 다.

namespace
{
    struct TestFilePosixInternal
    {
        static bool makeSymlink( const sw::AbsolutePath& link, const sw::AbsolutePath& target ) { return ::symlink( target.c_str(), link.c_str() ) == 0; }

        /** @brief 링크 항목 자체가 남았는지입니다(끊어진 링크도 본다 — `FileUtil::exists` 는 끊어진 링크를 없는 것으로 답한다). */
        static bool hasEntry( const sw::AbsolutePath& path )
        {
            struct stat info;
            return ::lstat( path.c_str(), &info ) == 0;
        }
    };
} // namespace

/**
 * @brief [FileTest] 폴더 심볼릭 링크를 지우면 링크만 사라지고 대상 폴더 안은 남는다 — 링크를 바로 지울 때, 링크를 품은 폴더를 지울 때, 대상이 없어진 링크 모두.
 *        파일 심볼릭 링크의 이름 바꾸기는 링크 자체를 옮긴다.
 * @details 변이: 경로 질의의 링크 판정(`lstat`)을 `stat` 으로 바꾸면 링크가 폴더로 보여 `keep.txt` 가 지워져 진다.
 */
SW_TEST_CASE( FileTest, RemovingASymlinkKeepsTheTarget )
{
    const sw::AbsolutePath root   = sw::test::makeScratchPath( "symlink" );
    const sw::AbsolutePath target = root.join( "target" );
    const sw::AbsolutePath keep   = target.join( "keep.txt" );
    const sw::AbsolutePath link   = root.join( "link" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureDirectoryExists( target ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeTextFile( keep, "keep" ).has_value() );
    SW_REQUIRE_TRUE( TestFilePosixInternal::makeSymlink( link, target ) );

    SW_EXPECT_TRUE( sw::FileUtil::isDirectory( link ) ); // 종류는 따라간 쪽이다
    const sw::optional<sw::AbsolutePath> canonicalLink   = sw::FileUtil::makeCanonicalPath( link );
    const sw::optional<sw::AbsolutePath> canonicalTarget = sw::FileUtil::makeCanonicalPath( target );
    SW_REQUIRE_TRUE( canonicalLink.has_value() && canonicalTarget.has_value() );
    SW_EXPECT_EQUAL( canonicalTarget->str(), canonicalLink->str() );

    SW_EXPECT_TRUE( sw::FileUtil::removeDirectory( link ).has_value() );
    SW_EXPECT_FALSE( TestFilePosixInternal::hasEntry( link ) );
    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( keep ) );

    const sw::AbsolutePath holder = root.join( "holder" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureDirectoryExists( holder ).has_value() );
    SW_REQUIRE_TRUE( TestFilePosixInternal::makeSymlink( holder.join( "inner" ), target ) );
    SW_EXPECT_TRUE( sw::FileUtil::removeDirectory( holder ).has_value() );
    SW_EXPECT_FALSE( TestFilePosixInternal::hasEntry( holder ) );
    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( keep ) );

    const sw::AbsolutePath brokenLink = root.join( "brokenLink" );
    SW_REQUIRE_TRUE( TestFilePosixInternal::makeSymlink( brokenLink, root.join( "gone" ) ) );
    SW_EXPECT_TRUE( sw::FileUtil::removeDirectory( brokenLink ).has_value() );
    SW_EXPECT_FALSE( TestFilePosixInternal::hasEntry( brokenLink ) );

    const sw::AbsolutePath fileLink = root.join( "file-link.txt" );
    const sw::AbsolutePath moved    = root.join( "moved-link.txt" );
    SW_REQUIRE_TRUE( TestFilePosixInternal::makeSymlink( fileLink, keep ) );
    SW_REQUIRE_TRUE( sw::FileUtil::renamePath( fileLink, moved ).has_value() );
    SW_EXPECT_FALSE( TestFilePosixInternal::hasEntry( fileLink ) );
    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( keep ) );
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( moved, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "keep" ), text );
}

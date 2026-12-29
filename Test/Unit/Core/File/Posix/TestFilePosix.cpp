#include "pch.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWriteTarget.h"
#include "Core/File/PlatformFileSystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFilePosix )

// POSIX 전용 파일 케이스 — 플랫폼 폴더(`Posix/`)라 Windows 가 아닌 곳에서만 짓는다. Windows 짝(정션 · 심볼릭 링크)은 `Windows/TestFileWindows.cpp` 다.

namespace
{
    struct FilePosixTestInternal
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
 * @brief [FilePosixTest] 폴더 심볼릭 링크를 지우면 링크만 사라지고 대상 폴더 안은 남는다 — 링크를 바로 지울 때, 링크를 품은 폴더를 지울 때, 대상이 없어진 링크 모두.
 *        파일 심볼릭 링크의 이름 바꾸기는 링크 자체를 옮긴다.
 * @details 변이: 경로 질의의 링크 판정(`lstat`)을 `stat` 으로 바꾸면 링크가 폴더로 보여 `keep.txt` 가 지워져 진다.
 */
SW_TEST_CASE( FilePosixTest, RemovingASymlinkKeepsTheTarget )
{
    const sw::AbsolutePath root   = sw::test::TestRunner::makeScratchPath( "symlink" );
    const sw::AbsolutePath target = root.join( "target" );
    const sw::AbsolutePath keep   = target.join( "keep.txt" );
    const sw::AbsolutePath link   = root.join( "link" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( target ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( keep, "keep" ).has_value() );
    SW_REQUIRE_TRUE( FilePosixTestInternal::makeSymlink( link, target ) );

    SW_EXPECT_TRUE( sw::FileUtil::isFolder( link ) ); // 종류는 따라간 쪽이다
    const sw::optional<sw::AbsolutePath> canonicalLink   = sw::FileUtil::makeCanonicalPath( link );
    const sw::optional<sw::AbsolutePath> canonicalTarget = sw::FileUtil::makeCanonicalPath( target );
    SW_REQUIRE_TRUE( canonicalLink.has_value() && canonicalTarget.has_value() );
    SW_EXPECT_EQUAL( canonicalTarget->str(), canonicalLink->str() );

    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( link ).has_value() );
    SW_EXPECT_FALSE( FilePosixTestInternal::hasEntry( link ) );
    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( keep ) );

    const sw::AbsolutePath holder = root.join( "holder" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( holder ).has_value() );
    SW_REQUIRE_TRUE( FilePosixTestInternal::makeSymlink( holder.join( "inner" ), target ) );
    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( holder ).has_value() );
    SW_EXPECT_FALSE( FilePosixTestInternal::hasEntry( holder ) );
    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( keep ) );

    const sw::AbsolutePath brokenLink = root.join( "brokenLink" );
    SW_REQUIRE_TRUE( FilePosixTestInternal::makeSymlink( brokenLink, root.join( "gone" ) ) );
    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( brokenLink ).has_value() );
    SW_EXPECT_FALSE( FilePosixTestInternal::hasEntry( brokenLink ) );

    const sw::AbsolutePath fileLink = root.join( "file-link.txt" );
    const sw::AbsolutePath moved    = root.join( "moved-link.txt" );
    SW_REQUIRE_TRUE( FilePosixTestInternal::makeSymlink( fileLink, keep ) );
    SW_REQUIRE_TRUE( sw::FileUtil::renamePath( fileLink, moved ).has_value() );
    SW_EXPECT_FALSE( FilePosixTestInternal::hasEntry( fileLink ) );
    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( keep ) );
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( moved, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "keep" ), text );
}

/**
 * @brief [FilePosixTest] 폴더 안 심볼릭 링크가 밖을 가리키면 그 아래 아직 없는 경로도 폴더 밖이다. 끊어진 링크 아래 경로는 풀 수 없어 어느 폴더 안으로도 보지 않는다.
 * @details 변이: `resolveRealPath` 가 있는 조상을 풀지 않고 없는 꼬리를 글로만 판정하면 링크 아래 새 파일이 폴더 안으로 판정돼 진다.
 *          `FileWriteTarget` 이 실제 자리를 연 폴더 핸들에서 읽지 않고 글로 이으면 `canReach( outside )` 가 거짓이 돼 진다.
 */
SW_TEST_CASE( FilePosixTest, MissingPathUnderASymlinkToOutsideIsNotInside )
{
    const sw::AbsolutePath root    = sw::test::TestRunner::makeScratchPath( "symlinkoutside" );
    const sw::AbsolutePath folder  = root.join( "allowed" );
    const sw::AbsolutePath outside = root.join( "outside" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( outside ).has_value() );
    SW_REQUIRE_TRUE( FilePosixTestInternal::makeSymlink( folder.join( "link" ), outside ) );

    const sw::AbsolutePath throughLink = folder.join( "link/new/file.txt" );
    SW_EXPECT_FALSE( sw::FileUtil::isPathUnderFolder( folder, throughLink ) );
    const sw::expected<sw::FileWriteTarget> linked = sw::FileWriteTarget::open( throughLink );
    SW_REQUIRE_TRUE( linked.has_value() );
    SW_EXPECT_TRUE( linked->canReach( outside, sw::RootInclusion::IncludeRoot ) );
    SW_EXPECT_FALSE( linked->isUnder( folder, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_TRUE( sw::FileUtil::isPathUnderFolder( folder, folder.join( "new/file.txt" ) ) );

    SW_REQUIRE_TRUE( FilePosixTestInternal::makeSymlink( folder.join( "broken" ), root.join( "gone" ) ) );
    SW_EXPECT_FALSE( sw::FileUtil::resolveRealPath( folder.join( "broken/file.txt" ) ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::isPathUnderFolder( folder, folder.join( "broken/file.txt" ) ) );
    SW_EXPECT_FALSE( sw::FileWriteTarget::open( folder.join( "broken/file.txt" ) ).has_value() );
}

/**
 * @brief [FilePosixTest] 판정 뒤 링크를 밖으로 바꿔도 지우기 · 만들기는 판정 때 연 폴더에서 일어난다. 쓰기 입구가 경로 글을 다시 열지 않고 쥔 폴더 핸들을 기준으로 한다.
 * @details 변이: `FileUtil::removeFile( target )` 이나 자식 만들기가 `target.getPath()` 를 다시 열면 바뀐 링크를 따라가 `outside/victim.txt` 가 지워지고
 *          `outside/new.txt` 가 생겨 진다.
 */
SW_TEST_CASE( FilePosixTest, SwappingASymlinkAfterTheCheckKeepsChangesInside )
{
    const sw::AbsolutePath root    = sw::test::TestRunner::makeScratchPath( "symlinkswap" );
    const sw::AbsolutePath inside  = root.join( "inside" );
    const sw::AbsolutePath outside = root.join( "outside" );
    const sw::AbsolutePath link    = root.join( "link" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( inside ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( outside ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( inside.join( "victim.txt" ), "inside" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( outside.join( "victim.txt" ), "outside" ).has_value() );
    SW_REQUIRE_TRUE( FilePosixTestInternal::makeSymlink( link, inside ) );

    const sw::expected<sw::FileWriteTarget> removal  = sw::FileWriteTarget::open( link.join( "victim.txt" ) );
    const sw::expected<sw::FileWriteTarget> creation = sw::FileWriteTarget::open( link.join( "new.txt" ) );
    SW_REQUIRE_TRUE( removal.has_value() && creation.has_value() );
    // 글은 링크 아래이고 실제 자리는 `inside` 아래다(`isUnder` 는 글과 실제 자리가 모두 그 폴더 아래여야 참이라 `inside` 로는 묻지 않는다)
    SW_EXPECT_TRUE( removal->isUnder( link, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_TRUE( removal->canReach( inside, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_FALSE( removal->canReach( outside, sw::RootInclusion::IncludeRoot ) );

    // 판정이 끝난 뒤 링크를 밖으로 바꾼다
    SW_REQUIRE_TRUE( sw::FileUtil::removeFolder( link ).has_value() );
    SW_REQUIRE_TRUE( FilePosixTestInternal::makeSymlink( link, outside ) );

    SW_EXPECT_TRUE( sw::FileUtil::removeFile( *removal ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::exists( inside.join( "victim.txt" ) ) );
    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( outside.join( "victim.txt" ) ) );

    FILE* const pFile = sw::PlatformFileSystem::createChildFile( creation->getFolder(), creation->getName(), sw::PlatformFileSystem::kDefaultFileMode );
    SW_REQUIRE_TRUE( pFile != nullptr );
    (void)std::fclose( pFile );
    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( inside.join( "new.txt" ) ) );
    SW_EXPECT_FALSE( sw::FileUtil::exists( outside.join( "new.txt" ) ) );
}

/**
 * @brief [FilePosixTest] 판정 뒤 쥔 폴더를 옮기고 그 이름에 밖을 가리키는 링크를 놓아도 자식 만들기 · 복사 · 폴더 만들기는 옮겨 간 쥔 폴더 안에서 일어난다.
 * @details 쥔 폴더 핸들은 지우기 공유를 열어 두어 이름 바꾸기를 막지 않는다. 자식 연산이 쥔 폴더 핸들 기준으로 열어야 막힌다.
 *          변이: 자식 연산이 `parent._realPath` 에 이름을 붙인 경로로 다시 열면 바꿔 놓은 링크를 따라 `outside` 아래에 만들어(또는 만든 뒤 자리 검사로 실패해) 진다.
 */
SW_TEST_CASE( FilePosixTest, MovingTheHeldFolderAfterTheCheckKeepsChildOpsInside )
{
    const sw::AbsolutePath root    = sw::test::TestRunner::makeScratchPath( "heldmove" );
    const sw::AbsolutePath inside  = root.join( "inside" );
    const sw::AbsolutePath moved   = root.join( "moved" );
    const sw::AbsolutePath outside = root.join( "outside" );
    const sw::AbsolutePath source  = root.join( "source.txt" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( inside ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( outside ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( source, "copied" ).has_value() );

    const sw::expected<sw::FileWriteTarget> target = sw::FileWriteTarget::open( inside.join( "new.txt" ) );
    SW_REQUIRE_TRUE( target.has_value() );

    // 판정이 끝난 뒤 쥔 폴더를 옮기고 옛 이름이 밖을 가리키게 한다
    SW_REQUIRE_TRUE( sw::FileUtil::renamePath( inside, moved ).has_value() );
    SW_REQUIRE_TRUE( FilePosixTestInternal::makeSymlink( inside, outside ) );

    FILE* const pFile = sw::PlatformFileSystem::createChildFile( target->getFolder(), target->getName(), sw::PlatformFileSystem::kDefaultFileMode );
    SW_REQUIRE_TRUE( pFile != nullptr );
    (void)std::fclose( pFile );
    SW_EXPECT_TRUE( sw::PlatformFileSystem::copyFileToChild( source.str(), target->getFolder(), "copy.txt" ) );
    SW_EXPECT_TRUE( sw::PlatformFileSystem::createChildFolder( target->getFolder(), "sub" ) );

    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( moved.join( "new.txt" ) ) );
    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( moved.join( "copy.txt" ) ) );
    SW_EXPECT_TRUE( sw::FileUtil::isFolder( moved.join( "sub" ) ) );
    SW_EXPECT_FALSE( sw::FileUtil::exists( outside.join( "new.txt" ) ) );
    SW_EXPECT_FALSE( sw::FileUtil::exists( outside.join( "copy.txt" ) ) );
    SW_EXPECT_FALSE( sw::FileUtil::exists( outside.join( "sub" ) ) );
}

SW_TEST_FILE_END()

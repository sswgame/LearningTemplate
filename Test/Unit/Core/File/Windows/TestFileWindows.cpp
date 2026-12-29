#include "pch.h"

#include "Core/Base/PlatformOSHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWriteTarget.h"
#include "Core/File/PlatformFileSystem.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

#include <winioctl.h>

SW_TEST_FILE_BEGIN( TestFileWindows )

// Windows 전용 파일 케이스 — 플랫폼 폴더(`Windows/`)라 Windows 에서만 짓는다(파일 안 `#if` 를 두지 않는다).

namespace
{
    struct FileWindowsTestInternal
    {
        /** @brief 마운트 지점 재분석 버퍼의 머리입니다(`REPARSE_DATA_BUFFER` 의 `MountPointReparseBuffer` 갈래, ntifs.h 에만 있어 여기 적는다). */
        struct MountPointHeader
        {
            DWORD _reparseTag;
            WORD  _reparseDataLength;
            WORD  _reserved;
            WORD  _substituteNameOffset;
            WORD  _substituteNameLength;
            WORD  _printNameOffset;
            WORD  _printNameLength;
        };

        /** @brief @p link 에 @p target 을 가리키는 정션을 만듭니다(`mklink /J` 와 같은 `FSCTL_SET_REPARSE_POINT`, 관리자 권한이 필요 없다). */
        static bool makeMountPoint( const sw::AbsolutePath& link, const sw::AbsolutePath& target )
        {
            if ( sw::FileUtil::ensureFolderExists( link ).has_value() == false )
                return false;
            sw::string targetText = target.str();
            sw::StringUtil::replaceChar( targetText, '/', '\\' );
            sw::wstring substitute = L"\\??\\"; // NT 경로 접두
            substitute.append( sw::StringUtil::utf8ToUTF16( targetText.c_str() ) );
            const size_t substituteBytes = substitute.size() * sizeof( wchar_t );
            // 대체 이름 + 끝 0, 빈 표시 이름 + 끝 0
            sw::vector<uint8> buffer( sizeof( MountPointHeader ) + substituteBytes + 2 * sizeof( wchar_t ), 0 );
            MountPointHeader  header{};
            header._reparseTag           = IO_REPARSE_TAG_MOUNT_POINT;
            header._reparseDataLength    = static_cast<WORD>( buffer.size() - offsetof( MountPointHeader, _substituteNameOffset ) );
            header._substituteNameLength = static_cast<WORD>( substituteBytes );
            header._printNameOffset      = static_cast<WORD>( substituteBytes + sizeof( wchar_t ) );
            sw::Memory::copy( buffer.data(), &header, sizeof( header ) );
            sw::Memory::copy( buffer.data() + sizeof( header ), substitute.c_str(), substituteBytes );

            const HANDLE handle = CreateFileW( sw::PlatformFileUtil::toWindowsFilePath( link.str() ).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                               FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr );
            if ( handle == INVALID_HANDLE_VALUE )
                return false;
            DWORD      returned = 0;
            const BOOL bSet     = DeviceIoControl( handle, FSCTL_SET_REPARSE_POINT, buffer.data(), static_cast<DWORD>( buffer.size() ), nullptr, 0, &returned, nullptr );
            CloseHandle( handle );
            return bSet != FALSE;
        }

        /** @brief 개발자 모드가 아니면 권한이 없어 실패한다 — 부른 쪽이 건너뛴다. */
        static bool makeSymlink( const sw::AbsolutePath& link, const sw::AbsolutePath& target, const bool bFolder )
        {
            const DWORD flags = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE | ( bFolder ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0 );
            return CreateSymbolicLinkW( sw::PlatformFileUtil::toWindowsFilePath( link.str() ).c_str(), sw::PlatformFileUtil::toWindowsFilePath( target.str() ).c_str(), flags ) != FALSE;
        }

        /** @brief 링크 항목 자체가 남았는지입니다(끊어진 링크도 본다 — `FileUtil::exists` 는 끊어진 링크를 없는 것으로 답한다). */
        static bool hasEntry( const sw::AbsolutePath& path ) { return GetFileAttributesW( sw::PlatformFileUtil::toWindowsFilePath( path.str() ).c_str() ) != INVALID_FILE_ATTRIBUTES; }

        /**
         * @brief 폴더 링크 @p link(→ @p target) 를 지워도 대상 안은 남는다 — 링크를 바로 지울 때와 링크를 품은 폴더를 지울 때 모두. 정규 경로는 링크를 푼다.
         * @details 변이: 경로 질의의 링크 판정을 따라간 핸들의 태그로 되돌리면 정션 · 폴더 심볼릭 링크가 폴더로 보여 `keep.txt` 가 지워져 진다.
         */
        static void expectRemovingLinkKeepsTarget( const sw::AbsolutePath& root, const sw::AbsolutePath& link, const sw::AbsolutePath& target )
        {
            const sw::AbsolutePath keep = target.join( "keep.txt" );
            SW_EXPECT_TRUE( sw::FileUtil::isFolder( link ) ); // 종류는 따라간 쪽이다
            SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( link.join( "keep.txt" ) ) );
            const sw::optional<sw::AbsolutePath> canonicalLink   = sw::FileUtil::makeCanonicalPath( link );
            const sw::optional<sw::AbsolutePath> canonicalTarget = sw::FileUtil::makeCanonicalPath( target );
            SW_REQUIRE_TRUE( canonicalLink.has_value() && canonicalTarget.has_value() );
            SW_EXPECT_EQUAL( canonicalTarget->str(), canonicalLink->str() );

            SW_EXPECT_TRUE( sw::FileUtil::removeFolder( link ).has_value() );
            SW_EXPECT_FALSE( hasEntry( link ) );
            SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( keep ) );

            // 링크를 품은 폴더를 지울 때는 나열이 링크를 가린다
            const sw::AbsolutePath holder = root.join( "holder" );
            SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( holder ).has_value() );
            SW_REQUIRE_TRUE( makeMountPoint( holder.join( "inner" ), target ) );
            SW_EXPECT_TRUE( sw::FileUtil::removeFolder( holder ).has_value() );
            SW_EXPECT_FALSE( hasEntry( holder ) );
            SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( keep ) );
        }
    };
} // namespace

/** @brief [FileWindowsTest] 정션은 링크다 — 지우면 정션만 사라지고 대상 폴더 안은 남는다. 대상이 없어진 정션도 지워진다. */
SW_TEST_CASE( FileWindowsTest, RemovingAJunctionKeepsTheTarget )
{
    const sw::AbsolutePath root   = sw::test::TestRunner::makeScratchPath( "junction" );
    const sw::AbsolutePath target = root.join( "target" );
    const sw::AbsolutePath link   = root.join( "link" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( target ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( target.join( "keep.txt" ), "keep" ).has_value() );
    SW_REQUIRE_TRUE( FileWindowsTestInternal::makeMountPoint( link, target ) );
    FileWindowsTestInternal::expectRemovingLinkKeepsTarget( root, link, target );

    const sw::AbsolutePath goneTarget = root.join( "gone" );
    const sw::AbsolutePath brokenLink = root.join( "brokenLink" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( goneTarget ).has_value() );
    SW_REQUIRE_TRUE( FileWindowsTestInternal::makeMountPoint( brokenLink, goneTarget ) );
    SW_REQUIRE_TRUE( sw::FileUtil::removeFolder( goneTarget ).has_value() );
    SW_EXPECT_TRUE( sw::FileUtil::removeFolder( brokenLink ).has_value() );
    SW_EXPECT_FALSE( FileWindowsTestInternal::hasEntry( brokenLink ) );
}

/**
 * @brief [FileWindowsTest] 폴더 안 정션이 밖을 가리키면 그 아래 아직 없는 경로도 폴더 밖이다. 끊어진 정션 아래 경로는 풀 수 없어 어느 폴더 안으로도 보지 않는다.
 * @details 변이: `resolveRealPath` 가 있는 조상을 풀지 않고 없는 꼬리를 글로만 판정하면 정션 아래 새 파일이 폴더 안으로 판정돼 진다.
 *          `FileWriteTarget` 이 실제 자리를 연 폴더 핸들에서 읽지 않고 글로 이으면 `canReach( outside )` 가 거짓이 돼 진다.
 */
SW_TEST_CASE( FileWindowsTest, MissingPathUnderAJunctionToOutsideIsNotInside )
{
    const sw::AbsolutePath root    = sw::test::TestRunner::makeScratchPath( "junctionoutside" );
    const sw::AbsolutePath folder  = root.join( "allowed" );
    const sw::AbsolutePath outside = root.join( "outside" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( outside ).has_value() );
    SW_REQUIRE_TRUE( FileWindowsTestInternal::makeMountPoint( folder.join( "link" ), outside ) );

    const sw::AbsolutePath throughLink = folder.join( "link/new/file.txt" );
    SW_EXPECT_FALSE( sw::FileUtil::isPathUnderFolder( folder, throughLink ) );
    const sw::expected<sw::FileWriteTarget> linked = sw::FileWriteTarget::open( throughLink );
    SW_REQUIRE_TRUE( linked.has_value() );
    SW_EXPECT_TRUE( linked->canReach( outside, sw::RootInclusion::IncludeRoot ) );
    SW_EXPECT_FALSE( linked->isUnder( folder, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_TRUE( sw::FileUtil::isPathUnderFolder( folder, folder.join( "new/file.txt" ) ) );

    const sw::AbsolutePath goneTarget = root.join( "gone" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( goneTarget ).has_value() );
    SW_REQUIRE_TRUE( FileWindowsTestInternal::makeMountPoint( folder.join( "broken" ), goneTarget ) );
    SW_REQUIRE_TRUE( sw::FileUtil::removeFolder( goneTarget ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::resolveRealPath( folder.join( "broken/file.txt" ) ).has_value() );
    SW_EXPECT_FALSE( sw::FileUtil::isPathUnderFolder( folder, folder.join( "broken/file.txt" ) ) );
    SW_EXPECT_FALSE( sw::FileWriteTarget::open( folder.join( "broken/file.txt" ) ).has_value() );
}

/**
 * @brief [FileWindowsTest] 판정 뒤 정션을 밖으로 바꿔도 지우기 · 만들기는 판정 때 연 폴더에서 일어난다. 쓰기 입구가 경로 글을 다시 열지 않고 쥔 폴더의 실제 자리를 기준으로 한다.
 * @details 변이: `FileUtil::removeFile( target )` 이나 자식 만들기가 `target.getPath()` 를 다시 열면 바뀐 정션을 따라가 `outside/victim.txt` 가 지워지고
 *          `outside/new.txt` 가 생겨 진다.
 */
SW_TEST_CASE( FileWindowsTest, SwappingAJunctionAfterTheCheckKeepsChangesInside )
{
    const sw::AbsolutePath root    = sw::test::TestRunner::makeScratchPath( "junctionswap" );
    const sw::AbsolutePath inside  = root.join( "inside" );
    const sw::AbsolutePath outside = root.join( "outside" );
    const sw::AbsolutePath link    = root.join( "link" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( inside ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( outside ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( inside.join( "victim.txt" ), "inside" ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( outside.join( "victim.txt" ), "outside" ).has_value() );
    SW_REQUIRE_TRUE( FileWindowsTestInternal::makeMountPoint( link, inside ) );

    const sw::expected<sw::FileWriteTarget> removal  = sw::FileWriteTarget::open( link.join( "victim.txt" ) );
    const sw::expected<sw::FileWriteTarget> creation = sw::FileWriteTarget::open( link.join( "new.txt" ) );
    SW_REQUIRE_TRUE( removal.has_value() && creation.has_value() );
    // 글은 정션 아래이고 실제 자리는 `inside` 아래다(`isUnder` 는 글과 실제 자리가 모두 그 폴더 아래여야 참이라 `inside` 로는 묻지 않는다)
    SW_EXPECT_TRUE( removal->isUnder( link, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_TRUE( removal->canReach( inside, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_FALSE( removal->canReach( outside, sw::RootInclusion::IncludeRoot ) );

    // 판정이 끝난 뒤 정션을 밖으로 바꾼다
    SW_REQUIRE_TRUE( sw::FileUtil::removeFolder( link ).has_value() );
    SW_REQUIRE_TRUE( FileWindowsTestInternal::makeMountPoint( link, outside ) );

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
 * @brief [FileWindowsTest] 지킬 폴더 자체가 정션이어도 미리 푼 폴더(`ResolvedFolder`)가 그 대상 아래 쓰기를 잡는다. 푼 자리는 만든 때의 것이라 판정이 폴더를 다시 풀지 않는다.
 * @details 쓰기 게이트는 지킬 폴더를 세울 때 한 번 푼다. 변이: 미리 푼 판이 폴더를 다시 풀면 정션을 다른 곳으로 바꾼 뒤의 판정이 거짓이 돼 진다(쓰기마다 폴더를 열어 읽던 모양이다).
 */
SW_TEST_CASE( FileWindowsTest, ResolvedJunctionFolderKeepsItsRealPath )
{
    const sw::AbsolutePath root    = sw::test::TestRunner::makeScratchPath( "junctionguard" );
    const sw::AbsolutePath content = root.join( "content" );
    const sw::AbsolutePath other   = root.join( "other" );
    const sw::AbsolutePath guarded = root.join( "guarded" ); // 지킬 폴더 — `content` 를 가리키는 정션
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( content ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( other ).has_value() );
    SW_REQUIRE_TRUE( FileWindowsTestInternal::makeMountPoint( guarded, content ) );

    const sw::ResolvedFolder                resolved = sw::ResolvedFolder::resolve( guarded );
    const sw::expected<sw::FileWriteTarget> direct   = sw::FileWriteTarget::open( content.join( "asset.txt" ) ); // 글은 지킬 폴더 밖, 실제 자리는 그 대상 아래
    SW_REQUIRE_TRUE( direct.has_value() );
    SW_EXPECT_TRUE( direct->canReach( guarded, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_TRUE( direct->canReach( resolved, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_FALSE( direct->isUnder( resolved, sw::RootInclusion::ExcludeRoot ) ); // 가두기는 글도 그 폴더 아래여야 한다

    // 정션을 다른 곳으로 바꾼다 — 경로 판은 지금 자리로 다시 풀고, 미리 푼 판은 만든 때의 자리 그대로다
    SW_REQUIRE_TRUE( sw::FileUtil::removeFolder( guarded ).has_value() );
    SW_REQUIRE_TRUE( FileWindowsTestInternal::makeMountPoint( guarded, other ) );
    SW_EXPECT_FALSE( direct->canReach( guarded, sw::RootInclusion::ExcludeRoot ) );
    SW_EXPECT_TRUE( direct->canReach( resolved, sw::RootInclusion::ExcludeRoot ) );
}

/**
 * @brief [FileWindowsTest] 판정 뒤 쥔 폴더를 옮기고 그 이름에 밖을 가리키는 정션를 놓아도 자식 만들기 · 복사 · 폴더 만들기는 옮겨 간 쥔 폴더 안에서 일어난다.
 * @details 쥔 폴더 핸들은 지우기 공유를 열어 두어 이름 바꾸기를 막지 않는다. 자식 연산이 쥔 폴더 핸들 기준으로 열어야 막힌다.
 *          변이: 자식 연산이 `parent._realPath` 에 이름을 붙인 경로로 다시 열면 바꿔 놓은 정션를 따라 `outside` 아래에 만들어(또는 만든 뒤 자리 검사로 실패해) 진다.
 */
SW_TEST_CASE( FileWindowsTest, MovingTheHeldFolderAfterTheCheckKeepsChildOpsInside )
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
    SW_REQUIRE_TRUE( FileWindowsTestInternal::makeMountPoint( inside, outside ) );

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

/**
 * @brief [FileWindowsTest] 폴더 심볼릭 링크도 링크만 지운다. 파일 심볼릭 링크의 이름 바꾸기는 링크 자체를 옮기고 대상 파일은 제자리다.
 * @details 심볼릭 링크는 개발자 모드나 권한이 있어야 만들어진다 — 없으면 건너뛴다(정션 케이스는 권한 없이 돈다).
 */
SW_TEST_CASE( FileWindowsTest, RemovingADirectorySymlinkKeepsTheTarget )
{
    const sw::AbsolutePath root   = sw::test::TestRunner::makeScratchPath( "symlink" );
    const sw::AbsolutePath target = root.join( "target" );
    const sw::AbsolutePath link   = root.join( "link" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( target ).has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( target.join( "keep.txt" ), "keep" ).has_value() );
    if ( FileWindowsTestInternal::makeSymlink( link, target, true ) == false )
        SW_TEST_SKIP( "creating a symbolic link needs Developer Mode or SeCreateSymbolicLinkPrivilege" );
    FileWindowsTestInternal::expectRemovingLinkKeepsTarget( root, link, target );

    const sw::AbsolutePath fileLink = root.join( "file-link.txt" );
    const sw::AbsolutePath moved    = root.join( "moved-link.txt" );
    SW_REQUIRE_TRUE( FileWindowsTestInternal::makeSymlink( fileLink, target.join( "keep.txt" ), false ) );
    SW_REQUIRE_TRUE( sw::FileUtil::renamePath( fileLink, moved ).has_value() );
    SW_EXPECT_FALSE( FileWindowsTestInternal::hasEntry( fileLink ) );
    SW_EXPECT_TRUE( sw::FileUtil::isRegularFile( target.join( "keep.txt" ) ) );
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( moved, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "keep" ), text );
}

/**
 * @brief [FileWindowsTest] 이 프로세스의 ANSI 코드 페이지는 UTF-8 이다(실행 파일 매니페스트 activeCodePage).
 * @details 엔진의 좁은 문자 문자열은 UTF-8 이다. 매니페스트가 빠지면 fopen · std::filesystem · CreateFileA · argv 가 다시 CP949 로
 *          해석되고, 한글 경로가 조용히 깨진다. 매니페스트를 붙이는 CMake 함수(sw_add_executable)가 빠진 실행 파일을 여기서 잡는다.
 */
SW_TEST_CASE( FileWindowsTest, ProcessUsesUTF8AnsiCodePage )
{
    SW_EXPECT_EQUAL( static_cast<uint32>( CP_UTF8 ), static_cast<uint32>( GetACP() ) );
}

/**
 * @brief [FileWindowsTest] 260 자(MAX_PATH)를 넘는 경로도 폴더를 만들고 쓰고 읽는다 — 파일 API 길목(`PlatformFileUtil::toWindowsFilePath`)이 확장 경로 접두를 붙인다.
 * @details 접두가 없던 때는 깊은 작업 트리의 테스트 임시 경로(266 자)에서 열기가 실패했다. 짧은 경로는 접두 없이 그대로다(접두를 받지 않는 API 와 로그가 같은 글을 본다).
 */
SW_TEST_CASE( FileWindowsTest, LongPathBeyondMaxPathIsWrittenAndRead )
{
    sw::string dir = sw::test::TestRunner::makeScratchPath( "SwLongPathRoot" ).str();
    while ( dir.size() < 300 )
    {
        dir += "/segment_padding_for_long_path";
    }
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( sw::FileUtil::toDiskPath( dir ) ).has_value() );
    sw::StringBuilder<sw::constant::buffer::kMax1024> filePathBuilder;
    filePathBuilder.appendFormat( "%#/long.txt", dir );
    const sw::AbsolutePath filePath( sw::FileUtil::toDiskPath( filePathBuilder.view() ) );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( filePath, "long path" ).has_value() );
    sw::string text;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( filePath, text ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "long path" ), text );

    SW_EXPECT_TRUE( sw::PlatformFileUtil::toWindowsFilePath( filePath.str() ).compare( 0, 4, L"\\\\?\\" ) == 0 );
    SW_EXPECT_TRUE( sw::PlatformFileUtil::toWindowsFilePath( "C:/short/x.txt" ) == sw::wstring( L"C:\\short\\x.txt" ) );

    // 접두는 들어가는 쪽 표기다 — 나오는 경로에는 없어 짧은 폴더 아래의 긴 파일도 그 폴더 안으로 판정된다.
    const sw::AbsolutePath shortRoot = sw::test::TestRunner::makeScratchPath( "SwLongPathRoot" );
    sw::string             relativePath;
    SW_REQUIRE_TRUE( sw::FileUtil::tryMakeRelativePath( shortRoot, filePath, relativePath ) );
    SW_EXPECT_EQUAL( filePath.str().substr( shortRoot.str().size() + 1 ), sw::PathUtil::normalizeSeparators( relativePath ) );
}

/**
 * @brief [FileWindowsTest] 4096 자를 넘는 경로도 절대 · 정규 경로로 풀린다 — 경로를 돌려주는 Win32 호출은 OS 가 알린 크기만큼 버퍼를 키워 받는다.
 * @details 고정 4096 자 버퍼일 때는 긴 경로 접두로 만들고 쓴 폴더를 `makeAbsolute` · `tryMakeCanonical` 이 실패로 돌렸다.
 */
SW_TEST_CASE( FileWindowsTest, PathQueriesBeyond4096CharactersSucceed )
{
    sw::string dir = sw::test::TestRunner::makeScratchPath( "SwVeryLongPathRoot" ).str();
    while ( dir.size() < 4300 )
    {
        dir += "/segment_padding_for_a_path_longer_than_the_old_fixed_buffer";
    }
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( sw::FileUtil::toDiskPath( dir ) ).has_value() );

    sw::string absolutePath;
    SW_REQUIRE_TRUE( sw::PlatformFileSystem::tryMakeAbsolute( dir, absolutePath ) );
    SW_EXPECT_EQUAL( dir.size(), absolutePath.size() );

    const sw::optional<sw::AbsolutePath> canonicalPath = sw::FileUtil::makeCanonicalPath( sw::FileUtil::toDiskPath( dir ) );
    SW_REQUIRE_TRUE( canonicalPath.has_value() );
    SW_EXPECT_TRUE( canonicalPath->str().size() >= 4300 );
}

SW_TEST_FILE_END()

// engine::removePaths — 여러 파일 · 폴더 · 없는 경로 · 읽기 전용 파일을 한 번에 지운 결과가 `FileUtil` 로 하나씩 지운 것과 같다.
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"

#include "Engine/Base/PathRemovalType.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPathRemovalType )

using namespace sw;

struct PathRemovalTypeTestInternal
{
    /** @brief 한 칸을 `FileUtil` 로 하나씩 지우는 기준입니다(`PathRemovalUtil::removePaths` 가 같아야 하는 답). */
    static bool removeSerial( const AbsolutePath& path, engine::PathRemovalType type )
    {
        switch ( type )
        {
            case engine::PathRemovalType::File:
            {
                return FileUtil::removeFile( path ).has_value();
            }
            case engine::PathRemovalType::QuietFile:
            {
                return FileUtil::tryRemoveFile( path );
            }
            case engine::PathRemovalType::Folder:
            {
                return FileUtil::removeFolder( path ).has_value();
            }
        }
        return false;
    }

    /** @brief @p root 아래 @p count 개의 경로를 담습니다. 네 번째마다 없는 경로로 둔다(@p bFolder 면 나머지는 파일이 든 폴더). */
    static void makeSet( const AbsolutePath& root, uint32 count, bool bFolder, vector<AbsolutePath>& outListPath )
    {
        SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
        const uint8 byte = 7;
        for ( uint32 index = 0; index < count; ++index )
        {
            const utf8   name[] = { 'p', '_', static_cast<utf8>( 'a' + index / 26 ), static_cast<utf8>( 'a' + index % 26 ), 0 };
            AbsolutePath path   = root.join( name );
            outListPath.push_back( path );
            if ( index % 4 == 3 )
                continue;
            const AbsolutePath file = bFolder ? path.join( "inner.bin" ) : path;
            SW_REQUIRE_TRUE( FileUtil::writeFile( file, { &byte, 1 } ).has_value() );
        }
    }

    /** @brief 같은 꼴의 두 묶음을 하나는 `PathRemovalUtil::removePaths` 로, 하나는 하나씩 지워 칸마다 · 개수 · 남은 것이 같은지 봅니다. */
    static void expectSameAsSerial( const utf8* pBulkName, const utf8* pOneName, engine::PathRemovalType type, uint32 count, bool bReadOnlyFirst )
    {
        const bool           bFolder = type == engine::PathRemovalType::Folder;
        vector<AbsolutePath> listBulk;
        vector<AbsolutePath> listOne;
        makeSet( test::TestRunner::makeScratchPath( pBulkName ), count, bFolder, listBulk );
        makeSet( test::TestRunner::makeScratchPath( pOneName ), count, bFolder, listOne );
        SW_REQUIRE_EQUAL( size_t( count ), listBulk.size() );
        SW_REQUIRE_EQUAL( size_t( count ), listOne.size() );
        if ( bReadOnlyFirst )
        {
            SW_REQUIRE_TRUE( FileUtil::setWritable( listBulk[0], false ).has_value() );
            SW_REQUIRE_TRUE( FileUtil::setWritable( listOne[0], false ).has_value() );
        }

        vector<uint8> listRemoved;
        const uint32  removedCount = engine::PathRemovalUtil::removePaths( span<const AbsolutePath>( listBulk ), type, listRemoved );
        SW_REQUIRE_EQUAL( listBulk.size(), listRemoved.size() );

        uint32 expectedCount = 0;
        for ( size_t index = 0; index < listOne.size(); ++index )
        {
            const bool bOne = removeSerial( listOne[index], type );
            expectedCount += bOne ? 1u : 0u;
            SW_EXPECT_EQUAL( bOne, listRemoved[index] == SW_TRUE );
            SW_EXPECT_EQUAL( FileUtil::exists( listOne[index] ), FileUtil::exists( listBulk[index] ) );
        }
        SW_EXPECT_EQUAL( expectedCount, removedCount );
        if ( bReadOnlyFirst ) // 남은 읽기 전용 파일이 뒷정리를 막지 않게 한다(지워진 파일에 속성을 쓰면 경고가 남는다)
        {
            for ( const AbsolutePath* pPath : { &listBulk[0], &listOne[0] } )
            {
                if ( FileUtil::exists( *pPath ) )
                    (void)FileUtil::setWritable( *pPath, true );
            }
        }
    }
};

/** @brief [PathRemovalTest] 파일 · 조용한 파일 · 폴더 지우기가 하나씩 지운 것과 같다(없는 경로는 지운 것으로 친다, 나누는 문턱 4 를 넘는 수) */
SW_TEST_CASE( PathRemovalTest, EveryTypeMatchesRemovingOneByOne )
{
    PathRemovalTypeTestInternal::expectSameAsSerial( "SwPathRemovalFileBulk", "SwPathRemovalFileOne", engine::PathRemovalType::File, 24, false );
    PathRemovalTypeTestInternal::expectSameAsSerial( "SwPathRemovalQuietBulk", "SwPathRemovalQuietOne", engine::PathRemovalType::QuietFile, 24, false );
    PathRemovalTypeTestInternal::expectSameAsSerial( "SwPathRemovalFolderBulk", "SwPathRemovalFolderOne", engine::PathRemovalType::Folder, 24, false );
}

/** @brief [PathRemovalTest] 읽기 전용 파일이 섞여도 칸마다 하나씩 지운 결과와 같다(플랫폼이 거절하면 그 칸만 SW_FALSE) */
SW_TEST_CASE( PathRemovalTest, ReadOnlyFileMatchesRemovingOneByOne )
{
    PathRemovalTypeTestInternal::expectSameAsSerial( "SwPathRemovalRoFileBulk", "SwPathRemovalRoFileOne", engine::PathRemovalType::File, 12, true );
    PathRemovalTypeTestInternal::expectSameAsSerial( "SwPathRemovalRoQuietBulk", "SwPathRemovalRoQuietOne", engine::PathRemovalType::QuietFile, 12, true );
}

/** @brief [PathRemovalTest] 많이 지워도 개수가 맞고, 없는 경로도 지운 칸이며, 앞서 채워 둔 출력은 목록 길이로 다시 채운다 */
SW_TEST_CASE( PathRemovalTest, CountsEveryRemovedPathAndResizesTheOutput )
{
    const uint32         count = 64;
    vector<AbsolutePath> listPath;
    PathRemovalTypeTestInternal::makeSet( test::TestRunner::makeScratchPath( "SwPathRemovalCount" ), count, false, listPath );
    vector<uint8> listRemoved( 5, SW_FALSE ); // 길이가 다른 앞선 값
    SW_EXPECT_EQUAL( count, engine::PathRemovalUtil::removePaths( span<const AbsolutePath>( listPath ), engine::PathRemovalType::File, listRemoved ) );
    SW_REQUIRE_EQUAL( size_t( count ), listRemoved.size() );
    for ( size_t index = 0; index < listPath.size(); ++index )
    {
        SW_EXPECT_EQUAL( SW_TRUE, listRemoved[index] );
        SW_EXPECT_FALSE( FileUtil::exists( listPath[index] ) );
    }
    // 이미 없는 것을 다시 지워도 모두 지운 칸이다
    SW_EXPECT_EQUAL( count, engine::PathRemovalUtil::removePaths( span<const AbsolutePath>( listPath ), engine::PathRemovalType::File, listRemoved ) );
    // 빈 목록은 0 이고 출력도 빈다
    vector<AbsolutePath> listEmpty;
    SW_EXPECT_EQUAL( 0u, engine::PathRemovalUtil::removePaths( span<const AbsolutePath>( listEmpty ), engine::PathRemovalType::Folder, listRemoved ) );
    SW_EXPECT_TRUE( listRemoved.empty() );
}

SW_TEST_FILE_END()

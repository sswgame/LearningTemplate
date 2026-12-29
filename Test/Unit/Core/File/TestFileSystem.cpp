#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestFileSystem )

// 파일 시스템 함수(네이티브 원시 연산 위의 재귀 만들기 · 지우기 · 순회 · 시각 · 읽기 전용 · 상대 경로).

using namespace sw;

// 상대 경로 글은 디스크 입구에 들어가지 않는다 — 형식(DiskPath)이 컴파일에서 막는다.
static_assert( std::is_invocable_v<decltype( &FileUtil::tryMakeRelativePath ), string_view, string_view, string&> == false, "tryMakeRelativePath takes disk paths, not text" );
static_assert( std::is_invocable_v<decltype( &FileUtil::setCurrentPath ), string_view> == false, "setCurrentPath takes a disk path, not text" );

namespace
{
    struct FileSystemTestInternal
    {
        static bool countEntry( void* pContext, const FileUtil::FolderEntry& entry )
        {
            uint32& count = *static_cast<uint32*>( pContext );
            if ( entry._bFolder == false )
                ++count;
            return true;
        }

        static bool stopAtFirst( void* pContext, const FileUtil::FolderEntry& )
        {
            ++*static_cast<uint32*>( pContext );
            return false;
        }
    };

    /** @brief `FileUtil::exists` 를 @p T 로 부를 수 있으면 true — 문자열 판은 private 이라 바깥에서는 부를 수 없다(접근 검사도 치환 실패다). */
    template <typename T, typename = void>
    struct CanCallExists : std::false_type
    {
    };
    template <typename T>
    struct CanCallExists<T, std::void_t<decltype( FileUtil::exists( std::declval<T>() ) )>> : std::true_type
    {
    };
    static_assert( CanCallExists<const AbsolutePath&>::value, "disk I/O takes AbsolutePath" );
    static_assert( CanCallExists<string>::value == false && CanCallExists<string_view>::value == false && CanCallExists<const utf8*>::value == false,
                   "disk I/O does not take strings - lift them with FileUtil::toDiskPath" );
    static_assert( std::is_convertible_v<string, AbsolutePath> == false && std::is_convertible_v<string_view, AbsolutePath> == false,
                   "a string never becomes a disk path implicitly" );
} // namespace

SW_TEST_CASE( FileSystemTest, CreatesWalksAndRemovesATree )
{
    const AbsolutePath root = test::TestRunner::makeScratchPath( "tree" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "a/b/c" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "a/one.txt" ), "1" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "a/b/c/two.txt" ), "22" ).has_value() );
    SW_EXPECT_TRUE( FileUtil::ensureFolderExists( root.join( "a/b/c" ) ).has_value() ); // 이미 있으면 성공

    uint32 fileCount = 0;
    SW_EXPECT_TRUE( FileUtil::forEachFolderEntry( root, ScanDepth::Recursive, FileSystemTestInternal::countEntry, &fileCount ) );
    SW_EXPECT_EQUAL( 2u, fileCount );

    uint32 visitCount = 0;
    SW_EXPECT_TRUE( FileUtil::forEachFolderEntry( root, ScanDepth::Recursive, FileSystemTestInternal::stopAtFirst, &visitCount ) ); // 콜백이 멈춘 것은 실패가 아니다
    SW_EXPECT_EQUAL( 1u, visitCount );

    FileStat stat{};
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( root.join( "a/b/c/two.txt" ), stat ) );
    SW_EXPECT_EQUAL( uint64{ 2 }, stat._sizeBytes );
    SW_EXPECT_FALSE( FileUtil::tryGetFileStat( root.join( "a" ), stat ) );                              // 폴더는 크기가 없다
    SW_EXPECT_FALSE( FileUtil::tryGetFileStat( root.join( "missing" ), stat ) );                        // 없는 파일은 0 이 아니라 실패다
    SW_EXPECT_TRUE( FileUtil::tryGetFileStat( root.join( "a" ), stat, FileUtil::StatTarget::FileOrFolder ) ); // 폴더의 쓰기 시각을 묻는 쪽은 폴더도 받는다
    SW_EXPECT_FALSE( FileUtil::tryGetFileStat( root.join( "missing" ), stat, FileUtil::StatTarget::FileOrFolder ) );

    // 읽기 전용 파일이 있어도 폴더째 지운다.
    SW_REQUIRE_TRUE( FileUtil::setWritable( root.join( "a/one.txt" ), false ).has_value() );
    SW_EXPECT_TRUE( FileUtil::isReadOnlyFile( root.join( "a/one.txt" ) ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root.join( "a" ) ).has_value() );
    SW_EXPECT_FALSE( FileUtil::exists( root.join( "a" ) ) );
}

SW_TEST_CASE( FileSystemTest, WriteTimeRoundTrips )
{
    const AbsolutePath file = test::TestRunner::makeScratchPath( "stamp.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "x" ).has_value() );
    const int64 ticks = FileUtil::getCurrentFileWriteTime() - 3600 * FileUtil::kFileTimeTicksPerSecond;
    SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( file, ticks ).has_value() );
    FileStat readStat{};
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( file, readStat ) );
    SW_EXPECT_EQUAL( ticks / FileUtil::kFileTimeTicksPerSecond, static_cast<int64>( readStat._writeTime ) / FileUtil::kFileTimeTicksPerSecond );
}

// 순회가 준 도장은 파일에 물은 도장과 같다 — 트리 훑기의 캐시(`AssetScanCache`)가 파일마다 다시 묻지 않고 이 값으로 바뀐 파일을 가린다.
SW_TEST_CASE( FileSystemTest, DirectoryEntryCarriesTheFileStat )
{
    const AbsolutePath root = test::TestRunner::makeScratchPath( "walkstamp" );
    const AbsolutePath file = root.join( "sub/stamp.txt" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "sub" ) ).has_value() && FileUtil::writeFile( file, "stamp" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( file, FileUtil::getCurrentFileWriteTime() - 3600 * FileUtil::kFileTimeTicksPerSecond ).has_value() );
    FileStat expected{};
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( file, expected ) );

    uint32     fileCount = 0;
    const bool bWalked   = FileUtil::forEachFolderEntry( root, ScanDepth::Recursive, [&fileCount, &expected]( const FileUtil::FolderEntry& entry )
    {
        if ( entry._bFolder )
        {
            SW_EXPECT_TRUE( entry._fileStat == FileStat{} );
            return true;
        }
        ++fileCount;
        SW_EXPECT_TRUE( entry._fileStat == expected );
        return true;
    } );
    SW_EXPECT_TRUE( bWalked );
    SW_EXPECT_EQUAL( 1u, fileCount );
}

SW_TEST_CASE( FileSystemTest, RelativePathIsTextual )
{
    const AbsolutePath root = test::TestRunner::makeScratchPath( "rel" );
    string             relative;
    SW_REQUIRE_TRUE( FileUtil::tryMakeRelativePath( root, root.join( "x/y.txt" ), relative ) );
    SW_EXPECT_EQUAL( string( "x/y.txt" ), relative );
    SW_REQUIRE_TRUE( FileUtil::tryMakeRelativePath( root.join( "x/z" ), root.join( "w" ), relative ) );
    SW_EXPECT_EQUAL( string( "../../w" ), relative );
    SW_REQUIRE_TRUE( FileUtil::tryMakeRelativePath( root, root, relative ) );
    SW_EXPECT_EQUAL( string( "." ), relative );
}

SW_TEST_CASE( FileSystemTest, OptionalReadTellsMissingFromFailed )
{
    const AbsolutePath file = test::TestRunner::makeScratchPath( "record.txt" );
    string             text;
    SW_EXPECT_TRUE( FileUtil::readOptionalTextFile( file, text ) == ReadResult::Missing ); // 로그 없음 - 오류 로그가 나면 케이스가 진다
    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "abc" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::readOptionalTextFile( file, text ) == ReadResult::Read );
    SW_EXPECT_EQUAL( string( "abc" ), text );
}

/** @brief [FileSystemTest] 여는 순간 없던 파일을 그 사이 다른 스레드가 만들어도 "없음" 이다 — 오류로 읽지 않는다(쿠킹 워커 둘이 같은 기록을 찾는 경우) */
SW_TEST_CASE( FileSystemTest, OptionalReadOfAFileAppearingMeanwhileIsNotAnError )
{
    constexpr uint32     kFileCount = 200;
    vector<AbsolutePath> listFile;
    for ( uint32 index = 0; index < kFileCount; ++index )
    {
        listFile.push_back( test::TestRunner::makeScratchPath( sw::to_string( index ) ) );
    }
    atomic<uint32> readingIndex{ 0 };
    atomic<bool>   bWriteFailed{ false };
    sw::thread     writer( ThreadTestAccess::getKey(), "TestWorker", [&listFile, &readingIndex, &bWriteFailed]()
        {
        for ( uint32 index = 0; index < kFileCount; ++index )
        {
            while ( readingIndex.load() < index )
            {
                ThreadUtil::yield();
            }
            if ( FileUtil::writeFile( listFile[index], "abc" ).has_value() == false )
                bWriteFailed.store( true ); // 아래 읽기가 오지 않을 파일을 기다리지 않는다
        }
    } );
    uint32 invalidCount = 0;
    for ( uint32 index = 0; index < kFileCount; ++index )
    {
        readingIndex.store( index );
        string     text;
        ReadResult result = ReadResult::Missing;
        while ( result == ReadResult::Missing && bWriteFailed.load() == false )
        {
            result = FileUtil::readOptionalTextFile( listFile[index], text );
        }
        if ( result == ReadResult::Invalid )
            ++invalidCount;
    }
    writer.join();
    SW_EXPECT_FALSE( bWriteFailed.load() );
    SW_EXPECT_EQUAL( 0u, invalidCount );
}

/** @brief [FileSystemTest] 상한을 준 읽기는 상한까지 읽고, 넘는 파일은 할당하지 않고 진다 */
SW_TEST_CASE( FileSystemTest, CappedReadRefusesLargerFiles )
{
    const AbsolutePath file = test::TestRunner::makeScratchPath( "capped.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "abcd" ).has_value() );
    string        text;
    vector<uint8> bytes;
    SW_EXPECT_TRUE( FileUtil::readOptionalTextFile( file, text, 4 ) == ReadResult::Read );
    SW_EXPECT_TRUE( FileUtil::readFile( file, bytes, ByteRange::whole(), 4 ).has_value() );
    SW_EXPECT_LOG( "File.ReadOverLimit" );
    SW_EXPECT_TRUE( FileUtil::readOptionalTextFile( file, text, 3 ) == ReadResult::Invalid );
    SW_EXPECT_FALSE( FileUtil::readFile( file, bytes, ByteRange::whole(), 3 ).has_value() );
}

SW_TEST_CASE( FileSystemTest, RelativePathsDoNotReachTheOS )
{
    // R2 - 디스크 I/O 는 절대 경로만 받는다. 작업 폴더로 풀지 않고 오류로 알린다(입구가 받을 때 절대화했어야 한다).
    SW_EXPECT_LOG( "File.RelativePath" );
    SW_EXPECT_FALSE( FileUtil::exists( FileUtil::toDiskPath( "Config/Engine/EngineConfig.json" ) ) ); // 작업 폴더가 저장소 루트여도 없다
}

/**
 * @brief 문자열 → 디스크 경로의 명시적 입구(`FileUtil::toDiskPath`): 엄격한 절대 경로는 구분자를 `/` 로 맞추고, 빈 글은 오류 없이 빈 경로이며 그 경로의 I/O 는 실패한다.
 * @details 변이: 구분자 정규화를 빼면 Windows 의 `\` 경로가 그대로 남아 진다. 빈 글에 오류를 남기면 이 케이스가 로그로 진다(빈 인자는 예전에도 조용한 실패였다).
 */
SW_TEST_CASE( FileSystemTest, ToDiskPathNormalizesAndEmptyFails )
{
    const AbsolutePath file     = test::TestRunner::makeScratchPath( "disk-path.txt" );
    string             text     = file.str(); // 글 입구를 본다
    const AbsolutePath diskPath = FileUtil::toDiskPath( text );
    SW_REQUIRE_FALSE( diskPath.empty() );
    SW_EXPECT_EQUAL( PathUtil::normalizeSeparators( file.str() ), diskPath.str() );
#if defined( SW_PLATFORM_WINDOWS )
    SW_EXPECT_EQUAL( string( "C:/a/b" ), FileUtil::toDiskPath( "C:\\a\\b" ).str() );
#endif
    SW_REQUIRE_TRUE( FileUtil::writeFile( diskPath, "abc" ).has_value() );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( diskPath ) );

    const AbsolutePath emptyPath = FileUtil::toDiskPath( "" ); // 로그 없음 - 오류 로그가 나면 케이스가 진다
    SW_EXPECT_TRUE( emptyPath.empty() );
    SW_EXPECT_FALSE( FileUtil::exists( emptyPath ) );
    string emptyText;
    SW_EXPECT_TRUE( FileUtil::readOptionalTextFile( emptyPath, emptyText ) != ReadResult::Read );
}

SW_TEST_FILE_END()

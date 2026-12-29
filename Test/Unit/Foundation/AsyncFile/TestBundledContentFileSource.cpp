/**
 * @file TestBundledContentFileSource.cpp
 * @brief 앱 묶음 소스(`BundledContentFileSource`) — 경로 ↔ 묶음 이름 옮기기, 나열, 묶음 파일 안 구간 읽기(`AsyncFileHandle::openNativeRange`).
 * @details 가짜 묶음 읽기가 APK 처럼 한 파일 안에 여러 파일을 압축 없이 이어 둔 묶음 파일을 만들고, 이름마다 (시작, 길이) 구간을 연다 — Android 의 `AAsset_openFileDescriptor64` 와 같은 모양이다.
 *          그래서 데스크톱에서 Android 의 팩 읽기 길(경로 옮기기 → 구간 핸들 → 위치 지정 · 비동기 읽기)을 그대로 지난다.
 */
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Concurrency/thread.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/AsyncFile/BundledContentFileSource.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/AsyncFile/AsyncFileIOSubsystemTestAccess.h"
#include "Unit/Foundation/AsyncFile/RootedTestPath.h"

SW_TEST_FILE_BEGIN( TestBundledContentFileSource )

using namespace sw;

namespace
{
    DiskPath makeRootedPath( string_view rest )
    { return test::RootedTestPath::make( rest ); }

    /** @brief 묶음 파일 하나에 파일들을 이어 둔 가짜 묶음 읽기입니다. 앞 · 사이에 다른 바이트를 끼워 구간 시작이 0 이 아니게 한다. */
    class FakeBundledReader final : public IBundledFileReader
    {
    public:
        struct Entry
        {
            string _name;
            uint64 _offset;
            uint64 _size;
        };

        thread::id           _callerThread{};       ///< 이 스레드에서 연 횟수를 센다(비동기 읽기가 부른 스레드를 막는지)
        mutable sw::atomic<int32> _callerOpenCount{ 0 }; ///< `_callerThread` 에서 부른 `open` 수

        explicit FakeBundledReader( const utf8* pScratchName )
            : _bundledPath{ test::TestRunner::makeScratchPath( pScratchName ).str() }
            , _listEntry{}
        {
        }

        /** @brief @p listFile 을 (이름, 내용) 순서로 이어 묶음 파일을 씁니다. */
        bool write( const vector<pair<string, string>>& listFile )
        {
            vector<uint8> bytes{ 'A', 'P', 'K', '!' }; // 묶음 머리 — 첫 파일도 0 에서 시작하지 않는다
            for ( const auto& [name, content] : listFile )
            {
                _listEntry.push_back( Entry{ name, bytes.size(), content.size() } );
                bytes.insert( bytes.end(), content.begin(), content.end() );
                bytes.push_back( '#' ); // 다음 파일 앞 구분 — 구간 끝을 넘어 읽으면 섞인다
            }
            return FileUtil::writeFile( FileUtil::toDiskPath( _bundledPath ), bytes.data(), bytes.size() ).has_value();
        }

        AsyncFileHandle open( string_view bundledName ) const override
        {
            if ( ThreadUtil::getCurrentThreadID() == _callerThread )
                _callerOpenCount.fetch_add( 1 );
            for ( const Entry& entry : _listEntry )
            {
                if ( entry._name == bundledName )
                    return AsyncFileHandle::openNativeRange( PlatformFileUtil::openNativeFileForRead( FileUtil::toDiskPath( _bundledPath ) ), entry._offset, entry._size, entry._name );
            }
            return AsyncFileHandle{};
        }

        bool collectFileNames( string_view bundledFolder, vector<string>& outListFileName ) const override
        {
            StringBuilder<constant::buffer::kMax1024> prefixBuilder;
            prefixBuilder.appendFormat( "%#/", bundledFolder );
            const string prefix( prefixBuilder.view() );
            for ( const Entry& entry : _listEntry )
            {
                const bool bUnder = entry._name.compare( 0, prefix.size(), prefix ) == 0 && entry._name.find( '/', prefix.size() ) == string::npos;
                if ( bUnder )
                    outListFileName.push_back( entry._name.substr( prefix.size() ) );
            }
            return true;
        }

    private:
        string        _bundledPath;
        vector<Entry> _listEntry;
    };

    vector<uint8> toBytes( string_view text )
    {
        return vector<uint8>( text.begin(), text.end() );
    }
} // namespace

/** @brief [BundledContentFileSourceTest] 걸린 폴더와 그 아래만 묶음 이름으로 옮기고, 이름이 같은 앞머리의 다른 폴더 · 밖 경로는 옮기지 않습니다. */
SW_TEST_CASE( BundledContentFileSourceTest, MapsOnlyPathsUnderTheMountRoot )
{
    string name;
    SW_REQUIRE_TRUE( BundledContentFileSource::tryMapToBundledName( "/data/app/files/Packs/engine.pack", "/data/app/files/Packs", "Packs", name ) );
    SW_EXPECT_TRUE( name == "Packs/engine.pack" );
    SW_REQUIRE_TRUE( BundledContentFileSource::tryMapToBundledName( "/data/app/files/Packs/", "/data/app/files/Packs", "Packs", name ) );
    SW_EXPECT_TRUE( name == "Packs" );
    SW_REQUIRE_TRUE( BundledContentFileSource::tryMapToBundledName( "C:\\Game\\Packs\\sub\\a.pack", "C:/Game/Packs/", "Packs", name ) );
    SW_EXPECT_TRUE( name == "Packs/sub/a.pack" );
    SW_EXPECT_FALSE( BundledContentFileSource::tryMapToBundledName( "/data/app/files/PacksOld/a.pack", "/data/app/files/Packs", "Packs", name ) );
    SW_EXPECT_FALSE( BundledContentFileSource::tryMapToBundledName( "/data/app/files/log.txt", "/data/app/files/Packs", "Packs", name ) );
    SW_EXPECT_FALSE( BundledContentFileSource::tryMapToBundledName( "/data/app/files/packs/a.pack", "/data/app/files/Packs", "Packs", name ) ); // 묶음 이름은 대소문자를 가린다
}

/** @brief [BundledContentFileSourceTest] 나열은 걸린 경로 아래 경로로 돌려주고, 묶음 안 파일은 구간만 읽힙니다(앞뒤 파일이 섞이지 않는다). */
SW_TEST_CASE( BundledContentFileSourceTest, ListsAndReadsBundledFiles )
{
    FakeBundledReader reader( "BundledContentFileSourceTest.bundle" );
    SW_REQUIRE_TRUE( reader.write( {
        {  "Packs/engine.pack",       "0123456789"},
        {    "Packs/game.pack", "\xEF\xBB\xBFgame"},
        {"Packs/sub/skip.pack",                "x"},
        {        "Other/a.txt",                "y"}
    } ) );
    const BundledContentFileSource source( reader, makeRootedPath( "app/Packs" ), "Packs" );

    SW_EXPECT_TRUE( source.isFolder( makeRootedPath( "app/Packs" ) ) );
    SW_EXPECT_TRUE( source.isFolder( makeRootedPath( "app/Packs/sub" ) ) );
    SW_EXPECT_FALSE( source.isFolder( makeRootedPath( "app/Packs/none" ) ) );
    SW_EXPECT_FALSE( source.isFolder( makeRootedPath( "app/Logs" ) ) );
    SW_EXPECT_TRUE( source.isFile( makeRootedPath( "app/Packs/engine.pack" ) ) );
    SW_EXPECT_FALSE( source.isFile( makeRootedPath( "app/Packs" ) ) );
    SW_EXPECT_FALSE( source.isFile( makeRootedPath( "app/Other/a.txt" ) ) ); // 걸린 폴더 밖은 묶음에 있어도 보이지 않는다

    vector<DiskPath> listPath;
    SW_REQUIRE_TRUE( source.collectFiles( makeRootedPath( "app/Packs/" ), listPath ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPath.size() ); // 하위 폴더 안은 빠진다
    SW_EXPECT_TRUE( listPath[0] == makeRootedPath( "app/Packs/engine.pack" ) );
    SW_EXPECT_TRUE( listPath[1] == makeRootedPath( "app/Packs/game.pack" ) );

    const AsyncFileHandle file = source.open( makeRootedPath( "app/Packs/engine.pack" ) );
    SW_REQUIRE_TRUE( file.isValid() );
    SW_EXPECT_EQUAL( uint64{ 10 }, file.getSize() );
    utf8 arrByte[3]{};
    SW_REQUIRE_TRUE( file.readAt( 7, arrByte, 3 ) );
    SW_EXPECT_TRUE( arrByte[0] == '7' && arrByte[2] == '9' );
    SW_EXPECT_FALSE( file.readAt( 8, arrByte, 3 ) ); // 구간 끝을 넘으면 묶음 파일에 바이트가 있어도 실패한다

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( source.readFile( makeRootedPath( "app/Packs/engine.pack" ), ByteRange::whole(), bytes ) );
    SW_EXPECT_TRUE( bytes == toBytes( "0123456789" ) );
    SW_REQUIRE_TRUE( source.readFile( makeRootedPath( "app/Packs/game.pack" ), ByteRange::whole(), bytes ) );
    SW_EXPECT_TRUE( bytes == toBytes( "\xEF\xBB\xBFgame" ) ); // 바이트 그대로 준다. BOM 은 글로 읽는 쪽(`AssetIO::readTextAsset`)이 뗀다
}

/** @brief [BundledContentFileSourceTest] 묶음 안 구간 파일도 비동기 읽기가 파일 기준 위치 · 구간 끝으로 끝납니다(두 백엔드). */
SW_TEST_CASE( BundledContentFileSourceTest, BundledRangeGoesThroughAsyncFileIO )
{
    FakeBundledReader reader( "BundledContentFileSourceTest.async.bundle" );
    SW_REQUIRE_TRUE( reader.write( {
        { "Packs/first.pack",        "abc"},
        {"Packs/second.pack", "0123456789"}
    } ) );
    const BundledContentFileSource source( reader, makeRootedPath( "app/Packs" ), "Packs" );
    for ( const AsyncIOBackendType type : { AsyncIOBackendType::Auto, AsyncIOBackendType::ThreadPool } )
    {
        AsyncFileIOSubsystem io;
        AsyncFileIODesc      settings;
        settings._backendType = type;
        SW_REQUIRE_TRUE( AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );

        vector<uint8>   bytes;
        uint64          resultOffset{ 0 };
        AsyncReadHandle range = io.read( source.open( makeRootedPath( "app/Packs/second.pack" ) ), ByteRange{ 2, 3 }, Priority::Normal,
                                         SW_DELEGATE_LAMBDA( AsyncReadCompleteDelegate, [&bytes, &resultOffset]( AsyncReadResult& result )
        {
            bytes        = std::move( result._bytes );
            resultOffset = result._offset;
        } ) );
        range.wait();
        SW_EXPECT_TRUE( range.getStatus() == AsyncIOStatus::Succeeded );
        SW_EXPECT_TRUE( bytes == toBytes( "234" ) );
        SW_EXPECT_EQUAL( uint64{ 2 }, resultOffset ); // 묶음 파일 안 위치가 아니라 파일 기준 위치다

        AsyncReadHandle tooFar = io.read( source.open( makeRootedPath( "app/Packs/second.pack" ) ), ByteRange{ 8, 3 }, Priority::Normal );
        tooFar.wait();
        SW_EXPECT_TRUE( tooFar.getStatus() == AsyncIOStatus::OutOfRange );

        vector<uint8>   whole;
        AsyncReadHandle wholeRead = source.readAsync( io, makeRootedPath( "app/Packs/first.pack" ), ByteRange::whole(), Priority::High,
                                                      SW_DELEGATE_LAMBDA( AsyncReadCompleteDelegate, [&whole]( AsyncReadResult& result )
        { whole = std::move( result._bytes ); } ) );
        wholeRead.wait();
        SW_EXPECT_TRUE( wholeRead.getStatus() == AsyncIOStatus::Succeeded );
        SW_EXPECT_TRUE( whole == toBytes( "abc" ) );

        AsyncFileIOSubsystemTestAccess::shutdown( io );
    }
}

/**
 * @brief [BundledContentFileSourceTest] 비동기 읽기는 묶음 항목을 부른 스레드가 아니라 IO 스레드에서 연다
 * @details 고치기 전에는 `readAsync` 가 부른 스레드에서 `open` 을 불러(AAssetManager 조회 · fd 열기) 게임 · 렌더 스레드를 막았다 — `_callerOpenCount` 가 1 이 되어 진다.
 */
SW_TEST_CASE( BundledContentFileSourceTest, AsyncReadOpensOffTheCallingThread )
{
    FakeBundledReader reader( "BundledContentFileSourceTest.thread.bundle" );
    SW_REQUIRE_TRUE( reader.write( {
        {"Packs/first.pack", "abc"}
    } ) );
    const BundledContentFileSource source( reader, makeRootedPath( "app/Packs" ), "Packs" );
    AsyncFileIOSubsystem           io;
    AsyncFileIODesc                settings;
    settings._backendType = AsyncIOBackendType::ThreadPool;
    SW_REQUIRE_TRUE( AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );
    reader._callerThread = ThreadUtil::getCurrentThreadID();
    AsyncReadHandle read = source.readAsync( io, makeRootedPath( "app/Packs/first.pack" ), ByteRange::whole(), Priority::Normal, {} );
    read.wait();
    SW_EXPECT_TRUE( read.getStatus() == AsyncIOStatus::Succeeded );
    SW_EXPECT_EQUAL( 0, reader._callerOpenCount.load() );
    AsyncFileIOSubsystemTestAccess::shutdown( io );
}

/** @brief [BundledContentFileSourceTest] 묶음 소스의 구간 읽기가 통째 읽기의 같은 자리와 같다. 구간은 묶음 파일 안 위치가 아닌 파일 기준이다(밉 범위 읽기, MR-1). */
SW_TEST_CASE( BundledContentFileSourceTest, RangeMatchesWholeBundledRead )
{
    FakeBundledReader reader( "ContentFileSourceTest.range.bundle" );
    SW_REQUIRE_TRUE( reader.write( {
        { "Packs/first.pack",        "abc"},
        {"Packs/second.pack", "0123456789"}
    } ) );
    const BundledContentFileSource source( reader, makeRootedPath( "app/Packs" ), "Packs" );
    AsyncFileIOSubsystem           io;
    SW_REQUIRE_TRUE( AsyncFileIOSubsystemTestAccess::initialize( io, AsyncFileIODesc{} ) );

    vector<uint8>   range;
    AsyncReadHandle rangeRead = source.readAsync( io, makeRootedPath( "app/Packs/second.pack" ), ByteRange{ 4, 3 }, Priority::Normal,
                                                  SW_DELEGATE_LAMBDA( AsyncReadCompleteDelegate, [&range]( AsyncReadResult& result )
    { range = std::move( result._bytes ); } ) );
    rangeRead.wait();
    SW_EXPECT_TRUE( rangeRead.getStatus() == AsyncIOStatus::Succeeded );
    SW_EXPECT_TRUE( range == toBytes( "456" ) );

    AsyncReadHandle tooFar = source.readAsync( io, makeRootedPath( "app/Packs/second.pack" ), ByteRange{ 9, 2 }, Priority::Normal, {} );
    tooFar.wait();
    SW_EXPECT_TRUE( tooFar.getStatus() == AsyncIOStatus::OutOfRange );
    AsyncFileIOSubsystemTestAccess::shutdown( io );
}

SW_TEST_FILE_END()

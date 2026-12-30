// FileServeContentSourceTest — 장치가 PC 의 팩 폴더를 HTTP 로 받아 읽는 소스(Fileserve): 구간으로 받아 거울에 두고, 도장이 같으면 다시 받지 않으며,
// 걸린 폴더 밖 · 서버 목록의 탈출 이름은 거절한다. 서버는 가짜 `IHTTPClient` 다(`Scripts/packaging/server_image.py` 와 같은 끝점 · 글)(nogpu).
#include "pch.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringUtil.h"
#include "Core/Concurrency/thread.h"

#include "Dev/Tools/Network/HTTP/FileServeContentSource.h"

#include "Engine/Network/HTTP/HTTPMessageParser.h"
#include "Engine/Network/HTTP/IHTTPClient.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/AsyncFile/AsyncFileIOSubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestFileServeContentSource )

using namespace sw;

namespace
{
    /** @struct FileServeContentSourceTestAccess @brief `FileServeContentSource` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FileServeContentSourceTestAccess
    {
        static constexpr const utf8* kReceivedChunkCountField = "_receivedChunkCount";

        static const DevCounter& getReceivedChunkCount( const FileServeContentSource& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kReceivedChunkCountField ); }
    };

    /** @brief 메모리 파일들을 fileserve 끝점(`/stat` · `/list` · `/file`)으로 내주는 가짜입니다. 경로는 인코딩할 글자가 없는 이름만 쓴다. */
    class FakeFileServeClient final : public IHTTPClient
    {
    public:
        struct File
        {
            vector<uint8> _bytes;
            uint64        _modifiedNanos{ 1 };
        };

        unordered_map<string, File> _mapFile;
        vector<string>              _listExtraName; ///< `/list` 에 덧붙일 이름(서버가 보낸 나쁜 이름)
        uint32                      _requestCount{ 0 };
        vector<thread::id>     _listFileThreadID;        ///< `/file` 을 보낸 스레드
        uint32                      _pendingRebakeCount{ 0 }; ///< 0 이 아니면 다음 `/file` 뒤에 그 파일의 수정 시각을 하나 올린다(받는 사이 다시 굽기)

        HTTPClientResponse send( const HTTPClientRequest& request ) override
        {
            const scoped_lock<mutex> lock{ _mutex }; // 소스는 백엔드 스레드 여럿에서 부른다
            ++_requestCount;
            HTTPClientResponse response;
            const string_view url      = request._url.str();
            const size_t      queryAt  = url.find( '?' );
            const string_view endpoint = url.substr( kBase.size(), queryAt - kBase.size() );
            const string      path     = findQuery( url, "path" );
            if ( endpoint == "/stat" )
            {
                const auto it = _mapFile.find( path );
                if ( path.empty() )
                {
                    setBody( response, "folder" );
                }
                else if ( it != _mapFile.end() )
                {
                    string text = "file ";
                    StringUtil::appendNumber( text, static_cast<uint64>( it->second._bytes.size() ) );
                    text += " ";
                    StringUtil::appendNumber( text, it->second._modifiedNanos );
                    setBody( response, text );
                }
                else
                {
                    response.setStatusCode( HTTPConstant::kStatusNotFound );
                }
                return response;
            }
            if ( endpoint == "/list" )
            {
                StringBuilder<constant::buffer::kMax256> text;
                for ( const auto& [name, file] : _mapFile )
                {
                    text.appendFormat( "%#\n", name );
                }
                for ( const string& name : _listExtraName )
                {
                    text.appendFormat( "%#\n", name );
                }
                setBody( response, text.view() );
                return response;
            }
            const auto it     = _mapFile.find( path );
            uint64     offset = 0;
            uint64     size   = 0;
            const bool bRangeRead = endpoint == "/file" && it != _mapFile.end() && StringUtil::parseUint64( findQuery( url, "offset" ), offset ) && StringUtil::parseUint64( findQuery( url, "size" ), size );
            if ( bRangeRead == false || offset + size > it->second._bytes.size() )
            {
                response.setStatusCode( HTTPConstant::kStatusNotFound );
                return response;
            }
            _listFileThreadID.push_back( ThreadUtil::getCurrentThreadID() );
            response.setStatusCode( HTTPConstant::kStatusOk );
            response._bodyBytes.append( it->second._bytes.data() + offset, static_cast<size_t>( size ) );
            if ( _pendingRebakeCount > 0 )
            {
                --_pendingRebakeCount;
                ++_mapFile[path]._modifiedNanos;
            }
            return response;
        }

        static constexpr string_view kBase{ "http://127.0.0.1:1112" }; // 평문은 개발 빌드의 루프백만 담긴다(`SecureURL::parseFromConfig`)

        static SecureURL makeBase() { return SecureURL::parseFromConfig( kBase ).value(); }

    private:
        static void setBody( HTTPClientResponse& response, string_view text )
        {
            response.setStatusCode( HTTPConstant::kStatusOk );
            response._bodyBytes.append( text );
        }

        static string findQuery( string_view url, string_view key )
        {
            const size_t queryAt = url.find( '?' );
            if ( queryAt == string_view::npos )
                return {};
            for ( const string_view pair : StringUtil::split( url.substr( queryAt + 1 ), "&" ) )
            {
                const bool bKeyPair = pair.size() > key.size() && pair.substr( 0, key.size() ) == key && pair[key.size()] == '=';
                if ( bKeyPair )
                    return string( pair.substr( key.size() + 1 ) );
            }
            return {};
        }

    private:
        mutex _mutex;
    };

    vector<uint8> makePattern( size_t size )
    {
        vector<uint8> bytes( size );
        for ( size_t index = 0; index < size; ++index )
        {
            bytes[index] = static_cast<uint8>( ( index * 31 ) & 0xFF );
        }
        return bytes;
    }
} // namespace

/**
 * @brief [FileServeContentSourceTest] 2.5 MiB 팩을 1 MiB 구간 셋으로 받아 거울에 두고, 다음 실행(새 소스)은 도장이 같아 받지 않으며, PC 쪽 수정 시각이 바뀌면 다시 받는다.
 *        결함이면 기동마다 팩 전체를 다시 받거나(느림), 다시 구운 팩을 받지 않는다(옛 콘텐츠)
 */
SW_TEST_CASE( FileServeContentSourceTest, MirrorsInChunksAndReusesFreshStamp )
{
    FakeFileServeClient client;
    const vector<uint8> pattern                         = makePattern( FileServeContentSource::kChunkBytes * 2 + FileServeContentSource::kChunkBytes / 2 );
    client._mapFile["game.pack"]                        = FakeFileServeClient::File{ pattern, 7 };
    const AbsolutePath                       mountRoot  = test::TestRunner::makeScratchPath( "FileServe/Packs" );
    const AbsolutePath                       mirrorRoot = test::TestRunner::makeScratchPath( "FileServe/Mirror" );
    StringBuilder<constant::buffer::kMax512> packPathBuilder;
    packPathBuilder.appendFormat( "%#/game.pack", mountRoot.str() );
    const string packPath( packPathBuilder.view() );

    {
        const FileServeContentSource source{ client, FakeFileServeClient::makeBase(), mountRoot, mirrorRoot };
        SW_EXPECT_TRUE( source.isFile( FileUtil::toDiskPath( packPath ) ) );
        SW_EXPECT_TRUE( source.isFolder( mountRoot ) );
        vector<uint8> bytes;
        SW_REQUIRE_TRUE( source.readFile( FileUtil::toDiskPath( packPath ), ByteRange::whole(), bytes ) );
        SW_EXPECT_TRUE( bytes == pattern );
        SW_EXPECT_EQUAL( uint64{ 3 }, FileServeContentSourceTestAccess::getReceivedChunkCount( source ).get() );
        SW_EXPECT_TRUE( source.open( FileUtil::toDiskPath( packPath ) ).isValid() ); // 이미 받은 거울 — 다시 받지 않는다
        SW_EXPECT_EQUAL( uint64{ 3 }, FileServeContentSourceTestAccess::getReceivedChunkCount( source ).get() );
    }
    {
        const FileServeContentSource source{ client, FakeFileServeClient::makeBase(), mountRoot, mirrorRoot };
        vector<uint8>                bytes;
        SW_REQUIRE_TRUE( source.readFile( FileUtil::toDiskPath( packPath ), ByteRange::whole(), bytes ) );
        SW_EXPECT_EQUAL( uint64{ 0 }, FileServeContentSourceTestAccess::getReceivedChunkCount( source ).get() );
    }
    client._mapFile["game.pack"]._modifiedNanos = 8;
    {
        const FileServeContentSource source{ client, FakeFileServeClient::makeBase(), mountRoot, mirrorRoot };
        vector<uint8>                bytes;
        SW_REQUIRE_TRUE( source.readFile( FileUtil::toDiskPath( packPath ), ByteRange::whole(), bytes ) );
        SW_EXPECT_EQUAL( uint64{ 3 }, FileServeContentSourceTestAccess::getReceivedChunkCount( source ).get() );
    }
}

/**
 * @brief [FileServeContentSourceTest] 소스 하나가 사는 동안 다시 구운 팩은 다음 열기가 받고, 먼저 연 핸들은 옛 내용을 끝까지 읽는다. 받는 사이 다시 구우면 그 열기는 실패하고 다음 열기가 새로 받는다.
 *        결함이면 실행 중 다시 굽기가 장치에 닿지 않거나, 두 판이 섞인 팩이 새 도장으로 남는다
 */
SW_TEST_CASE( FileServeContentSourceTest, ReceivesRebakedFileDuringOneRun )
{
    FakeFileServeClient client;
    client._mapFile["live.pack"]                       = FakeFileServeClient::File{ makePattern( 64 ), 1 };
    const AbsolutePath                       mountRoot = test::TestRunner::makeScratchPath( "FileServe/Packs" );
    const FileServeContentSource             source{ client, FakeFileServeClient::makeBase(), mountRoot, test::TestRunner::makeScratchPath( "FileServe/Rebake" ) };
    StringBuilder<constant::buffer::kMax512> packPath;
    packPath.appendFormat( "%#/live.pack", mountRoot.str() );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( source.readFile( FileUtil::toDiskPath( packPath.view() ), ByteRange::whole(), bytes ) );
    SW_EXPECT_EQUAL( size_t{ 64 }, bytes.size() );

    client._mapFile["live.pack"] = FakeFileServeClient::File{ makePattern( 128 ), 2 };
    SW_REQUIRE_TRUE( source.readFile( FileUtil::toDiskPath( packPath.view() ), ByteRange::whole(), bytes ) );
    SW_EXPECT_TRUE( bytes == makePattern( 128 ) );
    SW_EXPECT_EQUAL( uint64{ 2 }, FileServeContentSourceTestAccess::getReceivedChunkCount( source ).get() );

    client._mapFile["live.pack"] = FakeFileServeClient::File{ makePattern( 32 ), 3 };
    client._pendingRebakeCount   = 1;
    SW_EXPECT_LOG( "FileServe.DownloadFailed" );
    SW_EXPECT_FALSE( source.readFile( FileUtil::toDiskPath( packPath.view() ), ByteRange::whole(), bytes ) );
    SW_REQUIRE_TRUE( source.readFile( FileUtil::toDiskPath( packPath.view() ), ByteRange::whole(), bytes ) );
    SW_EXPECT_TRUE( bytes == makePattern( 32 ) );
    SW_EXPECT_EQUAL( uint64{ 4 }, FileServeContentSourceTestAccess::getReceivedChunkCount( source ).get() );
}

/**
 * @brief [FileServeContentSourceTest] 비동기 읽기는 백엔드 스레드에서 받고, 같은 파일을 두 스레드가 함께 열어도 한 번만 받는다. 없는 파일은 FileNotFound 로 끝난다.
 *        결함이면 게임 스레드가 망을 기다리거나 팩을 두 번 받는다
 */
SW_TEST_CASE( FileServeContentSourceTest, AsyncReadsDownloadOnceOnBackendThread )
{
    FakeFileServeClient client;
    client._mapFile["async.pack"]                      = FakeFileServeClient::File{ makePattern( FileServeContentSource::kChunkBytes + 100 ), 1 };
    const AbsolutePath                       mountRoot = test::TestRunner::makeScratchPath( "FileServe/Packs" );
    const FileServeContentSource             source{ client, FakeFileServeClient::makeBase(), mountRoot, test::TestRunner::makeScratchPath( "FileServe/Async" ) };
    StringBuilder<constant::buffer::kMax512> packPath;
    packPath.appendFormat( "%#/async.pack", mountRoot.str() );
    StringBuilder<constant::buffer::kMax512> missingPath;
    missingPath.appendFormat( "%#/missing.pack", mountRoot.str() );

    AsyncFileIOSubsystem io;
    AsyncFileIODesc      settings{};
    settings._backendType           = AsyncIOBackendType::ThreadPool;
    settings._threadPoolThreadCount = 2;
    SW_REQUIRE_TRUE( AsyncFileIOSubsystemTestAccess::initialize( io, settings ) );
    const AsyncReadHandle whole   = source.readAsync( io, FileUtil::toDiskPath( packPath.view() ), ByteRange::whole(), Priority::Normal, {} );
    const AsyncReadHandle range   = source.readAsync( io, FileUtil::toDiskPath( packPath.view() ), ByteRange{ FileServeContentSource::kChunkBytes, 100 }, Priority::Normal, {} );
    const AsyncReadHandle missing = source.readAsync( io, FileUtil::toDiskPath( missingPath.view() ), ByteRange::whole(), Priority::Normal, {} );
    whole.wait();
    range.wait();
    missing.wait();
    AsyncFileIOSubsystemTestAccess::shutdown( io );

    SW_EXPECT_TRUE( whole.getStatus() == AsyncIOStatus::Succeeded );
    SW_EXPECT_TRUE( range.getStatus() == AsyncIOStatus::Succeeded );
    SW_EXPECT_TRUE( missing.getStatus() == AsyncIOStatus::FileNotFound );
    SW_REQUIRE_EQUAL( size_t{ 2 }, client._listFileThreadID.size() );
    for ( const thread::id threadID : client._listFileThreadID )
    {
        SW_EXPECT_TRUE( threadID != ThreadUtil::getCurrentThreadID() );
    }
}

/**
 * @brief [FileServeContentSourceTest] 걸린 폴더 밖 경로는 묻지도 않고 없는 파일이며, 서버 목록에 탈출 이름(`../x`)이 섞이면 그 목록을 거절한다.
 *        결함이면 장치가 팩 폴더 밖 경로를 서버에 묻거나, 서버 응답 하나로 거울 밖(앱 데이터)에 파일을 쓴다
 */
SW_TEST_CASE( FileServeContentSourceTest, RefusesPathsOutsideTheMountAndEscapingNames )
{
    FakeFileServeClient client;
    client._mapFile["a.pack"]          = FakeFileServeClient::File{ makePattern( 16 ), 1 };
    const AbsolutePath           mount = test::TestRunner::makeScratchPath( "FileServe/Packs" );
    const FileServeContentSource source{ client, FakeFileServeClient::makeBase(), mount, test::TestRunner::makeScratchPath( "FileServe/Mirror" ) };

    SW_EXPECT_FALSE( source.isFile( test::TestRunner::makeScratchPath( "Elsewhere/a.pack" ) ) );
    StringBuilder<constant::buffer::kMax512> outsidePath;
    outsidePath.appendFormat( "%#x/a.pack", mount.str() );
    SW_EXPECT_FALSE( source.open( FileUtil::toDiskPath( outsidePath.view() ) ).isValid() ); // `<root>x` 는 다른 폴더다
    outsidePath.clear();
    outsidePath.appendFormat( "%#/../escape.pack", mount.str() );
    SW_EXPECT_FALSE( source.open( FileUtil::toDiskPath( outsidePath.view() ) ).isValid() ); // `..` 성분은 거울 밖이다
    outsidePath.clear();
    outsidePath.appendFormat( "%#/sub/../a.pack", mount.str() );
    SW_EXPECT_TRUE( FileUtil::toDiskPath( outsidePath.view() ).str() == mount.join( "a.pack" ).str() ); // 경로 형식이 `..` 를 접어 소스에 닿지 않는다
    SW_EXPECT_EQUAL( 0u, client._requestCount );

    vector<DiskPath> listPath;
    SW_REQUIRE_TRUE( source.collectFiles( mount, listPath ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPath.size() );
    StringBuilder<constant::buffer::kMax512> expectedPath;
    expectedPath.appendFormat( "%#/a.pack", PathRules::trimTrailingSlashes( PathUtil::normalizeSeparators( mount.str() ) ) );
    SW_EXPECT_TRUE( listPath[0].str() == expectedPath.view() );

    client._listExtraName.push_back( "../escape.pack" );
    listPath.clear();
    SW_EXPECT_LOG( "FileServe.BadListName" );
    SW_EXPECT_FALSE( source.collectFiles( mount, listPath ) );
    SW_EXPECT_TRUE( listPath.empty() );
}

SW_TEST_FILE_END()

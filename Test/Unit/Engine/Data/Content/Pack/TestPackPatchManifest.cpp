#include "pch.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/Pack/PackChunkManifest.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/Data/Content/Pack/PackPatchManifest.h"
#include "Engine/Data/Content/Pack/PackReader.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/Pack/PackManagerTestAccess.h"
#include "Unit/Engine/Data/Content/Pack/PackTestUtil.h"
#include "Unit/Foundation/AsyncFile/AsyncFileIOSubsystemTestAccess.h"
#include "Unit/Foundation/Network/Security/FakeNetSecurityProvider.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <type_traits>

namespace sw
{
    /** @struct AtomicFileWriterTestAccess @brief `AtomicFileWriter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AtomicFileWriterTestAccess
    {
        static bool markSparse( AtomicFileWriter& self )
        {
            return self._pFile != nullptr && PlatformFileUtil::markSparse( self._pFile );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestPackPatchManifest )

// 색인 서명 — 패치 목록은 팩 전체가 아니라 색인 구역의 요약에 서명하고, 리더는 여는 핸들로 색인을 견준 뒤에만 열며 읽을 때 블록마다 견준다.
// SHA-256 은 가짜 제공자(`FakeNetSecurityProvider::computeFakeDigest`)로 본다 — 규칙(어느 바이트를 요약하고 언제 견주는가)이 대상이다.

using namespace sw;

namespace
{
    /** @struct PackPatchManifestTestAccess @brief `PackPatchManifest` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PackPatchManifestTestAccess
    {
        static constexpr const utf8* kValidateSignatureText = "validateSignatureText";

        static bool validateSignatureText( const PackPatchManifest& self, string_view sourceName ) { return test::ReflectedMethod<bool( string_view )>::call( self, kValidateSignatureText, sourceName ); }
    };

    struct PackPatchTestUtil
    {
        /** @brief 서명 채널의 패치 팩(블록 해시 표 + 색인 요약)을 씁니다. */
        static optional<PackStreamWriter::WriteResult> writeSignedPack( const AbsolutePath& packPath, INetSecurityProvider& provider )
        {
            vector<pair<string, vector<uint8>>> listEntry;
            listEntry.emplace_back( "game/data/test/a.xml", vector<uint8>( 3000, uint8{ 'a' } ) );
            listEntry.emplace_back( "game/data/test/b.xml", vector<uint8>( 2 * PackTestUtil::kBlockSize + 9, uint8{ 'b' } ) );
            VectorUtil::sort( listEntry, []( const pair<string, vector<uint8>>& left, const pair<string, vector<uint8>>& right )
            { return PackStreamWriter::makePathHash( left.first ) < PackStreamWriter::makePathHash( right.first ); } );
            PackWriterDesc desc   = PackTestUtil::makeDesc( "" );
            desc._pDigestProvider = &provider;
            PackStreamWriter writer;
            expected<void>   step = writer.open( packPath, desc );
            for ( size_t index = 0; index < listEntry.size() && step.has_value(); ++index )
            {
                step = writer.append( listEntry[index].first, PackEntryStorage::Blocks, std::move( listEntry[index].second ) );
            }
            if ( step.has_value() == false )
                return nullopt;
            expected<PackStreamWriter::WriteResult> closed = writer.close();
            return closed.has_value() ? optional<PackStreamWriter::WriteResult>{ std::move( *closed ) } : nullopt;
        }

        /** @brief 파일의 @p offset 바이트를 뒤집습니다. */
        static bool writeFlippedByte( const AbsolutePath& path, uint64 offset )
        {
            vector<uint8> bytes;
            if ( FileUtil::readFile( path, bytes ).has_value() == false || offset >= bytes.size() )
                return false;
            bytes[static_cast<size_t>( offset )] ^= 0x5Au;
            return FileUtil::writeFile( path, bytes ).has_value();
        }

        /** @brief 파일 끝의 헤더를 읽습니다. */
        static PackHeader readHeader( const AbsolutePath& path )
        {
            vector<uint8> bytes;
            PackHeader    header{};
            if ( FileUtil::readFile( path, bytes ).has_value() && bytes.size() >= sizeof( PackHeader ) )
                Memory::copy( &header, bytes.data() + bytes.size() - sizeof( PackHeader ), sizeof( PackHeader ) );
            return header;
        }
    };
    using Util = PackPatchTestUtil;

    /** @class RetiringContentFileSource @brief 파일을 여는 사이 암호 제공자를 내리는 콘텐츠 소스입니다. */
    class RetiringContentFileSource final : public IContentFileSource
    {
    public:
        explicit RetiringContentFileSource( INetSecurityProvider& provider )
            : _inner{}
            , _provider{ provider }
        {
        }

        AsyncFileHandle open( const DiskPath& path ) const override
        {
            _provider.retire();
            return _inner.open( path );
        }
        bool            isFile( const DiskPath& path ) const override { return _inner.isFile( path ); }
        bool            isFolder( const DiskPath& path ) const override { return _inner.isFolder( path ); }
        bool            collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const override { return _inner.collectFiles( folder, outListPath ); }
        bool            readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const override { return _inner.readFile( path, range, outBytes ); }
        AsyncReadHandle readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, AsyncReadCompleteDelegate onComplete ) const override
        {
            return _inner.readAsync( io, path, range, priority, std::move( onComplete ) );
        }

    private:
        DiskContentFileSource _inner;
        INetSecurityProvider& _provider;
    };
} // namespace

// 서명 뒤 색인 구역이 바뀐 팩은 마운트하지 않는다. 블록 해시 표가 없는 팩도 신뢰를 받아 마운트하지 않는다.
SW_TEST_CASE( PackPatchTest, TamperedIndexFailsAtMount )
{
    SW_EXPECT_LOG( "PackReader.IndexDigestMismatch" );
    SW_EXPECT_LOG( "PackReader.TrustedPackWithoutBlockHashes" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    SW_EXPECT_LOG( "PackManager.FailedOpenMountPack" );
    test::FakeNetSecurityProvider provider;
    provider._bHashOk           = SW_TRUE;
    const AbsolutePath packPath = test::TestRunner::makeScratchPath( "patch_2.pack" );
    const optional<PackStreamWriter::WriteResult> written  = Util::writeSignedPack( packPath, provider );
    SW_REQUIRE_TRUE( written.has_value() && written->_indexDigest.has_value() );
    const PackIndexTrust trust{ provider, *written->_indexDigest };

    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    SW_REQUIRE_TRUE( packs.mountPatchPack( packPath, 100, {}, &trust ) );
    SW_EXPECT_TRUE( packs.unmountPack( packPath ) );

    const PackHeader header = Util::readHeader( packPath );
    SW_REQUIRE_TRUE( Util::writeFlippedByte( packPath, header._stringPoolOffset + 1 ) ); // 첫 항목 경로의 첫 글자
    SW_EXPECT_FALSE( packs.mountPatchPack( packPath, 100, {}, &trust ) );

    // 서명하지 않은 쓰기의 팩(블록 해시 표 없음)은 색인 요약이 맞아도 신뢰로 열지 않는다.
    SW_REQUIRE_TRUE( PackTestUtil::writeTextPack( packPath, "", {
                                                                    { "game/data/test/a.xml", "a" }
    } ) );
    vector<uint8> fileBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( packPath, fileBytes ).has_value() );
    const PackHeader unsignedHeader = Util::readHeader( packPath );
    PackDigest       unsignedDigest;
    test::FakeNetSecurityProvider::computeFakeDigest( fileBytes.data() + unsignedHeader._indexOffset, static_cast<int32>( fileBytes.size() - unsignedHeader._indexOffset ),
                                                      unsignedDigest._arrByte );
    const PackIndexTrust unsignedTrust{ provider, unsignedDigest };
    SW_EXPECT_FALSE( packs.mountPatchPack( packPath, 100, {}, &unsignedTrust ) );
    SW_EXPECT_TRUE( FileUtil::removeFile( packPath ).has_value() );
}

// 색인은 그대로이고 페이로드 블록 하나가 바뀐 팩은 열리지만, 그 블록을 읽는 순간 거절한다 — 다른 항목은 읽힌다.
SW_TEST_CASE( PackPatchTest, TamperedPayloadBlockFailsAtRead )
{
    SW_EXPECT_LOG( "PackReader.BlockDigestMismatch" );
    test::FakeNetSecurityProvider provider;
    provider._bHashOk           = SW_TRUE;
    const AbsolutePath packPath = test::TestRunner::makeScratchPath( "patch_3.pack" );
    const optional<PackStreamWriter::WriteResult> written  = Util::writeSignedPack( packPath, provider );
    SW_REQUIRE_TRUE( written.has_value() && written->_indexDigest.has_value() );
    const PackIndexTrust trust{ provider, *written->_indexDigest };

    // 페이로드는 오프셋 0 부터다 — 그 자리의 항목(경로 해시 순 첫 항목)의 첫 블록을 바꾼다.
    SW_REQUIRE_TRUE( Util::writeFlippedByte( packPath, 0 ) );
    PackReader reader;
    SW_REQUIRE_TRUE( reader.open( DiskContentFileSource{}, packPath, &trust ) );
    string        tamperedPath;
    string        intactPath;
    PackReader::FileEntry entry;
    for ( const string& path : { string( "game/data/test/a.xml" ), string( "game/data/test/b.xml" ) } )
    {
        SW_REQUIRE_TRUE( reader.tryGetFileEntry( path, entry ) );
        ( entry._dataOffset == 0 ? tamperedPath : intactPath ) = path;
    }
    vector<uint8> bytes;
    SW_EXPECT_FALSE( reader.readFile( tamperedPath, ByteRange::whole(), bytes ) );
    SW_EXPECT_TRUE( reader.readFile( intactPath, ByteRange::whole(), bytes ) );
    reader.close();
    SW_EXPECT_TRUE( FileUtil::removeFile( packPath ).has_value() );
}

/**
 * @brief [PackPatchTest] 서명 채널은 미룬 청크 팩을 청크 목록의 색인 요약으로 연다. 디스크에 있던 청크라도 색인이 바뀌었으면 붙이지 않고, 목록에 없는 팩과 제공자가 내려간 뒤의 청크도 붙이지 않는다
 * @details 쿠커가 목록에 적는 색인 요약(`PackReader::tryComputeIndexDigest`)은 쓰기가 낸 요약과 같은 구간을 센다.
 */
SW_TEST_CASE( PackPatchTest, SignedChannelMountsChunkPacksByIndexDigest )
{
    test::FakeNetSecurityProvider provider;
    provider._bHashOk             = SW_TRUE;
    const AbsolutePath folder     = test::TestRunner::makeScratchPath( "SignedChunkPacks" );
    const AbsolutePath enginePack = folder.join( "engine" ).join( "engine.pack" );
    const string       chunkName  = "game_test.scene_one.0.pack";
    const AbsolutePath chunkPath  = folder.join( PackFolderLayout::kChunkFolder ).join( chunkName );
    PackWriterDesc     desc   = PackTestUtil::makeDesc( "game" );
    desc._pDigestProvider = &provider;
    PackStreamWriter writer;
    SW_REQUIRE_TRUE( writer.open( chunkPath, desc ).has_value() );
    SW_REQUIRE_TRUE( writer.append( "data/test/b.xml", PackEntryStorage::Blocks, vector<uint8>( 3000, uint8{ 'b' } ) ).has_value() );
    const expected<PackStreamWriter::WriteResult> written = writer.close();
    SW_REQUIRE_TRUE( written.has_value() && written->_indexDigest.has_value() );

    vector<uint8> fileBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( chunkPath, fileBytes ).has_value() );
    PackChunkPackFile pack{ chunkName, fileBytes.size(), {}, {} };
    SW_REQUIRE_TRUE( PackReader::tryComputeIndexDigest( provider, fileBytes.data(), fileBytes.size(), pack._indexSHA256 ) );
    SW_EXPECT_TRUE( pack._indexSHA256 == *written->_indexDigest );

    PackChunkManifest chunkManifest;
    SW_REQUIRE_TRUE( chunkManifest.addChunk( PackChunkManifest::Files{ "game_test.scene_one", { pack } }, "test" ) );
    vector<uint8> manifestBytes;
    chunkManifest.makeBytes( manifestBytes );
    SW_REQUIRE_TRUE( PackTestUtil::writeManifestPack( enginePack, "engine", manifestBytes ) );
    PackManager::FolderScan scan;
    scan._packsFolder = folder;
    scan._listDomainFile.push_back( enginePack );
    // 서명 채널은 서명 없는 청크 목록을 담은 폴더를 마운트하지 않는다.
    {
        const DiskContentFileSource diskSource;
        PackManager                 packs{ diskSource };
        packs.setPatchTrust( PackPatchTrust{ provider, NetPublicKey{} } );
        SW_EXPECT_LOG( "PackManager.ChunkManifestUnsigned" );
        SW_EXPECT_FALSE( packs.mountPackFolder( scan ).has_value() );
        SW_EXPECT_EQUAL( size_t{ 0 }, PackManagerTestAccess::getMountedPackCount( packs ) );
    }
    // 가짜 제공자는 목록 서명을 확인하지 못한다. 목록은 신뢰를 걸기 전에 읽고 청크 마운트만 서명 채널로 본다(목록 서명은 `PackPatchCommandLineTest.CheckPatch` 가 실제 키로 본다).
    {
        const DiskContentFileSource diskSource;
        PackManager                 packs{ diskSource };
        SW_REQUIRE_TRUE( packs.mountPackFolder( scan ).has_value() );
        packs.setPatchTrust( PackPatchTrust{ provider, NetPublicKey{} } );
        SW_EXPECT_FALSE( packs.hasFile( "game/data/test/b.xml" ) ); // 미룬 청크는 기동 때 붙지 않는다
        SW_EXPECT_TRUE( packs.mountChunkPack( chunkName ) );
        SW_EXPECT_TRUE( packs.hasFile( "game/data/test/b.xml" ) );
        SW_EXPECT_LOG( "PackManager.ChunkPackNotListed" );
        SW_EXPECT_FALSE( packs.mountChunkPack( "game_test.other.0.pack" ) );
    }

    // 색인 구역의 한 바이트(스트링 풀 첫머리의 마운트 도메인)를 바꾼다 — 서명 채널은 그 청크를 붙이지 않는다.
    const PackHeader header = Util::readHeader( chunkPath );
    SW_REQUIRE_TRUE( Util::writeFlippedByte( chunkPath, header._stringPoolOffset + 1 ) );
    {
        const DiskContentFileSource diskSource;
        PackManager                 packs{ diskSource };
        SW_REQUIRE_TRUE( packs.mountPackFolder( scan ).has_value() );
        packs.setPatchTrust( PackPatchTrust{ provider, NetPublicKey{} } );
        SW_EXPECT_LOG( "PackReader.IndexDigestMismatch" );
        SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
        SW_EXPECT_LOG( "PackManager.FailedOpenMountPack" );
        SW_EXPECT_FALSE( packs.mountChunkPack( chunkName ) );

        // 제공자가 내려간 뒤에는 확인할 수 없으므로 신뢰 없이 붙이지도 않는다.
        provider.retire();
        SW_EXPECT_LOG( "PackReader.IndexProviderRetired" );
        SW_EXPECT_FALSE( packs.mountChunkPack( chunkName ) );
    }
    SW_EXPECT_TRUE( FileUtil::removeFile( chunkPath ).has_value() );
    SW_EXPECT_TRUE( FileUtil::removeFile( enginePack ).has_value() );
}

/** @brief [PackPatchTest] 암호 제공자(모듈의 것)가 내려간 뒤에는 서명한 팩을 요약 없이 읽지 않고 오류로 진다 — 사라진 제공자를 부르지 않는다 */
SW_TEST_CASE( PackPatchTest, RetiredProviderRefusesSignedReads )
{
    SW_EXPECT_LOG( "PackReader.DigestProviderRetired" );
    const AbsolutePath packPath = test::TestRunner::makeScratchPath( "patch_4.pack" );
    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    vector<uint8>      bytes;
    {
        test::FakeNetSecurityProvider provider;
        provider._bHashOk  = SW_TRUE;
        const optional<PackStreamWriter::WriteResult> written = Util::writeSignedPack( packPath, provider );
        SW_REQUIRE_TRUE( written.has_value() && written->_indexDigest.has_value() );
        const PackIndexTrust trust{ provider, *written->_indexDigest };
        SW_REQUIRE_TRUE( packs.mountPatchPack( packPath, 100, {}, &trust ) );
        SW_EXPECT_TRUE( packs.readFile( "game/data/test/a.xml", ByteRange::whole(), bytes ) );
        provider.retire();
    }
    SW_EXPECT_FALSE( packs.readFile( "game/data/test/a.xml", ByteRange::whole(), bytes ) );
    packs.unmountAll();
    SW_EXPECT_TRUE( FileUtil::removeFile( packPath ).has_value() );
}

/**
 * @brief [PackPatchTest] 팩을 여는 사이 제공자가 내려가면 그 팩을 붙이지 않는다
 * @details 리더가 제공자의 포인터를 들면 여는 사이 사라진 제공자로 색인 요약을 센다.
 */
SW_TEST_CASE( PackPatchTest, ProviderRetiredWhileOpeningIsNotMounted )
{
    SW_EXPECT_LOG( "PackReader.IndexProviderRetired" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    SW_EXPECT_LOG( "PackManager.FailedOpenMountPack" );
    const AbsolutePath            packPath = test::TestRunner::makeScratchPath( "patch_7.pack" );
    test::FakeNetSecurityProvider provider;
    provider._bHashOk                                     = SW_TRUE;
    const optional<PackStreamWriter::WriteResult> written = Util::writeSignedPack( packPath, provider );
    SW_REQUIRE_TRUE( written.has_value() && written->_indexDigest.has_value() );
    const PackIndexTrust            trust{ provider, *written->_indexDigest };
    const RetiringContentFileSource source{ provider };
    PackManager                     packs{ source };
    SW_EXPECT_FALSE( packs.mountPatchPack( packPath, 100, {}, &trust ) );
    SW_EXPECT_FALSE( packs.hasFile( "game/data/test/a.xml" ) );
    SW_EXPECT_TRUE( FileUtil::removeFile( packPath ).has_value() );
}

/** @brief [PackPatchTest] 신뢰의 제공자가 내려간 뒤에는 앞서 받은 색인 요약으로도 붙이지 않는다 */
SW_TEST_CASE( PackPatchTest, TrustTakenBeforeRetireDoesNotMount )
{
    SW_EXPECT_LOG( "PackReader.IndexProviderRetired" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    SW_EXPECT_LOG( "PackManager.FailedOpenMountPack" );
    const AbsolutePath            packPath = test::TestRunner::makeScratchPath( "patch_8.pack" );
    test::FakeNetSecurityProvider provider;
    provider._bHashOk                                     = SW_TRUE;
    const optional<PackStreamWriter::WriteResult> written = Util::writeSignedPack( packPath, provider );
    SW_REQUIRE_TRUE( written.has_value() && written->_indexDigest.has_value() );
    const PackIndexTrust        trust{ provider, *written->_indexDigest };
    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    packs.setPatchTrust( PackPatchTrust{ provider, NetPublicKey{} } );
    SW_REQUIRE_TRUE( packs.mountPatchPack( packPath, 100, {}, &trust ) ); // 팩은 바르다. 아래의 거절은 내려간 제공자 때문이다
    SW_REQUIRE_TRUE( packs.unmountPack( packPath ) );
    provider.retire();
    SW_EXPECT_FALSE( packs.mountPatchPack( packPath, 100, {}, &trust ) );
    SW_EXPECT_TRUE( FileUtil::removeFile( packPath ).has_value() );
}

/**
 * @brief [PackPatchTest] 제공자를 놓기 전에 걸린 비동기 읽기도 놓은 뒤에 끝나면 제공자를 부르지 않고 오류로 진다
 * @details IO 스레드가 하나이고, 앞 읽기(신뢰 없이 연 리더라 제공자를 쓰지 않는다)의 완료 콜백이 래치를 기다리며 그 스레드를 붙잡는다. 그동안 서명 리더의
 *          읽기는 계획만 찍혀 있다. 그 사이 제공자를 놓고 래치를 푼다. 계획이 제공자 포인터의 사본을 들면 이 읽기는 놓은 제공자로 요약을 세어 성공한다.
 */
SW_TEST_CASE( PackPatchTest, AsyncReadPlannedBeforeReleaseSeesTheRelease )
{
    SW_EXPECT_LOG( "PackReader.DigestProviderRetired" );
    test::FakeNetSecurityProvider provider;
    provider._bHashOk           = SW_TRUE;
    const AbsolutePath packPath = test::TestRunner::makeScratchPath( "patch_6.pack" );
    const optional<PackStreamWriter::WriteResult> written  = Util::writeSignedPack( packPath, provider );
    SW_REQUIRE_TRUE( written.has_value() && written->_indexDigest.has_value() );
    const PackIndexTrust trust{ provider, *written->_indexDigest };
    PackReader           reader;
    SW_REQUIRE_TRUE( reader.open( DiskContentFileSource{}, packPath, &trust ) );
    PackReader blocker;
    SW_REQUIRE_TRUE( blocker.open( DiskContentFileSource{}, packPath ) );

    AsyncFileIODesc desc;
    desc._backendType           = AsyncIOBackendType::ThreadPool;
    desc._threadPoolThreadCount = 1;
    desc._maxInFlightCount      = 1;
    AsyncFileIOSubsystem io;
    SW_REQUIRE_TRUE( AsyncFileIOSubsystemTestAccess::initialize( io, desc ) );

    mutex             latch;
    unique_lock<mutex> latchLock{ latch };
    bool              bFirstSucceeded  = false;
    bool              bSecondSucceeded = true;
    const uint64      pathHash         = PackStreamWriter::makePathHash( "game/data/test/a.xml" );
    AsyncReadHandle   first            = blocker.readAsync( io, pathHash, ByteRange::whole(), Priority::Normal,
                                                           SW_DELEGATE_LAMBDA( AssetReadCompleteDelegate, [&latch, &bFirstSucceeded]( bool bSuccess, vector<uint8>& )
    {
        bFirstSucceeded = bSuccess;
        const scoped_lock<mutex> waitLatch{ latch }; // 하나뿐인 IO 스레드를 래치가 풀릴 때까지 붙잡는다
    } ) );
    AsyncReadHandle   second           = reader.readAsync( io, pathHash, ByteRange::whole(), Priority::Normal,
                                                           SW_DELEGATE_LAMBDA( AssetReadCompleteDelegate, [&bSecondSucceeded]( bool bSuccess, vector<uint8>& )
    { bSecondSucceeded = bSuccess; } ) );
    SW_REQUIRE_TRUE( first.isValid() && second.isValid() );
    reader.close(); // 닫은 리더의 걸린 읽기도 내려감을 본다
    provider.retire();
    latchLock.unlock();
    first.wait();
    second.wait();
    SW_EXPECT_TRUE( bFirstSucceeded );
    SW_EXPECT_FALSE( bSecondSucceeded );
    AsyncFileIOSubsystemTestAccess::shutdown( io );
    blocker.close();
    SW_EXPECT_TRUE( FileUtil::removeFile( packPath ).has_value() );
}

// 신뢰는 제공자 없이 만들 수 없다. 확인한 목록에서 받은 신뢰는 확인에 쓴 제공자를 든다.
SW_TEST_CASE( PackPatchTest, IndexTrustAlwaysHasAProvider )
{
    static_assert( std::is_default_constructible_v<PackIndexTrust> == false, "a trust without a provider must not be constructible" );
    static_assert( std::is_constructible_v<PackIndexTrust, INetSecurityProvider*, PackDigest> == false, "the provider is taken by reference" );
    test::FakeNetSecurityProvider provider;
    PackDigest                    digest{};
    digest._arrByte[0] = 3;
    const PackIndexTrust trust{ provider, digest };
    SW_EXPECT_TRUE( NetSecurityProviderRef::ScopedAccess{ trust.getProvider() }.get() == &provider );
    SW_EXPECT_FALSE( trust.getIndexDigest() != digest );
}

/** @brief [PackPatchTest] 제공자가 둘이면 팩마다 제 제공자의 내려감만 본다 */
SW_TEST_CASE( PackPatchTest, EachPackFollowsItsOwnProvider )
{
    SW_EXPECT_LOG( "PackReader.DigestProviderRetired" );
    const AbsolutePath            firstPath  = test::TestRunner::makeScratchPath( "patch_5.pack" );
    const AbsolutePath            secondPath = test::TestRunner::makeScratchPath( "patch_9.pack" );
    test::FakeNetSecurityProvider first;
    test::FakeNetSecurityProvider second;
    first._bHashOk                                              = SW_TRUE;
    second._bHashOk                                             = SW_TRUE;
    const optional<PackStreamWriter::WriteResult> firstWritten  = Util::writeSignedPack( firstPath, first );
    const optional<PackStreamWriter::WriteResult> secondWritten = Util::writeSignedPack( secondPath, second );
    SW_REQUIRE_TRUE( firstWritten.has_value() && firstWritten->_indexDigest.has_value() );
    SW_REQUIRE_TRUE( secondWritten.has_value() && secondWritten->_indexDigest.has_value() );
    const PackIndexTrust firstTrust{ first, *firstWritten->_indexDigest };
    const PackIndexTrust secondTrust{ second, *secondWritten->_indexDigest };

    PackReader firstReader;
    PackReader secondReader;
    SW_REQUIRE_TRUE( firstReader.open( DiskContentFileSource{}, firstPath, &firstTrust ) );
    SW_REQUIRE_TRUE( secondReader.open( DiskContentFileSource{}, secondPath, &secondTrust ) );
    first.retire();
    vector<uint8> bytes;
    SW_EXPECT_FALSE( firstReader.readFile( "game/data/test/a.xml", ByteRange::whole(), bytes ) );
    SW_EXPECT_TRUE( secondReader.readFile( "game/data/test/a.xml", ByteRange::whole(), bytes ) );
    firstReader.close();
    secondReader.close();
    SW_EXPECT_TRUE( FileUtil::removeFile( firstPath ).has_value() );
    SW_EXPECT_TRUE( FileUtil::removeFile( secondPath ).has_value() );
}

// 서명 확인 비용은 색인 크기에만 비례하고 팩 크기 한도가 없다 — 페이로드가 2 GiB 너머에 있는 팩(앞은 성긴 파일의 구멍)을 신뢰로 열고 읽는다.
SW_TEST_CASE( PackPatchTest, PatchOverTwoGiBIsAccepted )
{
    test::FakeNetSecurityProvider provider;
    provider._bHashOk                = SW_TRUE;
    const AbsolutePath packPath      = test::TestRunner::makeScratchPath( "patch_big.pack" );
    const uint64       payloadOffset = 5ull * constant::memory::kBytesPerGigabyte / 2; // 2.5 GiB
    const string       entryPath     = "game/data/test/far.xml";
    const string       payload       = "far away";
    const uint32       payloadSize   = static_cast<uint32>( payload.size() );
    const uint8*       pPayload      = reinterpret_cast<const uint8*>( payload.data() );

    // 색인 구역: FAT · 블록 표 · 블록 해시 표 · 스트링 풀 · 헤더(쓰는 쪽과 같은 배치).
    PackFileEntryOnDisk fileEntry{};
    fileEntry._pathHash = Hash::compute( entryPath, TextCase::IgnoreCase );
    SW_REQUIRE_TRUE( fileEntry.trySetPlacement( payloadOffset, PackEntryStorage::Blocks ) );
    fileEntry._compressedSize   = payloadSize;
    fileEntry._uncompressedSize = payloadSize;
    fileEntry._firstBlock       = 0;
    fileEntry._stringPoolOffset = 1; // 풀 맨 앞은 빈 마운트 도메인(NUL 하나)
    const PackBlockEntryOnDisk block{ payloadSize, Hash::compute<HashAlgorithm::CRC32>( pPayload, payloadSize ) };
    PackDigest                 blockDigest;
    test::FakeNetSecurityProvider::computeFakeDigest( pPayload, static_cast<int32>( payloadSize ), blockDigest._arrByte );
    string pool( 1, '\0' );
    pool.append( entryPath );
    pool.push_back( '\0' );

    PackHeader header{};
    header._magic            = kPackFormat._tag;
    header._formatVersion    = kPackFormat._version;
    header._sectorAlignment  = kPackSectorAlignment;
    header._flags            = static_cast<uint16>( static_cast<uint16>( PackFlag::HasCRC32 ) | static_cast<uint16>( PackFlag::HasStringPool ) | static_cast<uint16>( PackFlag::HasBlockHash ) );
    header._fileCount        = 1;
    header._indexOffset      = payloadOffset + payloadSize;
    header._indexSize        = sizeof( PackFileEntryOnDisk );
    header._blockTableOffset = header._indexOffset + header._indexSize;
    header._blockHashOffset  = header._blockTableOffset + sizeof( PackBlockEntryOnDisk );
    header._blockCount       = 1;
    header._blockSize        = kPackMinBlockSize;
    header._stringPoolOffset = header._blockHashOffset + sizeof( PackDigest );
    header._stringPoolSize   = pool.size();
    header._totalDataSize    = header._indexOffset;
    vector<uint8> listIndexByte;
    const auto    appendIndex = [&listIndexByte]( const void* pData, size_t size )
    {
        const uint8* pByte = static_cast<const uint8*>( pData );
        listIndexByte.insert( listIndexByte.end(), pByte, pByte + size );
    };
    appendIndex( &fileEntry, sizeof( fileEntry ) );
    appendIndex( &block, sizeof( block ) );
    appendIndex( &blockDigest, sizeof( blockDigest ) );
    appendIndex( pool.data(), pool.size() );
    appendIndex( &header, sizeof( header ) );

    AtomicFileWriter file;
    SW_REQUIRE_TRUE( file.open( packPath ).has_value() );
    if ( AtomicFileWriterTestAccess::markSparse( file ) == false )
        SW_TEST_SKIP( "the scratch volume cannot hold sparse files - a 2.5 GiB pack would be written for real" ); // 소멸하는 쓰기가 임시 파일을 지운다
    SW_REQUIRE_TRUE( file.appendZeros( payloadOffset ).has_value() );                                             // 성긴 파일의 구멍 — 디스크를 쓰지 않는다
    SW_REQUIRE_TRUE( file.append( pPayload, payloadSize ).has_value() );
    SW_REQUIRE_TRUE( file.append( listIndexByte.data(), listIndexByte.size() ).has_value() );
    SW_REQUIRE_TRUE( file.commit().has_value() );

    PackDigest indexDigest;
    test::FakeNetSecurityProvider::computeFakeDigest( listIndexByte.data(), static_cast<int32>( listIndexByte.size() ), indexDigest._arrByte );
    const PackIndexTrust trust{ provider, indexDigest };
    PackReader reader;
    SW_REQUIRE_TRUE( reader.open( DiskContentFileSource{}, packPath, &trust ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( reader.readFile( entryPath, ByteRange::whole(), bytes ) );
    SW_EXPECT_TRUE( StringUtil::viewBytes( bytes ) == payload );
    reader.close();
    SW_EXPECT_TRUE( FileUtil::removeFile( packPath ).has_value() );
}

// 차이는 런타임 팩 조회처럼 대소문자만 다른 경로를 한 경로로 본다. 한 목록에 대소문자만 다른 경로가 둘이면 같은 해시 항목 둘이 되므로 오류다.
SW_TEST_CASE( PackPatchTest, DeltaFoldsPathCase )
{
    PackDelta delta;
    SW_REQUIRE_TRUE( PackDelta::tryCompute( { { "game/Data/A.xml", 1 } }, { { "game/data/a.xml", 1 }, { "game/data/b.xml", 2 } }, delta ) );
    SW_EXPECT_TRUE( delta._listChangedPath == ( vector<string>{ "game/data/b.xml" } ) );
    SW_EXPECT_TRUE( delta._listRemovedPath.empty() );

    SW_EXPECT_LOG( "PackPatch.PackBuildRecordLists" );
    SW_EXPECT_FALSE( PackDelta::tryCompute( {}, { { "game/data/A.xml", 1 }, { "game/data/a.xml", 2 } }, delta ) );
}

// 서명이 지면 목록은 그대로다. 요약만 있고 서명 없는 꼴(읽기가 거절하는 모양)로 바뀌지 않는다.
SW_TEST_CASE( PackPatchTest, FailedSignLeavesManifestUnchanged )
{
    SW_EXPECT_LOG( "PackPatch.PackPatchCouldNot" );
    test::FakeNetSecurityProvider provider; // 가짜 제공자의 서명은 늘 진다
    PackPatchManifest             manifest;
    manifest._fromBuild    = "1";
    manifest._toBuild      = "2";
    manifest._packFileName = "patch_2.pack";
    PackDigest digest{};
    digest._arrByte[0] = 1;
    SW_EXPECT_FALSE( PackPatchManifest::sign( provider, "not a key", digest, manifest ) );
    SW_EXPECT_TRUE( manifest._indexSHA256Hex.empty() && manifest._signatureHex.empty() );
    SW_EXPECT_TRUE( PackPatchManifestTestAccess::validateSignatureText( manifest, "test" ) );
}

SW_TEST_FILE_END()

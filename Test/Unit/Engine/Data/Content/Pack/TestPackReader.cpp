#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"

#include "Engine/Data/Content/Pack/PackReader.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/Pack/PackTestUtil.h"
#include "Unit/Foundation/AsyncFile/AsyncFileIOSubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestPackReader )

using namespace sw;

namespace
{
    /** @struct PackReaderTestAccess @brief `PackReader` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PackReaderTestAccess
    {
        static constexpr const utf8* kFileMutexField = "_fileMutex";
        static constexpr const utf8* kFileField = "_file";

        static bool isOpen( const PackReader& self )
        {
            ScopedLock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kFileMutexField ) ) };
            return test::ReflectedFieldRead::readReference<AsyncFileHandle>( self, kFileField ).isValid();
        }
    };

    /**
     * @brief 무압축 형식 3 팩을 바이트로 직접 짓습니다. 필드를 망가뜨려 손상 입력을 만듭니다.
     * @details `add` 는 항목을 모으기만 하고 `finalize` 가 경로 해시 순으로 세워 FAT · 블록 표 · 페이로드 · 풀을 짓는다(쓰는 쪽과 같은 규칙).
     *          망가뜨리는 테스트는 `finalize` 뒤의 칸을 바꾸므로 항목 번호는 해시 순서다 — 경로는 `getPath` 로 찾는다.
     */
    struct PackImage
    {
        PackHeader                        _header{};
        vector<PackFileEntryOnDisk>       _listEntry;
        vector<PackBlockEntryOnDisk>      _listBlock;
        vector<uint8>                     _listData;
        string                            _pool;
        vector<pair<string, string>> _listAdded;

        explicit PackImage( string_view domain = "game/test" )
        {
            _header._magic         = kPackFormat._tag;
            _header._formatVersion   = kPackFormat._version;
            _header._sectorAlignment = kPackSectorAlignment;
            _header._flags           = static_cast<uint16>( PackFlag::HasStringPool ) | static_cast<uint16>( PackFlag::HasCRC32 );
            _header._blockSize     = kPackMinBlockSize;
            _pool.assign( domain );
            _pool.push_back( '\0' );
        }

        void add( string_view path, string_view content ) { _listAdded.emplace_back( string{ path }, string{ content } ); }

        /** @brief 모은 항목으로 구역을 짓고 머리를 채웁니다. 망가뜨리기 전에 부릅니다. */
        void finalize()
        {
            VectorUtil::sort( _listAdded, []( const pair<string, string>& left, const pair<string, string>& right )
            { return Hash::compute( left.first, TextCase::IgnoreCase ) < Hash::compute( right.first, TextCase::IgnoreCase ); } );
            for ( const pair<string, string>& added : _listAdded )
            {
                PackFileEntryOnDisk entry;
                entry._pathHash = Hash::compute( added.first, TextCase::IgnoreCase );
                SW_REQUIRE_TRUE( entry.trySetPlacement( _listData.size(), PackEntryStorage::Blocks ) );
                entry._compressedSize   = static_cast<uint32>( added.second.size() );
                entry._uncompressedSize = static_cast<uint32>( added.second.size() );
                entry._firstBlock       = static_cast<uint32>( _listBlock.size() );
                entry._stringPoolOffset = static_cast<uint32>( _pool.size() );
                for ( size_t offset = 0; offset < added.second.size(); offset += kPackMinBlockSize )
                {
                    const size_t size = added.second.size() - offset < kPackMinBlockSize ? added.second.size() - offset : kPackMinBlockSize;
                    _listBlock.push_back( { static_cast<uint32>( offset + size ), Hash::compute<HashAlgorithm::CRC32>( added.second.data() + offset, size ) } );
                }
                _listEntry.push_back( entry );
                _pool.append( added.first );
                _pool.push_back( '\0' );
                _listData.insert( _listData.end(), added.second.begin(), added.second.end() );
            }
            _header._fileCount        = static_cast<uint32>( _listEntry.size() );
            _header._totalDataSize    = _listData.size();
            _header._indexOffset      = _listData.size();
            _header._indexSize        = _listEntry.size() * sizeof( PackFileEntryOnDisk );
            _header._blockTableOffset = _header._indexOffset + _header._indexSize;
            _header._blockCount       = static_cast<uint32>( _listBlock.size() );
            _header._stringPoolOffset = _header._blockTableOffset + _listBlock.size() * sizeof( PackBlockEntryOnDisk );
            _header._stringPoolSize   = _pool.size();
        }

        /** @brief `finalize` 뒤 항목 @p index 의 경로입니다. */
        string getPath( size_t index ) const { return string{ _pool.c_str() + _listEntry[index]._stringPoolOffset }; }

        void write( const AbsolutePath& path ) const
        {
            vector<uint8> bytes;
            const auto    append = [&bytes]( const void* pData, size_t size )
            {
                const uint8* pByte = static_cast<const uint8*>( pData );
                bytes.insert( bytes.end(), pByte, pByte + size );
            };
            append( _listData.data(), _listData.size() );
            append( _listEntry.data(), _listEntry.size() * sizeof( PackFileEntryOnDisk ) );
            append( _listBlock.data(), _listBlock.size() * sizeof( PackBlockEntryOnDisk ) );
            append( _pool.data(), _pool.size() );
            append( &_header, sizeof( PackHeader ) );
            SW_REQUIRE_TRUE( FileUtil::writeFile( path, bytes.data(), bytes.size() ).has_value() );
        }
    };

    /** @brief 임시 팩 파일 하나입니다. 끝나면 지웁니다. */
    struct PackTestFile
    {
        AbsolutePath _path;

        PackTestFile()
            : _path{ test::TestRunner::makeScratchPath( "SwPackReaderTest.pack" ) }
        {
        }
        ~PackTestFile() { (void)FileUtil::removeFile( _path ); }

        /** @brief @p image 를 쓰고 여는 결과를 돌려줍니다. */
        bool open( const PackImage& image, PackReader& reader ) const
        {
            image.write( _path );
            return reader.open( DiskContentFileSource{}, _path );
        }
    };

    struct PackReaderTestUtil
    {
        static PackImage makeValidImage( string_view domain = "game/test" )
        {
            PackImage image( domain );
            image.add( "maps/town.xml", "<Town/>" );
            image.add( "maps/deep/cave.xml", "<Cave/>" );
            image.add( "top.txt", "hello" );
            image.finalize();
            return image;
        }
    };
    using Util = PackReaderTestUtil;
} // namespace

// ---------------------------------------------------------------------- 읽기

SW_TEST_CASE( PackReaderTest, ReadsEntriesAndHeader )
{
    const PackTestFile file;
    PackReader         reader;
    SW_REQUIRE_TRUE( file.open( Util::makeValidImage(), reader ) );
    SW_EXPECT_TRUE( PackReaderTestAccess::isOpen( reader ) );
    SW_EXPECT_EQUAL( 3u, reader.getFileCount() );
    SW_EXPECT_TRUE( reader.getMountDomain() == "game/test" );
    SW_EXPECT_TRUE( reader.hasFile( "maps/town.xml" ) );
    SW_EXPECT_FALSE( reader.hasFile( "maps/nope.xml" ) );

    string text;
    SW_REQUIRE_TRUE( reader.readTextFile( "maps/deep/cave.xml", text ) );
    SW_EXPECT_TRUE( text == "<Cave/>" );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( reader.readFile( "top.txt", ByteRange::whole(), bytes ) );
    SW_EXPECT_EQUAL( size_t{ 5 }, bytes.size() );
    SW_EXPECT_FALSE( reader.readFile( "maps/nope.xml", ByteRange::whole(), bytes ) );

    PackFileEntry entry;
    SW_REQUIRE_TRUE( reader.tryGetFileEntry( "top.txt", entry ) );
    SW_EXPECT_TRUE( entry._relativePath == "top.txt" );

    reader.close();
    SW_EXPECT_FALSE( PackReaderTestAccess::isOpen( reader ) );
    SW_EXPECT_FALSE( reader.hasFile( "top.txt" ) );
    SW_EXPECT_TRUE( reader.getMountDomain().empty() );
}

SW_TEST_CASE( PackReaderTest, TextFilesLoseTheirByteOrderMark )
{
    PackImage image;
    image.add( "bom.txt", "\xEF\xBB\xBFtext" );
    image.finalize();
    const PackTestFile file;
    PackReader         reader;
    SW_REQUIRE_TRUE( file.open( image, reader ) );
    string text;
    SW_REQUIRE_TRUE( reader.readTextFile( "bom.txt", text ) );
    SW_EXPECT_TRUE( text == "text" );
}

// 폴더 나열은 그 폴더의 항목만이고 대소문자를 보지 않는다. 아래 폴더는 들지 않는다.
SW_TEST_CASE( PackReaderTest, FolderListingHoldsOnlyItsOwnEntries )
{
    const PackTestFile file;
    PackReader         reader;
    SW_REQUIRE_TRUE( file.open( Util::makeValidImage(), reader ) );
    vector<string> listPath;
    reader.collectFolderEntries( "MAPS", listPath );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPath.size() );
    SW_EXPECT_TRUE( listPath[0] == "maps/town.xml" );
    listPath.clear();
    reader.collectFolderEntries( "", listPath );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPath.size() );
    SW_EXPECT_TRUE( listPath[0] == "top.txt" );
    listPath.clear();
    reader.collectFolderEntries( "nowhere", listPath );
    SW_EXPECT_TRUE( listPath.empty() );
    reader.collectAllEntryPaths( listPath );
    SW_EXPECT_EQUAL( size_t{ 3 }, listPath.size() );
}

SW_TEST_CASE( PackReaderTest, EmptyPackStillHasItsDomain )
{
    PackImage image;
    image.finalize();
    const PackTestFile file;
    PackReader         reader;
    SW_REQUIRE_TRUE( file.open( image, reader ) );
    SW_EXPECT_EQUAL( 0u, reader.getFileCount() );
    SW_EXPECT_TRUE( reader.getMountDomain() == "game/test" );
}

SW_TEST_CASE( PackReaderTest, MovedReaderKeepsTheFile )
{
    const PackTestFile file;
    PackReader         reader;
    SW_REQUIRE_TRUE( file.open( Util::makeValidImage(), reader ) );
    PackReader moved = std::move( reader );
    SW_EXPECT_TRUE( moved.hasFile( "top.txt" ) );
    vector<uint8> bytes;
    SW_EXPECT_TRUE( moved.readFile( "top.txt", ByteRange::whole(), bytes ) );
}

// 옮겨진 쪽은 닫힌 리더와 같다. 헤더 사본(항목 수 · DLC id)이 옛 팩 값으로 남지 않는다.
SW_TEST_CASE( PackReaderTest, MovedFromReaderIsClosed )
{
    const PackTestFile file;
    PackImage          image = Util::makeValidImage( "dlc/test" ); // AppID 는 DLC 팩만 갖는다
    image._header._dlcAppID  = 7;
    PackReader reader;
    SW_REQUIRE_TRUE( file.open( image, reader ) );
    PackReader moved = std::move( reader );
    SW_EXPECT_EQUAL( 3u, moved.getFileCount() );
    SW_EXPECT_FALSE( PackReaderTestAccess::isOpen( reader ) ); // NOLINT(bugprone-use-after-move) 옮겨진 쪽의 상태가 이 테스트의 대상이다
    SW_EXPECT_EQUAL( 0u, reader.getFileCount() );
    SW_EXPECT_EQUAL( 0u, reader.getDLCAppID() );
    SW_EXPECT_EQUAL( 0u, reader.getHeader()._fileCount );
    SW_EXPECT_TRUE( reader.getMountDomain().empty() );
    SW_EXPECT_FALSE( reader.hasFile( "top.txt" ) );

    PackReader assigned;
    assigned = std::move( moved );
    SW_EXPECT_EQUAL( 0u, moved.getFileCount() ); // NOLINT(bugprone-use-after-move) 옮겨진 쪽의 상태가 이 테스트의 대상이다
    SW_EXPECT_EQUAL( 7u, assigned.getDLCAppID() );
}

SW_TEST_CASE( PackReaderTest, OpeningAgainReplacesTheOldContents )
{
    const PackTestFile file;
    PackReader         reader;
    SW_REQUIRE_TRUE( file.open( Util::makeValidImage(), reader ) );
    PackImage other( "game/other" );
    other.add( "only.txt", "x" );
    other.finalize();
    SW_REQUIRE_TRUE( file.open( other, reader ) );
    SW_EXPECT_FALSE( reader.hasFile( "top.txt" ) );
    SW_EXPECT_TRUE( reader.hasFile( "only.txt" ) );
    SW_EXPECT_TRUE( reader.getMountDomain() == "game/other" );
}

// ---------------------------------------------------------------------- 손상된 머리

SW_TEST_CASE( PackReaderTest, MissingFileIsAnError )
{
    SW_EXPECT_LOG( "PackReader.FailedOpenPack" );
    PackReader reader;
    SW_EXPECT_FALSE( reader.open( DiskContentFileSource{}, test::TestRunner::makeScratchPath( "SwNoSuchPack.pack" ) ) );
    SW_EXPECT_FALSE( reader.open( DiskContentFileSource{}, DiskPath{} ) );
    SW_EXPECT_FALSE( PackReaderTestAccess::isOpen( reader ) );
}

/** @brief [PackReaderTest] AppID 는 DLC 팩(`dlc/<이름>`)에만 있고 꼭 있다 — 빠진 DLC 팩과 AppID 를 적은 본편 · 개발 전용 팩은 열지 않는다 */
SW_TEST_CASE( PackReaderTest, DLCAppIDMustMatchTheDomain )
{
    SW_EXPECT_LOG( "PackReader.DLCAppIDMismatch" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    struct Param
    {
        string_view _domain;
        uint32      _dlcAppID;
        bool        _bOpen;
    };
    const PackTestFile file;
    for ( const Param& param : { Param{ "dlc/test", 7, true }, Param{ "dlc/test", 0, false }, Param{ "DLC/Test", 0, false }, Param{ "game", 7, false }, Param{ "dev/dlc/test", 0, true }, Param{ "dev/dlc/test", 7, false } } )
    {
        PackImage image         = Util::makeValidImage( param._domain );
        image._header._dlcAppID = param._dlcAppID;
        PackReader reader;
        SW_EXPECT_EQUAL( param._bOpen, file.open( image, reader ) );
        SW_EXPECT_EQUAL( param._bOpen, PackReaderTestAccess::isOpen( reader ) );
    }
}

SW_TEST_CASE( PackReaderTest, WrongMagicAndVersionAreRefused )
{
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_LOG( "Format.HeadRefused" );
    const PackTestFile file;
    PackReader         reader;
    PackImage          image = Util::makeValidImage();
    image._header._magic     = 0x12345678u;
    SW_EXPECT_FALSE( file.open( image, reader ) );
    SW_EXPECT_FALSE( PackReaderTestAccess::isOpen( reader ) );
    image                        = Util::makeValidImage();
    image._header._formatVersion = kPackFormat._version + 1;
    SW_EXPECT_FALSE( file.open( image, reader ) );
}

// 풀 방법이 없으므로 평문으로 풀지 않고 거절한다.
SW_TEST_CASE( PackReaderTest, EncryptedPacksAreRefused )
{
    SW_EXPECT_LOG( "PackReader.EncryptedPacksNotSupported" );
    const PackTestFile file;
    PackReader         reader;
    PackImage          image = Util::makeValidImage();
    image._header._flags     = static_cast<uint16>( image._header._flags | static_cast<uint16>( PackFlag::Encrypted ) );
    SW_EXPECT_FALSE( file.open( image, reader ) );
}

// 모르는 압축 방식인 팩은 열 때 거절한다. 열어 두면 항목마다 읽을 때 진다.
SW_TEST_CASE( PackReaderTest, UnknownCompressionTypeIsRefused )
{
    SW_EXPECT_LOG( "PackReader.UnknownCompressionType" );
    const PackTestFile file;
    PackReader         reader;
    PackImage          image      = Util::makeValidImage();
    image._header._compressionType = 7; // `CompressionCodecType` 에 없는 값
    SW_EXPECT_FALSE( file.open( image, reader ) );
    SW_EXPECT_FALSE( PackReaderTestAccess::isOpen( reader ) );
}

// 쓰는 쪽이 적는 섹터 경계 · 페이로드 구역 크기도 읽는 쪽이 본다. 항목은 페이로드 구역(`_totalDataSize`) 안이어야 한다.
SW_TEST_CASE( PackReaderTest, SectorAlignmentAndPayloadRegionAreChecked )
{
    SW_EXPECT_LOG( "PackReader.PayloadRegionInvalid" );
    SW_EXPECT_LOG( "PackReader.PayloadRegionInvalid" );
    SW_EXPECT_LOG( "PackReader.PackEntryPayloadLies" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    const PackTestFile file;
    PackReader         reader;

    PackImage wrongSector                = Util::makeValidImage();
    wrongSector._header._sectorAlignment = 512;
    SW_EXPECT_FALSE( file.open( wrongSector, reader ) );

    PackImage payloadPastIndex              = Util::makeValidImage();
    payloadPastIndex._header._totalDataSize = payloadPastIndex._header._indexOffset + 1;
    SW_EXPECT_FALSE( file.open( payloadPastIndex, reader ) );

    PackImage shortPayload              = Util::makeValidImage();
    shortPayload._header._totalDataSize = shortPayload._header._totalDataSize - 1; // 마지막 항목이 구역 밖으로 나간다
    SW_EXPECT_FALSE( file.open( shortPayload, reader ) );
    SW_EXPECT_FALSE( PackReaderTestAccess::isOpen( reader ) );
}

SW_TEST_CASE( PackReaderTest, ShortFileIsRefused )
{
    SW_EXPECT_LOG( "PackReader.CorruptedPackHeader" );
    const PackTestFile file;
    const uint8        arrShort[4] = { 1, 2, 3, 4 };
    SW_REQUIRE_TRUE( FileUtil::writeFile( file._path, arrShort, sizeof( arrShort ) ).has_value() );
    PackReader reader;
    SW_EXPECT_FALSE( reader.open( DiskContentFileSource{}, file._path ) );
}

// 머리가 말하는 크기를 믿고 할당하지 않는다.
SW_TEST_CASE( PackReaderTest, HeaderGeometryIsChecked )
{
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    SW_EXPECT_LOG( "PackReader.PackIndexSizeDisagrees" );
    SW_EXPECT_LOG( "PackReader.PackIndexTableLies" );
    SW_EXPECT_LOG( "PackReader.PackStringPoolLies" );
    SW_EXPECT_LOG( "PackReader.PackNoEntryPath" );
    const PackTestFile file;
    PackReader         reader;

    PackImage disagrees          = Util::makeValidImage();
    disagrees._header._indexSize = 7;
    SW_EXPECT_FALSE( file.open( disagrees, reader ) );

    PackImage outsideIndex          = Util::makeValidImage();
    outsideIndex._header._fileCount = 1000000;
    outsideIndex._header._indexSize = 1000000ull * sizeof( PackFileEntryOnDisk );
    SW_EXPECT_FALSE( file.open( outsideIndex, reader ) );

    PackImage overflowIndex            = Util::makeValidImage();
    overflowIndex._header._indexOffset = ~0ull - 8; // `offset + size` 가 넘친다
    SW_EXPECT_FALSE( file.open( overflowIndex, reader ) );

    PackImage outsidePool               = Util::makeValidImage();
    outsidePool._header._stringPoolSize = 1ull << 40;
    SW_EXPECT_FALSE( file.open( outsidePool, reader ) );

    PackImage noPool      = Util::makeValidImage();
    noPool._header._flags = static_cast<uint16>( PackFlag::HasCRC32 );
    SW_EXPECT_FALSE( file.open( noPool, reader ) );
    SW_EXPECT_FALSE( PackReaderTestAccess::isOpen( reader ) );
}

SW_TEST_CASE( PackReaderTest, PoolWithoutADomainIsRefused )
{
    SW_EXPECT_LOG( "PackReader.PackNoMountDomain" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    PackImage image;
    image._pool = "no terminator";
    image.finalize();
    const PackTestFile file;
    PackReader         reader;
    SW_EXPECT_FALSE( file.open( image, reader ) );
}

// ---------------------------------------------------------------------- 손상된 항목

// 손상된 32 바이트 항목 하나가 4 GB 할당 요청이 되면 안 된다.
SW_TEST_CASE( PackReaderTest, EntryPayloadMustLieInsideTheFile )
{
    SW_EXPECT_LOG( "PackReader.PackEntryPayloadLies" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    const PackTestFile file;
    PackReader         reader;
    PackImage          farOffset = Util::makeValidImage();
    SW_REQUIRE_TRUE( farOffset._listEntry[0].trySetPlacement( 1ull << 40, PackEntryStorage::Blocks ) );
    SW_EXPECT_FALSE( file.open( farOffset, reader ) );

    PackImage hugeSize                       = Util::makeValidImage();
    hugeSize._listEntry[0]._compressedSize   = 0xFFFFFFFFu;
    hugeSize._listEntry[0]._uncompressedSize = 0xFFFFFFFFu;
    SW_EXPECT_FALSE( file.open( hugeSize, reader ) );
}

// 블록 줄은 항목 크기 · 앞 항목의 줄과 맞아야 한다 — 읽기가 블록 표의 자리를 그대로 믿는다.
SW_TEST_CASE( PackReaderTest, BlocksMustMatchTheEntry )
{
    SW_EXPECT_LOG( "PackReader.PackEntryBlocksDisagree" );
    SW_EXPECT_LOG( "PackReader.PackBlockTableDisagrees" );
    SW_EXPECT_LOG( "PackReader.PackBlockSizeInvalid" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    const PackTestFile file;
    PackReader         reader;
    PackImage          biggerRaw              = Util::makeValidImage();
    biggerRaw._listEntry[0]._uncompressedSize = 0x00100000u; // 블록 줄이 모자란다
    SW_EXPECT_FALSE( file.open( biggerRaw, reader ) );

    PackImage skipped                 = Util::makeValidImage();
    skipped._listEntry[1]._firstBlock = 0; // 앞 항목의 줄과 겹친다
    SW_EXPECT_FALSE( file.open( skipped, reader ) );

    PackImage spareBlock = Util::makeValidImage();
    spareBlock._listBlock.push_back( { 1u, 0u } );
    spareBlock._header._blockCount = static_cast<uint32>( spareBlock._listBlock.size() );
    spareBlock._header._stringPoolOffset += sizeof( PackBlockEntryOnDisk );
    SW_EXPECT_FALSE( file.open( spareBlock, reader ) );

    PackImage oddBlockSize          = Util::makeValidImage();
    oddBlockSize._header._blockSize = kPackMinBlockSize + 1;
    SW_EXPECT_FALSE( file.open( oddBlockSize, reader ) );
}

// 선언한 원본 크기가 블록 수를 바꾸지 않을 만큼만 틀리면 열기는 지나므로, 읽기가 블록마다 실제로 나온 크기와 견줘 거절해야 한다.
// 모드 팩 검사(`ModSession::validatePack`)가 이 선언 크기의 합으로 상한을 본다.
SW_TEST_CASE( PackReaderTest, DeclaredSizeMustMatchTheUnpackedBytes )
{
    SW_EXPECT_LOG( "PackReader.OriginalSizeEntryExceeds" );
    const PackTestFile file;
    for ( const int32 delta : { 1, -1 } )
    {
        PackReader reader;
        PackImage  image = Util::makeValidImage();
        image._listEntry[0]._uncompressedSize += static_cast<uint32>( delta );
        SW_REQUIRE_TRUE( file.open( image, reader ) );
        vector<uint8> bytes;
        SW_EXPECT_FALSE( reader.readFile( image.getPath( 0 ), ByteRange::whole(), bytes ) );
        SW_EXPECT_TRUE( bytes.empty() );
    }
}

SW_TEST_CASE( PackReaderTest, EntryPathMustLieInThePoolAndMatchItsHash )
{
    SW_EXPECT_LOG( "PackReader.PackEntryPathLies" );
    SW_EXPECT_LOG( "PackReader.PackEntryPathDoes" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    const PackTestFile file;
    PackReader         reader;
    PackImage          outside              = Util::makeValidImage();
    outside._listEntry[0]._stringPoolOffset = 0xFFFFFFF0u;
    SW_EXPECT_FALSE( file.open( outside, reader ) );

    PackImage wrongHash = Util::makeValidImage();
    wrongHash._listEntry[0]._pathHash ^= 1u;
    SW_EXPECT_FALSE( file.open( wrongHash, reader ) );
}

// 체크섬이 다른 항목은 내주지 않는다. 저장된 값을 0 으로 지워도 검사가 꺼지지 않는다.
SW_TEST_CASE( PackReaderTest, CorruptedPayloadFailsTheChecksum )
{
    SW_EXPECT_LOG( "PackReader.CRC32ChecksumMismatchPack" );
    const PackTestFile file;
    PackReader         reader;
    PackImage          image = Util::makeValidImage();
    image._listData[0] ^= 0xFFu; // 해시 순 첫 항목의 첫 바이트
    SW_REQUIRE_TRUE( file.open( image, reader ) );
    vector<uint8> bytes;
    SW_EXPECT_FALSE( reader.readFile( image.getPath( 0 ), ByteRange::whole(), bytes ) );
    SW_EXPECT_TRUE( bytes.empty() );
    SW_EXPECT_TRUE( reader.readFile( image.getPath( 1 ), ByteRange::whole(), bytes ) ); // 다른 항목은 읽힌다

    PackImage zeroed            = Util::makeValidImage();
    zeroed._listBlock[0]._crc32 = 0;
    SW_REQUIRE_TRUE( file.open( zeroed, reader ) );
    SW_EXPECT_FALSE( reader.readFile( zeroed.getPath( 0 ), ByteRange::whole(), bytes ) );
}

SW_TEST_CASE( PackReaderTest, ChecksumIsOptionalByFlag )
{
    const PackTestFile file;
    PackReader         reader;
    PackImage          image = Util::makeValidImage();
    image._header._flags     = static_cast<uint16>( PackFlag::HasStringPool );
    image._listData[0] ^= 0xFFu;
    SW_REQUIRE_TRUE( file.open( image, reader ) );
    vector<uint8> bytes;
    SW_EXPECT_TRUE( reader.readFile( image.getPath( 0 ), ByteRange::whole(), bytes ) );
}

// ---------------------------------------------------------------------- 정렬 배열 색인 · 범위 읽기

// 리더는 FAT 을 그대로 들고 이진 탐색한다 — 경로 해시 오름차순이 아니거나 같은 해시가 둘이면 열지 않는다.
SW_TEST_CASE( PackReaderTest, UnsortedIndexIsRefused )
{
    SW_EXPECT_LOG( "PackReader.UnsortedIndex" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    const PackTestFile file;
    PackReader         reader;
    PackImage          swapped = Util::makeValidImage();
    std::swap( swapped._listEntry[0], swapped._listEntry[1] );
    SW_EXPECT_FALSE( file.open( swapped, reader ) );
    SW_EXPECT_FALSE( PackReaderTestAccess::isOpen( reader ) );

    PackImage duplicated               = Util::makeValidImage();
    duplicated._listEntry[1]._pathHash = duplicated._listEntry[0]._pathHash;
    SW_EXPECT_FALSE( file.open( duplicated, reader ) );
}

// 범위 읽기는 걸친 블록만 읽어 풀고, 결과는 통째 읽기에서 같은 범위를 자른 것과 같다. 항목 밖 범위는 오류다.
SW_TEST_CASE( PackReaderTest, RangeReadEqualsTheSameSliceOfAWholeRead )
{
    const AbsolutePath packPath  = test::TestRunner::makeScratchPath( "SwPackReaderRange.pack" );
    const uint32       blockSize = PackTestUtil::kBlockSize;
    vector<uint8>      content( 4 * blockSize + 777 );
    for ( size_t index = 0; index < content.size(); ++index )
    {
        content[index] = static_cast<uint8>( index < content.size() / 2 ? ( index * 31 ) ^ ( index >> 9 ) : index / 4096 );
    }
    vector<pair<string, vector<uint8>>> listEntry;
    listEntry.emplace_back( "textures/mips.dds", content );
    listEntry.emplace_back( "small.txt", vector<uint8>{ 'h', 'i' } );
    SW_REQUIRE_TRUE( PackTestUtil::writePack( packPath, PackTestUtil::makeDesc( "game/test", CompressionCodecType::Zlib ), listEntry ) );

    PackReader reader;
    SW_REQUIRE_TRUE( reader.open( DiskContentFileSource{}, packPath ) );
    const uint64  pathHash = Hash::compute( string_view( "textures/mips.dds" ), TextCase::IgnoreCase );
    vector<uint8> whole;
    SW_REQUIRE_TRUE( reader.readFile( pathHash, ByteRange::whole(), whole ) );
    SW_REQUIRE_TRUE( whole == content );

    const uint32                    size       = static_cast<uint32>( content.size() );
    const pair<uint32, uint32> arrRange[] = {
        {                0,             1},
        {                0,     blockSize},
        {    blockSize - 1,             2},
        {        blockSize,     blockSize},
        {              100, 3 * blockSize},
        {         size - 7,             7},
        {             size,             0},
        {                0,          size},
        {2 * blockSize + 5,             0},
    };
    for ( const pair<uint32, uint32>& range : arrRange )
    {
        vector<uint8> slice;
        SW_REQUIRE_TRUE( reader.readFile( pathHash, ByteRange{ range.first, range.second }, slice ) );
        SW_EXPECT_TRUE( slice == vector<uint8>( whole.begin() + range.first, whole.begin() + range.first + range.second ) );
    }

    SW_EXPECT_LOG( "PackReader.RangeOutsideEntry" );
    vector<uint8> outside;
    SW_EXPECT_FALSE( reader.readFile( pathHash, ByteRange{ size - 1, 2 }, outside ) );
    SW_EXPECT_FALSE( reader.readFile( pathHash, ByteRange{ uint64{ size } + 1, 0 }, outside ) );
    SW_EXPECT_FALSE( reader.readFile( Hash::compute( string_view( "nope.dds" ), TextCase::IgnoreCase ), ByteRange{ 0, 1 }, outside ) );
    // 끝까지(`kToEnd`)는 시작이 항목 안일 때만 된다. 경로 입구도 같은 판정을 탄다.
    SW_EXPECT_FALSE( reader.readFile( pathHash, ByteRange{ uint64{ size } + 1, ByteRange::kToEnd }, outside ) );
    SW_EXPECT_FALSE( reader.readFile( "textures/mips.dds", ByteRange{ size - 1, 2 }, outside ) );
    SW_EXPECT_TRUE( outside.empty() );
    vector<uint8> tail;
    SW_REQUIRE_TRUE( reader.readFile( "textures/mips.dds", ByteRange{ blockSize + 3, ByteRange::kToEnd }, tail ) );
    SW_EXPECT_TRUE( tail == vector<uint8>( whole.begin() + blockSize + 3, whole.end() ) );
    SW_REQUIRE_TRUE( reader.readFile( "textures/mips.dds", ByteRange{ size, ByteRange::kToEnd }, tail ) );
    SW_EXPECT_TRUE( tail.empty() );
    reader.close();
    SW_EXPECT_TRUE( FileUtil::removeFile( packPath ).has_value() );
}

// 블록 하나가 망가지면 그 블록에 걸친 읽기만 거절한다 — 다른 블록의 범위 읽기는 된다.
SW_TEST_CASE( PackReaderTest, CorruptBlockIsRefused )
{
    SW_EXPECT_LOG( "PackReader.CRC32ChecksumMismatchPack" );
    string content( 3 * kPackMinBlockSize + 10, 'a' );
    for ( size_t index = 0; index < content.size(); ++index )
    {
        content[index] = static_cast<utf8>( 'a' + index % 26 );
    }
    PackImage image;
    image.add( "big.bin", content );
    image.finalize();
    image._listData[2 * kPackMinBlockSize + 5] ^= 0x5Au; // 블록 2 안
    const PackTestFile file;
    PackReader         reader;
    SW_REQUIRE_TRUE( file.open( image, reader ) );
    const uint64  pathHash = Hash::compute( string_view( "big.bin" ), TextCase::IgnoreCase );
    vector<uint8> bytes;
    SW_EXPECT_FALSE( reader.readFile( pathHash, ByteRange::whole(), bytes ) );
    SW_EXPECT_TRUE( bytes.empty() );
    SW_EXPECT_FALSE( reader.readFile( pathHash, ByteRange{ uint64{ 2 } * kPackMinBlockSize, 1 }, bytes ) );
    SW_EXPECT_FALSE( reader.readFile( pathHash, ByteRange{ kPackMinBlockSize, uint64{ 2 } * kPackMinBlockSize }, bytes ) ); // 블록 1 · 2 에 걸친다
    SW_REQUIRE_TRUE( reader.readFile( pathHash, ByteRange{ 10, kPackMinBlockSize }, bytes ) );                              // 블록 0 · 1
    SW_EXPECT_TRUE( bytes.size() == kPackMinBlockSize && bytes[0] == static_cast<uint8>( content[10] ) );
    SW_EXPECT_TRUE( reader.readFile( pathHash, ByteRange{ uint64{ 3 } * kPackMinBlockSize, 10 }, bytes ) ); // 블록 3
}

// ---------------------------------------------------------------------- 항목 저장 방식

// `Stored` 항목은 팩 코덱과 상관없이 블록의 저장 바이트가 원본이다 — 범위 읽기가 풀기 없이 같은 구간을 준다. 같은 팩의 `Blocks` 항목은 그대로 풀린다.
SW_TEST_CASE( PackReaderTest, StoredEntryRangeReadReturnsTheSameSpan )
{
    const AbsolutePath packPath  = test::TestRunner::makeScratchPath( "SwPackReaderStored.pack" );
    const uint32       blockSize = PackTestUtil::kBlockSize;
    vector<uint8>      stored( 2 * blockSize + 321 );
    for ( size_t index = 0; index < stored.size(); ++index )
    {
        stored[index] = static_cast<uint8>( ( index * 131 ) ^ ( index >> 7 ) );
    }
    const vector<uint8> compressed( size_t{ 3 } * blockSize, uint8{ 'z' } );
    const string        storedPath     = "textures/rock.dds";
    const string        compressedPath = "data/level.xml";
    const bool          bStoredFirst   = PackStreamWriter::makePathHash( storedPath ) < PackStreamWriter::makePathHash( compressedPath );
    PackStreamWriter    writer;
    SW_REQUIRE_TRUE( writer.open( packPath, PackTestUtil::makeDesc( "game/test", CompressionCodecType::Zlib ) ).has_value() );
    for ( uint32 order = 0; order < 2; ++order )
    {
        const bool bStored = ( order == 0 ) == bStoredFirst;
        SW_REQUIRE_TRUE( writer.append( bStored ? storedPath : compressedPath, bStored ? PackEntryStorage::Stored : PackEntryStorage::Blocks, bStored ? stored : compressed ).has_value() );
    }
    SW_REQUIRE_TRUE( writer.close().has_value() );

    PackReader reader;
    SW_REQUIRE_TRUE( reader.open( DiskContentFileSource{}, packPath ) );
    PackFileEntry entry;
    SW_REQUIRE_TRUE( reader.tryGetFileEntry( storedPath, entry ) );
    SW_EXPECT_TRUE( entry._storage == PackEntryStorage::Stored );
    SW_EXPECT_EQUAL( entry._uncompressedSize, entry._compressedSize ); // 압축하지 않았다
    SW_REQUIRE_TRUE( reader.tryGetFileEntry( compressedPath, entry ) );
    SW_EXPECT_TRUE( entry._storage == PackEntryStorage::Blocks && entry._compressedSize < entry._uncompressedSize );

    const uint64  storedHash = Hash::compute( storedPath, TextCase::IgnoreCase );
    vector<uint8> whole;
    SW_REQUIRE_TRUE( reader.readFile( storedHash, ByteRange::whole(), whole ) );
    SW_REQUIRE_TRUE( whole == stored );
    const pair<uint32, uint32> arrRange[] = {
        {                                       0,       128},
        {                           blockSize - 3,         6},
        {                          blockSize + 10, blockSize},
        {static_cast<uint32>( stored.size() ) - 9,         9}
    };
    for ( const pair<uint32, uint32>& range : arrRange )
    {
        vector<uint8> slice;
        SW_REQUIRE_TRUE( reader.readFile( storedHash, ByteRange{ range.first, range.second }, slice ) );
        SW_EXPECT_TRUE( slice == vector<uint8>( stored.begin() + range.first, stored.begin() + range.first + range.second ) );
    }
    SW_REQUIRE_TRUE( reader.readFile( compressedPath, ByteRange::whole(), whole ) );
    SW_EXPECT_TRUE( whole == compressed );
    // 압축(`Blocks`) 항목의 구간은 걸친 블록을 풀어 자른다. 거절하지 않는다.
    vector<uint8> compressedSlice;
    SW_REQUIRE_TRUE( reader.readFile( compressedPath, ByteRange{ blockSize - 2, blockSize + 4 }, compressedSlice ) );
    SW_EXPECT_TRUE( compressedSlice == vector<uint8>( compressed.begin() + blockSize - 2, compressed.begin() + 2 * blockSize + 2 ) );
    reader.close();
    SW_EXPECT_TRUE( FileUtil::removeFile( packPath ).has_value() );
}

// 저장 방식은 디스크 값이다 — 모르는 값의 항목이 있는 팩은 열지 않는다.
SW_TEST_CASE( PackReaderTest, UnknownEntryStorageIsRefused )
{
    SW_EXPECT_LOG( "PackReader.UnknownEntryStorage" );
    SW_EXPECT_LOG( "PackReader.FailedLoadFATIndex" );
    const PackTestFile file;
    PackReader         reader;
    PackImage          image = Util::makeValidImage();
    SW_REQUIRE_TRUE( image._listEntry[0].trySetPlacement( image._listEntry[0].getDataOffset(), static_cast<PackEntryStorage>( kPackEntryStorageCount ) ) );
    SW_EXPECT_FALSE( file.open( image, reader ) );
    SW_EXPECT_FALSE( PackReaderTestAccess::isOpen( reader ) );
}

// 56 비트를 넘는 오프셋은 잘라 적지 않는다. 잘린 값은 팩 안의 다른 자리를 가리킨다.
SW_TEST_CASE( PackReaderTest, PlacementRefusesOffsetPastFiftySixBits )
{
    PackFileEntryOnDisk entry{};
    SW_REQUIRE_TRUE( entry.trySetPlacement( PackFileEntryOnDisk::kMaxDataOffset, PackEntryStorage::Stored ) );
    SW_EXPECT_FALSE( entry.trySetPlacement( PackFileEntryOnDisk::kMaxDataOffset + 1, PackEntryStorage::Blocks ) );
    SW_EXPECT_EQUAL( PackFileEntryOnDisk::kMaxDataOffset, entry.getDataOffset() );
    SW_EXPECT_EQUAL( static_cast<uint8>( PackEntryStorage::Stored ), entry.getStorageValue() );
}

// ---------------------------------------------------------------------- 구간 읽기(텍스처 밉 범위 — MR-1)

/** @brief [PackReaderTest] 비동기 구간 읽기는 통째 읽기의 같은 구간이고, 항목 밖 구간은 오류다 */
SW_TEST_CASE( PackReaderTest, RangeReadOnUncompressedEntryMatchesWholeRead )
{
    SW_EXPECT_LOG( "PackReader.RangeOutsideEntry" );
    const PackTestFile file;
    PackReader         reader;
    SW_REQUIRE_TRUE( file.open( Util::makeValidImage(), reader ) );
    AsyncFileIOSubsystem io;
    SW_REQUIRE_TRUE( AsyncFileIOSubsystemTestAccess::initialize( io, AsyncFileIODesc{} ) );

    vector<uint8>   range;
    bool            bSucceeded = false;
    AsyncReadHandle read       = reader.readAsync( io, Hash::compute( string_view( "maps/deep/cave.xml" ), TextCase::IgnoreCase ), ByteRange{ 1, 4 }, Priority::Normal,
                                                   SW_DELEGATE_LAMBDA( AssetReadCompleteDelegate, [&range, &bSucceeded]( bool bSuccess, vector<uint8>& bytes )
          {
        bSucceeded = bSuccess;
        range      = std::move( bytes );
    } ) );
    SW_REQUIRE_TRUE( read.isValid() );
    read.wait();
    SW_EXPECT_TRUE( bSucceeded );
    SW_EXPECT_TRUE( string( range.begin(), range.end() ) == "Cave" );

    SW_EXPECT_FALSE( reader.readAsync( io, Hash::compute( string_view( "top.txt" ), TextCase::IgnoreCase ), ByteRange{ 3, 3 }, Priority::Normal, {} ).isValid() ); // 5 바이트 항목의 3+3
    AsyncFileIOSubsystemTestAccess::shutdown( io );
}

SW_TEST_FILE_END()

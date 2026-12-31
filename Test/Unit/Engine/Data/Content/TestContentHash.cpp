#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Content/ContentHash.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ContentHashCacheSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestContentHash )
using namespace sw;

/**
 * @file TestContentHash.cpp
 * @brief 쿠킹 판정이 쓰는 내용 해시(`ContentHash::computeBytesHash`)의 값과 영속 해시 캐시(`ContentHashCacheSubsystem::load` · `save`)를 굳히는 테스트입니다.
 * @details 해시는 원시 바이트의 FNV-1a 64 입니다. 값이 바뀌면 모든 쿠킹 기록(`.cookrec`)이 낡아 한 번에 다시 굽게 되므로 고정 값으로 단언한다.
 *          캐시 테스트는 서비스의 캐시가 아니라 따로 지은 캐시 둘(앞 프로세스 · 뒤 프로세스 자리)로 한다.
 */
namespace
{
    vector<uint8> makeBytes( const utf8* pText )
    {
        vector<uint8> bytes;
        for ( const utf8* pChar = pText; *pChar != '\0'; ++pChar )
        {
            bytes.push_back( static_cast<uint8>( *pChar ) );
        }
        return bytes;
    }

    /** @brief @p path 에 @p pText 를 쓰고 쓰기 시각을 한 시간 전으로 돌립니다(바깥 도구가 오래전에 쓴 파일 — 시간 창 밖이라 캐시된다). */
    void writeHourOldFile( const AbsolutePath& path, const utf8* pText )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( path, pText ).has_value() );
        const int64 hourAgo = FileUtil::getCurrentFileWriteTime() - 3600 * FileUtil::kFileTimeTicksPerSecond;
        SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( path, hourAgo ).has_value() );
    }

    AbsolutePath makeCachePath()
    {
        return test::TestRunner::makeScratchPath( "ContentHashCacheSubsystem.bin" );
    }
} // namespace

using namespace sw;

/** @brief [ContentHashTest] 알려진 입력의 해시 값이 변하지 않았는가(원시 바이트 — CR 도 섞인다). */
SW_TEST_CASE( ContentHashTest, KnownInputsKeepTheirHash )
{
    SW_EXPECT_EQUAL( ContentHash::computeBytesHash( makeBytes( "" ) ), static_cast<uint64>( 0xcbf29ce484222325ull ) );
    SW_EXPECT_EQUAL( ContentHash::computeBytesHash( makeBytes( "abc" ) ), static_cast<uint64>( 0xe71fa2190541574bull ) );
    SW_EXPECT_EQUAL( ContentHash::computeBytesHash( makeBytes( "line one\r\nline two\r\n\r\nend" ) ), static_cast<uint64>( 0xa3c494099a916911ull ) );
    SW_EXPECT_EQUAL( ContentHash::computeBytesHash( makeBytes( "line one\nline two\n\nend" ) ), static_cast<uint64>( 0xd0db6e813abda55cull ) );
    SW_EXPECT_EQUAL( ContentHash::computeBytesHash( makeBytes( "\r\r\r" ) ), static_cast<uint64>( 0xf33f44187abe6c26ull ) );
    SW_EXPECT_EQUAL( ContentHash::computeBytesHash( makeBytes( "\xED\x95\x9C\xEA\xB8\x80 content\r\n" ) ), static_cast<uint64>( 0x761b05afe4890423ull ) );
}

/** @brief [ContentHashTest] 내용 해시는 같은 바이트의 `Hash::compute` 와 같고, 조각으로 이어 센 값도 같다(쿠킹 기록 · 팩 스트림이 디스크에 남긴 값이 그대로다). */
SW_TEST_CASE( ContentHashTest, MatchesHashCompute )
{
    const vector<uint8> bytes = makeBytes( "line one\nline two\n" );
    SW_EXPECT_EQUAL( ContentHash::computeBytesHash( bytes ), Hash::compute( bytes.data(), bytes.size() ) );
    const uint64 firstPart = ContentHash::appendBytes( ContentHash::kInitialState, bytes.data(), 5 );
    SW_EXPECT_EQUAL( ContentHash::appendBytes( firstPart, bytes.data() + 5, bytes.size() - 5 ), Hash::compute( bytes.data(), bytes.size() ) );
    SW_EXPECT_EQUAL( ContentHash::kInitialState, Hash::kSeed64 );
}

/** @brief [ContentHashTest] 0x0D 의 자리만 다른 두 바이너리는 다른 해시다 — 예전에는 CR 을 건너뛰어 같은 해시였다(바뀐 입력을 쿠킹이 놓쳤다). */
SW_TEST_CASE( ContentHashTest, BinaryWithMovedCRHashesDifferently )
{
    const vector<uint8> first{ 0x01, 0x0D, 0x02, 0x03 };
    const vector<uint8> second{ 0x01, 0x02, 0x0D, 0x03 };
    SW_EXPECT_NOT_EQUAL( ContentHash::computeBytesHash( first ), ContentHash::computeBytesHash( second ) );
}

/** @brief [ContentHashCacheTest] 앞 프로세스가 저장한 캐시를 실은 뒤 프로세스는 도장이 같은 파일을 한 바이트도 읽지 않는다. */
SW_TEST_CASE( ContentHashCacheTest, SecondProcessReadsNoBytes )
{
    const AbsolutePath path      = test::TestRunner::makeScratchPath( "aged.txt" );
    const AbsolutePath cachePath = makeCachePath();
    writeHourOldFile( path, "aged content" );
    const uint64 expected = ContentHash::computeBytesHash( makeBytes( "aged content" ) );
    {
        ContentHashCacheSubsystem first;
        SW_REQUIRE_TRUE( first.load( cachePath ).has_value() ); // 파일이 아직 없다 — 빈 캐시로 성공
        SW_EXPECT_EQUAL( first.loadFileHash( path ).value(), expected );
        SW_EXPECT_NOT_EQUAL( ContentHashCacheSubsystemTestAccess::getHashedByteCount( first ), uint64( 0 ) );
        SW_REQUIRE_TRUE( first.save().has_value() );
    }
    ContentHashCacheSubsystem second;
    SW_REQUIRE_TRUE( second.load( cachePath ).has_value() );
    SW_EXPECT_EQUAL( second.loadFileHash( path ).value(), expected );
    SW_EXPECT_EQUAL( ContentHashCacheSubsystemTestAccess::getHashedByteCount( second ), uint64( 0 ) );
}

/**
 * @brief [ContentHashCacheTest] 저장 시각의 시간 창 안에 고쳐진 도장은 싣지 않는다 — 저장 뒤 같은 틱에 같은 크기로 다시 쓴 파일을 뒤 프로세스가 다시 해시한다.
 * @details 앞 캐시는 창 안의 도장을 남기지 않지만(자기 쓰기도), 저장 쪽도 같은 창으로 거른다 — 그 항목이 저장되면 같은 도장의 다른 내용을 뒤 프로세스가 옛 해시로 믿는다.
 */
SW_TEST_CASE( ContentHashCacheTest, StampInsideTheWriteWindowIsHashedAgain )
{
    const AbsolutePath path      = test::TestRunner::makeScratchPath( "fresh.txt" );
    const AbsolutePath cachePath = makeCachePath();
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "aaaa" ).has_value() );
    FileStat writtenStat{};
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( path, writtenStat ) );
    const int64 writeTicks = static_cast<int64>( writtenStat._writeTime );
    {
        ContentHashCacheSubsystem first;
        SW_REQUIRE_TRUE( first.load( cachePath ).has_value() );
        first.recordOwnWrite( path );
        SW_EXPECT_EQUAL( first.loadFileHash( path ).value(), ContentHash::computeBytesHash( makeBytes( "aaaa" ) ) );
        SW_REQUIRE_TRUE( first.save().has_value() );
    }
    // 바깥 도구가 같은 틱에 같은 크기로 다시 썼다 — 도장이 같다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "bbbb" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( path, writeTicks ).has_value() );
    ContentHashCacheSubsystem second;
    SW_REQUIRE_TRUE( second.load( cachePath ).has_value() );
    SW_EXPECT_EQUAL( second.loadFileHash( path ).value(), ContentHash::computeBytesHash( makeBytes( "bbbb" ) ) );
    SW_EXPECT_EQUAL( ContentHashCacheSubsystemTestAccess::getHashedByteCount( second ), uint64( 4 ) );
}

/** @brief [ContentHashCacheTest] 자기 쓰기 뒤 같은 틱에 바깥 도구가 같은 크기로 다시 쓴 파일도 새 해시다 — 자기 쓰기도 시간 창이 지나야 캐시에 남는다. */
SW_TEST_CASE( ContentHashCacheTest, ExternalRewriteInTheOwnWriteTickIsSeen )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "ownrace.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "aaaa" ).has_value() );
    FileStat writtenStat{};
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( path, writtenStat ) );
    const int64               writeTicks = static_cast<int64>( writtenStat._writeTime );
    ContentHashCacheSubsystem cache;
    cache.recordOwnWrite( path );
    SW_EXPECT_EQUAL( cache.loadFileHash( path ).value(), ContentHash::computeBytesHash( makeBytes( "aaaa" ) ) );
    // 바깥 도구가 같은 틱에 같은 크기로 다시 썼다 — 도장이 같고 이 캐시에는 알림이 없다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "bbbb" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( path, writeTicks ).has_value() );
    SW_EXPECT_EQUAL( cache.loadFileHash( path ).value(), ContentHash::computeBytesHash( makeBytes( "bbbb" ) ) );
}

/** @brief [ContentHashCacheTest] 다른 판의 캐시 파일은 빈 캐시로 읽는다 — 항목을 믿지 않고 다시 해시한다(오류가 아니다). */
SW_TEST_CASE( ContentHashCacheTest, CacheFromAnotherVersionIsDropped )
{
    const AbsolutePath path      = test::TestRunner::makeScratchPath( "versioned.txt" );
    const AbsolutePath cachePath = makeCachePath();
    writeHourOldFile( path, "versioned" );
    {
        ContentHashCacheSubsystem first;
        SW_REQUIRE_TRUE( first.load( cachePath ).has_value() );
        SW_EXPECT_TRUE( first.loadFileHash( path ).has_value() );
        SW_REQUIRE_TRUE( first.save().has_value() );
    }
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( cachePath, bytes ).has_value() );
    SW_REQUIRE_TRUE( bytes.size() >= 12 );
    const uint32 otherVersion = ContentHashCacheSubsystem::kCacheVersion + 1; // 머리: 표지(4 B) · 틀의 판(4 B) 뒤의 해시 바이트 판(4 B, 리틀 엔디언)
    for ( uint32 byteIndex = 0; byteIndex < 4; ++byteIndex )
    {
        bytes[8 + byteIndex] = static_cast<uint8>( otherVersion >> ( 8 * byteIndex ) );
    }
    SW_REQUIRE_TRUE( FileUtil::writeFile( cachePath, bytes ).has_value() );
    ContentHashCacheSubsystem second;
    SW_REQUIRE_TRUE( second.load( cachePath ).has_value() );
    SW_EXPECT_EQUAL( second.loadFileHash( path ).value(), ContentHash::computeBytesHash( makeBytes( "versioned" ) ) );
    SW_EXPECT_EQUAL( ContentHashCacheSubsystemTestAccess::getHashedByteCount( second ), uint64( 9 ) );
}

/**
 * @brief [ContentHashCacheTest] 쓰기 횟수는 확장자마다 따로 센다. 비우기와 확장자 없는 경로(폴더)는 모두에 든다.
 * @details 이 횟수가 오르면 셰이더 입력 해시의 기억(`ShaderCompileSession`)을 모두 버린다. 변이: 확장자를 가리지 않고 세면 첫 단언이 진다.
 */
SW_TEST_CASE( ContentHashCacheTest, WriteSerialIsCountedPerExtension )
{
    ContentHashCacheSubsystem cache;
    const uint64              initial = cache.getWriteSerial( ".hlsli" );
    cache.recordOwnWrite( test::TestRunner::makeScratchPath( "run.log" ) );
    SW_EXPECT_EQUAL( initial, cache.getWriteSerial( ".hlsli" ) );
    cache.recordOwnWrite( test::TestRunner::makeScratchPath( "source.hlsli" ) );
    const uint64 afterSource = cache.getWriteSerial( ".hlsli" );
    SW_EXPECT_NOT_EQUAL( initial, afterSource );
    cache.recordOwnWrite( test::TestRunner::makeScratchPath( "removed_folder" ) );
    const uint64 afterFolder = cache.getWriteSerial( ".hlsli" );
    SW_EXPECT_NOT_EQUAL( afterSource, afterFolder );
    cache.clear();
    SW_EXPECT_NOT_EQUAL( afterFolder, cache.getWriteSerial( ".hlsli" ) );
}

/**
 * @brief [ContentHashTest] 이 프로세스가 같은 크기로 곧바로 다시 쓴 파일도 새 해시다 — 쓰기 경로가 캐시에 알리므로 시간 창 · 캐시 비우기를 기다리지 않는다.
 * @details 같은 틱 안의 같은 크기 다시 쓰기는 (크기, 쓰기 시각) 도장이 같다. 예전에는 시간 창이 막 쓴 파일을 캐시하지 않아 가렸고, 그 전에는 옛 해시가 돌아왔다.
 *          지운 파일은 오류다.
 */
SW_TEST_CASE( ContentHashTest, OwnRewriteOfTheSameSizeIsSeenAtOnce )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "rewrite.txt" );
    for ( const utf8* pText : { "aaaa", "bbbb", "cccc", "aaaa" } )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( path, pText ).has_value() );
        const uint64 expected = ContentHash::computeBytesHash( makeBytes( pText ) );
        SW_EXPECT_EQUAL( ContentHash::computeFile( path ).value(), expected );
        SW_EXPECT_EQUAL( ContentHash::computeFile( path ).value(), expected ); // 두 번째는 캐시에서 — 같은 값이어야 한다
    }
    SW_REQUIRE_TRUE( FileUtil::removeFile( path ).has_value() );
    // 지운 파일은 값이 아니라 오류다(0 으로 접으면 "없던 입력" 기록과 같아진다). 스트림 해시는 크기를 조용히 묻고(tryGetFileStat) 없음을 오류(NotFound)로 돌려주므로 로그는 없다 — 판단은 부른 쪽 몫이다.
    SW_EXPECT_FALSE( ContentHash::computeFile( path ).has_value() );
}

SW_TEST_FILE_END()

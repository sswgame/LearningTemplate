// DerivedDataCacheTest — DDC 층 목록: 뒤(공유) 층 히트는 앞(로컬) 층에 채우고, 키 서술이 다르거나 본문이 깨진 항목은 미스이며, 읽기 전용 층에는 쓰지 않으며, 쓰기 가능 층의 히트는 항목 시각을 올린다(nogpu).
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Content/ContentHash.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Cook/DerivedDataCacheTestAccess.h"

SW_TEST_FILE_BEGIN( TestDerivedDataCache )

using namespace sw;

namespace
{
    struct DerivedDataCacheFixture
    {
        AbsolutePath _localRoot{ test::TestRunner::makeScratchPath( "DDC/Local" ) };
        AbsolutePath _sharedRoot{ test::TestRunner::makeScratchPath( "DDC/Shared" ) };

        /** @brief 로컬(쓰기) + 공유(@p sharedAccess) 두 층입니다. */
        DerivedDataCache makeLayered( DerivedDataAccess sharedAccess ) const
        {
            return DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
                DerivedDataLayer{ _localRoot, DerivedDataAccess::ReadWrite},
                DerivedDataLayer{_sharedRoot,                 sharedAccess}
            } );
        }
        /** @brief 공유 층 하나만 쓰는 캐시입니다(다른 머신이 공유 층을 채운 것). */
        DerivedDataCache makeSharedWriter() const { return DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
            DerivedDataLayer{ _sharedRoot, DerivedDataAccess::ReadWrite }
 } ); }
    };

    const vector<uint8> kPayload{ 1, 2, 3, 4, 5 };
    constexpr uint64    kKey = 0xabcdef0123456789ull;
} // namespace

/**
 * @brief [DerivedDataCacheTest] 공유 층에만 있는 항목을 찾으면 같은 바이트를 돌려주고 로컬 층에 채운다
 */
SW_TEST_CASE( DerivedDataCacheTest, SharedHitFillsLocal )
{
    const DerivedDataCacheFixture fixture;
    SW_REQUIRE_TRUE( fixture.makeSharedWriter().store( kKey, "job-a", kPayload ) );

    const DerivedDataCache cache = fixture.makeLayered( DerivedDataAccess::ReadOnly );
    SW_EXPECT_TRUE( cache.makePath( 0, kKey ) == fixture._localRoot.join( "ab/abcdef0123456789" ) ); // 층 루트 아래 `<키 앞 두 글자>/<키>` — 형식으로 잇는다
    SW_EXPECT_TRUE( cache.makePath( 1, kKey ).getParent().getParent() == fixture._sharedRoot );
    SW_EXPECT_FALSE( FileUtil::exists( cache.makePath( 0, kKey ) ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( cache.tryGet( kKey, "job-a", bytes ) );
    SW_EXPECT_TRUE( bytes == kPayload );
    SW_EXPECT_TRUE( FileUtil::exists( cache.makePath( 0, kKey ) ) );

    // 채운 로컬 항목만으로도 히트다(공유 층이 사라져도).
    const DerivedDataCache localOnly = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ fixture._localRoot, DerivedDataAccess::ReadWrite }
    } );
    vector<uint8>          localBytes;
    SW_REQUIRE_TRUE( localOnly.tryGet( kKey, "job-a", localBytes ) );
    SW_EXPECT_TRUE( localBytes == kPayload );
}

/**
 * @brief [DerivedDataCacheTest] 같은 64 비트 키라도 키 서술이 다르면 미스다 — 키 충돌이 조용히 틀린 산출물이 되지 않는다
 */
SW_TEST_CASE( DerivedDataCacheTest, KeyCollisionIsAMiss )
{
    SW_EXPECT_LOG( "DDC.KeyCollision" ); // 충돌 미스는 경고로 남는다 — 조용히 다시 구우면 키 서술 결함이 묻힌다
    const DerivedDataCacheFixture fixture;
    const DerivedDataCache        cache = fixture.makeLayered( DerivedDataAccess::ReadOnly );
    SW_REQUIRE_TRUE( cache.store( kKey, "job-a", kPayload ) );

    vector<uint8> bytes;
    SW_EXPECT_FALSE( cache.tryGet( kKey, "job-b", bytes ) );
    SW_EXPECT_TRUE( bytes.empty() );
    SW_EXPECT_TRUE( cache.tryGet( kKey, "job-a", bytes ) );
}

/**
 * @brief [DerivedDataCacheTest] 본문이 머리의 해시와 다르면 미스다 — 공유 층(다른 머신이 쓴 바이트)은 신뢰 경계다
 */
SW_TEST_CASE( DerivedDataCacheTest, CorruptPayloadIsAMiss )
{
    SW_EXPECT_LOG( "DDC.PayloadCorrupt" ); // 깨진 본문은 경고, 잘린 머리는 옛 형식과 같은 정보 로그(DDC.EntryInvalid)다
    const DerivedDataCacheFixture fixture;
    const DerivedDataCache        cache = fixture.makeLayered( DerivedDataAccess::ReadOnly );
    SW_REQUIRE_TRUE( cache.store( kKey, "job-a", kPayload ) );

    const AbsolutePath path = cache.makePath( 0, kKey );
    vector<uint8>      entry;
    SW_REQUIRE_TRUE( FileUtil::readFile( path, entry ).has_value() );
    entry.back() ^= 0xff; // 본문 마지막 바이트를 뒤집는다
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, entry.data(), entry.size() ).has_value() );

    vector<uint8> bytes;
    SW_EXPECT_FALSE( cache.tryGet( kKey, "job-a", bytes ) );

    // 머리가 잘린 항목도 미스다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, entry.data(), 5 ).has_value() );
    SW_EXPECT_FALSE( cache.tryGet( kKey, "job-a", bytes ) );
}

/**
 * @brief [DerivedDataCacheTest] 저장은 쓰기 가능 층에만 한다 — 읽기 전용 공유 층에는 파일이 생기지 않는다
 */
SW_TEST_CASE( DerivedDataCacheTest, ReadOnlyLayerIsNotWritten )
{
    const DerivedDataCacheFixture fixture;
    const DerivedDataCache        cache = fixture.makeLayered( DerivedDataAccess::ReadOnly );
    SW_REQUIRE_TRUE( cache.store( kKey, "job-a", kPayload ) );
    SW_EXPECT_TRUE( FileUtil::exists( cache.makePath( 0, kKey ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( cache.makePath( 1, kKey ) ) );

    const DerivedDataCache writable = fixture.makeLayered( DerivedDataAccess::ReadWrite );
    SW_REQUIRE_TRUE( writable.store( kKey, "job-a", kPayload ) );
    SW_EXPECT_TRUE( FileUtil::exists( writable.makePath( 1, kKey ) ) );
}

/**
 * @brief [DerivedDataCacheTest] 같은 서술 · 같은 본문의 항목이 있으면 다시 쓰지 않고(파일 시각 그대로), 본문이 다르면 원자 교체로 바꾼다
 * @details 같은 내용의 원본 둘(병렬 임포트) · 같은 셰이더를 함께 컴파일하는 프로세스가 한 파일의 교체를 다투던 자리다.
 */
SW_TEST_CASE( DerivedDataCacheTest, ExistingSameEntryIsKept )
{
    const DerivedDataCacheFixture fixture;
    const DerivedDataCache        cache = fixture.makeLayered( DerivedDataAccess::ReadOnly );
    SW_REQUIRE_TRUE( cache.store( kKey, "job-a", kPayload ) );
    const AbsolutePath path     = cache.makePath( 0, kKey );
    const int64        oldTicks = FileUtil::getCurrentFileWriteTime() - 100 * FileUtil::kFileTimeTicksPerSecond; // 다시 쓰면 지금 시각으로 바뀐다
    SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( path, oldTicks ).has_value() );

    SW_REQUIRE_TRUE( cache.store( kKey, "job-a", kPayload ) );
    FileStat entryStat{};
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( path, entryStat ) );
    SW_EXPECT_EQUAL( oldTicks, static_cast<int64>( entryStat._writeTime ) );

    const vector<uint8> changed{ 9, 9, 9 };
    SW_REQUIRE_TRUE( cache.store( kKey, "job-a", changed ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( cache.tryGet( kKey, "job-a", bytes ) );
    SW_EXPECT_TRUE( bytes == changed );
    uint64 payloadHash = 0;
    SW_EXPECT_TRUE( DerivedDataCacheTestAccess::validateEntry( path, "job-a", bytes, payloadHash ) == DerivedDataEntryState::Valid );
    SW_EXPECT_EQUAL( ContentHash::computeBytesHash( changed ), payloadHash ); // 뒤 층 히트의 채우기가 이 값을 머리에 적는다
    SW_EXPECT_TRUE( DerivedDataCacheTestAccess::validateEntry( path, "job-b", bytes, payloadHash ) == DerivedDataEntryState::KeyCollision );
}

/**
 * @brief [DerivedDataCacheTest] 쓰기 가능 층의 찾기 히트는 항목 시각을 지금으로 올린다 — 정리(`clean-dev-caches`)가 이 시각 순으로 지운다. 읽기 전용 층은 건드리지 않는다
 */
SW_TEST_CASE( DerivedDataCacheTest, HitTouchesWritableEntry )
{
    const DerivedDataCacheFixture fixture;
    constexpr int64               kDayTicks = constant::time::kSecondsPerDay * FileUtil::kFileTimeTicksPerSecond;
    const int64                   oldTicks  = FileUtil::getCurrentFileWriteTime() - 4 * kDayTicks;
    SW_REQUIRE_TRUE( fixture.makeSharedWriter().store( kKey, "job", kPayload ) );
    const DerivedDataCache cache = fixture.makeLayered( DerivedDataAccess::ReadOnly );
    SW_REQUIRE_TRUE( cache.store( kKey, "job", kPayload ) );
    for ( size_t layerIndex = 0; layerIndex < 2; ++layerIndex )
    {
        SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( cache.makePath( layerIndex, kKey ), oldTicks ).has_value() );
    }

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( cache.tryGet( kKey, "job", bytes ) ); // 앞(로컬) 층 히트
    FileStat localStat{};
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( cache.makePath( 0, kKey ), localStat ) );
    SW_EXPECT_TRUE( static_cast<int64>( localStat._writeTime ) > oldTicks + kDayTicks );

    const DerivedDataCache sharedOnly = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ fixture._sharedRoot, DerivedDataAccess::ReadOnly }
    } );
    SW_REQUIRE_TRUE( sharedOnly.tryGet( kKey, "job", bytes ) );
    FileStat sharedStat{};
    SW_REQUIRE_TRUE( FileUtil::tryGetFileStat( sharedOnly.makePath( 0, kKey ), sharedStat ) );
    SW_EXPECT_EQUAL( oldTicks, static_cast<int64>( sharedStat._writeTime ) );
}

/**
 * @brief [DerivedDataCacheTest] 동작 키의 기록을 쓰고 다시 읽는다 — 항목과 다른 파일이라 서로를 덮지 않는다
 */
SW_TEST_CASE( DerivedDataCacheTest, RecordsRoundTripBesideEntries )
{
    const DerivedDataCacheFixture fixture;
    const DerivedDataCache        cache = fixture.makeLayered( DerivedDataAccess::ReadOnly );
    CookRecord                    record;
    SW_EXPECT_FALSE( cache.readRecord( 9, record ) );
    record._key        = 0x1234u;
    record._outputHash = 0x5678u;
    record._listInput.push_back( CookInput{ CookInputType::Asset, "engine/shaders/x.hlsli", "", uint64{ 0 } } );
    record._listInput.push_back( CookInput{ CookInputType::Asset, "engine/shaders/none.hlsli", "", nullopt } ); // 찾지 못한 입력은 해시 0 과 다르게 돌아온다
    SW_REQUIRE_TRUE( cache.writeRecord( 9, record ) );
    SW_REQUIRE_TRUE( cache.store( 9, "job", kPayload ) );
    CookRecord read;
    SW_REQUIRE_TRUE( cache.readRecord( 9, read ) );
    SW_EXPECT_EQUAL( record._key, read._key );
    SW_EXPECT_EQUAL( record._outputHash, read._outputHash );
    SW_EXPECT_TRUE( read._listInput == record._listInput );
}

SW_TEST_FILE_END()

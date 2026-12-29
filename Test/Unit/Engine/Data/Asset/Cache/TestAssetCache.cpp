// AssetCacheTest — 정책 템플릿 캐시(`AssetCache<정책>`): 코드로 짓는 표(Built)와 파일에서 읽는 표(File)가 한 틀로 레지스트리 계약(종류 이름 · isCached · 수 · 메모리 줄 · 비우기 · 다시 읽기)을 답하고,
// 적중 경로의 비용은 표 조회와 같다(벤치는 끈 채 두고 Release 에서 잰다).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Data/Asset/Cache/AssetCache.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestAssetCache )

using namespace sw;

namespace
{
    /** @struct AssetCacheBaseTestAccess @brief `AssetCacheBase` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetCacheBaseTestAccess
    {
        static constexpr const utf8* kUncountedReasonField = "_pUncountedReason";

        static bool isCounted( const AssetCacheBase& self ) { return test::ReflectedFieldRead::readReference<const utf8*>( self, kUncountedReasonField ) == nullptr; }
    };

    /** @brief 표의 값입니다. 파일 표에서는 경로 길이로 짓고, 경로가 `missing` 으로 시작하면 읽지 못한다. */
    struct FakeValue
    {
        int32 _value{ 0 };

        static shared_ptr<FakeValue> loadFromAsset( const AssetID& assetID )
        {
            if ( assetID.view().substr( 0, 7 ) == "missing" )
                return nullptr;
            return sw::make_shared<FakeValue>( FakeValue{ static_cast<int32>( assetID.view().size() ) } );
        }
        bool reloadFromAsset( const AssetID& assetID )
        {
            if ( assetID.view().substr( 0, 7 ) == "missing" )
                return false;
            _value += 100;
            return true;
        }
        /** @brief 런타임에 바꾼 값이 있으면(음수로 적는다) 되돌리고 1 입니다. */
        uint32 restoreFileValues()
        {
            if ( _value >= 0 )
                return 0;
            _value = -_value;
            return 1;
        }
    };

    /** @brief 코드로 짓는 값 표의 정책입니다. */
    struct FakeBuiltPolicy
    {
        using KeyType                                    = int32;
        using ValueType                                  = FakeValue;
        static constexpr const utf8*      kAssetTypeName = "TestAssetCacheBuilt";
        static constexpr AssetCacheSource kSource        = AssetCacheSource::Built;
        static constexpr MemoryTag        kMemoryTag     = MemoryTag::Mesh;
    };

    /** @brief 파일 대신 경로 길이로 값을 짓는 파일 표의 정책입니다. */
    struct FakeFilePolicy
    {
        using KeyType                                    = string;
        using ValueType                                  = FakeValue;
        static constexpr const utf8*      kAssetTypeName = "TestAssetCacheFile";
        static constexpr AssetCacheSource kSource        = AssetCacheSource::File;
        static constexpr MemoryTag        kMemoryTag     = MemoryTag::Material;
    };

    static_assert( AssetCache<FakeBuiltPolicy>::kReloadable == false, "a built cache has no file to reload" );
    static_assert( AssetCache<FakeFilePolicy>::kReloadable, "a file cache registers a hot reload function" );
} // namespace

/** @brief [AssetCacheTest] 코드로 짓는 표는 키마다 한 번 짓고, 경로가 아니라 isCached 는 거짓이며, 메모리 줄은 `<종류>#<번호>` 다 */
SW_TEST_CASE( AssetCacheTest, BuiltCacheBuildsOncePerKey )
{
    AssetCache<FakeBuiltPolicy> cache;
    SW_EXPECT_EQUAL( string( FakeBuiltPolicy::kAssetTypeName ), string( cache.getAssetTypeName() ) );
    SW_EXPECT_TRUE( AssetCacheBaseTestAccess::isCounted( cache ) );

    uint32     buildCount = 0;
    const auto build      = [&buildCount]( int32 key )
    {
        ++buildCount;
        return sw::make_shared<FakeValue>( FakeValue{ key } );
    };
    const shared_ptr<FakeValue> pFirst  = cache.getOrCreate( 7, build );
    const shared_ptr<FakeValue> pSecond = cache.getOrCreate( 7, build );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_EXPECT_TRUE( pFirst.get() == pSecond.get() );
    SW_EXPECT_EQUAL( uint32( 1 ), buildCount );
    SW_EXPECT_EQUAL( size_t( 1 ), cache.getCachedCount() );
    SW_EXPECT_FALSE( cache.isCached( "7" ) );
    SW_EXPECT_FALSE( cache.reloadComposed( "7" ) );

    vector<AssetMemoryEntry> listEntry;
    cache.collectMemoryEntries( listEntry );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEntry.size() );
    SW_EXPECT_EQUAL( string( "TestAssetCacheBuilt#0" ), listEntry[0]._path );
    SW_EXPECT_EQUAL( uint64( sizeof( FakeValue ) ), listEntry[0]._cpuBytes );
    SW_EXPECT_EQUAL( uint32( 2 ), listEntry[0]._referenceCount );

    cache.clear();
    SW_EXPECT_EQUAL( size_t( 0 ), cache.getCachedCount() );
    SW_EXPECT_EQUAL( 7, pFirst->_value ); // 쥔 쪽의 값은 산다
    SW_EXPECT_TRUE( AssetCacheRegistrationUtil::getReloadFunction<AssetCache<FakeBuiltPolicy>>() == nullptr );
}

/** @brief [AssetCacheTest] 파일 표는 경로로 한 번 읽고, 다시 읽기는 쥔 값을 제자리에서 바꾸며, 쥔 쪽이 없으면 NotTracked · 읽지 못하면 Failed 다 */
SW_TEST_CASE( AssetCacheTest, FileCacheReloadsHeldValueInPlace )
{
    AssetCache<FakeFilePolicy>  cache;
    const AssetID               id{ string_view( "probe.fake" ) };
    const shared_ptr<FakeValue> pHeld = cache.load( id );
    SW_REQUIRE_NOT_NULL( pHeld );
    SW_EXPECT_EQUAL( 10, pHeld->_value );
    SW_EXPECT_TRUE( cache.load( id ).get() == pHeld.get() );
    SW_EXPECT_TRUE( cache.isCached( "probe.fake" ) );
    SW_EXPECT_TRUE( cache.findLive( id ).get() == pHeld.get() );
    SW_EXPECT_TRUE( cache.load( AssetID{ string_view( "missing.fake" ) } ) == nullptr );
    SW_EXPECT_EQUAL( size_t( 1 ), cache.getCachedCount() ); // 읽지 못한 경로는 표에 남지 않는다

    SW_EXPECT_TRUE( cache.reload( id ) == ReloadResult::Reloaded );
    SW_EXPECT_EQUAL( 110, pHeld->_value ); // 같은 객체가 바뀌었다
    SW_EXPECT_TRUE( cache.reloadComposed( "probe.fake" ) );
    SW_EXPECT_EQUAL( 210, pHeld->_value );
    SW_EXPECT_TRUE( cache.reload( AssetID{ string_view( "unheld.fake" ) } ) == ReloadResult::NotTracked );

    // 게임 인스턴스 경계: 쥔 값마다 런타임에 바꾼 것만 되돌린다.
    SW_EXPECT_EQUAL( size_t( 0 ), cache.resetGameInstanceValues() );
    pHeld->_value = -pHeld->_value;
    SW_EXPECT_EQUAL( size_t( 1 ), cache.resetGameInstanceValues() );
    SW_EXPECT_EQUAL( 210, pHeld->_value );

    vector<AssetMemoryEntry> listEntry;
    cache.collectMemoryEntries( listEntry );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEntry.size() );
    SW_EXPECT_EQUAL( string( "probe.fake" ), listEntry[0]._path );

    cache.clear();
    SW_EXPECT_FALSE( cache.isCached( "probe.fake" ) );
    SW_EXPECT_TRUE( cache.reload( id ) == ReloadResult::NotTracked ); // 표에서 뗀 값은 다시 읽지 않는다
    SW_EXPECT_TRUE( AssetCacheRegistrationUtil::getReloadFunction<AssetCache<FakeFilePolicy>>() != nullptr || build::kShipping );
}

/**
 * @brief [AssetCacheTest] 짓거나 읽은 값과 표의 칸은 처음 놓친 호출자의 태그가 아니라 정책의 `kMemoryTag` 로 잡힌다(코드로 짓는 표 · 파일 표 모두)
 * @details 변이: 캐시가 태그 구간을 열지 않으면 값이 부른 쪽(Game) 줄에 잡혀 두 단언이 모두 진다.
 */
SW_TEST_CASE( AssetCacheTest, ValuesUseThePolicyTagNotTheCallerTag )
{
    AssetCache<FakeBuiltPolicy> builtCache;
    AssetCache<FakeFilePolicy>  fileCache;

    const ScopedMemoryTag callerScope{ MemoryTag::Game };
    const int64           gameBytes  = Memory::getThreadLiveBytes( MemoryTag::Game );
    const int64           builtBytes = Memory::getThreadLiveBytes( FakeBuiltPolicy::kMemoryTag );
    const int64           fileBytes  = Memory::getThreadLiveBytes( FakeFilePolicy::kMemoryTag );

    const shared_ptr<FakeValue> pBuilt = builtCache.getOrCreate( 3, []( int32 key )
    { return sw::make_shared<FakeValue>( FakeValue{ key } ); } );
    const shared_ptr<FakeValue> pRead  = fileCache.load( AssetID{ string_view( "tagged.fake" ) } );
    SW_REQUIRE_NOT_NULL( pBuilt );
    SW_REQUIRE_NOT_NULL( pRead );

    if constexpr ( kMemoryTagScopesEnabled )
    {
        SW_EXPECT_TRUE( Memory::getThreadLiveBytes( FakeBuiltPolicy::kMemoryTag ) - builtBytes >= static_cast<int64>( sizeof( FakeValue ) ) );
        SW_EXPECT_TRUE( Memory::getThreadLiveBytes( FakeFilePolicy::kMemoryTag ) - fileBytes >= static_cast<int64>( sizeof( FakeValue ) ) );
        // 부른 쪽 줄에는 남은 것이 없다(키 문자열 같은 임시 버퍼는 구간 안에서 놓였다).
        SW_EXPECT_EQUAL( gameBytes, Memory::getThreadLiveBytes( MemoryTag::Game ) );
    }
}

/**
 * @brief [AssetCacheTest] 적중 한 번의 비용(ns)입니다. `AssetCache::getOrCreate` 적중과, 같은 표의 `WeakInternTable::findLive` 를 바로 부른 기준을 함께 로그로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=AssetCacheTest.*` 5 번, 줄마다 중앙값. 판정: 캐시 적중이 기준보다 5 % 넘게 느리면
 *          그 차이를 내는 정책 칸(계측 · 분기)을 템플릿 밖으로 뺀다(NEXT 0.3 Engine 줄의 캐시 기준). 시간 문턱은 두지 않는다(부하와 무관한 판정은 로그 비교로 한다).
 */
SW_TEST_CASE( AssetCacheTest, HitCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 120 ) )
{
    static constexpr int32  kKeyCount   = 1024;
    static constexpr uint32 kIterations = 2'000'000;

    AssetCache<FakeBuiltPolicy>       cache;
    WeakInternTable<int32, FakeValue> baseline{ FakeBuiltPolicy::kMemoryTag };
    vector<shared_ptr<FakeValue>>     listHeld;
    listHeld.reserve( static_cast<size_t>( kKeyCount ) * 2 );
    for ( int32 key = 0; key < kKeyCount; ++key )
    {
        listHeld.push_back( cache.getOrCreate( key, []( int32 k )
        { return sw::make_shared<FakeValue>( FakeValue{ k } ); } ) );
        listHeld.push_back( baseline.insertOrGetLive( key, sw::make_shared<FakeValue>( FakeValue{ key } ) ) );
    }

    int64           checksum = 0;
    const Stopwatch cacheWatch;
    for ( uint32 iteration = 0; iteration < kIterations; ++iteration )
    {
        checksum += cache.getOrCreate( static_cast<int32>( iteration % kKeyCount ), []( int32 )
        { return shared_ptr<FakeValue>{}; } )
                        ->_value;
    }
    const int64 cacheNanos = cacheWatch.getElapsed().toNanoseconds();

    const Stopwatch tableWatch;
    for ( uint32 iteration = 0; iteration < kIterations; ++iteration )
    {
        checksum -= baseline.findLive( static_cast<int32>( iteration % kKeyCount ) )->_value;
    }
    const int64 tableNanos = tableWatch.getElapsed().toNanoseconds();

    SW_LOG_INFO_ID( "AssetCacheTest.HitCost", "AssetCache::getOrCreate hit %# ns, WeakInternTable::findLive %# ns (per lookup, %# keys)",
                    static_cast<float64>( cacheNanos ) / kIterations, static_cast<float64>( tableNanos ) / kIterations, kKeyCount );
    SW_EXPECT_EQUAL( int64( 0 ), checksum ); // 두 고리가 같은 값을 읽었다(최적화가 고리를 지우지 않게 결과를 쓴다)
}

SW_TEST_FILE_END()

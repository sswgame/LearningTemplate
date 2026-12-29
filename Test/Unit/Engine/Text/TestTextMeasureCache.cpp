// TextMeasureCache — LRU: 상한에서 전체를 비우지 않고 가장 오래 안 쓴 것만 버리며, 자주 쓰는 항목이 남고, 항목 수가 상한을 넘지 않는다. 계측 칸에 센 값이 맞고,
// 해시가 부딪힌 다른 글은 적중이 아니다. `TextLayoutEngine::measure` 가 이 캐시를 쓰는지는 가짜 래스터라이저로 본다(nogpu).
#include "pch.h"
#include "Core/String/fixed_string.h"

#include "Core/Diagnostics/CacheStats.h"
#include "Core/String/StringUtil.h"

#include "Engine/Text/TextLayoutEngine.h"
#include "Engine/Text/TextMeasureCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Text/FakeFontRasterizer.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestTextMeasureCache )
using namespace sw;

namespace
{
    /** @struct TextMeasureCacheTestAccess @brief `TextMeasureCache` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TextMeasureCacheTestAccess
    {
        static constexpr const utf8* kStatsField = "_stats";
        static constexpr const utf8* kGetCount = "getCount";
        static constexpr const utf8* kMapField = "_map";

        static void clear( TextMeasureCache& self )
        {
            test::ReflectedFieldRead::edit<CacheStatsHandle>( self, kStatsField ).addItemCount( -static_cast<int64>( test::ReflectedMethod<size_t()>::call( self, kGetCount ) ) );
            test::ReflectedFieldRead::edit<LRUCache<uint64, TextMeasureCache::Entry>>( self, kMapField ) = LRUCache<uint64, TextMeasureCache::Entry>{};
            test::ReflectedFieldRead::edit<CacheStatsHandle>( self, kStatsField ).recordClear();
        }
        static size_t getCount( const TextMeasureCache& self ) { return test::ReflectedMethod<size_t()>::call( self, kGetCount ); }
    };

    /** @brief 해시를 직접 정한 키를 만듭니다 — 부딪힘을 일부러 만드는 케이스의 자리입니다(`_hash` 의 `PROPERTY( NoSave )` 개발 구성 칸에 씁니다). */
    struct TextMeasureKeyTestAccess
    {
        static constexpr const utf8* kHashField = "_hash";

        static sw::TextMeasureKey makeWithHash( uint64 hash, sw::string_view text, uint64 contextHash )
        {
            sw::TextMeasureKey key{ text, contextHash };
            sw::test::ReflectedFieldRead::write( key, kHashField, hash );
            return key;
        }
    };

    struct TextMeasureCacheTestInternal
    {
        /** @brief 키 @p key 에 어울리는 크기입니다(값으로 승격 · 보존을 확인한다). */
        static sw::float2 makeSize( uint64 key ) { return sw::float2{ static_cast<float32>( key ), static_cast<float32>( key ) + 0.5f }; }

        /** @brief 번호로 만든 키와 그 글의 저장소입니다. 해시는 번호 그대로이고 글은 번호를 문자로 쓴 것이라, 번호가 다르면 글도 다르다. 키는 글 보기를 들므로 이 값이 사는 동안만 쓴다. */
        struct OwnedKey
        {

            uint64     _number;
            sw::string _text;
            explicit OwnedKey( uint64 number )
                : _number{ number }
                , _text{ sw::to_string( number ) }
            {
            }

            sw::TextMeasureKey get() const { return TextMeasureKeyTestAccess::makeWithHash( _number, _text, 0 ); }
        };

        static OwnedKey makeKey( uint64 number ) { return OwnedKey{ number }; }

        /** @brief 칸 @p name 의 스냅샷입니다. 없으면 빈 값입니다. */
        static sw::CacheStatsSnapshot readSnapshot( sw::string_view name )
        {
            sw::vector<sw::CacheStatsSnapshot> listSnapshot;
            sw::CacheStats::collect( listSnapshot );
            for ( const sw::CacheStatsSnapshot& snapshot : listSnapshot )
            {
                if ( sw::string_view{ snapshot._name } == name )
                    return snapshot;
            }
            return sw::CacheStatsSnapshot{};
        }
    };
} // namespace

/**
 * @brief [TextMeasureCacheTest] 상한이 차도 전체를 비우지 않는다 — 넘친 순간 가장 오래 안 쓴 항목 하나만 빠지고 나머지 값은 그대로다
 * @details 상한에서 전부 비우면 그 순간 쓰이던 모든 글이 같은 프레임에 다시 측정된다(thrash).
 */
SW_TEST_CASE( TextMeasureCacheTest, FullCacheEvictsOnlyTheOldestEntry )
{
    sw::TextMeasureCache cache( 8, "TestTextMeasureCache.Evict" );
    for ( uint64 key = 0; key < 8; ++key )
    {
        cache.insert( TextMeasureCacheTestInternal::makeKey( key ).get(), TextMeasureCacheTestInternal::makeSize( key ) );
    }
    SW_EXPECT_EQUAL( static_cast<size_t>( 8 ), TextMeasureCacheTestAccess::getCount( cache ) );

    cache.insert( TextMeasureCacheTestInternal::makeKey( 8 ).get(), TextMeasureCacheTestInternal::makeSize( 8 ) ); // 가득 — 0 하나만 버린다
    SW_EXPECT_EQUAL( static_cast<size_t>( 8 ), TextMeasureCacheTestAccess::getCount( cache ) );
    SW_EXPECT_NULL( cache.find( TextMeasureCacheTestInternal::makeKey( 0 ).get() ) );
    for ( uint64 key = 1; key <= 8; ++key )
    {
        const sw::float2* pSize = cache.find( TextMeasureCacheTestInternal::makeKey( key ).get() );
        SW_REQUIRE_NOT_NULL( pSize );
        SW_EXPECT_EQUAL( TextMeasureCacheTestInternal::makeSize( key )._x, pSize->_x );
        SW_EXPECT_EQUAL( TextMeasureCacheTestInternal::makeSize( key )._y, pSize->_y );
    }
}

/**
 * @brief [TextMeasureCacheTest] 넣은 칸(글 사본)은 그 글을 처음 잰 쪽의 태그가 아니라 캐시의 `kMemoryTag` 로 잡힌다
 * @details 변이: `insert` 가 태그 구간을 열지 않으면 글 사본이 부른 쪽(Game) 줄에 잡혀 두 단언이 모두 진다.
 */
SW_TEST_CASE( TextMeasureCacheTest, EntriesUseTheCacheTagNotTheCallerTag )
{
    sw::TextMeasureCache     cache( 4, "TestTextMeasureCache.Tag" );
    const sw::string         text( 256, 'x' ); // 작은 문자열 최적화를 넘겨 글 사본이 힙에 놓이게 한다
    const sw::TextMeasureKey key{ text, 0 };

    const sw::ScopedMemoryTag callerScope{ sw::MemoryTag::Game };
    const int64               cacheBytes = sw::Memory::getThreadLiveBytes( sw::TextMeasureCache::kMemoryTag );
    const int64               gameBytes  = sw::Memory::getThreadLiveBytes( sw::MemoryTag::Game );
    cache.insert( key, sw::float2{ 1.0f, 2.0f } );
    if constexpr ( sw::kMemoryTagScopesEnabled )
    {
        SW_EXPECT_TRUE( sw::Memory::getThreadLiveBytes( sw::TextMeasureCache::kMemoryTag ) - cacheBytes >= static_cast<int64>( text.size() ) );
        SW_EXPECT_EQUAL( gameBytes, sw::Memory::getThreadLiveBytes( sw::MemoryTag::Game ) );
    }
}

/**
 * @brief [TextMeasureCacheTest] 찾은 항목은 가장 최근에 쓴 것이 되어 다음 버리기에서 남고, 그다음으로 오래된 항목이 빠진다
 */
SW_TEST_CASE( TextMeasureCacheTest, FindKeepsAnEntryFromEviction )
{
    sw::TextMeasureCache cache( 4, "TestTextMeasureCache.Touch" );
    for ( uint64 key = 0; key < 4; ++key )
    {
        cache.insert( TextMeasureCacheTestInternal::makeKey( key ).get(), TextMeasureCacheTestInternal::makeSize( key ) );
    }
    SW_EXPECT_NOT_NULL( cache.find( TextMeasureCacheTestInternal::makeKey( 0 ).get() ) ); // 순서 {1, 2, 3, 0}

    cache.insert( TextMeasureCacheTestInternal::makeKey( 4 ).get(), TextMeasureCacheTestInternal::makeSize( 4 ) ); // 1 을 버린다
    SW_EXPECT_EQUAL( static_cast<size_t>( 4 ), TextMeasureCacheTestAccess::getCount( cache ) );
    SW_EXPECT_NULL( cache.find( TextMeasureCacheTestInternal::makeKey( 1 ).get() ) );
    SW_EXPECT_NOT_NULL( cache.find( TextMeasureCacheTestInternal::makeKey( 0 ).get() ) );
}

/**
 * @brief [TextMeasureCacheTest] 자주 쓰는 항목은 차가운 항목이 계속 쏟아져도 남고, 항목 수는 언제나 상한 이내다
 */
SW_TEST_CASE( TextMeasureCacheTest, HotEntrySurvivesAColdStreamAndCountStaysBounded )
{
    constexpr size_t kCapacity  = 16;
    constexpr uint64 kHotKey    = 1000000;
    constexpr uint64 kColdCount = 2000;

    sw::TextMeasureCache cache( kCapacity, "TestTextMeasureCache.Hot" );
    cache.insert( TextMeasureCacheTestInternal::makeKey( kHotKey ).get(), TextMeasureCacheTestInternal::makeSize( kHotKey ) );
    for ( uint64 cold = 0; cold < kColdCount; ++cold )
    {
        cache.insert( TextMeasureCacheTestInternal::makeKey( cold ).get(), TextMeasureCacheTestInternal::makeSize( cold ) );
        SW_REQUIRE_TRUE( TextMeasureCacheTestAccess::getCount( cache ) <= kCapacity );
        if ( cold % 4 == 0 )
        {
            const sw::float2* pHot = cache.find( TextMeasureCacheTestInternal::makeKey( kHotKey ).get() );
            SW_REQUIRE_NOT_NULL( pHot );
            SW_REQUIRE_EQUAL( TextMeasureCacheTestInternal::makeSize( kHotKey )._x, pHot->_x );
        }
    }
    SW_EXPECT_NULL( cache.find( TextMeasureCacheTestInternal::makeKey( 0 ).get() ) ); // 한 번 쓰고 안 쓴 항목은 사라졌다
}

/**
 * @brief [TextMeasureCacheTest] 적중 · 실패 · 비우기와 항목 수가 계측 칸에 맞게 센다(버리기에서도 항목 수가 어긋나지 않고, 캐시가 사라지면 몫을 뺀다)
 */
SW_TEST_CASE( TextMeasureCacheTest, StatsCountLookupsClearsAndItems )
{
    constexpr sw::string_view    kName  = "TestTextMeasureCache.Stats";
    const sw::CacheStatsSnapshot before = TextMeasureCacheTestInternal::readSnapshot( kName );
    {
        sw::TextMeasureCache cache( 4, kName );
        SW_EXPECT_NULL( cache.find( TextMeasureCacheTestInternal::makeKey( 1 ).get() ) ); // 실패 1
        for ( uint64 key = 0; key < 6; ++key )
        {
            cache.insert( TextMeasureCacheTestInternal::makeKey( key ).get(), TextMeasureCacheTestInternal::makeSize( key ) ); // 0 · 1 을 버린다
        }
        SW_EXPECT_NOT_NULL( cache.find( TextMeasureCacheTestInternal::makeKey( 5 ).get() ) ); // 적중 1
        SW_EXPECT_NOT_NULL( cache.find( TextMeasureCacheTestInternal::makeKey( 2 ).get() ) ); // 적중 2
        SW_EXPECT_NULL( cache.find( TextMeasureCacheTestInternal::makeKey( 99 ).get() ) );    // 실패 2

        const sw::CacheStatsSnapshot during = TextMeasureCacheTestInternal::readSnapshot( kName );
        SW_EXPECT_EQUAL( before._hitCount + 2, during._hitCount );
        SW_EXPECT_EQUAL( before._missCount + 2, during._missCount );
        SW_EXPECT_EQUAL( before._clearCount, during._clearCount );
        SW_EXPECT_EQUAL( before._itemCount + static_cast<int64>( TextMeasureCacheTestAccess::getCount( cache ) ), during._itemCount ); // 칸의 항목 수가 캐시의 실제 수와 같다

        TextMeasureCacheTestAccess::clear( cache );
        const sw::CacheStatsSnapshot cleared = TextMeasureCacheTestInternal::readSnapshot( kName );
        SW_EXPECT_EQUAL( before._clearCount + 1, cleared._clearCount );
        SW_EXPECT_EQUAL( before._itemCount, cleared._itemCount );
        SW_EXPECT_EQUAL( static_cast<size_t>( 0 ), TextMeasureCacheTestAccess::getCount( cache ) );

        cache.insert( TextMeasureCacheTestInternal::makeKey( 7 ).get(), TextMeasureCacheTestInternal::makeSize( 7 ) ); // 남겨 두고 소멸자가 몫을 빼는지 본다
    }
    const sw::CacheStatsSnapshot after = TextMeasureCacheTestInternal::readSnapshot( kName );
    SW_EXPECT_EQUAL( before._itemCount, after._itemCount );
}

/**
 * @brief [TextMeasureCacheTest] 해시가 부딪힌 다른 글은 적중이 아니다 — 크기를 돌려주지 않고 실패로 세며, 덮어쓰면 새 글만 남는다
 * @details 같은 해시에 글이 다르거나 문맥 해시가 다른 키를 만들어 본다. 해시만 키로 쓰던 옛 구현은 먼저 넣은 글의 크기를 그대로 돌려줬다.
 */
SW_TEST_CASE( TextMeasureCacheTest, CollidingHashWithDifferentTextIsAMiss )
{
    constexpr sw::string_view    kName  = "TestTextMeasureCache.Collision";
    const sw::CacheStatsSnapshot before = TextMeasureCacheTestInternal::readSnapshot( kName );

    sw::TextMeasureCache cache( 8, kName );
    constexpr uint64     kSharedHash = 42;
    const sw::float2     sizeA{ 10.0f, 1.0f };
    const sw::float2     sizeB{ 20.0f, 2.0f };

    cache.insert( TextMeasureKeyTestAccess::makeWithHash( kSharedHash, "alpha", 7 ), sizeA );
    const sw::float2* pSame = cache.find( TextMeasureKeyTestAccess::makeWithHash( kSharedHash, "alpha", 7 ) );
    SW_REQUIRE_NOT_NULL( pSame );
    SW_EXPECT_EQUAL( sizeA._x, pSame->_x );

    SW_EXPECT_NULL( cache.find( TextMeasureKeyTestAccess::makeWithHash( kSharedHash, "beta", 7 ) ) );  // 해시는 같고 글이 다르다
    SW_EXPECT_NULL( cache.find( TextMeasureKeyTestAccess::makeWithHash( kSharedHash, "alpha", 8 ) ) ); // 해시 · 글은 같고 문맥이 다르다
    const sw::CacheStatsSnapshot afterMiss = TextMeasureCacheTestInternal::readSnapshot( kName );
    SW_EXPECT_EQUAL( before._hitCount + 1, afterMiss._hitCount );
    SW_EXPECT_EQUAL( before._missCount + 2, afterMiss._missCount );

    cache.insert( TextMeasureKeyTestAccess::makeWithHash( kSharedHash, "beta", 7 ), sizeB ); // 같은 해시의 칸을 덮어쓴다
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), TextMeasureCacheTestAccess::getCount( cache ) );
    SW_EXPECT_NULL( cache.find( TextMeasureKeyTestAccess::makeWithHash( kSharedHash, "alpha", 7 ) ) );
    const sw::float2* pBeta = cache.find( TextMeasureKeyTestAccess::makeWithHash( kSharedHash, "beta", 7 ) );
    SW_REQUIRE_NOT_NULL( pBeta );
    SW_EXPECT_EQUAL( sizeB._x, pBeta->_x );
}

/**
 * @brief [TextMeasureCacheTest] 측정 캐시가 상한을 막 넘겨도 `TextLayoutEngine::measure` 는 앞서 잰 글을 다시 재지 않는다(가장 오래된 하나만 빠진다)
 * @details 서로 다른 글 상한 + 1 개를 재면 첫 글 하나만 버린다. 전부 비우는 구현이면 둘째 글을 다시 잴 때 실패(miss)지만, LRU 면 적중한다.
 */
SW_TEST_CASE( TextMeasureCacheTest, MeasureDoesNotRecomputeEarlierTextWhenTheCacheFills )
{
    constexpr uint32 kTextCount = 8193; // TextLayoutEngine.cpp 의 상한 8192 + 1

    sw::test::FakeFontSubsystemFixture fonts;
    sw::TextLayoutEngine               layout{ *fonts._fontService };
    sw::FontCatalogDef                 catalog = sw::test::FakeFontSubsystemFixture::makeCatalog( "Latin" );
    sw::test::FakeFontSubsystemFixture::addFamily( catalog, "Latin", "test/fonts/latin.ttf" );
    SW_REQUIRE_TRUE( fonts.initialize( catalog ) );

    sw::TextLayoutStyle style{};
    style._fontSize = 10.0f;

    const sw::CacheStatsSnapshot before = TextMeasureCacheTestInternal::readSnapshot( "TextMeasure" );
    for ( uint32 index = 0; index < kTextCount; ++index )
    {
        sw::fixed_string<sw::constant::buffer::kMax32> text;
        formatstring( text, "w%#", index );
        (void)layout.measure( text, style, 0.0f );
    }
    const sw::CacheStatsSnapshot filled = TextMeasureCacheTestInternal::readSnapshot( "TextMeasure" );
    SW_EXPECT_EQUAL( before._missCount + kTextCount, filled._missCount );
    SW_EXPECT_EQUAL( before._itemCount + static_cast<int64>( kTextCount ) - 1, filled._itemCount ); // 비우지 않았다 — 첫 글 하나만 빠졌다

    (void)layout.measure( "w1", style, 0.0f ); // 남은 것 중 가장 오래된 글
    const sw::CacheStatsSnapshot again = TextMeasureCacheTestInternal::readSnapshot( "TextMeasure" );
    SW_EXPECT_EQUAL( filled._hitCount + 1, again._hitCount );
    SW_EXPECT_EQUAL( filled._missCount, again._missCount ); // 다시 재지 않았다
}

SW_TEST_FILE_END()

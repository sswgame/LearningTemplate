#include "pch.h"

#include "Engine/Data/Asset/PreloadJob.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/AssetPinSetTestAccess.h"

SW_TEST_FILE_BEGIN( TestAssetPinSet )

// AssetPinSetTest — 미리 읽은 에셋 고정 세트: 예산을 넘으면 가장 오래 안 쓴 것부터 놓고(쓰기 · 다시 넣기가 순서를 새로 한다), 경로 철자는 정규화해 찾는다.
// 혼자 예산보다 큰 것은 붙들지 않는다. 토큰은 가짜 값이다(nogpu).

namespace
{
    sw::shared_ptr<const void> makePin()
    {
        return sw::make_shared<int32>( 0 );
    }
} // namespace

/**
 * @brief [AssetPinSetTest] 예산을 넘으면 가장 오래 안 쓴 것부터 놓는다 — `touch` 와 다시 넣기가 순서를 새로 한다
 */
SW_TEST_CASE( AssetPinSetTest, EvictsLeastRecentlyUsed )
{
    sw::AssetPinSet pins{ 30 };
    SW_REQUIRE_TRUE( pins.add( "game/a.mesh", makePin(), 10 ) );
    SW_REQUIRE_TRUE( pins.add( "game/b.mesh", makePin(), 10 ) );
    SW_REQUIRE_TRUE( pins.add( "game/c.mesh", makePin(), 10 ) );
    pins.touch( "game/a.mesh" );                                 // 순서: b, c, a
    SW_REQUIRE_TRUE( pins.add( "game/c.mesh", makePin(), 10 ) ); // 이미 든 것 — 순서만: b, a, c
    SW_REQUIRE_TRUE( pins.add( "game/d.mesh", makePin(), 15 ) ); // 45 > 30 → b, a 를 놓는다

    SW_EXPECT_FALSE( sw::AssetPinSetTestAccess::contains( pins, "game/b.mesh" ) );
    SW_EXPECT_FALSE( sw::AssetPinSetTestAccess::contains( pins, "game/a.mesh" ) );
    SW_EXPECT_TRUE( sw::AssetPinSetTestAccess::contains( pins, "game/c.mesh" ) );
    SW_EXPECT_TRUE( sw::AssetPinSetTestAccess::contains( pins, "game/d.mesh" ) );
    SW_EXPECT_EQUAL( size_t( 2 ), sw::AssetPinSetTestAccess::getCount( pins ) );
    SW_EXPECT_EQUAL( uint64( 25 ), sw::AssetPinSetTestAccess::getPinnedBytes( pins ) );
}

/**
 * @brief [AssetPinSetTest] 빈 토큰과 혼자 예산보다 큰 것은 붙들지 않고, 놓기 · 비우기가 합을 맞춘다. 경로 철자는 정규화해 찾는다
 */
SW_TEST_CASE( AssetPinSetTest, RejectsAndRemoves )
{
    SW_EXPECT_LOG( "AssetPinSet.AssetBytesLargerPin" ); // 예산보다 큰 것을 거절하는 경고가 이 테스트가 보려는 동작이다
    sw::AssetPinSet pins{ 20 };
    SW_EXPECT_FALSE( pins.add( "game/empty.mesh", nullptr, 1 ) );
    SW_EXPECT_FALSE( pins.add( "game/huge.mesh", makePin(), 21 ) );
    SW_EXPECT_EQUAL( size_t( 0 ), sw::AssetPinSetTestAccess::getCount( pins ) );

    SW_REQUIRE_TRUE( pins.add( "game/x/a.mesh", makePin(), 5 ) );
    SW_REQUIRE_TRUE( pins.add( "game/x/b.mesh", makePin(), 7 ) );
    SW_EXPECT_TRUE( sw::AssetPinSetTestAccess::contains( pins, "game\\x\\a.mesh" ) );
    SW_EXPECT_TRUE( pins.remove( "game\\x\\a.mesh" ) );
    SW_EXPECT_FALSE( pins.remove( "game/x/a.mesh" ) );
    SW_EXPECT_EQUAL( uint64( 7 ), sw::AssetPinSetTestAccess::getPinnedBytes( pins ) );

    pins.clear();
    SW_EXPECT_EQUAL( size_t( 0 ), sw::AssetPinSetTestAccess::getCount( pins ) );
    SW_EXPECT_EQUAL( uint64( 0 ), sw::AssetPinSetTestAccess::getPinnedBytes( pins ) );
    SW_REQUIRE_TRUE( pins.add( "game/x/b.mesh", makePin(), 7 ) ); // 비운 뒤 다시 넣을 수 있다
}

/**
 * @brief [AssetPinSetTest] 이미 든 것의 `touch` · 다시 넣기는 조회 키 글을 새로 잡지 않는다(읽기 캐시가 맞을 때마다 부른다)
 */
SW_TEST_CASE( AssetPinSetTest, TouchDoesNotAllocate )
{
    constexpr const utf8*            kPath = "game/characters/knight/mesh/knight_body_armor.mesh"; // 짧은 문자열 최적화보다 길다
    sw::AssetPinSet                  pins{ 30 };
    const sw::shared_ptr<const void> pin = makePin();
    SW_REQUIRE_TRUE( pins.add( kPath, pin, 10 ) );
    pins.touch( kPath ); // 키 자리의 용량을 한 번 잡는다

    const sw::test::ScopedAllocationCount allocations;
    pins.touch( kPath );
    const bool   bAdded = pins.add( kPath, pin, 10 );
    const uint64 count  = allocations.getCount();
    SW_EXPECT_TRUE( bAdded );
    if ( sw::test::ScopedAllocationCount::kCountsAreActive )
        SW_EXPECT_EQUAL( uint64( 0 ), count );
}

SW_TEST_FILE_END()

#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/Cache/AssetRefCountTable.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAssetRefCountTable )

// AssetRefCountTableTest — 텍스처 · 머티리얼 캐시가 함께 쓰는 참조 수 표: 같은 경로는 같은 칸, 마지막 참조에서 지움, 더 놓아도 되감기지 않음,
// 올리는 중이면 그 스레드가 끝날 때 지움(늦은 해제), 고정한 칸은 남김.

namespace
{
    struct FakeEntry
    {
        sw::unique_ptr<int32> _value;
        bool                  _bBusy{ false };
        bool                  _bPinned{ false };
    };

    struct FakePolicy
    {
        using Entry   = FakeEntry;
        using Payload = sw::unique_ptr<int32>;

        static bool    isBusy( const Entry& entry ) { return entry._bBusy; }
        static bool    isPinned( const Entry& entry ) { return entry._bPinned; }
        static Payload takePayload( Entry& entry ) { return std::move( entry._value ); }
    };

    using FakeTable = sw::AssetRefCountTable<FakePolicy>;

    /** @brief 캐시의 `acquire` 와 같은 길입니다(없으면 값을 만들고 참조를 하나 센다). */
    int32* acquireFake( FakeTable& table, const sw::string& key, int32 value )
    {
        FakeTable::Slot& slot = table.getOrCreate( key );
        if ( slot._value == nullptr )
            slot._value = sw::make_unique<int32>( value );
        table.addReference( slot );
        return slot._value.get();
    }
} // namespace

/**
 * @brief [AssetRefCountTableTest] 같은 경로는 같은 값을 주고, 마지막 참조를 놓으면 칸이 지워져 값이 꺼내지며, 다시 요청하면 새 값을 만든다
 */
SW_TEST_CASE( AssetRefCountTableTest, ReleasesAtZeroAndRecreates )
{
    FakeTable        table;
    const sw::string key{ "game/x/a.dds" };
    int32* const     pFirst = acquireFake( table, key, 1 );
    SW_EXPECT_TRUE( acquireFake( table, key, 2 ) == pFirst );
    SW_EXPECT_EQUAL( uint32( 2 ), table.find( key )->second.getRefCount() );

    sw::unique_ptr<int32> pErased;
    SW_EXPECT_TRUE( table.releaseReference( key, pErased ) == sw::AssetReferenceRelease::Referenced );
    SW_EXPECT_TRUE( pErased == nullptr );
    SW_EXPECT_TRUE( table.releaseReference( key, pErased ) == sw::AssetReferenceRelease::Erased );
    SW_REQUIRE_TRUE( pErased != nullptr );
    SW_EXPECT_EQUAL( 1, *pErased );
    SW_EXPECT_EQUAL( size_t( 0 ), table.size() );
    SW_EXPECT_TRUE( table.releaseReference( key, pErased ) == sw::AssetReferenceRelease::NotFound );

    int32* const pAgain = acquireFake( table, key, 3 );
    SW_EXPECT_EQUAL( 3, *pAgain );
    SW_EXPECT_TRUE( acquireFake( table, key, 4 ) == pAgain ); // 다시 만든 칸도 같은 경로에는 같은 값을 준다
}

/**
 * @brief [AssetRefCountTableTest] 쥔 수보다 많이 놓아도 참조 수가 되감기지 않는다
 * @details 변이: 0 을 막지 않으면 참조 수가 42억으로 감겨 다음 획득 · 놓기 짝 뒤에도 칸이 남는다.
 */
SW_TEST_CASE( AssetRefCountTableTest, OverReleaseDoesNotWrap )
{
    FakeTable        table;
    const sw::string key{ "game/x/b.material.xml" };
    FakeTable::Slot& slot = table.getOrCreate( key ); // 고정한 칸(CPU 텍스처)처럼 참조 없이 만든다
    slot._bPinned         = true;
    sw::unique_ptr<int32> pErased;
    SW_EXPECT_TRUE( table.releaseReference( key, pErased ) == sw::AssetReferenceRelease::OverReleased );
    SW_EXPECT_EQUAL( uint32( 0 ), slot.getRefCount() );

    (void)acquireFake( table, key, 1 );
    SW_EXPECT_TRUE( table.releaseReference( key, pErased ) == sw::AssetReferenceRelease::Pinned );
    SW_EXPECT_EQUAL( size_t( 1 ), table.size() );
    slot._bPinned = false; // 소유자가 놓았다
    SW_EXPECT_TRUE( table.eraseIfUnused( table.find( key ), pErased ) );
    SW_EXPECT_EQUAL( size_t( 0 ), table.size() );
}

/**
 * @brief [AssetRefCountTableTest] 올리는 중인 칸은 마지막 참조를 놓아도 남고, 올리던 쪽이 표시를 내린 뒤 `eraseIfUnused` 가 지운다
 */
SW_TEST_CASE( AssetRefCountTableTest, BusySlotIsErasedByLoader )
{
    FakeTable        table;
    const sw::string key{ "game/x/c.dds" };
    (void)acquireFake( table, key, 1 );
    table.find( key )->second._bBusy = true;
    sw::unique_ptr<int32> pErased;
    SW_EXPECT_TRUE( table.releaseReference( key, pErased ) == sw::AssetReferenceRelease::Deferred );
    SW_EXPECT_TRUE( pErased == nullptr );
    SW_EXPECT_FALSE( table.eraseIfUnused( table.find( key ), pErased ) ); // 아직 올리는 중

    table.find( key )->second._bBusy = false;
    SW_EXPECT_TRUE( table.eraseIfUnused( table.find( key ), pErased ) );
    SW_REQUIRE_TRUE( pErased != nullptr );
    SW_EXPECT_EQUAL( 1, *pErased );
    SW_EXPECT_EQUAL( size_t( 0 ), table.size() );
}

SW_TEST_FILE_END()

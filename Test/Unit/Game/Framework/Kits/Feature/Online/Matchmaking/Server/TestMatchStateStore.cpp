// MatchStateStoreTest — 경기 상태의 저장소 왕복(메모리 저장소): 다시 읽기, 수명 지남, 크기 상한, 지우기, 낮은 순번이 높은 순번을 덮지 않는 것.
// 온라인 키트라 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchStateStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMatchStateStore )

using namespace sw;

namespace
{
    constexpr UnixMilliseconds kNow{ 1700000000000ll };

    MatchStateSettings makePolicy()
    {
        MatchStateSettings policy;
        policy._saveInterval = Duration::fromSeconds( 5 );
        policy._lifetime     = Duration::fromSeconds( 600 );
        policy._maxBytes     = 64;
        return policy;
    }

    /** @brief 새 프로세스처럼 읽어 게임 바이트를 돌려줍니다. */
    vector<uint8> loadAt( MemoryServiceStore& store, UnixMilliseconds now )
    {
        MatchStateStore state;
        state.initialize( &store, 1, makePolicy(), nullptr );
        state.startLoading( now );
        vector<uint8> bytes;
        SW_EXPECT_FALSE( state.tryGetLoaded( bytes ) );
        (void)store.pollCompletions();
        SW_EXPECT_TRUE( state.tryGetLoaded( bytes ) );
        return bytes;
    }
} // namespace

/** @brief [MatchStateStoreTest] 저장한 바이트는 다음 실행이 읽고, 수명이 지났거나 지운 뒤면 비어 있으며, 상한을 넘는 저장은 버린다 */
SW_TEST_CASE( MatchStateStoreTest, SaveLoadExpireRemove )
{
    MemoryServiceDatabase database;
    MemoryServiceStore    store( &database );
    MatchStateStore       state;
    state.initialize( &store, 1, makePolicy(), nullptr );
    const vector<uint8> first{ 1, 2, 3 };
    state.save( first, kNow );
    (void)store.pollCompletions();
    SW_EXPECT_TRUE( loadAt( store, kNow ) == first );
    SW_EXPECT_TRUE( loadAt( store, UnixMilliseconds{ kNow.count() + 601000 } ).empty() );

    // 같은 밀리초의 두 번째 저장도 순번이 올라 앞의 것을 덮는다
    const vector<uint8> second{ 4 };
    state.save( second, kNow );
    (void)store.pollCompletions();
    SW_EXPECT_TRUE( loadAt( store, kNow ) == second );

    SW_EXPECT_LOG( "MatchStateStore.TooLarge" );
    state.save( vector<uint8>( 65, uint8{ 9 } ), kNow );
    SW_EXPECT_TRUE( loadAt( store, kNow ) == second );

    // 같은 인스턴스는 기동 때 읽은 값이 아니라 마지막에 맡긴 값을 돌려준다
    vector<uint8> current;
    SW_EXPECT_TRUE( state.tryGetLoaded( current ) );
    SW_EXPECT_TRUE( current == second );

    state.remove( kNow );
    SW_EXPECT_TRUE( state.tryGetLoaded( current ) );
    SW_EXPECT_TRUE( current.empty() );
    (void)store.pollCompletions();
    SW_EXPECT_TRUE( loadAt( store, kNow ).empty() );
    SW_EXPECT_EQUAL( 0, state.getPendingCount() );
}

/** @brief [MatchStateStoreTest] 더 이른 순번의 쓰기는 저장된 더 늦은 상태를 덮지 않는다 */
SW_TEST_CASE( MatchStateStoreTest, OlderSequenceDoesNotOverwrite )
{
    MemoryServiceDatabase database;
    MemoryServiceStore    store( &database );
    MatchStateStore       newer;
    MatchStateStore       older;
    newer.initialize( &store, 1, makePolicy(), nullptr );
    older.initialize( &store, 1, makePolicy(), nullptr );
    const vector<uint8> kept{ 1 };
    newer.save( kept, UnixMilliseconds{ kNow.count() + 1000 } );
    older.save( vector<uint8>{ 2 }, kNow );
    (void)store.pollCompletions();
    SW_EXPECT_TRUE( loadAt( store, kNow ) == kept );
}

SW_TEST_FILE_END()

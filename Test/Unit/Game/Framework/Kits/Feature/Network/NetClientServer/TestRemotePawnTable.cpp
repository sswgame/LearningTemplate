#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemotePawnTable.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRemotePawnTable )

using namespace sw;

namespace
{
    struct TestRemote
    {
        GameObjectHandle _object{};
        uint32           _netObjectID{ 0 };
        uint32           _spawnCount{ 0 };
    };
} // namespace

/**
 * @brief [RemotePawnTableTest] 처음 보인 복제 객체만 세우고, 보이는 id 목록에서 빠진 항목만 거둔다
 * @details 음성 대조: 이미 있는 항목을 다시 세우면 세운 수가 2 가 되고, 목록에서 빠진 항목을 거두지 않으면 남는다.
 */
SW_TEST_CASE( RemotePawnTableTest, SpawnsNewAndRemovesUnseen )
{
    RemotePawnTable<TestRemote> table;
    uint32                      destroyedCount = 0;
    const auto                  spawn          = []( TestRemote& added )
    { ++added._spawnCount; };
    const auto destroy = [&destroyedCount]( const TestRemote& )
    { ++destroyedCount; };

    table.retainVisible( vector<uint32>{ 7, 9 }, destroy );
    (void)table.getOrCreate( 7, spawn );
    (void)table.getOrCreate( 9, spawn );
    SW_EXPECT_EQUAL( size_t( 2 ), table.getCount() );

    table.retainVisible( vector<uint32>{ 7 }, destroy ); // 9 는 이번 프레임에 보이지 않는다
    const TestRemote& seven = table.getOrCreate( 7, spawn );
    SW_EXPECT_EQUAL( 1u, seven._spawnCount );
    SW_EXPECT_EQUAL( 1u, destroyedCount );
    SW_REQUIRE_EQUAL( size_t( 1 ), table.getCount() );
    SW_EXPECT_EQUAL( 7u, table.getEntries()[0]._netObjectID );

    table.clear( destroy );
    SW_EXPECT_EQUAL( 2u, destroyedCount );
    SW_EXPECT_EQUAL( size_t( 0 ), table.getCount() );
}

/**
 * @brief [RemotePawnTableTest] 복제 id 가 보이는 동안은 게임이 그 프레임에 자리를 정하지 않아도(표본 · 바닥 찾기 실패) 몸을 지우지 않는다
 * @details 그 프레임에 `getOrCreate` 하지 않은 항목까지 거두면 자리 계산의 `continue` 하나(사격장의 바닥 틱 모름 · 허브의 씬에 없는 바닥)가 상대 폰을 한 프레임 지운다.
 *          두 클라이언트 시나리오의 끝 대기(`hub_walk_south` 의 `Object.Exists HubRemotePawn == 0`)는 그 한 프레임을 상대가 나간 것으로 읽을 수 있다.
 *          음성 대조: 거두는 조건을 "이번 프레임에 `getOrCreate` 하지 않음" 으로 되돌리면 둘째 프레임에서 지운 수가 1 이 되고 다시 세운 수가 2 가 된다.
 */
SW_TEST_CASE( RemotePawnTableTest, KeepsVisibleEntryTheGameSkipped )
{
    RemotePawnTable<TestRemote> table;
    uint32                      destroyedCount = 0;
    const auto                  spawn          = []( TestRemote& added )
    { ++added._spawnCount; };
    const auto destroy = [&destroyedCount]( const TestRemote& )
    { ++destroyedCount; };
    const vector<uint32> listVisible{ 3, 7, 40 }; // 자기 폰(3) · 기믹(40) 같은 다른 id 가 섞인다

    table.retainVisible( listVisible, destroy );
    (void)table.getOrCreate( 7, spawn );

    table.retainVisible( listVisible, destroy ); // 이 프레임은 표본을 읽지 못해 getOrCreate 하지 않는다
    SW_EXPECT_EQUAL( 0u, destroyedCount );
    SW_REQUIRE_EQUAL( size_t( 1 ), table.getCount() );

    table.retainVisible( listVisible, destroy );
    const TestRemote& seven = table.getOrCreate( 7, spawn );
    SW_EXPECT_EQUAL( 1u, seven._spawnCount );
    SW_EXPECT_EQUAL( 0u, destroyedCount );
}

/**
 * @brief [RemotePawnTableTest] 보인 차례가 뒤섞여도 항목은 id 오름차순이고, 같은 id 를 다시 세우지 않는다
 * @details `getOrCreate` 가 이분 탐색이라 끝에 붙이는 구현으로 되돌리면 3 을 못 찾아 다시 세운다.
 */
SW_TEST_CASE( RemotePawnTableTest, KeepsEntriesSortedByNetObjectID )
{
    RemotePawnTable<TestRemote> table;
    const auto                  spawn = []( TestRemote& added )
    { ++added._spawnCount; };

    for ( const uint32 netObjectID : { 9u, 3u, 40u, 3u, 9u } )
    {
        (void)table.getOrCreate( netObjectID, spawn );
    }

    SW_REQUIRE_EQUAL( size_t( 3 ), table.getCount() );
    SW_EXPECT_EQUAL( 3u, table.getEntries()[0]._netObjectID );
    SW_EXPECT_EQUAL( 9u, table.getEntries()[1]._netObjectID );
    SW_EXPECT_EQUAL( 40u, table.getEntries()[2]._netObjectID );
    for ( const TestRemote& remote : table.getEntries() )
    {
        SW_EXPECT_EQUAL( 1u, remote._spawnCount );
    }
}

SW_TEST_FILE_END()

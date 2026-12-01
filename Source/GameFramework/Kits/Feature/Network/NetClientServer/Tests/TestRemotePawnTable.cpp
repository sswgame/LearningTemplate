#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Foundation/GameObjectHandle.h"

#include "GameFramework/Kits/Feature/Network/NetClientServer/RemotePawnTable.h"

using namespace sw;

namespace
{
    struct TestRemote
    {
        GameObjectHandle _object{};
        uint32           _netObjectID{ 0 };
        uint32           _spawnCount{ 0 };
        uint8            _bSeen{ SW_FALSE };
    };
} // namespace

/**
 * @brief [RemotePawnTableTest] 처음 보인 복제 객체만 세우고, 다음 프레임에 보이지 않은 항목만 거둔다
 * @details 음성 대조: 이미 있는 항목을 다시 세우면 세운 수가 2 가 되고, 표시를 지우지 않으면 사라진 항목이 남는다.
 */
SW_TEST_CASE( RemotePawnTableTest, SpawnsNewAndRemovesUnseen )
{
    RemotePawnTable<TestRemote> table;
    uint32                      destroyedCount = 0;
    const auto                  spawn          = []( TestRemote& added )
    { ++added._spawnCount; };
    const auto destroy = [&destroyedCount]( const TestRemote& )
    { ++destroyedCount; };

    table.beginFrame();
    (void)table.acquire( 7, spawn );
    (void)table.acquire( 9, spawn );
    table.endFrame( destroy );
    SW_EXPECT_EQUAL( size_t( 2 ), table.getCount() );

    table.beginFrame();
    const TestRemote& seven = table.acquire( 7, spawn ); // 9 는 이번 프레임에 보이지 않는다
    SW_EXPECT_EQUAL( 1u, seven._spawnCount );
    table.endFrame( destroy );
    SW_EXPECT_EQUAL( 1u, destroyedCount );
    SW_REQUIRE_EQUAL( size_t( 1 ), table.getCount() );
    SW_EXPECT_EQUAL( 7u, table.getEntries()[0]._netObjectID );

    table.clear( destroy );
    SW_EXPECT_EQUAL( 2u, destroyedCount );
    SW_EXPECT_EQUAL( size_t( 0 ), table.getCount() );
}

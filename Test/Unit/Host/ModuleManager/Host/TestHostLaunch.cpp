// ModuleStateTableTest — 호스트의 모듈 맡김 칸(nogpu): 맡긴 바이트는 한 번만 꺼내지고, 같은 키에 다시 맡기면 뒤의 것이 남는다.
#include "pch.h"

#include "Framework/TestCaseRegistration.h"
#include "Host/ModuleManager/Host/HostLaunch.h"

SW_TEST_FILE_BEGIN( TestHostLaunch )

using namespace sw;

/** @brief [ModuleStateTableTest] 꺼내면 칸이 빈다 — 리로드 뒤 한 번 되찾은 상태를 다음 리로드가 다시 얹지 않는다 */
SW_TEST_CASE( ModuleStateTableTest, TakeEmptiesTheSlot )
{
    ModuleStateTable table;
    vector<uint8>    listTaken;
    SW_EXPECT_FALSE( table.take( "editor.undo", listTaken ) ); // 맡긴 적 없는 키

    table.store( "editor.undo", vector<uint8>{ 1, 2, 3 } );
    table.store( "game.state", vector<uint8>{ 9 } );
    SW_REQUIRE_TRUE( table.take( "editor.undo", listTaken ) );
    SW_EXPECT_TRUE( listTaken == ( vector<uint8>{ 1, 2, 3 } ) );
    SW_EXPECT_FALSE( table.take( "editor.undo", listTaken ) ); // 두 번째는 없다

    SW_REQUIRE_TRUE( table.take( "game.state", listTaken ) ); // 다른 키는 그대로 남아 있었다
    SW_EXPECT_TRUE( listTaken == ( vector<uint8>{ 9 } ) );
}

/** @brief [ModuleStateTableTest] 같은 키에 다시 맡기면 앞의 것을 버린다 */
SW_TEST_CASE( ModuleStateTableTest, StoreReplacesTheSameKey )
{
    ModuleStateTable table;
    table.store( "kit.run", vector<uint8>{ 1 } );
    table.store( "kit.run", vector<uint8>{ 7, 8 } );
    vector<uint8> listTaken;
    SW_REQUIRE_TRUE( table.take( "kit.run", listTaken ) );
    SW_EXPECT_TRUE( listTaken == ( vector<uint8>{ 7, 8 } ) );
    SW_EXPECT_FALSE( table.take( "kit.run", listTaken ) );
}

SW_TEST_FILE_END()

// ModuleStateTableTest — 호스트의 모듈 맡김 칸(nogpu): 맡긴 바이트는 한 번만 꺼내지고, 같은 키에 다시 맡기면 뒤의 것이 남는다.
// HostLaunchTest — 개발 구성의 호스트가 개발 계층 없이 서지 않는다(배포의 반대쪽은 배포 빌드에 테스트가 없어 보지 않는다).
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Module/IDevToolsModule.h"

#include "Host/ModuleManager/Host/HostLaunch.h"

#include "Framework/TestCaseRegistration.h"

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

/** @brief [HostLaunchTest] 개발 구성인데 개발 계층을 주지 않으면 호스트 범위를 세우지 않고 오류로 멈춘다 — 핫 리로드 · 개발 도구 없이 조용히 서지 않는다 */
SW_TEST_CASE( HostLaunchTest, DevelopmentHostWithoutTheDevLayerFails, ._timeout = Duration::fromSeconds( 60 ), ._bIsolated = true )
{
    if constexpr ( build::kShipping )
    {
        SW_TEST_SKIP( "a shipping host has no dev layer - nullptr is its normal path" );
    }
    else
    {
        SW_EXPECT_LOG( "HostLaunch.DevLayerMismatch" );
        const unique_ptr<HostLaunch> pLaunch = make_unique<HostLaunch>();
        SW_EXPECT_FALSE( pLaunch->initializeHostScope( ModuleTypeLoaderDelegate{}, "HostLaunchTest", nullptr ) );
        SW_EXPECT_NULL( pLaunch->findDevToolsModule() );
        SW_EXPECT_EQUAL( uint32( 0 ), pLaunch->getHostScope().getSubsystemCount() ); // 아무것도 걸지 않고 돌아왔다
    }
}

SW_TEST_FILE_END()

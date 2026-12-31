// ModuleStateTableTest — 호스트의 모듈 맡김 칸(nogpu): 맡긴 바이트는 한 번만 꺼내지고, 같은 키에 다시 맡기면 뒤의 것이 남는다.
// HostLaunchTest — 개발 구성의 호스트가 개발 계층 없이 서지 않는다(배포의 반대쪽은 배포 빌드에 테스트가 없어 보지 않는다). 부팅 열이 주 스레드에 바탕 메모리 태그를 건다.
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Concurrency/thread.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Module/IDevToolsModule.h"

#include "Host/GameHost/HostLaunch.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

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

/**
 * @brief [HostLaunchTest] 부팅 열이 사는 동안 주 스레드의 바탕 태그는 EngineMisc 이고 여기서 띄운 스레드가 이어받으며, 사라지면 앞 태그로 돌아간다
 * @details 서브시스템 · 프레임 단계 밖의 기동 · 종료 할당(자동화 시나리오 읽기, 창 · 콜백 등록)이 Unknown 으로 새지 않게 한다.
 */
SW_TEST_CASE( HostLaunchTest, HostTagsItsThreadWhileItLives )
{
    if constexpr ( kMemoryTagScopesEnabled == false )
    {
        SW_TEST_SKIP( "memory tag scopes are compiled out in shipping" );
    }
    else
    {
        const ScopedMemoryTag baseTag{ MemoryTag::Unknown };
        MemoryTag             threadTag{ MemoryTag::Unknown };
        {
            const unique_ptr<HostLaunch> pLaunch = make_unique<HostLaunch>();
            SW_EXPECT_TRUE( Memory::getCurrentMemoryTag() == MemoryTag::EngineMisc );
            sw::thread worker{ ThreadTestAccess::getKey(), "HostLaunchTag", [&threadTag]()
            { threadTag = Memory::getCurrentMemoryTag(); } };
            worker.join();
        }
        SW_EXPECT_TRUE( threadTag == MemoryTag::EngineMisc );
        SW_EXPECT_TRUE( Memory::getCurrentMemoryTag() == MemoryTag::Unknown );
    }
}

SW_TEST_FILE_END()

// NetEmulationSubsystemTest — 세션 샤드에 건 회선 흉내를 다시 찾는 규칙(nogpu, 루프백 포트 0): 이 서브시스템이 감싸고 세션이 지금 든 것만 흉내로 돌려준다.
// 개발 명령 `net.emulation` 의 틀린 덮어쓰기는 엔진의 세션을 봐서 여기서 부르지 않는다(시나리오 dev_commands · net_conditions 가 명령을 돌린다).
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Tools/Network/NetEmulationSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Foundation/Network/Transport/Datagram/NetEmulationTransport.h"
#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/LoopbackServerConfig.h"
#include "Unit/Engine/Network/Session/NetSessionSubsystemTestAccess.h"
#include "Unit/Foundation/Network/Security/FakeNetSecurityProvider.h"

SW_TEST_FILE_BEGIN( TestNetEmulationSubsystem )

using namespace sw;

namespace
{
    /** @brief 평문 서버 세션을 루프백의 OS 가 고른 포트에 엽니다(이미 열려 있으면 다시 연다). */
    [[nodiscard]] bool openServerSession( NetSessionSubsystem& session )
    {
        ServerConfig config        = test::LoopbackServerConfig::make();
        config._bGameConnectTicket = false;
        NetSessionParams params;
        return NetSessionSubsystemTestAccess::tryMakeServerParams( session, config, params ) && session.initialize( params );
    }
} // namespace

/** @brief [NetEmulationSubsystemTest] 감싼 샤드만 흉내로 찾고, 데코레이터를 푼 뒤 다시 연 세션의 샤드는 옛 흉내로 돌려주지 않는다 */
SW_TEST_CASE( NetEmulationSubsystemTest, FindsOnlyTheEmulationTheSessionHolds )
{
    test::FakeNetSecurityProvider provider; // 세션보다 먼저 선언한다(`TestNetSessionTicketLink.cpp` 와 같은 세우기)
    NetSessionSubsystem           session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    session.getConnectSecurity().setProvider( &provider );
    NetEmulationSubsystem emulation{ session };
    NetEmulationSubsystem idleEmulation{ session }; // 데코레이터를 걸지 않은 서브시스템 — 감싼 적이 없다
    SW_REQUIRE_TRUE( emulation.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( openServerSession( session ) );
    SW_REQUIRE_TRUE( session.getShardCount() >= 1 );

    NetEmulationTransport* const pEmulation = emulation.find( session, 0 );
    SW_REQUIRE_NOT_NULL( pEmulation );
    SW_EXPECT_FALSE( pEmulation->getDefaultConditions().isActive() ); // 시작 값(`-gv_netEmulation*`)이 모두 0 이면 그대로 넘긴다
    SW_EXPECT_NULL( emulation.find( session, -1 ) );
    SW_EXPECT_NULL( emulation.find( session, session.getShardCount() ) );
    SW_EXPECT_NULL( idleEmulation.find( session, 0 ) );

    emulation.shutdownSubsystem(); // 데코레이터를 푼다
    SW_REQUIRE_TRUE( openServerSession( session ) );
    SW_EXPECT_NULL( emulation.find( session, 0 ) ); // 다시 연 샤드는 감싸지 않았다 — 앞 세션의 흉내 주소를 돌려주지 않는다
    session.shutdown();
    session.getConnectSecurity().setProvider( nullptr );
}

/**
 * @brief [NetEmulationSubsystemTest] 세션이 남이 만든 데코레이터를 들면 흉내로 돌려주지 않는다 — 형식이 같아도 자기가 만든 것만 알아본다
 * @details 세션을 둘 둬 두 흉내가 함께 살아 있게 한다. 한 세션을 다시 열면 앞 흉내가 사라져 뒤 흉내가 같은 주소를 받을 수 있다.
 */
SW_TEST_CASE( NetEmulationSubsystemTest, AnotherOwnersDecoratorIsNotReturned )
{
    test::FakeNetSecurityProvider provider;
    NetSessionSubsystem           session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    NetSessionSubsystem           otherSession{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    otherSession.setRunWireContent( NetSessionWireContent{} );
    session.getConnectSecurity().setProvider( &provider );
    otherSession.getConnectSecurity().setProvider( &provider );
    NetEmulationSubsystem emulation{ session };
    NetEmulationSubsystem otherEmulation{ otherSession };
    SW_REQUIRE_TRUE( emulation.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( otherEmulation.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( openServerSession( session ) );
    SW_REQUIRE_TRUE( openServerSession( otherSession ) );

    SW_EXPECT_NOT_NULL( emulation.find( session, 0 ) );
    SW_EXPECT_NOT_NULL( otherEmulation.find( otherSession, 0 ) );
    SW_EXPECT_NULL( emulation.find( otherSession, 0 ) ); // 데코레이터는 있지만 이 서브시스템의 것이 아니다
    otherEmulation.shutdownSubsystem();
    emulation.shutdownSubsystem();
    otherSession.shutdown();
    session.shutdown();
    otherSession.getConnectSecurity().setProvider( nullptr );
    session.getConnectSecurity().setProvider( nullptr );
}

/** @brief [NetEmulationSubsystemTest] 표에 없는 프리셋 이름은 오류를 남기고 흉내 없이(꺼진 조건) 감싼다 — 낱값으로 대신하지 않는다 */
SW_TEST_CASE( NetEmulationSubsystemTest, UnknownPresetLeavesTheLineUntouched )
{
    SW_EXPECT_LOG( "NetEmulationSubsystem.GvNetEmulationPresetNotPreset" );
    GlobalVariableInfo* const pPreset = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( "gv_netEmulationPreset" );
    SW_REQUIRE_NOT_NULL( pPreset );
    test::ScopedGlobalVariableValue presetValue{ *pPreset, "no-such-preset" };
    SW_REQUIRE_TRUE( presetValue.isApplied() );

    test::FakeNetSecurityProvider provider;
    NetSessionSubsystem           session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    session.getConnectSecurity().setProvider( &provider );
    NetEmulationSubsystem emulation{ session };
    SW_REQUIRE_TRUE( emulation.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_TRUE( openServerSession( session ) );
    NetEmulationTransport* const pEmulation = emulation.find( session, 0 );
    SW_REQUIRE_NOT_NULL( pEmulation );
    SW_EXPECT_FALSE( pEmulation->getDefaultConditions().isActive() );
    emulation.shutdownSubsystem();
    session.shutdown();
    session.getConnectSecurity().setProvider( nullptr );
}

SW_TEST_FILE_END()

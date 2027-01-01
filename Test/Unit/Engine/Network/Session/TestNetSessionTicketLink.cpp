// NetSessionTicketLinkTest — 씬 넷 링크의 `_bTicketRequired` · `_bLocalPlayer` 는 세션을 연 인자에서 온다(nogpu, 루프백 포트 0).
#include "pch.h"

#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/Network/ServerConfig.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Network/Session/LoopbackServerConfig.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/Security/FakeNetSecurityProvider.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestNetSessionTicketLink )

using namespace sw;

namespace
{
    /** @brief 두 세션을 번갈아 갱신하며 @p isDone 이 참이 될 때까지 기다립니다. 시한이 지나면 false 입니다. */
    template <typename FPredicate>
    bool pollUntil( NetSessionSubsystem& server, NetSessionSubsystem& client, const FPredicate& isDone )
    {
        return test::TestRunner::waitUntil( [&server, &client, &isDone]()
        {
            server.update();
            client.update();
            return isDone();
        } );
    }

    /** @brief 아무 토큰도 모르는 인증기입니다. 묶였는지만 본다. */
    class UnknownTokenAuthenticator final : public INetConnectAuthenticator
    {
    public:
        NetAuthenticationResult authenticate( const uint8*, int32, NetSessionSecret&, uint64& ) override { return NetAuthenticationResult::Rejected; }
    };
} // namespace

/** @brief [NetSessionTicketLinkTest] 접속 티켓을 켠 서버 설정으로 연 세션만 링크가 티켓을 요구한다고 알리고, 닫으면 남지 않는다 */
SW_TEST_CASE( NetSessionTicketLinkTest, LinkFollowsTheServerConfig )
{
    test::FakeNetSecurityProvider provider;
    NetSessionSubsystem           session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    session.getConnectSecurity().setProvider( &provider );
    ServerConfig config = test::LoopbackServerConfig::make();

    config._bGameConnectTicket = true;
    optional<NetSessionParams> params = NetSessionParams::tryMakeServer( config, session.getConnectSecurity() );
    SW_REQUIRE_TRUE( params.has_value() );
    SW_REQUIRE_TRUE( session.initialize( *params ) );
    SW_EXPECT_TRUE( session.makeNetLink()._bTicketRequired == SW_TRUE );

    config._bGameConnectTicket = false;
    params = NetSessionParams::tryMakeServer( config, session.getConnectSecurity() );
    SW_REQUIRE_TRUE( params.has_value() );
    SW_REQUIRE_TRUE( session.initialize( *params ) );
    SW_EXPECT_TRUE( session.makeNetLink()._bTicketRequired == SW_FALSE );
    session.shutdown();
    session.getConnectSecurity().setProvider( nullptr );
}

/** @brief [NetSessionTicketLinkTest] 결함: 서버 설정으로 여는 게임 포트가 연결 상한을 채우지 않아 샤드마다 16 명만 받았다. 설정의 상한이 그대로 옮겨지고, 상한이 없는 설정은 열지 않는다 */
SW_TEST_CASE( NetSessionTicketLinkTest, ServerConfigDecidesTheConnectionLimit )
{
    SW_EXPECT_LOG( "ServerConfig.GameConnectionLimitMissing" );
    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    ServerConfig        config         = test::LoopbackServerConfig::make();
    config._maxGameConnectionsPerShard = 100;
    optional<NetSessionParams> params = NetSessionParams::tryMakeServer( config, session.getConnectSecurity() );
    SW_REQUIRE_TRUE( params.has_value() );
    SW_EXPECT_EQUAL( 100, params->_hostSettings._maxConnections );

    config._maxGameConnectionsPerShard = 0;
    SW_EXPECT_FALSE( NetSessionParams::tryMakeServer( config, session.getConnectSecurity() ).has_value() );
}

/** @brief [NetSessionTicketLinkTest] 링크는 이 프로세스에서 플레이하는 사람이 있는 서버(리슨 호스트)를 알린다 — 서버 설정으로 연 전용 서버와 클라이언트는 아니다 */
SW_TEST_CASE( NetSessionTicketLinkTest, LinkTellsAListenHostFromADedicatedServer )
{
    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    const ServerConfig config = test::LoopbackServerConfig::make();
    optional<NetSessionParams> params = NetSessionParams::tryMakeServer( config, session.getConnectSecurity() );
    SW_REQUIRE_TRUE( params.has_value() );
    SW_REQUIRE_TRUE( session.initialize( *params ) );
    SW_EXPECT_TRUE( session.makeNetLink()._bLocalPlayer == SW_FALSE );

    params->_bLocalPlayer = true;
    SW_REQUIRE_TRUE( session.initialize( *params ) );
    SW_EXPECT_TRUE( session.makeNetLink()._bLocalPlayer == SW_TRUE );

    NetSessionParams clientParams;
    clientParams._role          = NetSessionRole::Client;
    clientParams._serverAddress = NetAddress::makeLoopback( session.getListenPort() );
    clientParams._bLocalPlayer  = true; // 서버만 읽는다
    SW_REQUIRE_TRUE( session.initialize( clientParams ) );
    SW_EXPECT_TRUE( session.makeNetLink()._bLocalPlayer == SW_FALSE );
    session.shutdown();
}

/** @brief [NetSessionTicketLinkTest] 결함: 엔진 종료가 모듈 라이브러리를 내린 뒤에 세션을 닫아, 봉인기를 만든 모듈의 사라진 코드를 불렀다 — 종료의 앞 단계(`stopSubsystem`)에서 이미 닫힌다 */
SW_TEST_CASE( NetSessionTicketLinkTest, EncryptedSessionClosesBeforeModulesUnload )
{
    test::FakeNetSecurityProvider provider;
    NetSessionSubsystem           session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    session.getConnectSecurity().setProvider( &provider );
    ServerConfig config        = test::LoopbackServerConfig::make();
    config._bGameConnectTicket = true;
    optional<NetSessionParams> params = NetSessionParams::tryMakeServer( config, session.getConnectSecurity() );
    SW_REQUIRE_TRUE( params.has_value() );
    SW_REQUIRE_TRUE( session.initialize( *params ) );
    session.stopSubsystem();
    SW_EXPECT_FALSE( session.isActive() );
    session.shutdownSubsystem(); // 이미 닫혔다
    session.getConnectSecurity().setProvider( nullptr );
}

/** @brief [NetSessionTicketLinkTest] 암호 제공자가 내려가기 전에 그 봉인기를 쥔 세션이 닫히고 접속 보안 자리가 빈다 — 서브시스템의 종료 순서에 기대지 않는다 */
SW_TEST_CASE( NetSessionTicketLinkTest, RetiringProviderClosesTheSession )
{
    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    {
        test::FakeNetSecurityProvider provider;
        session.getConnectSecurity().setProvider( &provider );
        ServerConfig config        = test::LoopbackServerConfig::make();
        config._bGameConnectTicket = true;
        optional<NetSessionParams> params = NetSessionParams::tryMakeServer( config, session.getConnectSecurity() );
        SW_REQUIRE_TRUE( params.has_value() );
        SW_REQUIRE_TRUE( session.initialize( *params ) );
        provider.retire();
        SW_EXPECT_FALSE( session.isActive() );
        SW_EXPECT_NULL( session.getConnectSecurity().findProvider() );
        // 평문 세션은 제공자와 무관하다.
        session.getConnectSecurity().setProvider( &provider );
        config._bGameConnectTicket = false;
        params = NetSessionParams::tryMakeServer( config, session.getConnectSecurity() );
        SW_REQUIRE_TRUE( params.has_value() );
        SW_REQUIRE_TRUE( session.initialize( *params ) );
    }
    SW_EXPECT_TRUE( session.isActive() );
    SW_EXPECT_NULL( session.getConnectSecurity().findProvider() ); // 제공자가 사라지면 저절로 빈다
    session.shutdown();
}

/** @brief [NetSessionTicketLinkTest] 닫힌 세션의 링크는 비고, 같은 세션 객체로 새로 열어도 되살아나지 않는다 — 새로 만든 링크만 쓸 수 있다 */
SW_TEST_CASE( NetSessionTicketLinkTest, ClosedSessionLinkStaysEmpty )
{
    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    ServerConfig     config = test::LoopbackServerConfig::make();
    optional<NetSessionParams> params = NetSessionParams::tryMakeServer( config, session.getConnectSecurity() );
    SW_REQUIRE_TRUE( params.has_value() );
    SW_REQUIRE_TRUE( session.initialize( *params ) );
    const SceneNetContext link = session.makeNetLink();
    SW_EXPECT_TRUE( link.isComplete() );

    session.shutdown();
    SW_EXPECT_FALSE( link.isComplete() );
    SW_REQUIRE_TRUE( session.initialize( *params ) );
    SW_EXPECT_FALSE( link.isComplete() );
    SW_EXPECT_TRUE( session.makeNetLink().isComplete() );
    session.shutdown();
}

/** @brief [NetSessionTicketLinkTest] 클라이언트는 붙어 있던 서버를 잃은 까닭과 종료 통지를 남기고, 붙지 못한 시도는 잃은 것이 아니다 — 게임이 다시 붙을지 정한다 */
SW_TEST_CASE( NetSessionTicketLinkTest, LostServerLeavesItsReason, ._timeout = Duration::fromSeconds( 60 ) )
{
    SW_EXPECT_LOG( SW_LOG_ID_NET_SESSION_LOST_SERVER );
    NetSessionSubsystem server{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    server.setRunWireContent( NetSessionWireContent{} );
    NetSessionSubsystem client{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    client.setRunWireContent( NetSessionWireContent{} );
    ServerConfig     config = test::LoopbackServerConfig::make();
    optional<NetSessionParams> serverParams = NetSessionParams::tryMakeServer( config, server.getConnectSecurity() );
    SW_REQUIRE_TRUE( serverParams.has_value() );
    SW_REQUIRE_TRUE( server.initialize( *serverParams ) );
    SW_REQUIRE_TRUE( server.startListening() );
    NetSessionParams clientParams;
    clientParams._role          = NetSessionRole::Client;
    clientParams._serverAddress = NetAddress::makeLoopback( server.getListenPort() );
    SW_REQUIRE_TRUE( client.initialize( clientParams ) );
    SW_REQUIRE_TRUE( pollUntil( server, client, [&server, &client]()
    { return server.getConnectedCount() == 1 && client.getConnectedCount() == 1; } ) );
    SW_EXPECT_FALSE( client.getLostReason().has_value() );

    NetShutdownNotification notification;
    notification._reason = NetShutdownReason::Maintenance;
    server.sendShutdownNotification( notification );
    NetShutdownNotification received;
    SW_REQUIRE_TRUE( pollUntil( server, client, [&client, &received]()
    { return client.tryGetShutdownNotification( received ); } ) );
    SW_EXPECT_TRUE( received._reason == NetShutdownReason::Maintenance );
    server.disconnectPeers();
    SW_REQUIRE_TRUE( pollUntil( server, client, [&client]()
    { return client.getLostReason().has_value(); } ) );
    SW_EXPECT_TRUE( *client.getLostReason() == NetDisconnectReason::Remote );
    client.shutdown();
    SW_EXPECT_FALSE( client.getLostReason().has_value() );
    server.shutdown();
}

/** @brief [NetSessionTicketLinkTest] 서버 설정의 방어용 상한이 서버 세션에 적용되고, 접속한 클라이언트가 자기 파일 대신 그 값을 쓰며, 닫으면 둘 다 초기값으로 돌아간다 */
SW_TEST_CASE( NetSessionTicketLinkTest, ServerLimitsReachTheClientOnConnect, ._timeout = Duration::fromSeconds( 60 ) )
{
    const NetLimitSettings initial{};
    NetSessionSubsystem    server{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    server.setRunWireContent( NetSessionWireContent{} );
    NetSessionSubsystem client{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    client.setRunWireContent( NetSessionWireContent{} );
    ServerConfig config                   = test::LoopbackServerConfig::make();
    config._netLimit._maxObjectStateBytes = 20000;
    config._netLimit._maxCallArguments    = 12;
    optional<NetSessionParams> serverParams = NetSessionParams::tryMakeServer( config, server.getConnectSecurity() );
    SW_REQUIRE_TRUE( serverParams.has_value() );
    SW_REQUIRE_TRUE( server.initialize( *serverParams ) );
    SW_EXPECT_EQUAL( 20000, server.getLimits()._maxObjectStateBytes );
    SW_REQUIRE_TRUE( server.startListening() );
    NetSessionParams clientParams;
    clientParams._role          = NetSessionRole::Client;
    clientParams._serverAddress = NetAddress::makeLoopback( server.getListenPort() );
    SW_REQUIRE_TRUE( client.initialize( clientParams ) );
    SW_EXPECT_EQUAL( initial._maxObjectStateBytes, client.getLimits()._maxObjectStateBytes ); // 아직 붙지 않았다
    SW_EXPECT_TRUE( pollUntil( server, client, [&client]()
    { return client.getLimits()._maxObjectStateBytes == 20000; } ) );
    SW_EXPECT_EQUAL( 12, client.getLimits()._maxCallArguments );
    SW_EXPECT_EQUAL( initial._maxSplitStateBytes, client.getLimits()._maxSplitStateBytes );

    client.shutdown();
    server.shutdown();
    SW_EXPECT_EQUAL( initial._maxObjectStateBytes, client.getLimits()._maxObjectStateBytes );
    SW_EXPECT_EQUAL( initial._maxObjectStateBytes, server.getLimits()._maxObjectStateBytes );
}

/** @brief [NetSessionTicketLinkTest] 결함: 서버를 잃은 클라이언트의 씬이 세션이 닫히면 혼자 하는 월드로 여겨져 서버 세계가 저장됐다 — 클라이언트로 묶였던 월드는 세션이 닫혀도 서버의 것이고, 세션을 여는 앞머리를 알린다 */
SW_TEST_CASE( NetSessionTicketLinkTest, ServerWorldOutlivesTheSession )
{
    NetSessionSubsystem server{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    server.setRunWireContent( NetSessionWireContent{} );
    NetSessionSubsystem client{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    client.setRunWireContent( NetSessionWireContent{} );
    ServerConfig     config = test::LoopbackServerConfig::make();
    optional<NetSessionParams> serverParams = NetSessionParams::tryMakeServer( config, server.getConnectSecurity() );
    SW_REQUIRE_TRUE( serverParams.has_value() );
    SW_REQUIRE_TRUE( server.initialize( *serverParams ) );
    SW_REQUIRE_TRUE( server.startListening() );
    uint32             openingCount = 0;
    const Subscription opening      = client.onClientOpening().add( SW_DELEGATE_LAMBDA( Delegate<void()>, [&openingCount, &client]()
    {
        ++openingCount;
        SW_EXPECT_FALSE( client.isActive() ); // 아직 열지 않았다
    } ) );
    NetSessionParams   clientParams;
    clientParams._role          = NetSessionRole::Client;
    clientParams._serverAddress = NetAddress::makeLoopback( server.getListenPort() );
    SW_REQUIRE_TRUE( client.initialize( clientParams ) );
    SW_EXPECT_EQUAL( 1u, openingCount );

    GameObjectManager serverWorld;
    GameObjectManager clientWorld;
    SW_REQUIRE_TRUE( serverWorld.getSubsystem<SceneNetContextSubsystem>().link( server.makeNetLink(), 0 ) );
    SW_REQUIRE_TRUE( clientWorld.getSubsystem<SceneNetContextSubsystem>().link( client.makeNetLink(), 0 ) );
    SW_EXPECT_FALSE( serverWorld.getSubsystem<SceneNetContextSubsystem>().isServerWorld() ); // 서버 자신의 월드다
    SW_EXPECT_TRUE( clientWorld.getSubsystem<SceneNetContextSubsystem>().isServerWorld() );
    clientWorld.getSubsystem<SceneNetContextSubsystem>().unlink();
    client.shutdown();
    SW_EXPECT_FALSE( clientWorld.getSubsystem<SceneNetContextSubsystem>().isBound() );
    SW_EXPECT_TRUE( clientWorld.getSubsystem<SceneNetContextSubsystem>().isServerWorld() );
    serverWorld.getSubsystem<SceneNetContextSubsystem>().unlink();
    server.shutdown();
}

/** @brief [NetSessionTicketLinkTest] 접속한 클라이언트는 서버가 씬을 올리기 전에는 서버의 월드에 없고, 올린 뒤에 들어와 `Net.SessionWorldEntered` 줄을 남긴다(`netplay.wait` 가 기다리는 줄) */
SW_TEST_CASE( NetSessionTicketLinkTest, ClientLogsEnteringTheServerWorldAfterTheServerOpensIt, ._timeout = Duration::fromSeconds( 60 ) )
{
    SW_EXPECT_LOG( SW_LOG_ID_NET_SESSION_WORLD_ENTERED );
    NetSessionSubsystem server{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    server.setRunWireContent( NetSessionWireContent{} );
    NetSessionSubsystem client{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    client.setRunWireContent( NetSessionWireContent{} );
    ServerConfig               config       = test::LoopbackServerConfig::make();
    optional<NetSessionParams> serverParams = NetSessionParams::tryMakeServer( config, server.getConnectSecurity() );
    SW_REQUIRE_TRUE( serverParams.has_value() );
    SW_REQUIRE_TRUE( server.initialize( *serverParams ) );
    SW_REQUIRE_TRUE( server.startListening() );
    NetSessionParams clientParams;
    clientParams._role          = NetSessionRole::Client;
    clientParams._serverAddress = NetAddress::makeLoopback( server.getListenPort() );
    SW_REQUIRE_TRUE( client.initialize( clientParams ) );

    GameObjectManager serverWorld;
    GameObjectManager clientWorld;
    SW_REQUIRE_TRUE( clientWorld.getSubsystem<SceneNetContextSubsystem>().link( client.makeNetLink(), 1 ) );
    SW_REQUIRE_TRUE( pollUntil( server, client, [&server, &client]()
    { return server.getConnectedCount() == 1 && client.getConnectedCount() == 1; } ) );
    SW_EXPECT_FALSE( client.makeNetLink()._pPeers->isInWorld( 0 ) );

    SW_REQUIRE_TRUE( serverWorld.getSubsystem<SceneNetContextSubsystem>().link( server.makeNetLink(), 1 ) );
    SW_EXPECT_TRUE( pollUntil( server, client, [&client]()
    { return client.makeNetLink()._pPeers->isInWorld( 0 ); } ) );

    clientWorld.getSubsystem<SceneNetContextSubsystem>().unlink();
    serverWorld.getSubsystem<SceneNetContextSubsystem>().unlink();
    client.shutdown();
    server.shutdown();
}

/** @brief [NetSessionTicketLinkTest] 결함: 세션이 닫힌 클라이언트 월드가 권한 쪽(`hasAuthority` 참)이 되어 서버 판정을 스스로 냈다. 서버의 월드는 링크가 비어도 권한이 없다 */
SW_TEST_CASE( NetSessionTicketLinkTest, ClosedClientWorldHasNoAuthority )
{
    GameObjectManager         world;
    test::FakeNetPeers        peers{ NetPeerRole::Client };
    NetMessageRouter          router;
    SceneNetContextSubsystem& netLink = world.getSubsystem<SceneNetContextSubsystem>();
    SW_EXPECT_TRUE( netLink.hasAuthority() ); // 혼자 하는 월드
    peers._clientIndex = 0;
    SceneNetContext link;
    link._pPeers  = &peers;
    link._pRouter = &router;
    link._role    = NetPeerRole::Client;
    SW_REQUIRE_TRUE( netLink.link( link, 0 ) );
    SW_EXPECT_FALSE( netLink.hasAuthority() );

    router.closeSession();
    SW_EXPECT_FALSE( netLink.isBound() );
    SW_EXPECT_FALSE( netLink.hasAuthority() );
    netLink.unlink();
}

/**
 * @brief [NetSessionTicketLinkTest] 결함: 전용 서버가 키트(인증기)보다 먼저 게임 포트를 열어, 그 사이에 온 접속을 묶이지 않은 자리가 모두 거절했다.
 *        서버 설정 세션은 소켓만 묶고, 티켓 포트는 인증기가 묶인 뒤에만 받기 시작한다. 그동안 거절한 접속은 없다.
 */
SW_TEST_CASE( NetSessionTicketLinkTest, TicketPortListensOnlyAfterTheAuthenticatorIsBound )
{
    SW_EXPECT_LOG( "NetSessionSubsystem.ListenBeforeAuthenticator" );
    SW_EXPECT_LOG( "NetSessionSubsystem.NoDeferredListen" );
    test::FakeNetSecurityProvider provider;
    NetSessionSubsystem           session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    session.getConnectSecurity().setProvider( &provider );
    ServerConfig config        = test::LoopbackServerConfig::make();
    config._bGameConnectTicket = true;
    optional<NetSessionParams> params = NetSessionParams::tryMakeServer( config, session.getConnectSecurity() );
    SW_REQUIRE_TRUE( params.has_value() );
    SW_REQUIRE_TRUE( session.initialize( *params ) );
    SW_EXPECT_TRUE( session.isListenPending() );
    SW_EXPECT_TRUE( session.getListenPort() != 0 ); // 소켓은 이미 묶였다(포트 충돌은 키트를 세우기 전에 드러난다)
    SW_EXPECT_FALSE( session.startListening() );    // 키트가 아직 인증기를 묶지 않았다
    SW_EXPECT_TRUE( session.isListenPending() );

    UnknownTokenAuthenticator authenticator;
    SW_REQUIRE_TRUE( session.getConnectSecurity().registerAuthenticator( &authenticator ) );
    SW_EXPECT_TRUE( session.startListening() );
    SW_EXPECT_FALSE( session.isListenPending() );
    SW_EXPECT_FALSE( session.startListening() );                                                                                                            // 두 번 시작하지 않는다
    SW_EXPECT_EQUAL( uint64{ 0 }, test::ReflectedFieldRead::readReference<atomic<uint64>>( session.getConnectSecurity(), "_refusedWhileUnbound" ).load() ); // `PROPERTY( NoSave )` 개발 구성 칸
    session.shutdown();
    session.getConnectSecurity().unregisterAuthenticator( &authenticator );
    session.getConnectSecurity().setProvider( nullptr );
}

/** @brief [NetSessionTicketLinkTest] 받기 전에 온 클라이언트는 거절되지 않고 기다렸다가, 서버가 받기 시작하면 붙는다 */
SW_TEST_CASE( NetSessionTicketLinkTest, ClientWaitsUntilTheServerStartsListening, ._timeout = Duration::fromSeconds( 60 ) )
{
    NetSessionSubsystem server{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    server.setRunWireContent( NetSessionWireContent{} );
    NetSessionSubsystem client{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    client.setRunWireContent( NetSessionWireContent{} );
    ServerConfig     config = test::LoopbackServerConfig::make();
    optional<NetSessionParams> serverParams = NetSessionParams::tryMakeServer( config, server.getConnectSecurity() );
    SW_REQUIRE_TRUE( serverParams.has_value() );
    SW_REQUIRE_TRUE( server.initialize( *serverParams ) );
    NetSessionParams clientParams;
    clientParams._role          = NetSessionRole::Client;
    clientParams._serverAddress = NetAddress::makeLoopback( server.getListenPort() );
    SW_REQUIRE_TRUE( client.initialize( clientParams ) );
    for ( int32 turn = 0; turn < 20; ++turn )
    {
        server.update();
        client.update();
        MonotonicClock::sleep( Duration::fromSeconds( 0.005 ) );
    }
    SW_EXPECT_EQUAL( 0, server.getConnectedCount() ); // 서버는 아직 아무것도 읽지 않았다
    SW_EXPECT_FALSE( client.getLostReason().has_value() );

    SW_REQUIRE_TRUE( server.startListening() );
    SW_EXPECT_TRUE( pollUntil( server, client, [&server, &client]()
    { return server.getConnectedCount() == 1 && client.getConnectedCount() == 1; } ) );
    client.shutdown();
    server.shutdown();
}

SW_TEST_FILE_END()

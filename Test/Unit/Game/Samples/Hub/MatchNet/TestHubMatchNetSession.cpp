// HubMatchNetSessionTest — 원격 조작은 보낸 연결과 함께 나오고 연결마다 상한까지만 쌓이며, 자리 표는 온 차례대로 맡기고 떠난 자리를 다시 준다. 표를 함께 쓰는 다른 판의 메시지는 버린다. 씬을 넘으며 처리기를 바꿔 달아도 연결이 남는다(nogpu, 루프백 포트 0).
#include "pch.h"

#define SW_TEST_INTERNAL // 세션을 직접 세우느라 엔진 서비스(`AssetComposition`)를 찾는다
#include "Core/Base/Constants.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Samples/Hub/MatchNet/AreaSurvivalNetSession.h"
#include "Game/Samples/Hub/MatchNet/HubMatchNetSession.h"
#include "Game/Samples/Hub/MatchNet/LaneBattleNetSession.h"
#include "Game/Samples/Hub/MatchNet/NetStrangerRoadSessionComponent.h"
#include "Game/Samples/Hub/Network/IHubServer.h"

#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/LoopbackServerConfig.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestHubMatchNetSession )

using namespace sw;

namespace
{
    using RaidSession   = HubMatchNetSession<BossRaidSnapshot, BossRaidMemberInput>;
    using ReceivedInput = RaidSession::ReceivedInput;

    /** @brief 연결 @p connectionID 가 스킬 칸 @p skill 을 누른 조작을 보낸 것처럼 넣습니다. */
    void receiveSkill( RaidSession& session, int32 connectionID, uint8 skill )
    {
        NetMessageContext context;
        context._connectionID = connectionID;
        BossRaidMemberInput input;
        input._skill = skill;
        SW_EXPECT_TRUE( session.receive( NetMessageKey<BossRaidMemberInput>{}, context, input ) == NetHandleResult::Handled );
    }
} // namespace

/** @brief [HubMatchNetSessionTest] 자기장 본문은 그대로 돌아오고 잘린 바이트 · 남는 바이트를 거절하며, 음수 반지름 · 단계 상한 초과 · 유한하지 않은 자리는 쓰지도 읽지도 않는다 */
SW_TEST_CASE( HubMatchNetSessionTest, ZoneBodyIsStrict )
{
    using Util        = test::NetBodyTestUtil;
    using ZoneMessage = HubMatchNetMessage::Table::MessageOf<BattleRoyaleZoneState>;

    BattleRoyaleZoneState state;
    state._phaseIndex = 2;
    state._stage      = BattleRoyaleZonePhase::Shrinking;
    state._center     = float2{ 450.0f, 512.5f };
    state._radius     = 100.0f;
    state._nextRadius = 50.0f;
    Util::expectStrict<ZoneMessage>( state );

    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    BattleRoyaleZoneState negative = state;
    negative._radius               = -1.0f;
    Util::expectWriteRefused<ZoneMessage>( negative );
    BattleRoyaleZoneState late = state;
    late._phaseIndex           = 2000;
    Util::expectWriteRefused<ZoneMessage>( late );
    BattleRoyaleZoneState nowhere = state;
    nowhere._center._x            = std::numeric_limits<float32>::infinity();
    Util::expectWriteRefused<ZoneMessage>( nowhere );
}

/** @brief [HubMatchNetSessionTest] 원격 연결은 호스트(0)를 뺀 빈 자리를 온 차례대로 맡고 다시 물어도 같으며, 다 차면 자리가 없고, 떠난 자리는 다음 사람이 맡는다 */
SW_TEST_CASE( HubMatchNetSessionTest, RemoteSeatsAreGivenInOrderAndReused )
{
    constexpr int32    kSeatCount = 4; ///< 0 번은 호스트다
    HubRemoteSeatTable table;
    SW_EXPECT_EQUAL( constant::InvalidIndex::kInt32, table.getSeat( 7 ) );
    SW_EXPECT_EQUAL( 1, table.assign( 7, kSeatCount ) );
    SW_EXPECT_EQUAL( 2, table.assign( 0, kSeatCount ) );
    SW_EXPECT_EQUAL( 1, table.assign( 7, kSeatCount ) );
    SW_EXPECT_FALSE( table.isSeated( 0 ) || table.isSeated( 3 ) );

    SW_EXPECT_EQUAL( 3, table.assign( 2, kSeatCount ) );
    SW_EXPECT_EQUAL( constant::InvalidIndex::kInt32, table.assign( 3, kSeatCount ) );

    table.release( 7 );
    SW_EXPECT_FALSE( table.isSeated( 1 ) );
    SW_EXPECT_EQUAL( 2, table.getSeat( 0 ) );
    SW_EXPECT_EQUAL( 1, table.assign( 3, kSeatCount ) );
    table.clear();
    SW_EXPECT_FALSE( table.isSeated( 1 ) || table.isSeated( 2 ) );
}

/** @brief [HubMatchNetSessionTest] 조작은 온 차례대로 보낸 연결과 함께 나오고, 떠난 연결은 꺼내지 않은 조작 대신 떠났다는 알림만 남긴다(남은 연결의 조작은 그대로) */
SW_TEST_CASE( HubMatchNetSessionTest, InputKeepsItsConnectionAndLeavingReplacesIt )
{
    RaidSession session;
    receiveSkill( session, 0, 1 );
    receiveSkill( session, 1, 2 );
    session.onPeerLeftWorld( 0 );
    vector<ReceivedInput> listInput;
    session.takeInputs( listInput );
    SW_REQUIRE_EQUAL( 2u, listInput.size() );
    SW_EXPECT_TRUE( listInput[0]._connection == 1 && listInput[0]._bLeft == SW_FALSE && listInput[0]._input._skill == 2 );
    SW_EXPECT_TRUE( listInput[1]._connection == 0 && listInput[1]._bLeft == SW_TRUE );
    session.takeInputs( listInput );
    SW_EXPECT_TRUE( listInput.empty() );
}

/** @brief [HubMatchNetSessionTest] 꺼내지 않은 조작은 연결마다 상한까지만 쌓인다 — 한 연결이 줄을 채워도 다른 연결의 조작과 떠났다는 알림은 들어간다 */
SW_TEST_CASE( HubMatchNetSessionTest, PendingInputIsBoundedPerConnection )
{
    RaidSession session;
    for ( int32 count = 0; count < RaidSession::kMaxPendingInput + 10; ++count )
    {
        receiveSkill( session, 1, 1 );
    }
    receiveSkill( session, 2, 5 );
    session.onPeerLeftWorld( 3 );
    vector<ReceivedInput> listInput;
    session.takeInputs( listInput );
    SW_REQUIRE_EQUAL( static_cast<size_t>( RaidSession::kMaxPendingInput ) + 2, listInput.size() );
    SW_EXPECT_EQUAL( 2, listInput[listInput.size() - 2]._connection );
    SW_EXPECT_TRUE( listInput.back()._bLeft == SW_TRUE );
}

/** @brief [HubMatchNetSessionTest] 받은 마지막 상태를 들고 새 월드가 열리면 잊으며, 표를 함께 쓰는 다른 판의 상태는 버린다 */
SW_TEST_CASE( HubMatchNetSessionTest, OnlyTheMatchOwnStateIsKept )
{
    HubMatchNetSession<MechArenaSnapshot> session;
    const NetMessageContext               context;
    SW_EXPECT_TRUE( session.receive( NetMessageKey<SeaVoyageSnapshot>{}, context, SeaVoyageSnapshot{} ) == NetHandleResult::Handled );
    SW_EXPECT_NULL( session.findRemote() );
    MechArenaSnapshot snapshot;
    snapshot._tick = 9;
    SW_EXPECT_TRUE( session.receive( NetMessageKey<MechArenaSnapshot>{}, context, snapshot ) == NetHandleResult::Handled );
    SW_REQUIRE_NOT_NULL( session.findRemote() );
    SW_EXPECT_EQUAL( 9u, static_cast<uint32>( session.findRemote()->_tick ) );
    session.onWorldOpened( 1 );
    SW_EXPECT_NULL( session.findRemote() );
}

/** @brief [HubMatchNetSessionTest] 넷 세션이 없으면 혼자 하는 판으로 열리고, 있으면 영역을 쥐며, 다른 처리기가 쥔 영역은 열지 않다가 놓으면 열린다. 받을 연결은 월드에 든 것뿐이다 */
SW_TEST_CASE( HubMatchNetSessionTest, OneHandlerHoldsTheRange )
{
    RaidSession alone;
    SW_EXPECT_TRUE( alone.open() );
    SW_EXPECT_FALSE( alone.isClient() );
    SW_EXPECT_FALSE( alone.consumeSendTurn( 1.0f, Duration::zero(), true ) );

    NetSessionSubsystem netSession{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    netSession.setRunWireContent( NetSessionWireContent{} );
    ServerConfig     config = test::LoopbackServerConfig::make();
    optional<NetSessionParams> params = NetSessionParams::tryMakeServer( config, netSession.getConnectSecurity() );
    SW_REQUIRE_TRUE( params.has_value() );
    SW_REQUIRE_TRUE( netSession.initialize( *params ) );
    SW_REQUIRE_TRUE( netSession.startListening() );
    SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<NetSessionSubsystem>( &netSession ) );
    game::ScopedGameScope scopedScope( scope );

    RaidSession first;
    RaidSession second;
    SW_REQUIRE_TRUE( first.open() );
    SW_EXPECT_LOG( "Net.RouterTypeClaimed" );
    SW_EXPECT_LOG( "NetMatchLink.HandlerTaken" );
    SW_EXPECT_FALSE( second.open() );
    first.close();
    SW_REQUIRE_TRUE( second.open() );
    SW_EXPECT_FALSE( second.isClient() );

    vector<int32> listConnection;
    second.collectInWorld( listConnection );
    SW_EXPECT_TRUE( listConnection.empty() );
    netSession.getPeers().setInWorld( 1, true );
    second.collectInWorld( listConnection );
    SW_REQUIRE_EQUAL( 1u, listConnection.size() );
    SW_EXPECT_EQUAL( 1, listConnection[0] );
    SW_EXPECT_TRUE( second.consumeSendTurn( 0.1f, Duration::fromMilliseconds( 100 ), false ) );
    SW_EXPECT_FALSE( second.consumeSendTurn( 0.05f, Duration::fromMilliseconds( 100 ), false ) );
    SW_EXPECT_TRUE( second.consumeSendTurn( 0.0f, Duration::fromMilliseconds( 100 ), true ) );

    second.close();
    netSession.shutdown();
}

/**
 * @brief [HubMatchNetSessionTest] 한 세션에서 허브 → 레이드 → 구역 생존 → 공격로 대전 → 낯선 길로 씬을 넘어도 연결이 남는다 — 서버가 먼저 넘어가 두 쪽이 다른 씬의 처리기를 든 동안에도
 * @details 고치기 전에는 가방과 판 상태가 한 영역에, 명령 기록과 낯선 길이 한 영역에 다른 표를 달아, 서버가 먼저 넘어간 순간 판 맞춤(`Net.MessageTableVersionMismatch`)이 연결을 끊었다.
 */
SW_TEST_CASE( HubMatchNetSessionTest, SceneChangesKeepTheConnection )
{
    /** @brief 씬 하나가 두 쪽에 다는 처리기입니다. */
    struct SceneHandlers
    {
        INetMessageHandler* _pServer{ nullptr }; ///< 허브 씬의 서버 처리기는 `HubServerLink` 안에 있어 비운다
        INetMessageHandler* _pClient{ nullptr };
    };

    HubBagUpdates          bagClient;
    RaidSession            raidServer;
    RaidSession            raidClient;
    AreaSurvivalNetSession survivalServer;
    AreaSurvivalNetSession survivalClient;
    LaneBattleNetSession   laneServer;
    LaneBattleNetSession   laneClient;
    NetStrangerRoadServer  roadServer;
    NetStrangerRoadClient  roadClient;
    const SceneHandlers    arrScene[] = {
        {        nullptr,      &bagClient },
        {    &raidServer,     &raidClient },
        { &survivalServer, &survivalClient },
        {    &laneServer,     &laneClient },
        {    &roadServer,     &roadClient },
        {        nullptr,      &bagClient },
    };

    test::LoopbackCluster pair( 91u );
    SW_REQUIRE_TRUE( pair.connectSingleClient( 4000, 5000 ) );
    NetMessageRouter serverRouter;
    NetMessageRouter clientRouter;
    Subscription     serverSubscription;
    Subscription     clientSubscription;
    const auto       pollAll = [&]()
    {
        for ( int32 round = 0; round < 10; ++round )
        {
            pair.run( 0.05 );
            (void)serverRouter.poll( pair.getServer() );
            (void)clientRouter.poll( pair.getClient( 0 ) );
        }
    };
    for ( const SceneHandlers& scene : arrScene )
    {
        serverSubscription.reset();
        if ( scene._pServer != nullptr )
        {
            serverSubscription = serverRouter.registerHandler( scene._pServer );
            SW_EXPECT_TRUE( serverSubscription.isActive() );
        }
        pollAll(); // 클라이언트는 아직 앞 씬의 처리기를 들고 있다
        clientSubscription.reset();
        clientSubscription = clientRouter.registerHandler( scene._pClient );
        SW_EXPECT_TRUE( clientSubscription.isActive() );
        pollAll();
        SW_REQUIRE_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );
    }
}

/** @brief [HubMatchNetSessionTest] 첫 조작은 바로 올리고, 바뀐 조작은 50 ms 를 띄우고, 바뀌지 않은 조작도 1 초마다 다시 올린다. 넣지 못한 조작은 다음 걸음에 다시 올린다 */
SW_TEST_CASE( HubMatchNetSessionTest, InputIsPacedAndRefreshed )
{
    HubInputPacer pacer;
    SW_EXPECT_TRUE( pacer.isDue( false ) );
    pacer.markSent();
    SW_EXPECT_FALSE( pacer.isDue( true ) );
    pacer.advance( GameSeconds{ 0.06f } );
    SW_EXPECT_TRUE( pacer.isDue( true ) );
    SW_EXPECT_FALSE( pacer.isDue( false ) );
    pacer.advance( GameSeconds{ 0.95f } );
    SW_EXPECT_TRUE( pacer.isDue( false ) );
    pacer.advance( GameSeconds{ 0.01f } );
    SW_EXPECT_TRUE( pacer.isDue( false ) ); // 신뢰 창이 차 넣지 못했다
    pacer.markSent();
    SW_EXPECT_FALSE( pacer.isDue( false ) );
    pacer.reset();
    SW_EXPECT_TRUE( pacer.isDue( false ) );
}

SW_TEST_FILE_END()

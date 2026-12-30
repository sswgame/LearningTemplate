// NetStrangerRoadSessionTest — 낯선 동행의 신호 · 상태 본문의 왕복 · 잘림 · 범위. 허브의 씬들을 넘으며 처리기를 바꿔 달아도 연결이 남는다(nogpu, 루프백 포트 0).
#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalNetSession.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidSnapshot.h"
#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleNetSession.h"
#include "Game/Framework/Runtime/Base/Network/MatchNetSession.h"
#include "Game/Samples/Hub/MatchNet/NetStrangerRoadSessionComponent.h"
#include "Game/Samples/Hub/Network/IHubServer.h"

#include "Foundation/Network/Message/NetMessageRouter.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"

SW_TEST_FILE_BEGIN( TestNetStrangerRoadSession )

using namespace sw;

/** @brief [NetStrangerRoadSessionTest] 두 본문은 왕복하고 잘리거나 남으면 거절된다. 상한을 넘거나 음수인 에너지는 쓰지 않는다 */
SW_TEST_CASE( NetStrangerRoadSessionTest, BodiesAreStrict )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    test::NetBodyTestUtil::expectStrict<HubNetMessage::Table::MessageOf<NetStrangerRoadPingMessage>>( StrangerPingBody{} );
    StrangerPartnerView view;
    view._myEnergy      = 1000000;
    view._partnerEnergy = 40;
    view._pingCount     = 3;
    view._bPaired       = true;
    test::NetBodyTestUtil::expectStrict<HubNetMessage::Table::MessageOf<NetStrangerRoadStateMessage>>( view );

    view._myEnergy = 1000001;
    test::NetBodyTestUtil::expectWriteRefused<HubNetMessage::Table::MessageOf<NetStrangerRoadStateMessage>>( view );
    view._myEnergy = -1;
    test::NetBodyTestUtil::expectWriteRefused<HubNetMessage::Table::MessageOf<NetStrangerRoadStateMessage>>( view );
}

/**
 * @brief [NetStrangerRoadSessionTest] 한 세션에서 허브 → 레이드 → 구역 생존 → 공격로 대전 → 낯선 길로 씬을 넘어도 연결이 남는다 — 서버가 먼저 넘어가 두 쪽이 다른 씬의 처리기를 든 동안에도
 * @details 고치기 전에는 가방과 판 상태가 한 영역에, 명령 기록과 낯선 길이 한 영역에 다른 표를 달아, 서버가 먼저 넘어간 순간 판 맞춤(`Net.MessageTableVersionMismatch`)이 연결을 끊었다.
 */
SW_TEST_CASE( NetStrangerRoadSessionTest, SceneChangesKeepTheConnection )
{
    /** @brief 씬 하나가 두 쪽에 다는 처리기입니다. */
    struct SceneHandlers
    {
        INetMessageHandler* _pServer{ nullptr }; ///< 허브 씬의 서버 처리기는 `HubServerLink` 안에 있어 비운다
        INetMessageHandler* _pClient{ nullptr };
    };
    using RaidSession = MatchNetSession<BossRaidSnapshot, BossRaidMemberInput>;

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

SW_TEST_FILE_END()

#include "pch.h"

#define SW_TEST_INTERNAL // 상태 상한 가드(`ScopedNetStateLimit`)가 넷 세션의 상한을 직접 바꾼다

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Network/Session/NetStatePiece.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/World/Housing/Component/HousingPlotComponent.h"
#include "Game/Framework/Kits/Feature/World/Housing/HousingLayout.h"
#include "Game/Framework/Kits/Feature/World/Housing/HousingPartCatalog.h"
#include "Game/Framework/Kits/Feature/World/Housing/NetHousingMessage.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Engine/Network/Session/ScopedNetStateLimit.h"
#include "Unit/Foundation/Network/Message/NetMessageWriterTestAccess.h"
#include "Unit/Foundation/Network/FakeNetPeers.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestHousingReplication )

// 하우징 서버 권위 배치 — 남의 부지 · 겹침 · 예산 · 거리 · 요청률 거절과 깨진 요청, 늦게 들어온 클라이언트가 같은 부지 상태를 받는지,
// 주인이 주체라 다시 붙어도 같은지, 되돌리기 · 다시 하기의 거리, 큰 부지의 조각 전송 · 델타.

using namespace sw;
using test::FakeNetPeers;

namespace
{
    constexpr const utf8* kSnapshotQueueField = "_snapshotQueue"; ///< `HousingReplicationServer` 의 `PROPERTY( NoSave )` 칸
    constexpr const utf8* kStatsField         = "_stats";         ///< 서버 · 클라이언트 모두 `HousingReplicationStats` 의 `PROPERTY( NoSave )` 칸

    /** @brief 서버가 보내고 받은 셈입니다. */
    const HousingReplicationStats& getStats( const HousingReplicationServer& server ) { return test::ReflectedFieldRead::readReference<HousingReplicationStats>( server, kStatsField ); }
    /** @brief 클라이언트가 보내고 받은 셈입니다. */
    const HousingReplicationStats& getStats( const HousingReplicationClient& client ) { return test::ReflectedFieldRead::readReference<HousingReplicationStats>( client, kStatsField ); }

    /** @brief 첫 연결(0)에 아직 다 보내지 못한 부지 상태가 있으면 true 입니다(신뢰 창이 차 다음 틱으로 넘긴 것 포함). */
    bool isSnapshotPending( const HousingReplicationServer& server ) { return test::ReflectedFieldRead::readReference<NetStateSendQueue>( server, kSnapshotQueueField ).isPending( 0 ); }

    /** @brief 부지 하나(레이아웃 + 지갑)입니다. 레이아웃이 지갑 주소를 묶으므로 옮기지 않는다. */
    struct HousingNetTestPlotState
    {
        HousingLayout _layout;
        Wallet        _wallet;
        uint64        _owner;

        HousingNetTestPlotState( const HousingPlotDesc& settings, const HousingPartCatalog& catalog, int64 funds )
            : _layout{}
            , _wallet{}
            , _owner{ HousingOwnerID::kNone }
        {
            _layout.initialize( settings, catalog, _wallet );
            _wallet.setBalance( hashed_string( "Gold" ), funds );
        }

        HousingNetTestPlotState( const HousingNetTestPlotState& )            = delete;
        HousingNetTestPlotState& operator=( const HousingNetTestPlotState& ) = delete;

        HousingNetPlotRef makeNetPlot()
        {
            HousingNetPlotRef plot;
            plot._pLayout = &_layout;
            plot._pWallet = &_wallet;
            plot._pOwner  = &_owner;
            plot._origin  = AbsolutePosition{};
            return plot;
        }

        int64 getFunds() const { return _wallet.getBalance( hashed_string( "Gold" ) ); }
    };

    /** @brief 서버 하나(부지 "home")와 클라이언트 여럿을 가짜 상대로 잇습니다. 연결 번호는 클라이언트 순번입니다. */
    struct HousingNetFixture
    {
        static constexpr uint8 kGeneration = 1; ///< 서버와 클라이언트가 함께 있는 월드

        struct Client
        {
            FakeNetPeers                        _peers{ NetPeerRole::Client };
            HousingReplicationClient            _replication{};
            unique_ptr<HousingNetTestPlotState> _pPlot{};
            vector<HousingEditReply>            _listReply{};
        };

        HousingPartCatalog                  _catalog;
        HousingPlotDesc                     _settings;
        FakeNetPeers                        _serverPeers;
        HousingReplicationServer            _server;
        unique_ptr<HousingNetTestPlotState> _pServerPlot;
        vector<unique_ptr<Client>>          _listClient;

        explicit HousingNetFixture( int64 serverFunds, int32 maxRequestsPerTick = 16, float32 maxReach = 0.0f, const HousingCallerLocator& locator = HousingCallerLocator{}, int32 plotSize = 6 )
            : _catalog{}
            , _settings{}
            , _serverPeers{ NetPeerRole::Server }
            , _server{}
            , _pServerPlot{}
            , _listClient{}
        {
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( R"(<HousingPartCatalog currency="Gold" cellSize="1" levelHeight="3" socketSnapRadius="0.6">
                <Part id="floor" name="Floor" prefab="dev/editor/prefabs/housing/floor.prefab.xml" layer="Floor" height="0.1" cost="5" refundRatio="0.5"/>
                <Part id="wall" name="Wall" prefab="dev/editor/prefabs/housing/wall.prefab.xml" layer="Structure" height="2.8" cost="10" snapTo="wallEnd">
                    <Socket type="wallEnd" position="-0.5,0,0"/><Socket type="wallEnd" position="0.5,0,0"/>
                </Part></HousingPartCatalog>)",
                                                            "test" ) );
            _settings._plotID     = hashed_string( "home" );
            _settings._sizeX      = plotSize;
            _settings._sizeZ      = plotSize;
            _settings._levelCount = 2;
            _settings._maxReach   = maxReach;
            _pServerPlot          = make_unique<HousingNetTestPlotState>( _settings, _catalog, serverFunds );
            HousingReplicationServer::Desc config;
            config._maxRequestsPerTick = maxRequestsPerTick;
            config._callerLocator      = locator;
            SW_REQUIRE_TRUE( _server.initialize( &_serverPeers, config ) );
        }

        /** @brief 클라이언트를 새 연결로 붙입니다(@p principal 은 그 연결의 계정, 0 은 계정 없음). 클라이언트 지갑은 서버와 다르게 크다 — 판정이 서버 지갑으로만 되는지 본다. */
        Client& connect( uint64 principal = 0 )
        {
            _listClient.push_back( make_unique<Client>() );
            Client&     client       = *_listClient.back();
            const int32 connectionID = static_cast<int32>( _listClient.size() ) - 1;
            client._pPlot            = make_unique<HousingNetTestPlotState>( _settings, _catalog, 100000 );
            client._replication.initialize( &client._peers );
            client._peers.setWorldGeneration( kGeneration );
            _serverPeers.setWorldGeneration( kGeneration );
            client._peers.connect( 0 );
            _serverPeers.connectInWorld( connectionID, principal );
            _server.onPeerEnteredWorld( connectionID );
            return client;
        }

        static HousingEditRequest makePlace( const utf8* pPartID, float32 x, float32 z, int32 level = 0, float32 yawDegrees = 0.0f )
        {
            HousingEditRequest request;
            request._op                             = HousingEditOp::Place;
            request._candidate._partID              = hashed_string( pPartID );
            request._candidate._transform._position = float2{ x, z };
            request._candidate._transform._level    = level;
            request._candidate._transform._yaw      = yawDegrees * MathUtil::kDegreeToRadian;
            return request;
        }

        static HousingEditRequest makeOp( HousingEditOp op )
        {
            HousingEditRequest request;
            request._op = op;
            return request;
        }

        /** @brief 복제를 거치지 않고 @p layout 에 바닥 하나를 놓습니다. */
        static void placeFloor( HousingLayout& layout, float32 x, float32 z )
        {
            HousingCandidate candidate;
            candidate._partID              = hashed_string( "floor" );
            candidate._transform._position = float2{ x, z };
            uint32 placementID             = 0;
            SW_REQUIRE_TRUE( layout.place( candidate, placementID ) == HousingPlaceResult::Ok );
        }

        /** @brief 첫 클라이언트(연결 0)가 보낸 메시지 @p listSent 를 서버에 바로 넘깁니다. 받는 차례를 테스트가 정한다. */
        void deliver( const vector<FakeNetPeers::Sent>& listSent )
        {
            for ( const FakeNetPeers::Sent& sent : listSent )
            {
                (void)test::NetTestUtil::dispatchTo( _server, 0, sent._bytes, NetChannelType::ReliableOrdered );
            }
        }

        /** @brief 요청을 보냅니다. */
        void send( size_t clientIndex, const HousingEditRequest& request ) { SW_EXPECT_TRUE( _listClient[clientIndex]->_replication.sendEdit( _settings._plotID, request ) != 0 ); }

        /** @brief 서버 틱 하나: 클라이언트 → 서버를 나르고, 서버가 판정 · 방송하고, 서버 → 클라이언트를 나르고, 클라이언트가 적용합니다. */
        void update()
        {
            for ( size_t index = 0; index < _listClient.size(); ++index )
            {
                const vector<FakeNetPeers::Sent> listSent = _listClient[index]->_peers.takeSent();
                for ( const FakeNetPeers::Sent& sent : listSent )
                {
                    (void)test::NetTestUtil::dispatchTo( _server, static_cast<int32>( index ), sent._bytes, NetChannelType::ReliableOrdered );
                }
            }
            _server.update( vector<HousingNetPlotRef>{ _pServerPlot->makeNetPlot() } );
            const vector<FakeNetPeers::Sent> listOut = _serverPeers.takeSent();
            for ( const FakeNetPeers::Sent& sent : listOut )
            {
                Client& client = *_listClient[static_cast<size_t>( sent._connectionID )];
                SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( client._replication, 0, sent._bytes, NetChannelType::ReliableOrdered ) == NetHandleResult::Handled );
            }
            for ( unique_ptr<Client>& pClient : _listClient )
            {
                pClient->_listReply.clear();
                pClient->_replication.update( vector<HousingNetPlotRef>{ pClient->_pPlot->makeNetPlot() }, pClient->_listReply );
            }
        }

        /** @brief 연결 @p connectionID 를 닫습니다(서버 쪽). */
        void disconnect( int32 connectionID )
        {
            _serverPeers.drop( connectionID );
            _server.onPeerLeftWorld( connectionID );
        }

        /** @brief 클라이언트의 마지막 판정입니다(이번 틱에 하나 이상 받았어야 한다). */
        HousingPlaceResult lastReply( size_t clientIndex ) const
        {
            const vector<HousingEditReply>& listReply = _listClient[clientIndex]->_listReply;
            SW_EXPECT_FALSE( listReply.empty() );
            return listReply.empty() ? HousingPlaceResult::Pending : listReply.back()._result;
        }
    };
} // namespace

/**
 * @brief [HousingReplicationTest] 들어갔던 서버의 월드와 떨어지면(끊김 · 다른 씬) 답이 오지 않는 것을 안다 — 아직 들어가지 않은 것과 다르고, 다시 들어가면 돌아온다
 */
SW_TEST_CASE( HousingReplicationTest, ClientKnowsItsServerIsLost )
{
    FakeNetPeers             peers( NetPeerRole::Client );
    HousingReplicationClient client;
    client.initialize( &peers );
    SW_EXPECT_TRUE( client.pollAwaitingServer() );
    SW_EXPECT_FALSE( client.isServerLost() );
    peers.connect( 0 ); // 붙었지만 씬을 읽는 중이다
    SW_EXPECT_TRUE( client.pollAwaitingServer() );
    peers.setWorldGeneration( 1 );
    SW_EXPECT_FALSE( client.pollAwaitingServer() );
    SW_EXPECT_FALSE( client.isServerLost() );
    peers.setWorldGeneration( 0 );
    SW_EXPECT_FALSE( client.pollAwaitingServer() );
    SW_EXPECT_TRUE( client.isServerLost() );
    peers.setWorldGeneration( 1 );
    SW_EXPECT_FALSE( client.isServerLost() );
}

/** @brief [HousingPlotTest] 부지를 다시 열면 주인을 버린다 — 배치 · 지갑이 새 판인데 주인이 남으면 값 있는 부지를 사지 않고 쓴다 */
SW_TEST_CASE( HousingPlotTest, RestartDropsTheOwner )
{
    SW_EXPECT_LOG( "HousingPlot.PlotNeedsSceneComponent" ); // 씬 컴포넌트가 없어 판은 열리지 않는다 — 초기화는 그 앞이다
    GameObjectManager     manager;
    HousingPlotComponent* pPlot = manager.createGameObject( hashed_string( "Plot" ) )->addComponent<HousingPlotComponent>();
    SW_REQUIRE_NOT_NULL( pPlot );
    test::ReflectedFieldRead::edit<uint64>( *pPlot, "_ownerID" ) = 42;
    manager.beginPlay();
    SW_EXPECT_EQUAL( HousingOwnerID::kNone, pPlot->getOwnerID() );
    manager.endPlay();
}

/**
 * @brief [HousingReplicationTest] 방문은 주인이 연 부지만 받고 손님마다 한 번 센다. 열림 · 방문 수는 클라이언트에 간다
 */
SW_TEST_CASE( HousingReplicationTest, VisitsAreCountedOncePerGuestAndReplicated )
{
    HousingNetFixture fixture( 100 );
    fixture.connect();
    fixture.connect();
    fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
    fixture.update();
    fixture.send( 1, HousingNetFixture::makeOp( HousingEditOp::Visit ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture.lastReply( 1 ) == HousingPlaceResult::NotOpen );
    fixture.send( 1, HousingNetFixture::makeOp( HousingEditOp::OpenVisit ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture.lastReply( 1 ) == HousingPlaceResult::NotOwner );
    fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::OpenVisit ) );
    fixture.update();
    fixture.send( 1, HousingNetFixture::makeOp( HousingEditOp::Visit ) );
    fixture.send( 1, HousingNetFixture::makeOp( HousingEditOp::Visit ) );
    fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Visit ) ); // 제 부지는 세지 않는다
    fixture.update();
    fixture.update();
    SW_EXPECT_EQUAL( 1, fixture._pServerPlot->_layout.getVisitCount() );
    SW_EXPECT_TRUE( fixture._listClient[1]->_pPlot->_layout.isOpenToVisitors() );
    SW_EXPECT_EQUAL( 1, fixture._listClient[1]->_pPlot->_layout.getVisitCount() );
    fixture.disconnect( 0 ); // 세션 주인이 나가면 닫힌다
    fixture.update();
    SW_EXPECT_FALSE( fixture._pServerPlot->_layout.isOpenToVisitors() );
}

/**
 * @brief [HousingReplicationTest] 서버는 남의 부지 · 겹침 · 예산 초과 요청을 자기 레이아웃 · 지갑으로 거절한다 — 클라이언트의 큰 지갑은 판정에 들지 않는다
 */
SW_TEST_CASE( HousingReplicationTest, ServerRefusesOthersPlotOverlapAndBudget )
{
    HousingNetFixture fixture( 7 ); // 바닥(5) 하나만 살 수 있다
    fixture.connect();
    fixture.connect();

    // 주인 없는 부지의 편집은 거절, 차지는 먼저 온 쪽이 이긴다.
    fixture.send( 1, HousingNetFixture::makePlace( "floor", 0.5f, 0.5f ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture.lastReply( 1 ) == HousingPlaceResult::NotOwner );
    fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
    fixture.send( 1, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture.lastReply( 0 ) == HousingPlaceResult::Ok );
    SW_EXPECT_TRUE( fixture.lastReply( 1 ) == HousingPlaceResult::NotOwner );
    SW_EXPECT_TRUE( fixture._pServerPlot->_owner == HousingOwnerID::makeForConnection( 0, 0 ) ); // 계정 없는 연결 — 세션 주체
    SW_EXPECT_TRUE( fixture._listClient[0]->_replication.findOwner( hashed_string( "home" ) ) == HousingPlotOwner::Self );
    SW_EXPECT_TRUE( fixture._listClient[1]->_replication.findOwner( hashed_string( "home" ) ) == HousingPlotOwner::Other );

    // 남의 부지: 클라이언트 1 의 놓기 · 되돌리기는 판정 전에 거절된다.
    fixture.send( 1, HousingNetFixture::makePlace( "floor", 0.5f, 0.5f ) );
    fixture.send( 1, HousingNetFixture::makeOp( HousingEditOp::Undo ) );
    fixture.update();
    SW_REQUIRE_EQUAL( size_t{ 2 }, fixture._listClient[1]->_listReply.size() );
    SW_EXPECT_TRUE( fixture._listClient[1]->_listReply[0]._result == HousingPlaceResult::NotOwner );
    SW_EXPECT_TRUE( fixture._listClient[1]->_listReply[1]._result == HousingPlaceResult::NotOwner );
    SW_EXPECT_TRUE( fixture._pServerPlot->_layout.getPlacements().empty() );

    // 주인의 놓기 — 서버가 스냅하고 값을 서버 지갑에서 받는다. 같은 칸은 겹침, 둘째 바닥은 예산 초과.
    fixture.send( 0, HousingNetFixture::makePlace( "floor", 0.4f, 0.6f ) );
    fixture.send( 0, HousingNetFixture::makePlace( "floor", 0.5f, 0.5f ) );
    fixture.send( 0, HousingNetFixture::makePlace( "floor", 1.5f, 0.5f ) );
    fixture.update();
    SW_REQUIRE_EQUAL( size_t{ 3 }, fixture._listClient[0]->_listReply.size() );
    SW_EXPECT_TRUE( fixture._listClient[0]->_listReply[0]._result == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( 1u, fixture._listClient[0]->_listReply[0]._placementID );
    SW_EXPECT_TRUE( fixture._listClient[0]->_listReply[1]._result == HousingPlaceResult::Overlap );
    SW_EXPECT_TRUE( fixture._listClient[0]->_listReply[2]._result == HousingPlaceResult::NotEnoughFunds );
    SW_EXPECT_EQUAL( int64{ 2 }, fixture._pServerPlot->getFunds() );
    // 방송된 상태 — 두 클라이언트 모두 서버의 배치 · 잔액을 받는다(클라이언트의 큰 지갑은 서버 값으로 바뀐다).
    for ( const unique_ptr<HousingNetFixture::Client>& pClient : fixture._listClient )
    {
        SW_REQUIRE_EQUAL( size_t{ 1 }, pClient->_pPlot->_layout.getPlacements().size() );
        const HousingPlacement& placement = pClient->_pPlot->_layout.getPlacements()[0];
        SW_EXPECT_EQUAL( 1u, placement._placementID );
        SW_EXPECT_NEAR( 0.5f, placement._transform._position._x, 1.0e-5f );
        SW_EXPECT_NEAR( 0.5f, placement._transform._position._y, 1.0e-5f );
        SW_EXPECT_EQUAL( int64{ 2 }, pClient->_pPlot->getFunds() );
    }
    // 모르는 부지 · 모르는 부품.
    SW_EXPECT_TRUE( fixture._listClient[0]->_replication.sendEdit( hashed_string( "elsewhere" ), HousingNetFixture::makeOp( HousingEditOp::Undo ) ) != 0 );
    fixture.send( 0, HousingNetFixture::makePlace( "throne", 2.5f, 2.5f ) );
    fixture.update();
    SW_REQUIRE_EQUAL( size_t{ 1 }, fixture._listClient[0]->_listReply.size() ); // 모르는 부지의 답은 클라이언트가 버린다(그 부지가 없다)
    SW_EXPECT_TRUE( fixture._listClient[0]->_listReply[0]._result == HousingPlaceResult::UnknownPart );
    SW_EXPECT_EQUAL( uint64{ 2 }, getStats( fixture._server )._appliedCount ); // 적용은 차지 하나 + 놓기 하나
}

/**
 * @brief [HousingReplicationTest] 거리 · 요청률 · 깨진 날 값 — 거리는 서버의 위치 조회로만 보고(없으면 거절), 틱당 상한을 넘은 요청은 판정하지 않으며, 범위 밖 날 값은 깨진 메시지다
 */
SW_TEST_CASE( HousingReplicationTest, ServerChecksReachRateAndRawValues )
{
    {
        // 요청자는 부지에서 멀다(100, 100) — 거리 3 m 를 넘는다.
        HousingNetFixture fixture( 100, 16, 3.0f, SW_DELEGATE_LAMBDA( HousingCallerLocator, []( int32, AbsolutePosition& outPosition )
        {
            outPosition = AbsolutePosition{
                float3{ 100.0f, 0.0f, 100.0f }
            };
            return true;
        } ) );
        fixture.connect();
        fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
        fixture.send( 0, HousingNetFixture::makePlace( "floor", 0.5f, 0.5f ) );
        fixture.update();
        SW_REQUIRE_EQUAL( size_t{ 2 }, fixture._listClient[0]->_listReply.size() );
        SW_EXPECT_TRUE( fixture._listClient[0]->_listReply[1]._result == HousingPlaceResult::OutOfReach );
        SW_EXPECT_TRUE( fixture._pServerPlot->_layout.getPlacements().empty() );
    }
    {
        // 거리 제한이 있는데 위치 조회가 없으면 거절하고 오류를 한 번 남긴다(클라이언트 자리로 대신하지 않는다).
        HousingNetFixture fixture( 100, 16, 3.0f );
        fixture.connect();
        SW_EXPECT_LOG( "HousingReplication.NoCallerLocator" );
        fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
        fixture.send( 0, HousingNetFixture::makePlace( "floor", 0.5f, 0.5f ) );
        fixture.send( 0, HousingNetFixture::makePlace( "floor", 1.5f, 0.5f ) );
        fixture.update();
        SW_REQUIRE_EQUAL( size_t{ 3 }, fixture._listClient[0]->_listReply.size() );
        SW_EXPECT_TRUE( fixture._listClient[0]->_listReply[1]._result == HousingPlaceResult::OutOfReach );
        SW_EXPECT_TRUE( fixture._listClient[0]->_listReply[2]._result == HousingPlaceResult::OutOfReach );
    }
    {
        // 틱당 두 요청 — 셋째는 판정하지 않고 RateLimited.
        HousingNetFixture fixture( 100, 2 );
        fixture.connect();
        fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
        fixture.send( 0, HousingNetFixture::makePlace( "floor", 0.5f, 0.5f ) );
        fixture.send( 0, HousingNetFixture::makePlace( "floor", 1.5f, 0.5f ) );
        fixture.update();
        SW_REQUIRE_EQUAL( size_t{ 3 }, fixture._listClient[0]->_listReply.size() );
        SW_EXPECT_TRUE( fixture._listClient[0]->_listReply[0]._result == HousingPlaceResult::RateLimited ); // 바로 답했다 — 줄의 둘보다 먼저 온다
        SW_EXPECT_TRUE( fixture._listClient[0]->_listReply[1]._result == HousingPlaceResult::Ok );
        SW_EXPECT_TRUE( fixture._listClient[0]->_listReply[2]._result == HousingPlaceResult::Ok );
        SW_EXPECT_EQUAL( size_t{ 1 }, fixture._pServerPlot->_layout.getPlacements().size() );
        // 다음 틱에는 다시 받는다.
        fixture.send( 0, HousingNetFixture::makePlace( "floor", 1.5f, 0.5f ) );
        fixture.update();
        SW_EXPECT_TRUE( fixture.lastReply( 0 ) == HousingPlaceResult::Ok );
    }
    {
        // 범위 밖 자리 · 모르는 종류는 깨진 메시지 — 줄에 들지 않는다.
        HousingNetFixture fixture( 100 );
        const auto    writeEdit = []( BitWriter& body, uint32 op, float32 x )
        {
            body.writeVarUint( static_cast<uint64>( hashed_string( "home" ).getHash() ) );
            body.writeVarUint( 1u );
            body.writeBits( op, 4 );
            body.writeVarUint( static_cast<uint64>( hashed_string( "floor" ).getHash() ) );
            body.writeVarUint( 0u );
            body.writeFloat( x );
            body.writeFloat( 0.5f );
            body.writeVarInt( 0 );
            body.writeFloat( 0.0f );
            body.writeBool( false );
        };
        BitWriter farPlace;
        writeEdit( farPlace, static_cast<uint32>( HousingEditOp::Place ), 1.0e9f );
        test::NetBodyTestUtil::expectReadRefused<NetHousingMessage::Table::MessageOf<NetHousingEditMessage>>( farPlace );
        BitWriter unknownOp;
        writeEdit( unknownOp, static_cast<uint32>( HousingEditOp::Count ), 0.5f );
        test::NetBodyTestUtil::expectReadRefused<NetHousingMessage::Table::MessageOf<NetHousingEditMessage>>( unknownOp );
        NetMessageWriter writer;
        BitWriter&       message = writer.begin( NetHousingMessage::Table::getTypeOf<NetHousingEditMessage>() );
        message.writeBits( 0, 8 ); // 월드 세대
        writeEdit( message, static_cast<uint32>( HousingEditOp::Place ), 1.0e9f );
        SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( fixture._server, 0, NetMessageWriterTestAccess::getBytes( writer ), NetChannelType::ReliableOrdered ) == NetHandleResult::Malformed );
        SW_EXPECT_EQUAL( uint64{ 0 }, getStats( fixture._server )._editCount );
    }
}

/**
 * @brief [HousingReplicationTest] 늦게 들어온 클라이언트는 다음 틱에 같은 부지 상태(배치 id · 변환 · 다음 id · 잔액)를 받고, 주인이 떠나면 부지는 주인 없음으로 돌아간다
 */
SW_TEST_CASE( HousingReplicationTest, LateJoinerReceivesTheSamePlotState )
{
    HousingNetFixture fixture( 100 );
    fixture.connect();
    fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
    fixture.send( 0, HousingNetFixture::makePlace( "floor", 0.5f, 0.5f ) );
    fixture.send( 0, HousingNetFixture::makePlace( "floor", 1.5f, 0.5f ) );
    fixture.send( 0, HousingNetFixture::makePlace( "wall", 0.5f, 0.5f ) );
    fixture.send( 0, HousingNetFixture::makePlace( "floor", 2.5f, 0.5f ) );
    fixture.update();
    HousingEditRequest remove;
    remove._op          = HousingEditOp::Remove;
    remove._placementID = 4; // 마지막 바닥 — 다음 id 는 5 로 남는다
    fixture.send( 0, remove );
    fixture.update();
    SW_EXPECT_TRUE( fixture.lastReply( 0 ) == HousingPlaceResult::Ok );
    SW_REQUIRE_EQUAL( size_t{ 3 }, fixture._pServerPlot->_layout.getPlacements().size() );

    // 늦은 참가 — 부지는 이번 틱에 바뀌지 않았어도 들어온 연결은 상태를 받는다.
    HousingNetFixture::Client& late = fixture.connect();
    SW_EXPECT_TRUE( late._pPlot->_layout.getPlacements().empty() );
    fixture.update();
    const HousingLayout& serverLayout = fixture._pServerPlot->_layout;
    const HousingLayout& lateLayout   = late._pPlot->_layout;
    SW_REQUIRE_EQUAL( serverLayout.getPlacements().size(), lateLayout.getPlacements().size() );
    for ( size_t index = 0; index < serverLayout.getPlacements().size(); ++index )
    {
        const HousingPlacement& expected = serverLayout.getPlacements()[index];
        const HousingPlacement& actual   = lateLayout.getPlacements()[index];
        SW_EXPECT_EQUAL( expected._placementID, actual._placementID );
        SW_EXPECT_TRUE( expected._partID == actual._partID );
        SW_EXPECT_TRUE( expected._transform == actual._transform );
    }
    SW_EXPECT_EQUAL( serverLayout.getNextPlacementID(), lateLayout.getNextPlacementID() );
    SW_EXPECT_EQUAL( fixture._pServerPlot->getFunds(), late._pPlot->getFunds() );
    SW_EXPECT_TRUE( late._replication.findOwner( hashed_string( "home" ) ) == HousingPlotOwner::Other );
    SW_EXPECT_TRUE( fixture._listClient[0]->_listReply.empty() ); // 첫 클라이언트는 이번 틱에 새 답이 없다

    // 주인이 떠나면 주인 없음 — 늦게 들어온 쪽이 차지하고, 앞 주인의 편집은 되돌리지 못한다(이력을 비웠다).
    fixture.disconnect( 0 );
    fixture.update();
    SW_EXPECT_TRUE( late._replication.findOwner( hashed_string( "home" ) ) == HousingPlotOwner::None );
    fixture.send( 1, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
    fixture.send( 1, HousingNetFixture::makeOp( HousingEditOp::Undo ) );
    fixture.update();
    SW_REQUIRE_EQUAL( size_t{ 2 }, late._listReply.size() );
    SW_EXPECT_TRUE( late._listReply[0]._result == HousingPlaceResult::Ok );
    SW_EXPECT_TRUE( late._listReply[1]._result == HousingPlaceResult::NothingToUndo );
    SW_EXPECT_TRUE( late._replication.findOwner( hashed_string( "home" ) ) == HousingPlotOwner::Self );
}

/**
 * @brief [HousingReplicationTest] 다시 맞추기 요청을 보내지 못했거나 서버가 틱 요청 상한으로 버려도 클라이언트가 다시 보내 부지 상태를 받는다
 * @details 옛 구현은 요청을 한 번만 보내고 기다려 그 부지의 델타를 끝없이 버렸다.
 */
SW_TEST_CASE( HousingReplicationTest, LostSnapshotRequestIsSentAgain )
{
    HousingNetFixture          fixture( 100, 1 ); // 틱당 요청 하나
    HousingNetFixture::Client& client = fixture.connect();
    fixture.update(); // 처음 상태
    const HousingReplicationStats& stats = getStats( client._replication );
    SW_REQUIRE_EQUAL( uint64{ 1 }, stats._snapshotAppliedCount );

    // 서버와 갈린 배치 — 서버의 다음 델타가 클라이언트에 맞지 않아 다시 맞추기를 청한다.
    HousingNetFixture::placeFloor( client._pPlot->_layout, 1.5f, 0.5f );
    HousingNetFixture::placeFloor( client._pPlot->_layout, 0.5f, 0.5f );
    HousingNetFixture::placeFloor( fixture._pServerPlot->_layout, 0.5f, 0.5f );
    SW_EXPECT_LOG( "HousingReplication.DeltaRefused" );
    SW_EXPECT_LOG( "HousingLayout.SavedPlacementIDInvalid" ); // 갈린 목록에 델타를 얹으면 배치 검사가 까닭을 남기고 거절한다
    client._peers._listRejected.push_back( 0 );
    fixture.update();
    SW_EXPECT_EQUAL( uint64{ 0 }, stats._snapshotRequestCount ); // 보내지 못했다
    client._peers._listRejected.clear();
    fixture.update();
    SW_EXPECT_EQUAL( uint64{ 1 }, stats._snapshotRequestCount ); // 다음 갱신에 다시 보냈다

    // 같은 틱에 편집이 먼저 와 요청 상한을 다 썼다 — 서버는 다시 맞추기 요청을 답 없이 버린다.
    const vector<FakeNetPeers::Sent> listRequest = client._peers.takeSent();
    fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
    fixture.deliver( client._peers.takeSent() );
    fixture.deliver( listRequest );
    fixture.update();
    SW_EXPECT_EQUAL( size_t{ 2 }, client._pPlot->_layout.getPlacements().size() );

    for ( int32 tick = 0; tick < 200 && stats._snapshotAppliedCount < 2; ++tick )
    {
        fixture.update();
    }
    SW_EXPECT_EQUAL( uint64{ 2 }, stats._snapshotRequestCount );
    SW_EXPECT_EQUAL( uint64{ 2 }, stats._snapshotAppliedCount );
    SW_EXPECT_EQUAL( size_t{ 1 }, client._pPlot->_layout.getPlacements().size() );
}

/**
 * @brief [HousingReplicationTest] 주인은 연결이 아니라 주체다 — 계정 주인이 끊겼다 다시 붙으면(새 연결) 같은 주인이고, 다른 계정의 차지는 거절된다
 */
SW_TEST_CASE( HousingReplicationTest, OwnerIsThePrincipalAcrossReconnects )
{
    constexpr uint64 kAccount      = 77;
    constexpr uint64 kOtherAccount = 88;
    HousingNetFixture    fixture( 100 );
    fixture.connect( kAccount );
    fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
    fixture.send( 0, HousingNetFixture::makePlace( "floor", 0.5f, 0.5f ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture.lastReply( 0 ) == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( kAccount, fixture._pServerPlot->_owner );

    // 끊겨도 계정 주인은 남는다(세이브에 실리는 값).
    fixture.disconnect( 0 );
    fixture.update();
    SW_EXPECT_EQUAL( kAccount, fixture._pServerPlot->_owner );
    SW_EXPECT_TRUE( HousingOwnerID::isPersistent( fixture._pServerPlot->_owner ) );

    // 같은 계정이 새 연결로 붙으면 내 부지로 받고 바로 짓는다.
    HousingNetFixture::Client& back = fixture.connect( kAccount );
    fixture.update();
    SW_EXPECT_TRUE( back._replication.findOwner( hashed_string( "home" ) ) == HousingPlotOwner::Self );
    fixture.send( 1, HousingNetFixture::makePlace( "floor", 1.5f, 0.5f ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture.lastReply( 1 ) == HousingPlaceResult::Ok );

    // 다른 계정은 남의 부지 — 차지도 편집도 거절된다.
    HousingNetFixture::Client& other = fixture.connect( kOtherAccount );
    fixture.update();
    SW_EXPECT_TRUE( other._replication.findOwner( hashed_string( "home" ) ) == HousingPlotOwner::Other );
    fixture.send( 2, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
    fixture.send( 2, HousingNetFixture::makeOp( HousingEditOp::Undo ) );
    fixture.update();
    SW_REQUIRE_EQUAL( size_t{ 2 }, other._listReply.size() );
    SW_EXPECT_TRUE( other._listReply[0]._result == HousingPlaceResult::NotOwner );
    SW_EXPECT_TRUE( other._listReply[1]._result == HousingPlaceResult::NotOwner );
    SW_EXPECT_EQUAL( size_t{ 2 }, fixture._pServerPlot->_layout.getPlacements().size() );
}

/**
 * @brief [HousingReplicationTest] 되돌리기 · 다시 하기도 거리로 판정한다 — 서버는 그 편집이 건드릴 이력 칸의 자리를 서버가 아는 요청자 자리와 견준다
 */
SW_TEST_CASE( HousingReplicationTest, UndoAndRedoAreJudgedByTheirTargetReach )
{
    float3        caller{ 0.0f, 0.0f, 0.0f };
    float3*       pCaller = &caller;
    HousingNetFixture fixture( 100, 16, 3.0f, SW_DELEGATE_LAMBDA( HousingCallerLocator, [pCaller]( int32, AbsolutePosition& outPosition )
    {
        outPosition = AbsolutePosition{ *pCaller };
        return true;
    } ) );
    fixture.connect();
    fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Claim ) );
    fixture.send( 0, HousingNetFixture::makePlace( "floor", 0.5f, 0.5f ) );
    fixture.send( 0, HousingNetFixture::makePlace( "floor", 1.5f, 0.5f ) );
    HousingEditRequest remove;
    remove._op          = HousingEditOp::Remove;
    remove._placementID = 2;
    fixture.send( 0, remove );
    fixture.update();
    SW_EXPECT_TRUE( fixture.lastReply( 0 ) == HousingPlaceResult::Ok );
    SW_REQUIRE_EQUAL( size_t{ 1 }, fixture._pServerPlot->_layout.getPlacements().size() );

    // 요청자가 멀어지면 치운 바닥을 되돌리는 것(그 자리에 다시 놓기)도 닿지 않는다.
    caller = float3{ 100.0f, 0.0f, 100.0f };
    fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Undo ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture.lastReply( 0 ) == HousingPlaceResult::OutOfReach );
    SW_EXPECT_EQUAL( size_t{ 1 }, fixture._pServerPlot->_layout.getPlacements().size() );

    // 돌아오면 되돌린다. 다시 멀어지면 다시 하기(그 자리에서 치우기)도 닿지 않는다.
    caller = float3{ 0.0f, 0.0f, 0.0f };
    fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Undo ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture.lastReply( 0 ) == HousingPlaceResult::Ok );
    SW_EXPECT_EQUAL( size_t{ 2 }, fixture._pServerPlot->_layout.getPlacements().size() );
    caller = float3{ 100.0f, 0.0f, 100.0f };
    fixture.send( 0, HousingNetFixture::makeOp( HousingEditOp::Redo ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture.lastReply( 0 ) == HousingPlaceResult::OutOfReach );
    SW_EXPECT_EQUAL( size_t{ 2 }, fixture._pServerPlot->_layout.getPlacements().size() );
}

/**
 * @brief [HousingReplicationTest] 신뢰 메시지 하나(64 KB)를 넘는 부지(배치 4096)는 조각으로 가고 창이 차면 다음 틱에 잇는다 — 그 뒤 바뀐 배치는 델타로만 간다
 */
SW_TEST_CASE( HousingReplicationTest, LargePlotTravelsInChunksThenAsDeltas )
{
    constexpr int32 kPlotSize = 64;
    HousingNetFixture   fixture( 1000000, 16, 0.0f, HousingCallerLocator{}, kPlotSize );
    // 서버 월드의 편집(사람이 아닌 서버 코드)은 바로 적용된다 — 바닥 4096 개.
    for ( int32 z = 0; z < kPlotSize; ++z )
    {
        for ( int32 x = 0; x < kPlotSize; ++x )
        {
            HousingCandidate candidate;
            candidate._partID              = hashed_string( "floor" );
            candidate._transform._position = float2{ static_cast<float32>( x ) + 0.5f, static_cast<float32>( z ) + 0.5f };
            uint32 placementID             = 0;
            SW_REQUIRE_TRUE( fixture._pServerPlot->_layout.place( candidate, placementID ) == HousingPlaceResult::Ok );
        }
    }
    HousingNetFixture::Client& late = fixture.connect();
    // 신뢰 창이 조각 둘만 받는다 — 나머지는 서버가 들고 있다가 다음 틱에 잇는다(연결을 닫지 않는다).
    const int32 chunkFragmentCount          = NetStateDelta::getMaxStateBytes() / NetConnection::kMaxSingleMessageSize + 1;         // 머리 몫으로 하나 더
    fixture._serverPeers._heldFragmentCount = NetConnection::kReliableBulkWindow - 2 * chunkFragmentCount - chunkFragmentCount / 2; // 조각 둘 반
    fixture.update();
    SW_EXPECT_EQUAL( uint64{ 2 }, getStats( fixture._server )._snapshotChunkCount );
    SW_EXPECT_TRUE( isSnapshotPending( fixture._server ) );
    SW_EXPECT_TRUE( late._pPlot->_layout.getPlacements().empty() );
    fixture._serverPeers._heldFragmentCount = 0;
    for ( int32 tick = 0; tick < 8 && isSnapshotPending( fixture._server ); ++tick )
    {
        fixture.update();
    }
    SW_EXPECT_FALSE( isSnapshotPending( fixture._server ) );
    SW_EXPECT_TRUE( fixture._serverPeers._listDisconnected.empty() );
    SW_EXPECT_TRUE( getStats( fixture._server )._snapshotChunkCount > 4 ); // 4096 배치는 64 KB 를 넘는다 — 조각이 여럿이다
    SW_REQUIRE_EQUAL( size_t{ 4096 }, late._pPlot->_layout.getPlacements().size() );
    SW_EXPECT_EQUAL( uint64{ 1 }, getStats( late._replication )._snapshotAppliedCount );

    // 하나를 치우고 하나를 옮기면 델타 하나만 간다(조각은 더 가지 않는다).
    const uint64 chunkCount = getStats( fixture._server )._snapshotChunkCount;
    SW_REQUIRE_TRUE( fixture._pServerPlot->_layout.remove( 4096 ) == HousingPlaceResult::Ok );
    SW_REQUIRE_TRUE( fixture._pServerPlot->_layout.move( 1, HousingTransform{
                                                            float2{ 63.5f, 63.5f },
                                                            0, 0.0f
    },
                                                     HousingPlacementMode::Grid ) == HousingPlaceResult::Ok );
    fixture.update();
    SW_EXPECT_EQUAL( chunkCount, getStats( fixture._server )._snapshotChunkCount );
    SW_EXPECT_EQUAL( uint64{ 1 }, getStats( fixture._server )._deltaSentCount );
    SW_EXPECT_EQUAL( uint64{ 1 }, getStats( late._replication )._deltaAppliedCount );
    const HousingLayout& serverLayout = fixture._pServerPlot->_layout;
    const HousingLayout& lateLayout   = late._pPlot->_layout;
    SW_REQUIRE_EQUAL( serverLayout.getPlacements().size(), lateLayout.getPlacements().size() );
    for ( size_t index = 0; index < serverLayout.getPlacements().size(); ++index )
    {
        SW_EXPECT_EQUAL( serverLayout.getPlacements()[index]._placementID, lateLayout.getPlacements()[index]._placementID );
        SW_EXPECT_TRUE( serverLayout.getPlacements()[index]._transform == lateLayout.getPlacements()[index]._transform );
    }
    SW_EXPECT_EQUAL( fixture._pServerPlot->getFunds(), late._pPlot->getFunds() );
}

/**
 * @brief [HousingReplicationTest] 결함: 부지가 바뀔 때마다 나가던 상태를 처음부터 다시 보내, 틱마다 바뀌는 부지는 느린 연결에 끝내 닿지 않았다. 시작한 상태는 끝까지 간다
 */
SW_TEST_CASE( HousingReplicationTest, StartedStateArrivesWhileThePlotKeepsChanging )
{
    constexpr int32                 kPlotSize   = 32;
    constexpr int32                 kFilledRows = 16;
    constexpr int32                 kTickCount  = 120; // 틱마다 조각 둘이 나가므로 채운 부지의 상태보다 넉넉하다
    const test::ScopedNetStateLimit limit{ NetLimitSettings::kMinObjectStateLimit };
    HousingNetFixture               fixture( 1000000, 16, 0.0f, HousingCallerLocator{}, kPlotSize );
    const auto                      placeAt = [&fixture]( int32 index )
    { HousingNetFixture::placeFloor( fixture._pServerPlot->_layout, static_cast<float32>( index % kPlotSize ) + 0.5f, static_cast<float32>( index / kPlotSize ) + 0.5f ); };
    for ( int32 index = 0; index < kPlotSize * kFilledRows; ++index )
    {
        placeAt( index );
    }
    HousingNetFixture::Client& late         = fixture.connect();
    const int32                pieceBudget  = 2 * ( NetStateDelta::getMaxStateBytes() / NetConnection::kMaxSingleMessageSize + 1 );
    fixture._serverPeers._heldFragmentCount = NetConnection::kReliableBulkWindow - pieceBudget;
    fixture.update();
    SW_REQUIRE_TRUE( late._pPlot->_layout.getPlacements().empty() ); // 한 틱에 다 닿는 상태면 이 결함을 보지 못한다
    for ( int32 tick = 0; tick < kTickCount; ++tick )
    {
        placeAt( kPlotSize * kFilledRows + tick );
        fixture.update();
    }
    SW_EXPECT_TRUE( getStats( late._replication )._snapshotAppliedCount > 0 );
    SW_EXPECT_TRUE( isSnapshotPending( fixture._server ) );

    fixture._serverPeers._heldFragmentCount = 0;
    for ( int32 tick = 0; tick < 8 && isSnapshotPending( fixture._server ); ++tick )
    {
        fixture.update();
    }
    SW_EXPECT_FALSE( isSnapshotPending( fixture._server ) );
    SW_EXPECT_EQUAL( fixture._pServerPlot->_layout.getPlacements().size(), late._pPlot->_layout.getPlacements().size() );
}

/**
 * @brief [HousingReplicationTest] 스키마 결합형 본문 — 판정의 등록 밖 결과 · 잘린 상태 조각 · 첫 조각 없이 온 조각 · 부지 상태가 아닌 바이트는 깨진 메시지이고 쌓이지 않는다
 */
SW_TEST_CASE( HousingReplicationTest, BodyMessagesRejectUnknownValuesAndTruncation )
{
    HousingReplicationClient client;
    NetMessageWriter         writer;

    // 판정 — 결과 열거자 자리에 등록 밖 값을 꾸민다(요청 번호 · 부지 해시 뒤 8 비트 0xFF).
    BitWriter& badReply = writer.begin( NetHousingMessage::Table::getTypeOf<NetHousingReplyMessage>() );
    badReply.writeBits( 0, 8 ); // 월드 세대
    badReply.writeVarUint( 1u );
    badReply.writeVarUint( 7u );
    badReply.writeBits( 0xFFu, 8 );
    badReply.writeVarUint( 0u );
    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ), NetChannelType::ReliableOrdered ) == NetHandleResult::Malformed );

    const vector<uint8>     listBroken{ 1, 2, 3, 4 };
    HousingPlotSnapshotBody chunk;
    chunk._plotHash = 7;
    chunk._piece    = NetStatePiece::make( listBroken, 2 ); // 첫 조각이 없다
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetHousingMessage::Table, NetHousingPlotSnapshotMessage>( chunk ) ) );
    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ), NetChannelType::ReliableOrdered ) == NetHandleResult::Malformed );

    chunk._piece = NetStatePiece::make( listBroken, 0 );
    SW_REQUIRE_TRUE( ( writer.writeMessage<NetHousingMessage::Table, NetHousingPlotSnapshotMessage>( chunk ) ) );
    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ), NetChannelType::ReliableOrdered ) == NetHandleResult::Malformed );
    const vector<uint8> listTruncated( NetMessageWriterTestAccess::getBytes( writer ).begin(), NetMessageWriterTestAccess::getBytes( writer ).end() - 1 );
    SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( client, 0, listTruncated, NetChannelType::ReliableOrdered ) == NetHandleResult::Malformed );
}

/**
 * @brief [HousingReplicationTest] 부지 상태의 크기는 코드 상수가 아니라 엔진 설정이 막는다 — 설정을 올리면 옛 상한 4 MB 를 넘는 부지도 끝까지 모으고, 설정을 넘는 전체 크기는 깨진 메시지다
 */
SW_TEST_CASE( HousingReplicationTest, PlotPastTheOldCapArrivesWhole )
{
    constexpr int32 kOldLimitBytes = 4 * 1024 * 1024;
    BitWriter       stateWriter;
    SW_REQUIRE_TRUE( LayoutSerializer::write( HousingPlotStateBody{ HousingPlotOwner::Self, 0, vector<uint8>( static_cast<size_t>( kOldLimitBytes ) + 5, uint8{ 1 } ) }, stateWriter ) );
    const vector<uint8> stateBytes = stateWriter.releaseBytes();
    const auto          receiveAll = [&stateBytes]( HousingReplicationClient& client )
    {
        NetMessageWriter        writer;
        HousingPlotSnapshotBody body;
        body._plotHash = 7;
        for ( size_t offset = 0; offset < stateBytes.size(); offset += body._piece._bytes.size() )
        {
            body._piece = NetStatePiece::make( stateBytes, static_cast<uint32>( offset ) );
            if ( writer.writeMessage<NetHousingMessage::Table, NetHousingPlotSnapshotMessage>( body ) == false )
                return false;
            if ( test::NetTestUtil::dispatchTo( client, 0, NetMessageWriterTestAccess::getBytes( writer ), NetChannelType::ReliableOrdered ) != NetHandleResult::Handled )
                return false;
        }
        return true;
    };
    test::ScopedNetStateLimit limit{ kOldLimitBytes * 2, &NetLimitSettings::_maxSplitStateBytes };
    HousingReplicationClient  client;
    SW_EXPECT_TRUE( receiveAll( client ) );
    limit.set( kOldLimitBytes );
    HousingReplicationClient limited;
    SW_EXPECT_FALSE( receiveAll( limited ) );
}

/**
 * @brief [HousingReplicationTest] 편집 · 델타 본문은 빈 것 · 채운 것 모두 그대로 돌아오고 잘림 · 남는 바이트를 거절하며, 상한 · 범위를 넘는 값은 쓰지도 읽지도 않는다
 */
SW_TEST_CASE( HousingReplicationTest, BodiesAreStrict )
{
    SW_EXPECT_LOG( "Net.MessageBodyOutOfRange" );
    using Bodies = test::NetBodyTestUtil;
    const HousingTransformNetState transform{ float2{ 1.5f, -2.0f }, 1, 0.5f };
    Bodies::expectStrict<NetHousingMessage::Table::MessageOf<NetHousingEditMessage>>( HousingEditBody{} );
    Bodies::expectStrict<NetHousingMessage::Table::MessageOf<NetHousingEditMessage>>( HousingEditBody{ 7u, 1u, HousingEditOp::Visit, 300u, 4u, transform, HousingPlacementMode::Free } );
    Bodies::expectStrict<NetHousingMessage::Table::MessageOf<NetHousingPlotDeltaMessage>>( HousingPlotDeltaBody{} );
    Bodies::expectStrict<NetHousingMessage::Table::MessageOf<NetHousingPlotDeltaMessage>>(
        HousingPlotDeltaBody{ 7u, -5, HousingPlotOwner::Other, 9u, { 1u, 300u }, { HousingDeltaPlacement{ 2u, 300u, 1, true, transform }, HousingDeltaPlacement{ 3u, 1u, 0, false, transform } } } );

    HousingPlotDeltaBody tooMany;
    tooMany._listRemovedID.resize( static_cast<size_t>( NetHousingMessage::kMaxDeltaEntries ) + 1u );
    Bodies::expectWriteRefused<NetHousingMessage::Table::MessageOf<NetHousingPlotDeltaMessage>>( tooMany );
    HousingEditBody farEdit;
    farEdit._transform._position = float2{ 0.0f, 100001.0f };
    Bodies::expectWriteRefused<NetHousingMessage::Table::MessageOf<NetHousingEditMessage>>( farEdit );

    const auto writeDelta = []( BitWriter& delta, uint32 owner, uint32 removedCount )
    {
        const int32 countBits = BitMath::computeBitsRequired( 0, NetHousingMessage::kMaxDeltaEntries );
        delta.writeVarUint( 7u );    // 부지
        delta.writeVarInt( 0 );      // 잔액
        delta.writeBits( owner, 2 ); // 주인
        delta.writeVarUint( 1u );    // 다음 배치 id
        delta.writeBits( removedCount, countBits );
        delta.writeBits( 0u, countBits ); // 새로 · 바뀐 배치 수
    };
    BitWriter unknownOwner;
    writeDelta( unknownOwner, static_cast<uint32>( HousingPlotOwner::Count ), 0u );
    Bodies::expectReadRefused<NetHousingMessage::Table::MessageOf<NetHousingPlotDeltaMessage>>( unknownOwner );
    BitWriter hugeCount;
    writeDelta( hugeCount, static_cast<uint32>( HousingPlotOwner::Self ), static_cast<uint32>( NetHousingMessage::kMaxDeltaEntries ) + 1u );
    Bodies::expectReadRefused<NetHousingMessage::Table::MessageOf<NetHousingPlotDeltaMessage>>( hugeCount );
}

/**
 * @brief [HousingReplicationTest] 클라이언트에 아직 없는 부지의 델타는 상한까지만 들고, 넘으면 버렸다가 부지가 생길 때 상태를 통째로 다시 받는다
 * @details 옛 구현은 없는 부지의 일을 끝없이 쌓았다.
 */
SW_TEST_CASE( HousingReplicationTest, DeltasOfAnAbsentPlotAreDroppedAndResyncedLater )
{
    HousingNetFixture          fixture( 100000, 16, 0.0f, HousingCallerLocator{}, 12 );
    HousingNetFixture::Client& client = fixture.connect();
    // 서버 틱 하나. 클라이언트는 @p bPlotLoaded 일 때만 부지를 갱신에 넘긴다(부지 씬을 아직 읽지 않은 클라이언트).
    const auto runTick = [&fixture, &client]( bool bPlotLoaded )
    {
        for ( const FakeNetPeers::Sent& sent : client._peers.takeSent() )
        {
            (void)test::NetTestUtil::dispatchTo( fixture._server, 0, sent._bytes, NetChannelType::ReliableOrdered );
        }
        fixture._server.update( vector<HousingNetPlotRef>{ fixture._pServerPlot->makeNetPlot() } );
        for ( const FakeNetPeers::Sent& sent : fixture._serverPeers.takeSent() )
        {
            SW_EXPECT_TRUE( test::NetTestUtil::dispatchTo( client._replication, 0, sent._bytes, NetChannelType::ReliableOrdered ) == NetHandleResult::Handled );
        }
        client._listReply.clear();
        client._replication.update( bPlotLoaded ? vector<HousingNetPlotRef>{ client._pPlot->makeNetPlot() } : vector<HousingNetPlotRef>{}, client._listReply );
    };
    for ( int32 index = 0; index < 100; ++index )
    {
        HousingNetFixture::placeFloor( fixture._pServerPlot->_layout, 0.5f + static_cast<float32>( index % 12 ), 0.5f + static_cast<float32>( index / 12 ) );
        runTick( false );
    }
    SW_EXPECT_TRUE( getStats( client._replication )._snapshotRequestCount == 0 ); // 부지가 없는 동안은 청하지 않는다
    SW_EXPECT_TRUE( client._pPlot->_layout.getPlacements().empty() );

    for ( int32 tick = 0; tick < 16; ++tick )
    {
        runTick( true );
    }
    SW_EXPECT_TRUE( getStats( client._replication )._snapshotRequestCount >= 1 );
    SW_REQUIRE_EQUAL( fixture._pServerPlot->_layout.getPlacements().size(), client._pPlot->_layout.getPlacements().size() );
    SW_EXPECT_EQUAL( fixture._pServerPlot->_layout.getNextPlacementID(), client._pPlot->_layout.getNextPlacementID() );
    SW_EXPECT_EQUAL( fixture._pServerPlot->getFunds(), client._pPlot->getFunds() );
}

SW_TEST_FILE_END()

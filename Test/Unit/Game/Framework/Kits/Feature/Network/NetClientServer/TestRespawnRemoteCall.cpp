#include "pch.h"

#include "Core/Delegate/Subscription.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallClient.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemoteCallServer.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/RespawnFlow.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/RespawnRemoteTarget.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Message/INetMessageHandlerTestAccess.h"
#include "Unit/Foundation/Network/Message/NetMessageWriterTestAccess.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestRespawnRemoteCall )

// 부활 고르기의 멀티플레이 한 판 — 클라이언트가 선을 넘겨 부른 `RespawnRemoteTarget::requestRespawn` 을 서버의 `RespawnFlow` 가 서버 상태 · 서버 세계로 판정하고,
// 판정을 `receiveRespawnResult` 로 돌려보낸다. 꼴이 틀린 호출 · 함수 상한(초당 4)을 넘은 호출은 몸에 닿지 않는다.

using namespace sw;

namespace
{
    constexpr uint32 kPlayerID = 21;

    const hashed_string kGold{ "gold" };

    /** @brief 서버가 센 호출 결과입니다(`PROPERTY( NoSave )` 칸). */
    const RemoteCallStats& readServerStats( const RemoteCallServer& server )
    {
        return test::ReflectedFieldRead::readReference<RemoteCallStats>( server, "_stats" );
    }

    /** @brief 테스트가 넘기지 않는 한 연결 상한에 닿지 않는 호출률입니다(함수 상한만 본다). */
    const RemoteCallServerDesc kRoomyCallLimit{ 1000, Duration::fromSeconds( 1 ) };

    /** @brief 땅이 x 0..10 · 높이 1 인 서버 세계입니다. */
    class RespawnRemoteCallWorld final : public IRespawnWorld
    {
    public:
        optional<float3> findSafeLocation( const float3& position, float32 radius ) const override
        {
            const float3 candidate{ MathUtil::clamp( position._x, 0.0f, 10.0f ), 1.0f, position._z };
            if ( float3::getDistance( candidate, position ) > radius )
                return nullopt;
            return candidate;
        }
        bool isLocationReady( const float3& position ) const override
        {
            (void)position;
            return true;
        }
    };

    /** @brief 서버 하나 · 클라이언트 하나를 루프백으로 잇고, 서버에 부활 흐름 하나(MMO 꼴 — 고르기, 요청 전용 제자리 비용 50, 마을)를 둡니다. */
    struct RespawnRemoteCallFixture
    {
        test::LoopbackCluster     _cluster{ 21u };
        NetMessageRouter          _router; ///< 월드 세대만 쓴다(메시지는 루프백이 직접 전달한다)
        RemoteCallServer          _server;
        RemoteCallClient          _client;
        RespawnFlow               _flow;
        RespawnRemoteCallWorld    _world;
        Wallet                    _wallet;
        vector<RespawnSpawnPoint> _listPoint;
        RespawnRemoteTarget       _serverTarget;
        RespawnRemoteTarget       _clientTarget;
        int32                     _connectionID{ -1 };
        vector<Subscription>      _listRegistration;

        RespawnRemoteCallFixture()
        {
            SW_EXPECT_TRUE( _cluster.connectSingleClient( 4500, 4600 ) );
            SW_EXPECT_TRUE( _server.initialize( &_cluster.getServer(), _router, kRoomyCallLimit ) );
            _server.setClock( []() -> MonotonicNanoseconds
            { return MonotonicNanoseconds{}; } ); // 버킷이 다시 차지 않는다 — 몰아 보낸 호출의 판정이 실행 속도에 달리지 않게
            _client.initialize( &_cluster.getClient( 0 ), _router );
            _connectionID = _cluster.findSingleServerConnection();
            SW_EXPECT_TRUE( _connectionID >= 0 );

            RespawnRules       rules;
            RespawnPolicyEntry choice;
            choice._type = RespawnPolicyType::PlayerChoice;
            RespawnPolicyEntry inPlace;
            inPlace._type         = RespawnPolicyType::InPlace;
            inPlace._costCurrency = kGold;
            inPlace._costAmount   = 50;
            inPlace._safeRadius   = 4.0f;
            inPlace._bRequestOnly = true;
            RespawnPolicyEntry town;
            town._type = RespawnPolicyType::NearestSpawnPoint;
            rules._listPolicy.push_back( choice );
            rules._listPolicy.push_back( inPlace );
            rules._listPolicy.push_back( town );
            SW_EXPECT_TRUE( _flow.initialize( rules ) );
            RespawnSpawnPoint townPoint;
            townPoint._id       = hashed_string( "town" );
            townPoint._position = float3{ 0.0f, 1.0f, 0.0f };
            _listPoint.push_back( townPoint );
            _wallet.add( kGold, 80 );

            _serverTarget._pFlow                 = &_flow;
            _serverTarget._context._pListSpawnPoint = &_listPoint;
            _serverTarget._context._pWorld       = &_world;
            _serverTarget._context._pWallet      = &_wallet;
            // 판정은 그 연결의 클라이언트 대상으로 돌려보낸다(게임의 서버 링크 자리).
            _serverTarget._onResult = [this]( const RespawnRemoteTarget&, RespawnRequestResult result )
            { (void)_server.callClient( kPlayerID, "receiveRespawnResult", { ReflectedValue::make( result ) } ); };
        }

        /** @brief 등록 @p registration 을 fixture 가 쥡니다. 등록하지 못했으면 false 입니다. */
        [[nodiscard]] bool hold( Subscription registration )
        {
            const bool bActive = registration.isActive();
            _listRegistration.push_back( std::move( registration ) );
            return bActive;
        }

        void pollUntilDelivered()
        {
            _cluster.deliver( [this]( int32 connectionID, const SecretBuffer& buffer, NetChannelType channel )
            { (void)INetMessageHandlerTestAccess::handleMessage( _server, connectionID, buffer.data(), static_cast<int32>( buffer.size() ), channel ); }, [this]( const SecretBuffer& buffer, NetChannelType channel )
            { (void)INetMessageHandlerTestAccess::handleMessage( _client, 0, buffer.data(), static_cast<int32>( buffer.size() ), channel ); }, 8 );
        }

        uint32 requestRespawn( RespawnPolicyType type, uint32 pointHash )
        {
            return _client.callServer( kPlayerID, *RespawnRemoteTarget::StaticType(), "requestRespawn", { ReflectedValue::make( type ), ReflectedValue::make( pointHash ) } );
        }
    };
} // namespace

/**
 * @brief [RespawnRemoteCallTest] 클라이언트의 제자리 요청이 선을 지나 서버 흐름에 닿고, 서버가 자기 세계 · 지갑으로 판정해 스폰하며, 판정이 클라이언트로 돌아온다
 */
SW_TEST_CASE( RespawnRemoteCallTest, ServerDecidesAndRepliesOverTheWire )
{
    RespawnRemoteCallFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kPlayerID, *RespawnRemoteTarget::StaticType(), &fixture._serverTarget, fixture._connectionID ) ) );
    SW_REQUIRE_TRUE( fixture.hold( fixture._client.registerTarget( kPlayerID, *RespawnRemoteTarget::StaticType(), &fixture._clientTarget ) ) );

    // 서버가 아는 죽은 자리 — 땅 끝(x 10) 너머 구덩이
    SW_REQUIRE_TRUE( fixture._flow.notifyDied( float3{ 11.0f, -2.0f, 0.0f }, 0.0f ) );
    SW_EXPECT_FALSE( fixture._flow.update( GameSeconds{ 0.016f }, fixture._serverTarget._context ).has_value() );
    SW_REQUIRE_TRUE( fixture._flow.getPhase() == RespawnPhase::Selection );

    SW_EXPECT_NOT_EQUAL( 0u, fixture.requestRespawn( RespawnPolicyType::InPlace, 0u ) );
    fixture.pollUntilDelivered();
    SW_EXPECT_TRUE( fixture._serverTarget._lastResult == RespawnRequestResult::Accepted );
    SW_EXPECT_TRUE( fixture._clientTarget._lastResult == RespawnRequestResult::Accepted );
    SW_EXPECT_EQUAL( 1, fixture._clientTarget._resultCount );
    SW_EXPECT_EQUAL( uint64{ 1 }, readServerStats( fixture._server )._invokedCount );

    const optional<RespawnResult> spawned = fixture._flow.update( GameSeconds{ 0.016f }, fixture._serverTarget._context );
    SW_REQUIRE_TRUE( spawned.has_value() );
    SW_EXPECT_NEAR( 10.0, spawned->_position._x, 1e-4 );
    SW_EXPECT_NEAR( 1.0, spawned->_position._y, 1e-4 );
    SW_EXPECT_EQUAL( int64{ 30 }, fixture._wallet.getBalance( kGold ) );

    // 살아 있는데 또 고르면 서버가 거절하고 그 까닭이 돌아온다(돈은 그대로).
    SW_EXPECT_NOT_EQUAL( 0u, fixture.requestRespawn( RespawnPolicyType::PlayerChoice, hashed_string( "town" ).getHash() ) );
    fixture.pollUntilDelivered();
    SW_EXPECT_TRUE( fixture._clientTarget._lastResult == RespawnRequestResult::NotInSelection );
    SW_EXPECT_EQUAL( 2, fixture._clientTarget._resultCount );
    SW_EXPECT_EQUAL( int64{ 30 }, fixture._wallet.getBalance( kGold ) );
    SW_EXPECT_FALSE( fixture._flow.isDead() );
}

/**
 * @brief [RespawnRemoteCallTest] 정책으로 읽히지 않는 인자는 몸에 닿지 않고, 함수 상한(초당 4)을 넘은 호출은 판정하지 않고 거절한다
 */
SW_TEST_CASE( RespawnRemoteCallTest, MalformedAndFloodedCallsNeverReachTheFlow )
{
    RespawnRemoteCallFixture fixture;
    SW_REQUIRE_TRUE( fixture.hold( fixture._server.registerTarget( kPlayerID, *RespawnRemoteTarget::StaticType(), &fixture._serverTarget, fixture._connectionID ) ) );
    SW_REQUIRE_TRUE( fixture.hold( fixture._client.registerTarget( kPlayerID, *RespawnRemoteTarget::StaticType(), &fixture._clientTarget ) ) );
    SW_REQUIRE_TRUE( fixture._flow.notifyDied( float3{ 5.0f, 1.0f, 0.0f }, 0.0f ) );
    (void)fixture._flow.update( GameSeconds{ 0.016f }, fixture._serverTarget._context );
    SW_REQUIRE_TRUE( fixture._flow.getPhase() == RespawnPhase::Selection );

    // 손으로 짠 호출 — 정책 자리에 없는 열거자(조작한 클라이언트의 흉내)
    NetMessageWriter messageWriter;
    RemoteCallBody   call;
    call._sequence    = 1;
    call._targetID    = kPlayerID;
    call._functionID  = hashed_string::computeHash( "requestRespawn" );
    call._listInteger = vector<int64>{ 99, 0 }; // 99 는 등록되지 않은 `RespawnPolicyType`
    SW_REQUIRE_TRUE( ( messageWriter.writeMessage<NetRemoteCallMessage::Table, NetRemoteCallInvokeMessage>( call, NetChannelType::ReliableOrdered ) ) );
    const vector<uint8>& bytes = NetMessageWriterTestAccess::getBytes( messageWriter );
    (void)INetMessageHandlerTestAccess::handleMessage( fixture._server, fixture._connectionID, bytes.data(), messageWriter.getByteCount(), NetChannelType::ReliableOrdered );
    SW_EXPECT_EQUAL( uint64{ 0 }, readServerStats( fixture._server )._invokedCount );
    SW_EXPECT_EQUAL( 0, fixture._serverTarget._resultCount );
    SW_EXPECT_TRUE( fixture._flow.getPhase() == RespawnPhase::Selection );

    // 돈이 모자란 제자리를 여섯 번 몰아 보낸다 — 함수 버킷(한꺼번에 4)에서 위의 조작 호출이 하나를 썼으므로 셋만 몸에 닿고(판정 CannotAfford) 셋은 상한에 걸린다.
    fixture._wallet.setBalance( kGold, 10 );
    for ( int32 index = 0; index < 6; ++index )
    {
        (void)fixture.requestRespawn( RespawnPolicyType::InPlace, 0u );
    }
    fixture.pollUntilDelivered();
    SW_EXPECT_EQUAL( 3, fixture._serverTarget._resultCount );
    SW_EXPECT_EQUAL( uint64{ 3 }, readServerStats( fixture._server )._rateLimitedCount );
    SW_EXPECT_TRUE( fixture._serverTarget._lastResult == RespawnRequestResult::CannotAfford );
    SW_EXPECT_TRUE( fixture._flow.getPhase() == RespawnPhase::Selection );
    SW_EXPECT_EQUAL( int64{ 10 }, fixture._wallet.getBalance( kGold ) );
}

SW_TEST_FILE_END()

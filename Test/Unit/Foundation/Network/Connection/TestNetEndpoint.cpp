#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Diagnostics/ProfilerTimeline.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Connection/NetFlowLog.h"
#include "Foundation/Network/Connection/NetSlotTable.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Datagram/INetTransport.h"
#include "Foundation/Network/Transport/Datagram/NetEmulationTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Connection/NetEndpointTestAccess.h"
#include "Unit/Foundation/Network/LoopbackCluster.h"
#include "Unit/Foundation/Network/NetInboundReader.h"
#include "Unit/Foundation/Network/NetTestUtil.h"

SW_TEST_FILE_BEGIN( TestNetEndpoint )

// 엔드포인트 — 핸드셰이크(도전 · 가득 참 · 다른 프로토콜 · 다른 와이어 판), 나쁜 망(지연 · 흔들림 · 손실 · 중복 · 깨짐)에서의 신뢰 순서, 끊기 · 타임아웃,
// 디버거 대기, 잃은 수락, 만료된 도전, 한가할 때의 유지 패킷, 많은 연결, 64 KB 조각, 끊김 뒤 조각 버림, 보내기 상한과 포화.

using namespace sw;
using test::NetTestUtil;

namespace
{
    constexpr MonotonicNanoseconds kStart{};                                 ///< 테스트 시계의 기준점
    constexpr Duration             kFrame = Duration::fromSeconds( 1 ) / 60; ///< 게임 프레임 한 번

    struct NetEndpointTestInternal
    {
        /** @brief 흉내 거르개 — 서버가 보내는 `Accepted` 를 @p _remaining 개만 버린다. */
        struct AcceptedDropper
        {
            int32 _remaining{ 0 };
            int32 _droppedCount{ 0 };
        };

        static bool dropAccepted( const NetAddress& to, const uint8* pData, int32 size, void* pContext )
        {
            (void)to;
            AcceptedDropper& dropper = *static_cast<AcceptedDropper*>( pContext );
            if ( dropper._remaining <= 0 || NetEndpointTestAccess::peekPacketType( pData, size ) != NetEndpoint::PacketType::Accepted )
                return false;
            --dropper._remaining;
            ++dropper._droppedCount;
            return true;
        }

        /** @brief 클라이언트(엔드포인트 1)가 64 KB 신뢰 메시지 @p count 개를 보내고 서버가 모두 받기까지의 손 시각(초)입니다 — 1/60 초마다, @p maxDuration 을 넘으면 −1. */
        static float64 measureArrivalSeconds( test::LoopbackCluster& cluster, int32 count, Duration maxDuration )
        {
            for ( int32 index = 0; index < count; ++index )
            {
                const vector<uint8> message = NetTestUtil::makePatternMessage( static_cast<uint32>( 100 + index ), NetConnection::kMaxReliableMessageSize );
                if ( cluster.getClient( 0 ).send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, message ) == false )
                    return -1.0;
            }
            vector<vector<uint8>> listReceived;
            const float64         step = 1.0 / 60.0;
            for ( int32 frameIndex = 1; static_cast<float64>( frameIndex ) * step <= maxDuration.toSeconds(); ++frameIndex )
            {
                const float64 elapsed = static_cast<float64>( frameIndex ) * step;
                cluster.step( step );
                NetTestUtil::pollServerMessages( cluster, listReceived );
                if ( static_cast<int32>( listReceived.size() ) >= count )
                    return elapsed;
            }
            return -1.0;
        }
    };
} // namespace

// 연결 전 클라이언트와 서버는 자기 번호가 없다 — -1 같은 가짜 번호를 돌려주지 않는다.
SW_TEST_CASE( NetEndpointTest, ClientIndexIsEmptyBeforeConnect )
{
    NetEndpointDesc       settings;
    test::LoopbackCluster pair( 78u );
    NetTestUtil::addServerAndClient( pair, settings );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_EXPECT_FALSE( pair.getServer().getClientIndex().has_value() );
    SW_EXPECT_FALSE( pair.getClient( 0 ).getClientIndex().has_value() );
}

// 틀린 인자로 진 connect 는 지금 연결을 건드리지 않고, 다시 건 connect 는 앞 연결의 번호를 지운다.
SW_TEST_CASE( NetEndpointTest, ClientIndexFollowsTheCurrentConnection )
{
    NetEndpointDesc       settings;
    test::LoopbackCluster pair( 79u );
    NetTestUtil::addServerAndClient( pair, settings );
    NetEndpoint& client = pair.getClient( 0 );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    pair.run( 0.3 );
    SW_REQUIRE_TRUE( client.getClientIndex().has_value() );

    SW_EXPECT_FALSE( client.connect( NetConnectDesc{ NetAddress{} } ) );
    SW_EXPECT_TRUE( client.getClientIndex().has_value() );
    SW_EXPECT_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );

    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4999 ) } ) );
    SW_EXPECT_FALSE( client.getClientIndex().has_value() );
}

// 비동기로 걸던 중에 서버로 바뀌면 기다리던 결과가 끝난다(다음 update 가 채운다).
SW_TEST_CASE( NetEndpointTest, ListenEndsAPendingAsyncConnect )
{
    NetEndpointDesc       settings;
    test::LoopbackCluster pair( 80u );
    NetTestUtil::addServerAndClient( pair, settings );
    NetEndpoint&                       endpoint = pair.getClient( 0 );
    const TaskFuture<NetConnectResult> future   = endpoint.connectAsync( NetConnectDesc{ NetAddress::makeLoopback( 4999 ) } );
    SW_EXPECT_FALSE( future.isReady() );
    SW_REQUIRE_TRUE( endpoint.listen() );
    pair.run( 0.1 );
    SW_REQUIRE_TRUE( future.isReady() );
    SW_EXPECT_TRUE( future.get()._reason == NetDisconnectReason::Requested );
}

SW_TEST_CASE( NetEndpointTest, HostsHandshakeExchangeAndSurviveBadNetworks )
{
    NetEndpointDesc settings;
    settings._maxConnections = 2;
    test::LoopbackCluster pair( 77u );
    NetTestUtil::addServerAndClient( pair, settings );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    SW_EXPECT_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connecting );
    pair.run( 0.3 );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_EQUAL( 1, pair.getServer().getConnectedCount() );
    SW_EXPECT_EQUAL( 0, pair.getClient( 0 ).getClientIndex().value() );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ pair.getServer() }.takeEvents( listEvent );
    SW_EXPECT_TRUE( listEvent.size() == 1 && listEvent[0]._type == NetEndpointEvent::Type::Connected );

    // 나쁜 망 — 두 엔드포인트의 보내는 쪽 흉내에 지연 80 ms ± 30, 손실 20 %, 중복 10 %, 깨짐 5 %. 신뢰 메시지 200 개가 순서대로 한 번씩.
    NetEmulationConditions conditions;
    conditions._latency       = Duration::fromSeconds( 0.08 );
    conditions._jitter        = Duration::fromSeconds( 0.03 );
    conditions._lossRate      = 0.2f;
    conditions._duplicateRate = 0.1f;
    conditions._corruptRate   = 0.05f;
    pair.setConditions( conditions );
    for ( int32 index = 0; index < 200; ++index )
    {
        const vector<uint8> buffer = NetTestUtil::makeMessage( index, 24 );
        SW_REQUIRE_TRUE( pair.getClient( 0 ).send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, buffer ) );
    }
    vector<int32> listReceived;
    for ( int32 frame = 0; frame < 60 * 20 && listReceived.size() < 200; ++frame )
    {
        pair.run( 1.0 / 60.0 );
        int32                  connectionID = -1;
        NetChannelType         channel      = NetChannelType::Unreliable;
        SecretBuffer           buffer;
        test::NetInboundReader serverReader{ pair.getServer() };
        while ( serverReader.tryReadMessage( connectionID, channel, buffer ) )
        {
            SW_EXPECT_EQUAL( 0, connectionID );
            listReceived.push_back( NetTestUtil::readMessageValue( buffer ) );
        }
    }
    SW_REQUIRE_TRUE( listReceived.size() == 200 );
    for ( int32 index = 0; index < 200; ++index )
    {
        SW_EXPECT_EQUAL( index, listReceived[static_cast<size_t>( index )] );
    }
    // RTT · 손실률 · 깨짐은 패킷이 쌓여야 보인다(메시지 200 개는 패킷 스무 개 남짓에 다 실렸다) — 6 초 동안 매 프레임 입력 같은 비신뢰 메시지를 보낸다.
    for ( int32 frame = 0; frame < 60 * 6; ++frame )
    {
        const vector<uint8> input = NetTestUtil::makeMessage( frame, 8 );
        SW_REQUIRE_TRUE( pair.getClient( 0 ).send( NetSendTarget::connection( 0 ), NetChannelType::Unreliable, input ) );
        pair.run( 1.0 / 60.0 );
    }
    NetConnectionStats stats;
    SW_REQUIRE_TRUE( pair.getClient( 0 ).tryGetConnectionStats( 0, stats ) );
    SW_EXPECT_TRUE( pair.getServer().getCounters()._rejectedPacketCount > 0 ); // 깨진 패킷을 체크섬이 걸렀다
    SW_EXPECT_TRUE( 0.12f < stats._rtt && stats._rtt < 0.3f );                 // 지연 80 ms 왕복 + 흔들림
    SW_EXPECT_TRUE( 0.12f < stats._packetLoss && stats._packetLoss < 0.45f );  // 보낸 쪽 손실 20 % + 깨짐 5 %
    SW_EXPECT_EQUAL( 1, pair.getServer().getConnectedCount() );                // 나쁜 망에서도 끊기지 않았다

    // 서버 → 클라이언트 방송.
    pair.setConditions( NetEmulationConditions{} );
    const vector<uint8> hello = NetTestUtil::makeMessage( 4242 );
    SW_EXPECT_EQUAL( 1, pair.getServer().send( NetSendTarget::all(), NetChannelType::ReliableOrdered, hello.data(), 4 ) );
    pair.run( 0.2 );
    int32          connectionID = -1;
    NetChannelType channel      = NetChannelType::Unreliable;
    SecretBuffer   buffer;
    SW_REQUIRE_TRUE( test::NetInboundReader{ pair.getClient( 0 ) }.tryReadMessage( connectionID, channel, buffer ) );
    SW_EXPECT_EQUAL( 4242, NetTestUtil::readMessageValue( buffer ) );
    SW_EXPECT_TRUE( channel == NetChannelType::ReliableOrdered );
}

/**
 * @brief [NetEndpointTest] 모든 채널의 메시지가 보낸 곳과 받은 곳에서 같은 흐름 id 를 하나씩 남긴다(두 방향 — 신뢰 순서 · 신뢰 순서 없음 · 순서만 · 비신뢰)
 * @details 두 호스트가 한 프로세스라 흐름 링 하나에 양쪽이 쌓인다. 다른 케이스의 흐름과 섞이지 않게 종류 바이트(0xE1 ~ 0xE6)로 거른다.
 *          id 는 채널마다 양쪽이 같게 아는 번호로 만든다 — 신뢰 순서는 순번, 신뢰 순서 없음은 신뢰 ID, 비신뢰 · 순서만은 (패킷 번호, 패킷 안 자리).
 */
SW_TEST_CASE( NetEndpointTest, EveryChannelPairsItsSendAndReceiveFlows )
{
    NetEndpointDesc settings;
    settings._maxConnections = 2;
    test::LoopbackCluster pair( 91u );
    NetTestUtil::addServerAndClient( pair, settings );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    pair.run( 0.3 );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );

    struct FlowCase
    {
        uint8          _type;
        NetChannelType _channel;
        int32          _count;
        NetPeerRole    _sender;
    };
    // 순서만은 같은 종류의 아직 나가지 않은 것을 새것으로 바꾸므로 하나만 보낸다.
    const FlowCase arrCase[] = {
        {0xE1,     NetChannelType::ReliableOrdered, 3, NetPeerRole::Client},
        {0xE3,          NetChannelType::Unreliable, 2, NetPeerRole::Client},
        {0xE4, NetChannelType::UnreliableSequenced, 1, NetPeerRole::Client},
        {0xE5,   NetChannelType::ReliableUnordered, 2, NetPeerRole::Client},
        {0xE2,     NetChannelType::ReliableOrdered, 1, NetPeerRole::Server},
        {0xE6,          NetChannelType::Unreliable, 1, NetPeerRole::Server},
    };

    // 흐름 링은 프로세스에 하나라 앞 케이스 · 앞 회차의 흐름이 남아 있다 — 이 케이스가 기록한 구간만 읽는다.
    const uint64     beginNanos = static_cast<uint64>( MonotonicClock::now().count() );
    ProfilerTimeline timeline; // 기록 중인 타임라인이 있어야 흐름이 남는다
    timeline.setRecording( true );
    size_t serverExpected = 0;
    size_t clientExpected = 0;
    for ( const FlowCase& flowCase : arrCase )
    {
        for ( int32 index = 0; index < flowCase._count; ++index )
        {
            const vector<uint8> message = NetTestUtil::makeMessage( flowCase._type + ( index << 8 ) );
            if ( flowCase._sender == NetPeerRole::Server )
                SW_EXPECT_EQUAL( 1, pair.getServer().send( NetSendTarget::all(), flowCase._channel, message.data(), static_cast<int32>( message.size() ) ) );
            else
                SW_REQUIRE_TRUE( pair.getClient( 0 ).send( NetSendTarget::connection( 0 ), flowCase._channel, message ) );
        }
        ( flowCase._sender == NetPeerRole::Server ? clientExpected : serverExpected ) += static_cast<size_t>( flowCase._count );
    }
    vector<vector<uint8>> listServerReceived;
    size_t                clientReceived = 0;
    for ( int32 frame = 0; frame < 60 && ( listServerReceived.size() < serverExpected || clientReceived < clientExpected ); ++frame )
    {
        pair.run( 1.0 / 60.0 );
        NetTestUtil::pollServerMessages( pair, listServerReceived );
        int32                  connectionID = -1;
        NetChannelType         channel      = NetChannelType::Unreliable;
        SecretBuffer           buffer;
        test::NetInboundReader clientReader{ pair.getClient( 0 ) };
        while ( clientReader.tryReadMessage( connectionID, channel, buffer ) )
        {
            ++clientReceived;
        }
    }
    timeline.setRecording( false );
    const uint64 endNanos = static_cast<uint64>( MonotonicClock::now().count() );
    SW_REQUIRE_EQUAL( serverExpected, listServerReceived.size() );
    SW_REQUIRE_EQUAL( clientExpected, clientReceived );

    vector<NetFlowEvent> listFlow;
    NetFlowLog::collect( beginNanos, endNanos, listFlow );
    for ( const FlowCase& flowCase : arrCase )
    {
        vector<uint64> listSent;
        vector<uint64> listReceivedID;
        for ( const NetFlowEvent& flow : listFlow )
        {
            if ( flow._type == flowCase._type )
                ( flow._direction == NetFlowDirection::Receive ? listReceivedID : listSent ).push_back( flow._id );
        }
        fixed_string<constant::buffer::kMax32> label;
        formatstring( label, "type %#", static_cast<uint32>( flowCase._type ) );
        SW_EXPECT_TRUE_MSG( listSent.size() == static_cast<size_t>( flowCase._count ), label.c_str() );
        VectorUtil::sort( listSent );
        VectorUtil::sort( listReceivedID );
        SW_EXPECT_TRUE_MSG( listSent == listReceivedID, label.c_str() ); // 보낸 것마다 같은 id 의 받은 것이 하나
    }
}

SW_TEST_CASE( NetEndpointTest, HostsRejectFullServersForeignProtocolsAndDetectDisconnects )
{
    NetEndpointDesc settings;
    settings._maxConnections = 1;
    settings._timeout        = Duration::fromSeconds( 1 );
    settings._debugHold      = NetDebugHold::Off; // 디버거 아래에서 돌려도 원래 시간 초과를 본다
    LoopbackNetwork network;
    NetEndpoint     server;
    NetEndpoint     first;
    NetEndpoint     second;
    NetEndpoint     foreign;
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4000 ), settings ) );
    SW_REQUIRE_TRUE( first.initialize( network.createEndpoint( 5001 ), settings ) );
    SW_REQUIRE_TRUE( second.initialize( network.createEndpoint( 5002 ), settings ) );
    NetEndpointDesc otherGame = settings;
    otherGame._gameID         = 0xDEADBEEFu;
    SW_REQUIRE_TRUE( foreign.initialize( network.createEndpoint( 5003 ), otherGame ) );
    SW_EXPECT_TRUE( network.createEndpoint( 4000 ) == nullptr );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( first.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    MonotonicNanoseconds time   = kStart;
    const auto           runAll = [&]( float64 seconds, bool bServer, bool bFirst )
    {
        for ( int32 frameIndex = 0; static_cast<float64>( frameIndex ) / 60.0 < seconds; ++frameIndex )
        {
            time += kFrame;
            if ( bServer )
                server.update( time );
            if ( bFirst )
                first.update( time );
            second.update( time );
            foreign.update( time );
        }
    };
    runAll( 0.3, true, true );
    SW_REQUIRE_TRUE( first.getConnectionState( 0 ) == NetConnectionState::Connected );

    // 가득 찬 서버 · 다른 게임.
    SW_REQUIRE_TRUE( second.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    SW_REQUIRE_TRUE( foreign.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    SW_EXPECT_LOG( "Net.ConnectionRefused" ); // 서버가 다른 게임의 요청을 거절하며 남긴다
    SW_EXPECT_LOG( "Net.ServerRefused" );     // 클라이언트가 거절을 받으며 남긴다
    runAll( 0.5, true, true );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ second }.takeEvents( listEvent );
    SW_REQUIRE_TRUE( listEvent.size() == 1 );
    SW_EXPECT_TRUE( listEvent[0]._reason == NetDisconnectReason::ServerFull );
    // 다른 게임의 요청은 이유를 붙여 거절한다(타임아웃을 기다리지 않는다). 그 게임의 다른 패킷은 체크섬부터 틀린다.
    listEvent.clear();
    test::NetInboundReader{ foreign }.takeEvents( listEvent );
    SW_EXPECT_TRUE( listEvent.size() == 1 && listEvent[0]._reason == NetDisconnectReason::Rejected );
    SW_EXPECT_TRUE( foreign.getConnectionState( 0 ) == NetConnectionState::Disconnected );
    SW_EXPECT_EQUAL( 1, server.getConnectedCount() );

    // 끊기 — 클라이언트가 끊으면 서버가 알고, 자리가 빈다.
    first.disconnect( 0, NetLinger::none() );
    runAll( 0.2, true, true );
    // 서버를 내려도 되는지는 `_occupiedCount` 로 본다 — 붙은 수는 이미 0 이지만 끊김 처리(점수 저장)는 사건을 꺼낸 뒤에 돈다.
    SW_EXPECT_EQUAL( 0, server.getConnectedCount() );
    SW_EXPECT_EQUAL( 1, server.getCounters()._occupiedCount );
    listEvent.clear();
    test::NetInboundReader{ server }.takeEvents( listEvent );
    SW_REQUIRE_TRUE( listEvent.empty() == false );
    SW_EXPECT_TRUE( listEvent.back()._type == NetEndpointEvent::Type::Disconnected && listEvent.back()._reason == NetDisconnectReason::Remote );
    SW_EXPECT_EQUAL( 0, server.getCounters()._occupiedCount );

    // 타임아웃 — 서버가 멈추면 클라이언트는 1 초 뒤 끊긴 것으로 안다.
    SW_REQUIRE_TRUE( first.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    runAll( 0.3, true, true );
    SW_REQUIRE_TRUE( first.getConnectionState( 0 ) == NetConnectionState::Connected );
    test::NetInboundReader{ first }.takeEvents( listEvent );
    listEvent.clear();
    runAll( 1.5, false, true );
    test::NetInboundReader{ first }.takeEvents( listEvent );
    SW_REQUIRE_TRUE( listEvent.empty() == false );
    SW_EXPECT_TRUE( listEvent.back()._reason == NetDisconnectReason::Timeout );
}

/**
 * @brief [NetEndpointTest] 끊긴 연결의 번호는 게임 스레드가 끊김을 꺼내기 전에는 새 연결에 주지 않는다(감사 P0-8)
 * @details 슬롯 번호가 곧 연결 ID 라, 같은 갱신에서 A 의 끊김과 B 의 접속을 처리하면 게임 스레드가 A 에게 보낸 상태가 B 에게 갔다. 1 슬롯 서버에서
 *          A 가 끊긴 뒤 서버가 사건을 꺼내지 않은 동안 B 는 자리를 받지 못하고(가득 참), A 의 번호로 보낸 것은 거절된다. 꺼낸 뒤에는 B 가 들어온다.
 *          변이: 보류를 빼면 B 가 바로 번호 0 을 받아 첫 단언이 진다.
 */
SW_TEST_CASE( NetEndpointTest, ClosedSlotIsNotReusedBeforeTheGameThreadSeesTheDisconnect )
{
    NetEndpointDesc settings;
    settings._maxConnections = 1;
    settings._debugHold      = NetDebugHold::Off;
    LoopbackNetwork network;
    NetEndpoint     server;
    NetEndpoint     first;
    NetEndpoint     second;
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4100 ), settings ) );
    SW_REQUIRE_TRUE( first.initialize( network.createEndpoint( 5101 ), settings ) );
    SW_REQUIRE_TRUE( second.initialize( network.createEndpoint( 5102 ), settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( first.connect( NetConnectDesc{ NetAddress::makeLoopback( 4100 ) } ) );
    MonotonicNanoseconds time   = kStart;
    const auto           runAll = [&]( float64 seconds )
    {
        for ( int32 frameIndex = 0; static_cast<float64>( frameIndex ) / 60.0 < seconds; ++frameIndex )
        {
            time += kFrame;
            server.update( time );
            first.update( time );
            second.update( time );
        }
    };
    runAll( 0.3 );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ server }.takeEvents( listEvent );
    SW_REQUIRE_EQUAL( 1, server.getConnectedCount() );

    first.disconnect( 0, NetLinger::none() );
    runAll( 0.2 ); // 서버가 끊김을 처리했지만 게임 스레드는 아직 꺼내지 않았다
    SW_REQUIRE_TRUE( second.connect( NetConnectDesc{ NetAddress::makeLoopback( 4100 ) } ) );
    runAll( 0.5 );
    SW_EXPECT_TRUE( second.getConnectionState( 0 ) != NetConnectionState::Connected );
    const uint8 payload[] = { 1, 2, 3 };
    SW_EXPECT_FALSE( server.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, payload, static_cast<int32>( sizeof( payload ) ) ) ); // A 의 번호는 비었다 — B 에게 가지 않는다

    listEvent.clear();
    test::NetInboundReader{ server }.takeEvents( listEvent ); // 게임 스레드가 A 의 끊김을 본다 — 이제 번호를 다시 준다
    SW_REQUIRE_TRUE( listEvent.empty() == false && listEvent.back()._type == NetEndpointEvent::Type::Disconnected );
    SW_REQUIRE_TRUE( second.connect( NetConnectDesc{ NetAddress::makeLoopback( 4100 ) } ) );
    runAll( 0.5 );
    SW_EXPECT_TRUE( second.getConnectionState( 0 ) == NetConnectionState::Connected );
}

/**
 * @brief [NetEndpointTest] 디버거 대기를 알린 서버가 멈춰도(중단점) 클라이언트는 끊지 않고, 재개한 서버도 멈춘 동안을 시간 초과로 치지 않는다
 * @details 서버만 멈춤(클라이언트는 알림 비트를 보고 시한을 늘린다) → 둘 다 멈춤(한 프로세스가 통째로 멈춤 — 클라이언트는 알리지 않으므로 서버는
 *          가상 시계로만 버틴다) → 대기 시한(10 초)을 넘긴 멈춤은 끊긴다.
 */
SW_TEST_CASE( NetEndpointTest, DebugHoldKeepsTheConnectionThroughABreakpoint )
{
    // 디버거 대기는 개발 빌드 기능이다 — 배포 구성은 `Test/` 를 짓지 않으므로 이 케이스도 없다.
    NetEndpointDesc clientSettings;
    clientSettings._timeout          = Duration::fromSeconds( 1 );
    clientSettings._debugHoldTimeout = Duration::fromSeconds( 10 );
    clientSettings._debugHold        = NetDebugHold::Off;
    NetEndpointDesc serverSettings   = clientSettings;
    serverSettings._debugHold        = NetDebugHold::Always;
    LoopbackNetwork network;
    NetEndpoint     server;
    NetEndpoint     client;
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4000 ), serverSettings ) );
    SW_REQUIRE_TRUE( client.initialize( network.createEndpoint( 5000 ), clientSettings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    MonotonicNanoseconds time          = kStart;
    const auto           runForSeconds = [&]( float64 seconds, bool bServer, bool bClient )
    {
        for ( int32 frameIndex = 0; static_cast<float64>( frameIndex ) / 60.0 < seconds; ++frameIndex )
        {
            time += kFrame;
            if ( bServer )
                server.update( time );
            if ( bClient )
                client.update( time );
        }
    };
    runForSeconds( 0.3, true, true );
    SW_REQUIRE_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_TRUE( NetEndpointTestAccess::isDebugHoldAnnounced( server ) );
    SW_EXPECT_FALSE( NetEndpointTestAccess::isDebugHoldAnnounced( client ) );

    // 서버만 6 초 멈춘다 — 보통 시한(1 초)이면 끊겼을 것이다.
    runForSeconds( 6.0, false, true );
    SW_EXPECT_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    runForSeconds( 0.5, true, true ); // 서버가 쌓인 패킷을 비운다
    SW_EXPECT_EQUAL( 1, server.getConnectedCount() );

    // 둘 다 6 초 멈춘다 — 서버가 먼저 깨어난다. 클라이언트는 알리지 않았고 쌓인 패킷도 없으니 서버는 가상 시계로만 버틴다.
    time += Duration::fromSeconds( 6 );
    server.update( time );
    SW_EXPECT_EQUAL( 1, server.getConnectedCount() );
    client.update( time );
    runForSeconds( 0.5, true, true );
    SW_EXPECT_EQUAL( 1, server.getConnectedCount() );
    SW_EXPECT_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    const vector<uint8> hello = NetTestUtil::makeMessage( 77 );
    SW_REQUIRE_TRUE( client.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, hello ) );
    runForSeconds( 0.3, true, true );
    int32          connectionID = -1;
    NetChannelType channel      = NetChannelType::Unreliable;
    SecretBuffer   buffer;
    SW_REQUIRE_TRUE( test::NetInboundReader{ server }.tryReadMessage( connectionID, channel, buffer ) );
    SW_EXPECT_EQUAL( 77, NetTestUtil::readMessageValue( buffer ) );

    // 대기 시한(10 초)을 넘긴 멈춤은 끊긴다 — 9 초에는 살아 있고 12 초에는 끊겼다.
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ client }.takeEvents( listEvent );
    listEvent.clear();
    runForSeconds( 9.0, false, true );
    SW_EXPECT_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    runForSeconds( 3.0, false, true );
    test::NetInboundReader{ client }.takeEvents( listEvent );
    SW_REQUIRE_TRUE( listEvent.empty() == false );
    SW_EXPECT_TRUE( listEvent.back()._reason == NetDisconnectReason::Timeout );
}

/**
 * @brief [NetEndpointTest] 와이어 판이 다른 같은 게임의 클라이언트는 VersionMismatch 로 바로 거절된다 — 연결 요청 · 거절은 판과 상관없는 머리로 싸여 서로 읽힌다
 * @details 판(`NetWireVersion` · 키트 판)은 프로토콜 id 에 섞인다. 다른 판의 패킷은 체크섬부터 틀려 버려지므로, 요청까지 버리면 클라이언트는 5 초 뒤
 *          Timeout 만 알고 왜 안 되는지 모른다.
 */
SW_TEST_CASE( NetEndpointTest, WireVersionMismatchIsRefusedWithReason )
{
    static_assert( NetProtocol::makeProtocolID( 7u, 1u ) != NetProtocol::makeProtocolID( 7u, 2u ), "the wire version is part of the protocol id" );
    static_assert( NetProtocol::makeProtocolID( 7u, 1u ) != NetProtocol::makeProtocolID( 8u, 1u ), "the game id is part of the protocol id" );
    static_assert( NetWireVersion::combine( { 1u, 2u } ) != NetWireVersion::combine( { 2u, 1u } ), "layer order is part of the version" );

    NetEndpointDesc serverSettings;
    serverSettings._wireVersion = NetWireVersion::combine( { 1u, 4u } );
    NetEndpointDesc oldSettings = serverSettings;
    oldSettings._wireVersion    = NetWireVersion::combine( { 1u, 3u } );
    LoopbackNetwork network;
    NetEndpoint     server;
    NetEndpoint     current;
    NetEndpoint     outdated;
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4000 ), serverSettings ) );
    SW_REQUIRE_TRUE( current.initialize( network.createEndpoint( 5001 ), serverSettings ) );
    SW_REQUIRE_TRUE( outdated.initialize( network.createEndpoint( 5002 ), oldSettings ) );
    SW_EXPECT_TRUE( NetProtocol::makeProtocolID( serverSettings._gameID, serverSettings._wireVersion ) != NetProtocol::makeProtocolID( oldSettings._gameID, oldSettings._wireVersion ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( current.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    SW_REQUIRE_TRUE( outdated.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    MonotonicNanoseconds time = kStart;
    SW_EXPECT_LOG( "Net.ConnectionRefused" ); // 서버가 다른 판의 요청을 이유와 함께 거절한다
    SW_EXPECT_LOG( "Net.ServerRefused" );     // 옛 판 클라이언트가 그 거절을 받는다
    for ( int32 frame = 0; frame < 20; ++frame )
    {
        time += kFrame;
        server.update( time );
        current.update( time );
        outdated.update( time );
    }
    SW_EXPECT_TRUE( current.getConnectionState( 0 ) == NetConnectionState::Connected );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ outdated }.takeEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == NetEndpointEvent::Type::Disconnected );
    SW_EXPECT_TRUE( listEvent[0]._reason == NetDisconnectReason::VersionMismatch );
    SW_EXPECT_EQUAL( 1, server.getConnectedCount() );
}

/**
 * @brief [NetEndpointTest] 서버의 `Accepted` 를 잃어도 클라이언트는 서버가 준 자기 번호를 안다 — 먼저 온 데이터 패킷으로는 연결로 치지 않고 응답을 다시 보내 수락을 받는다
 * @details 첫 데이터 패킷이 수락을 대신하면 번호가 영구히 −1 로 남는다(수락은 다시 오지 않는다). 락스텝 · 롤백은 그 번호 + 1 을 플레이어 번호로 써서
 *          서버가 그 클라이언트의 입력을 위조로 버리고 판이 멈춘다.
 */
SW_TEST_CASE( NetEndpointTest, LostAcceptedStillReportsClientIndex )
{
    LoopbackNetwork                          network;
    NetEmulationTransport                    serverLink( network.createEndpoint( 4000 ) );
    NetEndpointTestInternal::AcceptedDropper dropper;
    NetEmulationConditions                   conditions;
    conditions._pDropFilter        = &NetEndpointTestInternal::dropAccepted;
    conditions._pDropFilterContext = &dropper;
    serverLink.setDefaultConditions( conditions );
    NetEndpoint server;
    NetEndpoint first;
    NetEndpoint second;
    SW_REQUIRE_TRUE( server.initialize( &serverLink, NetEndpointDesc{} ) );
    SW_REQUIRE_TRUE( first.initialize( network.createEndpoint( 5000 ), NetEndpointDesc{} ) );
    SW_REQUIRE_TRUE( second.initialize( network.createEndpoint( 5001 ), NetEndpointDesc{} ) );
    SW_REQUIRE_TRUE( server.listen() );
    MonotonicNanoseconds time   = kStart;
    const auto           runAll = [&]( float64 seconds )
    {
        for ( int32 frameIndex = 0; static_cast<float64>( frameIndex ) / 60.0 < seconds; ++frameIndex )
        {
            time += kFrame;
            server.update( time );
            first.update( time );
            second.update( time );
        }
    };
    // 첫째가 자리 0 을 가져가 둘째의 번호는 1 이다(기본값 0 과 갈린다).
    SW_REQUIRE_TRUE( first.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    runAll( 0.3 );
    SW_REQUIRE_EQUAL( 0, first.getClientIndex().value() );
    dropper._remaining = 1;
    SW_REQUIRE_TRUE( second.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    runAll( 0.5 );
    SW_EXPECT_EQUAL( 1, dropper._droppedCount );
    SW_REQUIRE_TRUE( second.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_EQUAL( 1, second.getClientIndex().value() );
    SW_EXPECT_EQUAL( 2, server.getConnectedCount() );
    // 수락 앞에 왔던 데이터 패킷의 신뢰 메시지는 재전송이 메운다.
    SW_REQUIRE_TRUE( server.send( NetSendTarget::connection( 1 ), NetChannelType::ReliableOrdered, NetTestUtil::makeMessage( 4321 ) ) );
    runAll( 0.5 );
    int32          connectionID = -1;
    NetChannelType channel      = NetChannelType::Unreliable;
    SecretBuffer   buffer;
    SW_REQUIRE_TRUE( test::NetInboundReader{ second }.tryReadMessage( connectionID, channel, buffer ) );
    SW_EXPECT_EQUAL( 4321, NetTestUtil::readMessageValue( buffer ) );
}

/**
 * @brief [NetEndpointTest] 도전 값은 시간 칸에 묶여 있다 — 만든 칸과 다음 칸(5~10 초) 안에 돌아온 응답만 자리를 잡고, 그보다 늦게 온 응답(가로챈 응답의 재사용)은 버린다
 * @details 서버는 도전을 기억하지 않으므로(상태 없는 도전) 값 자체가 만든 때를 담아야 한다. 올림 지연 12 초 클라이언트의 응답은 요청이 도착한 칸보다 두 칸 뒤에
 *          닿아 끝내 연결되지 않고, 올림 지연 2 초 클라이언트는 연결된다.
 */
SW_TEST_CASE( NetEndpointTest, ExpiredChallengeIsRejected )
{
    NetEndpointDesc settings;
    settings._connectTimeout = Duration::fromSeconds( 60 );
    LoopbackNetwork        network;
    NetEmulationTransport  slowLink( network.createEndpoint( 5000 ) );
    NetEmulationTransport  fineLink( network.createEndpoint( 5001 ) );
    NetEmulationConditions slow;
    slow._latency = Duration::fromSeconds( 12.0 );
    slowLink.setDefaultConditions( slow );
    NetEmulationConditions fine;
    fine._latency = Duration::fromSeconds( 2.0 );
    fineLink.setDefaultConditions( fine );
    NetEndpoint server;
    NetEndpoint slowClient;
    NetEndpoint fineClient;
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4000 ), settings ) );
    SW_REQUIRE_TRUE( slowClient.initialize( &slowLink, settings ) );
    SW_REQUIRE_TRUE( fineClient.initialize( &fineLink, settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( slowClient.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    SW_REQUIRE_TRUE( fineClient.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    MonotonicNanoseconds time = kStart;
    for ( int32 frame = 0; frame < 60 * 40; ++frame )
    {
        time += kFrame;
        server.update( time );
        slowClient.update( time );
        fineClient.update( time );
    }
    SW_EXPECT_TRUE( fineClient.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_TRUE( slowClient.getConnectionState( 0 ) == NetConnectionState::Connecting );
    SW_EXPECT_EQUAL( 1, server.getConnectedCount() );
}

SW_TEST_CASE( NetEndpointTest, IdleConnectionsSendKeepAlivesInsteadOfEveryInterval )
{
    test::LoopbackCluster pair( 77u );
    NetTestUtil::addServerAndClient( pair, NetEndpointDesc{} );
    SW_REQUIRE_TRUE( pair.getServer().listen() );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    pair.run( 0.5 );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );

    // 4 초 동안 아무것도 보내지 않는다 — 보낼 간격(1/30 초)마다가 아니라 유지 간격(0.25 초)마다 유지 패킷과 그 확인만 오간다.
    NetConnectionStats clientStats;
    NetConnectionStats serverStats;
    SW_REQUIRE_TRUE( pair.getClient( 0 ).tryGetConnectionStats( 0, clientStats ) );
    SW_REQUIRE_TRUE( pair.getServer().tryGetConnectionStats( 0, serverStats ) );
    const uint64 clientSent = clientStats._sentPacketCount;
    const uint64 serverSent = serverStats._sentPacketCount;
    pair.run( 4.0 );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).tryGetConnectionStats( 0, clientStats ) );
    SW_REQUIRE_TRUE( pair.getServer().tryGetConnectionStats( 0, serverStats ) );
    const uint64 clientIdleSent = clientStats._sentPacketCount - clientSent;
    const uint64 serverIdleSent = serverStats._sentPacketCount - serverSent;
    SW_EXPECT_TRUE( 8 <= clientIdleSent && clientIdleSent <= 40 ); // 30 Hz 였다면 120
    SW_EXPECT_TRUE( 8 <= serverIdleSent && serverIdleSent <= 40 );
    SW_EXPECT_TRUE( 0.0f < clientStats._rtt && clientStats._rtt < 0.1f ); // 유지 패킷도 RTT 를 측정한다(지연 없는 망)
    SW_EXPECT_TRUE( clientStats._packetLoss < 0.01f );                    // 확인만 담은 답은 확인을 바라지 않으니 잃은 것으로 세지 않는다
    SW_EXPECT_EQUAL( 1, pair.getServer().getConnectedCount() );

    // 보낼 것이 생기면 바로 — 다음 유지 시각을 기다리지 않는다. 메시지 길이 칸(11 비트)의 끝 1024 바이트(조각 하나)까지 한 패킷에 실린다.
    const vector<uint8> largest = NetTestUtil::makeMessage( 777, NetConnection::kMaxSingleMessageSize );
    SW_REQUIRE_TRUE( pair.getClient( 0 ).send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, largest ) );
    {
        SW_EXPECT_LOG( "Net.MessageTooLarge" ); // 조각나지 않는 채널은 조각 하나를 넘는 메시지를 오류와 함께 거절한다
        SW_EXPECT_FALSE( pair.getClient( 0 ).send( NetSendTarget::connection( 0 ), NetChannelType::Unreliable, NetTestUtil::makeMessage( 0, NetConnection::kMaxSingleMessageSize + 1 ) ) );
    }
    pair.run( 2.0 / 30.0 );
    int32          connectionID = -1;
    NetChannelType channel      = NetChannelType::Unreliable;
    SecretBuffer   buffer;
    SW_REQUIRE_TRUE( test::NetInboundReader{ pair.getServer() }.tryReadMessage( connectionID, channel, buffer ) );
    SW_EXPECT_EQUAL( NetConnection::kMaxSingleMessageSize, static_cast<int32>( buffer.size() ) );
    SW_EXPECT_EQUAL( 777, NetTestUtil::readMessageValue( buffer ) );
}

// 감사 N-8 — 깨어날 때마다 정원(여기서는 256) 전 슬롯을 훑지 않는다. 한가한 연결은 유지 간격 · 받은 패킷 때만 들여다본다.
SW_TEST_CASE( NetEndpointTest, UpdateVisitsOnlyDueConnectionsNotEverySlot )
{
    constexpr int32    kClientCount    = 8;
    constexpr int32    kUpdateCount    = 600;
    constexpr Duration kUpdateInterval = Duration::fromSeconds( 1 ) / 600; // 받을 것이 올 때마다 깨는 네트워크 스레드처럼 잦게 돈다
    NetEndpointDesc    settings;
    settings._maxConnections = 256;
    settings._debugHold      = NetDebugHold::Off;
    LoopbackNetwork network;
    NetEndpoint     server;
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4000 ), settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    NetEndpoint arrClient[kClientCount];
    for ( int32 index = 0; index < kClientCount; ++index )
    {
        SW_REQUIRE_TRUE( arrClient[index].initialize( network.createEndpoint( static_cast<uint16>( 6000 + index ) ), settings ) );
        SW_REQUIRE_TRUE( arrClient[index].connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    }
    MonotonicNanoseconds time      = kStart;
    const auto           runSteady = [&]( int32 updateCount )
    {
        for ( int32 step = 0; step < updateCount; ++step )
        {
            time += kUpdateInterval;
            server.update( time );
            for ( NetEndpoint& client : arrClient )
            {
                client.update( time );
            }
        }
    };
    runSteady( 300 );
    SW_REQUIRE_EQUAL( kClientCount, server.getConnectedCount() );

    const uint64 visitBefore = NetEndpointTestAccess::getSlotVisitCount( server );
    runSteady( kUpdateCount );
    const uint64 visited = NetEndpointTestAccess::getSlotVisitCount( server ) - visitBefore;
    // 전 슬롯 훑기는 256 × 600, 살아 있는 연결만 매번 훑어도 8 × 600 = 4800 이다. 한가한 연결은 유지 간격(0.25 초)과 받은 유지 패킷 때만 본다.
    SW_EXPECT_TRUE_MSG( 0 < visited && visited < static_cast<uint64>( kClientCount * kUpdateCount / 4 ), "idle connections are visited only when due" );
    SW_EXPECT_EQUAL( kClientCount, server.getConnectedCount() ); // 기한 큐가 유지 패킷 · 타임아웃을 놓치지 않는다

    // 보낼 것이 생기면 다음 유지 시각을 기다리지 않는다 — 넣은 메시지가 그 연결을 바로 기한으로 만든다.
    SW_REQUIRE_TRUE( server.send( NetSendTarget::connection( 3 ), NetChannelType::ReliableOrdered, NetTestUtil::makeMessage( 33 ) ) );
    runSteady( 40 ); // 보내기 간격(1/30 초)이 지나기를 기다릴 수 있다 — 유지 간격(0.25 초)보다 짧다
    int32          connectionID = -1;
    NetChannelType channel      = NetChannelType::Unreliable;
    SecretBuffer   buffer;
    bool           bArrived = false;
    for ( NetEndpoint& client : arrClient )
    {
        bArrived = bArrived || ( test::NetInboundReader{ client }.tryReadMessage( connectionID, channel, buffer ) && NetTestUtil::readMessageValue( buffer ) == 33 );
    }
    SW_EXPECT_TRUE( bArrived );
}

SW_TEST_CASE( NetEndpointTest, ServerTellsManyClientsApartByAddress )
{
    constexpr int32 kClientCount = 40;
    NetEndpointDesc settings;
    settings._maxConnections = 48;
    LoopbackNetwork network;
    NetEndpoint     server;
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4000 ), settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    NetEndpoint arrClient[kClientCount];
    for ( int32 index = 0; index < kClientCount; ++index )
    {
        SW_REQUIRE_TRUE( arrClient[index].initialize( network.createEndpoint( static_cast<uint16>( 6000 + index ) ), settings ) );
        SW_REQUIRE_TRUE( arrClient[index].connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    }
    MonotonicNanoseconds time   = kStart;
    const auto           runAll = [&]( float64 seconds )
    {
        for ( int32 frameIndex = 0; static_cast<float64>( frameIndex ) / 60.0 < seconds; ++frameIndex )
        {
            time += kFrame;
            server.update( time );
            for ( NetEndpoint& client : arrClient )
            {
                client.update( time );
            }
        }
    };
    runAll( 0.5 );
    SW_REQUIRE_EQUAL( kClientCount, server.getConnectedCount() );

    // 클라이언트마다 자기 번호를 보낸다 — 서버의 연결 id 가 그 클라이언트의 주소와 맞아야 한다.
    for ( int32 index = 0; index < kClientCount; ++index )
    {
        SW_REQUIRE_TRUE( arrClient[index].send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, NetTestUtil::makeMessage( index ) ) );
    }
    runAll( 0.2 );
    int32                  connectionID = -1;
    NetChannelType         channel      = NetChannelType::Unreliable;
    SecretBuffer           buffer;
    int32                  receivedCount = 0;
    test::NetInboundReader serverReader{ server };
    while ( serverReader.tryReadMessage( connectionID, channel, buffer ) )
    {
        const int32 clientIndex = NetTestUtil::readMessageValue( buffer );
        SW_EXPECT_EQUAL( static_cast<int32>( 6000 + clientIndex ), static_cast<int32>( server.getConnectionAddress( connectionID )._port ) );
        ++receivedCount;
    }
    SW_EXPECT_EQUAL( kClientCount, receivedCount );

    // 하나가 끊고 다시 붙어도 주소로 바른 자리를 찾는다.
    arrClient[7].disconnect( 0, NetLinger::none() );
    runAll( 0.2 );
    SW_EXPECT_EQUAL( kClientCount - 1, server.getConnectedCount() );
    SW_REQUIRE_TRUE( arrClient[7].connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    runAll( 0.5 );
    SW_REQUIRE_EQUAL( kClientCount, server.getConnectedCount() );
    SW_REQUIRE_TRUE( arrClient[7].send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, NetTestUtil::makeMessage( 7 ) ) );
    runAll( 0.2 );
    SW_REQUIRE_TRUE( test::NetInboundReader{ server }.tryReadMessage( connectionID, channel, buffer ) );
    SW_EXPECT_EQUAL( 6007, static_cast<int32>( server.getConnectionAddress( connectionID )._port ) );
}

/**
 * @brief [NetEndpointTest] 신뢰 순서 메시지는 64 KB 까지 조각으로 가고, 손실 · 중복 · 순서 바뀜 회선에서도 받는 쪽이 한 번 · 바이트 그대로 · 보낸 순서로 받는다
 * @details 조각 하나가 신뢰 id 하나다 — 잃은 조각만 다시 가고, 받는 쪽은 마지막 조각까지 모아 메시지 하나로 건넨다. 늦게 온 중복 조각은 메시지를 다시 만들지 않는다.
 */
SW_TEST_CASE( NetEndpointTest, ReliableMessagesUpTo64KbArriveWholeOverABadLine )
{
    NetEndpointDesc settings;
    settings._sendInterval = Duration::fromSeconds( 1 ) / 60;
    test::LoopbackCluster cluster( 41u );
    NetTestUtil::addServerAndClient( cluster, settings );
    SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
    NetEmulationConditions conditions;
    conditions._latency       = Duration::fromSeconds( 0.03 );
    conditions._jitter        = Duration::fromSeconds( 0.01 );
    conditions._lossRate      = 0.15f;
    conditions._duplicateRate = 0.05f;
    conditions._reorderRate   = 0.1f;
    cluster.setConditions( conditions );

    // 64 KB(조각 64) · 7 B · 40000 B(40) · 1025 B(2) — 조각 107 개, 창(255) 안.
    const vector<vector<uint8>> listSent = { NetTestUtil::makePatternMessage( 1u, NetConnection::kMaxReliableMessageSize ), NetTestUtil::makePatternMessage( 2u, 7 ),
                                             NetTestUtil::makePatternMessage( 3u, 40000 ), NetTestUtil::makePatternMessage( 4u, NetConnection::kMaxSingleMessageSize + 1 ) };
    for ( const vector<uint8>& message : listSent )
    {
        SW_REQUIRE_TRUE( cluster.getClient( 0 ).send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, message ) );
    }

    vector<vector<uint8>> listReceived;
    for ( int32 step = 0; step < 60 * 20 && listReceived.size() < listSent.size(); ++step )
    {
        cluster.step();
        NetTestUtil::pollServerMessages( cluster, listReceived );
    }
    cluster.run( 1.0 ); // 늦게 온 중복 조각 · 재전송이 메시지를 하나 더 만들지 않는다
    NetTestUtil::pollServerMessages( cluster, listReceived );

    SW_REQUIRE_EQUAL( listSent.size(), listReceived.size() );
    for ( size_t index = 0; index < listSent.size(); ++index )
    {
        SW_EXPECT_TRUE_MSG( listReceived[index] == listSent[index], "every message arrives whole, byte for byte, in the order sent" );
    }
    NetConnectionStats clientStats;
    SW_REQUIRE_TRUE( cluster.getClient( 0 ).tryGetConnectionStats( 0, clientStats ) );
    SW_EXPECT_TRUE( clientStats._resentMessageCount > 0 ); // 잃은 조각을 다시 보냈다(회선이 실제로 나빴다)
    SW_EXPECT_EQUAL( 0, clientStats._pendingReliableCount );
}

/**
 * @brief [NetEndpointTest] 큰 신뢰 메시지를 받는 도중 연결이 끊기면 모으던 조각은 버려진다 — 같은 자리에 다시 들어온 연결의 첫 메시지 앞에 옛 조각이 붙지 않는다
 */
SW_TEST_CASE( NetEndpointTest, DisconnectMidMessageLeavesNoFragmentsBehind )
{
    test::LoopbackCluster cluster( 43u );
    NetTestUtil::addServerAndClient( cluster, NetEndpointDesc{} );
    SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
    const vector<uint8> large = NetTestUtil::makePatternMessage( 8u, NetConnection::kMaxReliableMessageSize );
    SW_REQUIRE_TRUE( cluster.getClient( 0 ).send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, large ) );
    cluster.run( 0.2 ); // 조각 몇 개만 — 64 개가 다 가기 전
    vector<vector<uint8>> listReceived;
    NetTestUtil::pollServerMessages( cluster, listReceived );
    SW_REQUIRE_TRUE( listReceived.empty() );
    NetConnectionStats serverStats;
    SW_REQUIRE_TRUE( cluster.getServer().tryGetConnectionStats( 0, serverStats ) );
    SW_REQUIRE_TRUE( serverStats._receivedPacketCount > 3 ); // 서버는 앞 조각을 모으는 중이다

    cluster.getClient( 0 ).disconnect( 0, NetLinger::none() );
    cluster.run( 0.5 );
    SW_REQUIRE_EQUAL( 0, cluster.getServer().getConnectedCount() );
    SW_REQUIRE_TRUE( cluster.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    cluster.run( 0.5 );
    SW_REQUIRE_TRUE( cluster.isEveryLoopbackClientConnected() );

    const vector<uint8> smallMessage = NetTestUtil::makePatternMessage( 9u, 16 );
    SW_REQUIRE_TRUE( cluster.getClient( 0 ).send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, smallMessage ) );
    cluster.run( 0.5 );
    NetTestUtil::pollServerMessages( cluster, listReceived );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listReceived.size() );
    SW_EXPECT_TRUE_MSG( listReceived[0] == smallMessage, "no fragment of the old connection is glued to the new connection's first message" );
}

/**
 * @brief [NetEndpointTest] 연결 상한(초당 바이트)이 큰 메시지의 속도를 정한다 — 몫이 남으면 한 차례에 패킷 여럿, 다 쓰면 확인 · 유지만 가 타임아웃보다 오래 포화돼도 연결이 산다
 */
SW_TEST_CASE( NetEndpointTest, SendRateCapPacesLargeMessagesAndKeepsTheConnection )
{
    // 기본 상한(100 KB/s) — 64 KB 셋(192 KB)이 2 초 남짓. 차례(1/30 초)마다 패킷 하나였다면 36 KB/s 라 5 초를 넘는다.
    {
        test::LoopbackCluster cluster( 51u );
        NetTestUtil::addServerAndClient( cluster, NetEndpointDesc{} );
        SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
        const float64 seconds = NetEndpointTestInternal::measureArrivalSeconds( cluster, 3, Duration::fromSeconds( 10 ) );
        SW_EXPECT_TRUE_MSG( 1.5 < seconds && seconds < 3.5, "the default cap moves 192 KB at about 100 KB/s, several packets per send turn" );
    }
    // 상한 20 KB/s — 192 KB 는 머리 몫까지 10 초 남짓. 타임아웃(5 초)보다 오래 포화돼도 확인 · 유지가 가 연결이 산다.
    {
        NetEndpointDesc settings;
        settings._maxBytesPerSecond = 20000;
        test::LoopbackCluster cluster( 52u );
        NetTestUtil::addServerAndClient( cluster, settings );
        SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
        const float64 seconds = NetEndpointTestInternal::measureArrivalSeconds( cluster, 3, Duration::fromSeconds( 20 ) );
        SW_EXPECT_TRUE_MSG( 9.0 < seconds && seconds < 12.5, "a 20 KB/s cap paces 192 KB to about ten seconds" );
        SW_EXPECT_TRUE( cluster.isEveryLoopbackClientConnected() );
        SW_EXPECT_EQUAL( 1, cluster.getServer().getConnectedCount() );
        NetConnectionStats clientStats;
        SW_REQUIRE_TRUE( cluster.getClient( 0 ).tryGetConnectionStats( 0, clientStats ) );
        SW_EXPECT_TRUE( clientStats._sentBandwidth < 20000.0f * 8.0f / 1000.0f * 1.2f ); // 최근 1 초(킬로비트) — 상한 안
    }
}

/**
 * @brief [NetEndpointTest] 대역폭을 넘게 비신뢰를 쌓으면 그 연결이 포화로 보이고, 줄이 나이 상한으로 비고 토큰이 차면 다시 포화가 아니다(언리얼 IsNetReady)
 */
SW_TEST_CASE( NetEndpointTest, SaturatedConnectionIsReportedUntilTheQueueDrains )
{
    NetEndpointDesc settings;
    settings._maxBytesPerSecond = 2400; // 패킷 두 개쯤 — 초당
    test::LoopbackCluster cluster( 61u );
    NetTestUtil::addServerAndClient( cluster, settings );
    SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
    NetEndpoint& client = cluster.getClient( 0 );
    SW_EXPECT_FALSE( client.isConnectionSaturated( 0 ) );
    SW_EXPECT_FALSE( client.isConnectionSaturated( 5 ) ); // 없는 연결
    const vector<uint8> payload = NetTestUtil::makePatternMessage( 9u, 1000 );
    for ( int32 index = 0; index < 20; ++index )
    {
        SW_REQUIRE_TRUE( client.send( NetSendTarget::connection( 0 ), NetChannelType::Unreliable, payload ) );
    }
    cluster.step( 1.0 / 60.0 );
    SW_EXPECT_TRUE( client.isConnectionSaturated( 0 ) );
    for ( int32 frame = 0; frame < 120; ++frame )
    {
        cluster.step( 1.0 / 60.0 );
    }
    SW_EXPECT_FALSE( client.isConnectionSaturated( 0 ) );
    NetConnectionStats stats;
    SW_REQUIRE_TRUE( client.tryGetConnectionStats( 0, stats ) );
    SW_EXPECT_TRUE( stats._expiredUnreliableCount > 0 ); // 다 싣지 못한 것은 기다리다 버렸다
    SW_EXPECT_TRUE( cluster.isEveryLoopbackClientConnected() );
}

/**
 * @brief [NetEndpointTest] 상대가 확인하지 않아 신뢰 창이 차면 `FailOnFull` 보내기는 0 만 돌려주고, `CloseOnFull` 보내기는 신뢰 메시지를 버리지 않고 연결을 `ReliableOverflow` 로 닫는다(감사 N-3)
 */
SW_TEST_CASE( NetEndpointTest, FullReliableWindowClosesInsteadOfDroppingMessages )
{
    NetEndpointDesc settings;
    settings._debugHold = NetDebugHold::Off;
    LoopbackNetwork network;
    NetEndpoint     server;
    NetEndpoint     client;
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4200 ), settings ) );
    SW_REQUIRE_TRUE( client.initialize( network.createEndpoint( 5201 ), settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4200 ) } ) );
    MonotonicNanoseconds time = kStart;
    for ( int32 step = 0; step < 20; ++step )
    {
        time += kFrame;
        server.update( time );
        client.update( time );
    }
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ server }.takeEvents( listEvent );
    SW_REQUIRE_EQUAL( 1, server.getConnectedCount() );

    // 클라이언트가 멈췄다(확인이 오지 않는다) — 창이 찰 때까지 넣는다
    const uint8 payload[]   = { 7, 1, 2 };
    int32       queuedCount = 0;
    while ( server.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, payload, static_cast<int32>( sizeof( payload ) ), NetSendMode::failOnFull() ) )
    {
        ++queuedCount;
    }
    SW_EXPECT_EQUAL( NetConnection::kReliableBulkWindow, queuedCount );
    SW_EXPECT_EQUAL( 1, server.getConnectedCount() ); // 역압만 알렸다
    // 나눠 보내는 쪽이 자기 몫을 다 채워도 닫는 보내기의 자리는 남는다 — 큰 전송 사이의 작은 메시지가 연결을 닫지 않는다.
    for ( int32 index = queuedCount; index < NetConnection::kReliableWindow - 1; ++index )
    {
        SW_REQUIRE_TRUE( server.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, payload, static_cast<int32>( sizeof( payload ) ) ) );
    }
    SW_EXPECT_EQUAL( 1, server.getConnectedCount() );

    SW_EXPECT_LOG( "Net.ReliableOverflow" );
    SW_EXPECT_FALSE( server.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, payload, static_cast<int32>( sizeof( payload ) ) ) );
    listEvent.clear();
    test::NetInboundReader{ server }.takeEvents( listEvent );
    SW_REQUIRE_TRUE( listEvent.empty() == false );
    SW_EXPECT_TRUE( listEvent.back()._type == NetEndpointEvent::Type::Disconnected );
    SW_EXPECT_TRUE( listEvent.back()._reason == NetDisconnectReason::ReliableOverflow );
}

SW_TEST_CASE( NetEndpointTest, NextDueTimeTakesEarliestOfRetryTimeoutAndSendInterval )
{
    // 네트워크 스레드는 고정 주기가 아니라 이 기한까지만 잔다 — 시계 없이 순수 함수로 본다(감사 N-8).
    const NetEndpointDesc settings; // 보내기 1/30 · 유지 0.25 · 연결 제한 5 · 재요청 0.2
    NetSlotTable          table;
    table.reset( 1 );
    table.open( 0, NetConnectionState::Connecting );
    NetEndpointSlot& slot = table.get( 0 );

    slot._lastSendTime = MonotonicNanoseconds::min(); // 아직 보낸 적이 없다 — 바로
    SW_EXPECT_TRUE( kStart + Duration::fromSeconds( 10 ) == NetEndpointTestAccess::computeNextDueTime( kStart + Duration::fromSeconds( 10 ), slot, settings, Duration::fromSeconds( 5 ) ) );
    slot._connectStartTime = kStart + Duration::fromSeconds( 10 );
    slot._lastSendTime     = kStart + Duration::fromMilliseconds( 10100 ); // 재요청이 연결 제한보다 이르다
    SW_EXPECT_TRUE( kStart + Duration::fromMilliseconds( 10300 ) == NetEndpointTestAccess::computeNextDueTime( kStart + Duration::fromMilliseconds( 10100 ), slot, settings, Duration::fromSeconds( 5 ) ) );
    slot._connectStartTime = kStart + Duration::fromMilliseconds( 5200 ); // 연결 제한이 재요청보다 이르다
    SW_EXPECT_TRUE( kStart + Duration::fromMilliseconds( 10200 ) == NetEndpointTestAccess::computeNextDueTime( kStart + Duration::fromMilliseconds( 10100 ), slot, settings, Duration::fromSeconds( 5 ) ) );

    slot._state           = NetConnectionState::Connected;
    slot._lastSendTime    = kStart + Duration::fromSeconds( 10 );
    slot._lastReceiveTime = kStart + Duration::fromSeconds( 10 );
    SW_EXPECT_TRUE( kStart + Duration::fromMilliseconds( 10250 ) == NetEndpointTestAccess::computeNextDueTime( kStart + Duration::fromSeconds( 10 ), slot, settings, Duration::fromSeconds( 5 ) ) );        // 한가하면 유지(하트비트) 간격
    SW_EXPECT_TRUE( kStart + Duration::fromMilliseconds( 10100 ) == NetEndpointTestAccess::computeNextDueTime( kStart + Duration::fromSeconds( 10 ), slot, settings, Duration::fromMilliseconds( 100 ) ) ); // 타임아웃이 더 이르다
    SW_REQUIRE_TRUE( slot._connection->sendMessage( NetChannelType::ReliableOrdered, NetTestUtil::makeMessage( 1 ).data(), 4 ) );
    SW_EXPECT_TRUE( kStart + Duration::fromSeconds( 10 ) + settings._sendInterval == NetEndpointTestAccess::computeNextDueTime( kStart + Duration::fromSeconds( 10 ), slot, settings, Duration::fromSeconds( 5 ) ) ); // 보낼 것 · 재전송이 있으면 보내기 간격
}

SW_TEST_CASE( NetEndpointTest, PlainAndSealedPathsClassifyPayloadTokensAlike )
{
    // 평문 길과 봉인 길이 같은 판정 함수를 쓴다. 상태 · 역할 · 연결 값이 같으면 판정도 같아야 한다(평문은 암호 상태 없는 슬롯, 봉인은 키가 준비된 슬롯).
    using Result                               = NetEndpoint::PayloadTokenResult;
    constexpr NetEndpoint::PacketType kPayload = NetEndpoint::PacketType::Payload;
    NetEndpointSlot                   plain;
    NetEndpointSlot                   sealed;
    sealed._security                    = make_unique<NetSlotSecurity>();
    sealed._security->_bKeysReady       = SW_TRUE;
    const NetConnectionState arrState[] = { NetConnectionState::Disconnected, NetConnectionState::Connecting, NetConnectionState::Connected, NetConnectionState::Disconnecting };
    for ( const NetPeerRole role : { NetPeerRole::Client, NetPeerRole::Server } )
    {
        for ( const NetConnectionState state : arrState )
        {
            for ( const uint64 serverSalt : { uint64{ 0 }, uint64{ 0x55 } } )
            {
                for ( NetEndpointSlot* pSlot : { &plain, &sealed } )
                {
                    pSlot->_state      = state;
                    pSlot->_clientSalt = 0x1234;
                    pSlot->_serverSalt = serverSalt;
                }
                const uint32 token = static_cast<uint32>( plain.getConnectionToken() );
                for ( const uint32 sent : { token, token ^ 1u } )
                {
                    SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( role, kPayload, &plain, sent, false ) ==
                                    NetEndpoint::classifyPayloadToken( role, kPayload, &sealed, sent, true ) );
                }
            }
        }
        SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( role, kPayload, nullptr, 7, false ) == Result::RespondClosing );
        SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( role, kPayload, nullptr, 7, true ) == Result::RespondClosing );
    }

    plain._state       = NetConnectionState::Connected;
    const uint32 token = static_cast<uint32>( plain.getConnectionToken() );
    SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( NetPeerRole::Server, kPayload, &plain, token, false ) == Result::Accept );
    SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( NetPeerRole::Server, kPayload, &plain, token ^ 1u, false ) == Result::RespondClosing );
    plain._state = NetConnectionState::Connecting; // 클라이언트가 Accepted 를 못 받았다 — 응답을 다시 보낸다. 서버 슬롯은 Connecting 을 거치지 않으므로 버린다.
    SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( NetPeerRole::Client, kPayload, &plain, token, false ) == Result::ResendResponse );
    SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( NetPeerRole::Server, kPayload, &plain, token, false ) == Result::RespondClosing );

    // 봉인 길만의 갈래: 데이터가 아닌 봉인 패킷은 끊김 알림 없이 버리고, 키가 준비되지 않았거나 암호 방식이 어긋나면 받지 않는다.
    sealed._state = NetConnectionState::Connected;
    SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( NetPeerRole::Server, NetEndpoint::PacketType::Disconnect, &sealed, token ^ 1u, true ) == Result::Drop );
    SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( NetPeerRole::Server, NetEndpoint::PacketType::Disconnect, &sealed, token, true ) == Result::Accept );
    SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( NetPeerRole::Server, kPayload, &sealed, token, false ) == Result::RespondClosing );
    SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( NetPeerRole::Server, kPayload, &plain, token, true ) == Result::RespondClosing );
    sealed._security->_bKeysReady = SW_FALSE;
    SW_EXPECT_TRUE( NetEndpoint::classifyPayloadToken( NetPeerRole::Server, kPayload, &sealed, token, true ) == Result::RespondClosing );
}

SW_TEST_CASE( NetEndpointTest, WaitSecondsRunToTheNextUpdateWithinTheCap )
{
    const Duration cap = Duration::fromMilliseconds( 100 );
    SW_EXPECT_TRUE( NetEndpointTestAccess::computeWait( kStart + Duration::fromSeconds( 10 ), kStart + Duration::fromMilliseconds( 10050 ), cap ) == Duration::fromMilliseconds( 50 ) );
    SW_EXPECT_TRUE( NetEndpointTestAccess::computeWait( kStart + Duration::fromSeconds( 10 ), kStart + Duration::fromMilliseconds( 10250 ), cap ) == cap );                              // 상한
    SW_EXPECT_TRUE( NetEndpointTestAccess::computeWait( kStart + Duration::fromSeconds( 10 ), kStart + Duration::fromSeconds( 9 ), cap ) == Duration::zero() );                          // 지난 기한은 바로
    SW_EXPECT_TRUE( NetEndpointTestAccess::computeWait( kStart + Duration::fromSeconds( 10 ), MonotonicNanoseconds::min(), cap ) == Duration::zero() );                                  // 막 앞당긴 기한
    SW_EXPECT_TRUE( NetEndpointTestAccess::computeWait( kStart + Duration::fromSeconds( 10 ), MonotonicNanoseconds::max(), cap ) == cap );                                               // 연결 없음
    SW_EXPECT_TRUE( NetEndpointTestAccess::computeWait( kStart + Duration::fromSeconds( 10 ), kStart + Duration::fromSeconds( 11 ), Duration::fromSeconds( -1 ) ) == Duration::zero() ); // 틀린 상한은 0
}

SW_TEST_CASE( NetEndpointTest, ReconnectWaitsForHeldSlotInsteadOfServerFull )
{
    // 정원 1 — 끊고 바로 다시 붙는 클라이언트는 게임 스레드가 옛 슬롯의 끊김을 꺼내기 전에 도착한다. 가득 참으로 끝나지 않고 놓이면 붙는다.
    NetEndpointDesc settings;
    settings._maxConnections = 1;
    settings._debugHold      = NetDebugHold::Off;
    test::LoopbackCluster cluster( 9u );
    NetTestUtil::addServerAndClient( cluster, settings );
    SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ cluster.getServer() }.takeEvents( listEvent );

    cluster.getClient( 0 ).disconnect( 0, NetLinger::none() );
    SW_REQUIRE_TRUE( cluster.getClient( 0 ).connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    cluster.run( 0.5 ); // 서버는 끊김을 받았지만 사건을 아직 꺼내지 않았다 — 슬롯 0 은 붙잡혀 있다
    SW_EXPECT_TRUE( cluster.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connecting );
    listEvent.clear();
    test::NetInboundReader{ cluster.getServer() }.takeEvents( listEvent ); // 놓는다
    SW_EXPECT_TRUE( listEvent.empty() == false && listEvent.back()._type == NetEndpointEvent::Type::Disconnected );
    cluster.run( 0.5 );
    SW_EXPECT_TRUE( cluster.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Connected );
}

/** @brief [NetEndpointTest] 끊김 알림을 모두 잃어도 상대의 다음 패킷에 다시 알려 타임아웃(5 초) 전에 끊긴다 */
SW_TEST_CASE( NetEndpointTest, LostDisconnectIsSentAgainToAPeerStillTalking )
{
    NetEndpointDesc settings;
    settings._debugHold = NetDebugHold::Off;
    test::LoopbackCluster cluster( 93u );
    NetTestUtil::addServerAndClient( cluster, settings );
    SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
    NetEmulationConditions conditions;
    conditions._lossRate = 1.0f;
    cluster.setConditions( conditions );
    cluster.getServer().disconnect( 0, NetLinger::none() ); // 알림 셋을 모두 잃는다
    cluster.run( 0.1 );
    SW_EXPECT_TRUE( cluster.isEveryLoopbackClientConnected() );
    cluster.setConditions( NetEmulationConditions{} );
    cluster.run( 2.0 );
    SW_EXPECT_TRUE( cluster.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Disconnected );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ cluster.getClient( 0 ) }.takeEvents( listEvent );
    SW_REQUIRE_TRUE( listEvent.empty() == false );
    SW_EXPECT_TRUE( listEvent.back()._reason == NetDisconnectReason::Remote );
}

/**
 * @brief [NetEndpointTest] 확인하지 않은 주소에는 받은 것보다 많이 보내지 않는다 — 위조한 연결 요청 · 다른 판 · 다른 게임 · 잘린 요청 · 위조 응답 · 데이터 · 끊김, 1200 바이트 요청
 * @details 보낸 주소는 위조할 수 있으므로 더 보내면 남을 때리는 증폭기가 된다(RFC 9000 8.1). 답은 패킷마다 많아야 하나이고 뒤따라 더 나가는 것이 없다.
 */
SW_TEST_CASE( NetEndpointTest, UnconfirmedAddressNeverGetsMoreThanItSent )
{
    using PacketType = NetEndpoint::PacketType;
    SW_EXPECT_LOG( "Net.ConnectionRefused" ); // 다른 판 · 다른 게임의 요청을 서버가 이유와 함께 거절한다
    NetEndpointDesc             settings;
    LoopbackNetwork             network;
    test::RecordingTransport    serverTransport( network.createEndpoint( 4000 ) );
    LoopbackNetwork::Transport* pRequest   = network.createEndpoint( 6000 );
    LoopbackNetwork::Transport* pForeign   = network.createEndpoint( 6001 );
    LoopbackNetwork::Transport* pTruncated = network.createEndpoint( 6002 );
    LoopbackNetwork::Transport* pInvalid   = network.createEndpoint( 6003 );
    LoopbackNetwork::Transport* pPadded    = network.createEndpoint( 6004 );
    NetEndpoint                 server;
    SW_REQUIRE_TRUE( server.initialize( &serverTransport, settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    const uint32        protocolID = NetProtocol::makeProtocolID( settings._gameID, settings._wireVersion );
    const uint64        identity   = ( static_cast<uint64>( settings._gameID ) << 32 ) | protocolID;
    const vector<uint8> request    = NetTestUtil::makeControlPacket( NetProtocol::kHandshakeID, PacketType::ConnectRequest, 11u, identity );
    NetTestUtil::sendRaw( *pRequest, request, 20 );
    NetTestUtil::sendRaw( *pForeign, NetTestUtil::makeControlPacket( NetProtocol::kHandshakeID, PacketType::ConnectRequest, 12u, identity ^ 1u ), 5 );
    NetTestUtil::sendRaw( *pForeign, NetTestUtil::makeControlPacket( NetProtocol::kHandshakeID, PacketType::ConnectRequest, 12u, identity ^ ( 1ull << 32 ) ^ 1u ), 5 );
    NetTestUtil::sendRaw( *pTruncated, NetTestUtil::resizePacket( request, static_cast<int32>( request.size() ) - 1 ), 5 );
    NetTestUtil::sendRaw( *pInvalid, NetTestUtil::makeControlPacket( protocolID, PacketType::ChallengeResponse, 13u, 14u ), 5 );
    NetTestUtil::sendRaw( *pInvalid, NetTestUtil::makeControlPacket( protocolID, PacketType::Payload, 15u, 16u ), 5 );
    NetTestUtil::sendRaw( *pInvalid, NetTestUtil::makeControlPacket( protocolID, PacketType::Disconnect, 17u, 18u ), 5 );
    NetTestUtil::sendRaw( *pInvalid, NetTestUtil::makeControlPacket( protocolID, PacketType::PathProbe, 19u, 20u ), 5 );
    NetTestUtil::sendRaw( *pPadded, NetTestUtil::resizePacket( request, 1200 ), 1 );
    for ( int32 frame = 1; frame <= 120; ++frame )
    {
        server.update( kStart + kFrame * frame );
    }
    for ( const LoopbackNetwork::Transport* pPeer : { pRequest, pForeign, pTruncated, pInvalid, pPadded } )
    {
        const test::RecordingTransport::Traffic& traffic = serverTransport.getTraffic( pPeer->getLocalAddress() );
        SW_EXPECT_TRUE( traffic._receivedBytes > 0 );
        SW_EXPECT_TRUE( traffic._sentBytes <= traffic._receivedBytes );
    }
    SW_EXPECT_EQUAL( 20, serverTransport.getTraffic( pRequest->getLocalAddress() )._sentCount );
    SW_EXPECT_EQUAL( 10, serverTransport.getTraffic( pForeign->getLocalAddress() )._sentCount );
    SW_EXPECT_EQUAL( 0, serverTransport.getTraffic( pTruncated->getLocalAddress() )._sentCount );
    SW_EXPECT_EQUAL( 0, serverTransport.getTraffic( pInvalid->getLocalAddress() )._sentCount );
    SW_EXPECT_EQUAL( 1, serverTransport.getTraffic( pPadded->getLocalAddress() )._sentCount );
    SW_EXPECT_EQUAL( 0, server.getConnectedCount() );
}

/**
 * @brief [NetEndpointTest] 가득 찬 서버 · 이미 연결된 주소 · 닫힌 연결에 쏟는 패킷에도 받은 것보다 많이 보내지 않는다 — 끊김 알림은 재요청 간격마다 하나, 알림보다 작은 패킷에는 답하지 않는다
 */
SW_TEST_CASE( NetEndpointTest, FullServerAndClosedConnectionDoNotAmplify )
{
    using PacketType = NetEndpoint::PacketType;
    NetEndpointDesc settings;
    settings._maxConnections = 1;
    settings._debugHold      = NetDebugHold::Off;
    LoopbackNetwork             network;
    test::RecordingTransport    serverTransport( network.createEndpoint( 4000 ) );
    LoopbackNetwork::Transport* pClient = network.createEndpoint( 5000 );
    LoopbackNetwork::Transport* pLate   = network.createEndpoint( 6000 );
    test::RecordingTransport    clientTransport( pClient );
    NetEndpoint                 server;
    NetEndpoint                 client;
    SW_REQUIRE_TRUE( server.initialize( &serverTransport, settings ) );
    SW_REQUIRE_TRUE( client.initialize( &clientTransport, settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    MonotonicNanoseconds time = kStart;
    const auto           step = [&]()
    {
        time += kFrame;
        client.update( time );
        server.update( time );
    };
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        step();
    }
    SW_REQUIRE_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    const vector<uint8> request  = clientTransport.findLastSent( PacketType::ConnectRequest );
    const vector<uint8> response = clientTransport.findLastSent( PacketType::ChallengeResponse );
    const vector<uint8> payload  = clientTransport.findLastSent( PacketType::Payload );
    SW_REQUIRE_TRUE( request.empty() == false && response.empty() == false && payload.empty() == false );

    // 가득 찬 서버의 거절과, 연결된 주소가 되풀이한 요청(답하지 않는다) · 응답(수락 하나씩).
    serverTransport.clear();
    const uint64 identity = ( static_cast<uint64>( settings._gameID ) << 32 ) | NetProtocol::makeProtocolID( settings._gameID, settings._wireVersion );
    NetTestUtil::sendRaw( *pLate, NetTestUtil::makeControlPacket( NetProtocol::kHandshakeID, PacketType::ConnectRequest, 21u, identity ), 10 );
    NetTestUtil::sendRaw( *pClient, request, 10 );
    NetTestUtil::sendRaw( *pClient, response, 3 );
    step();
    step();
    const test::RecordingTransport::Traffic late = serverTransport.getTraffic( pLate->getLocalAddress() );
    SW_EXPECT_EQUAL( 10, late._sentCount );
    SW_EXPECT_TRUE( late._sentBytes <= late._receivedBytes );
    const test::RecordingTransport::Traffic accepted = serverTransport.sumSent( PacketType::Accepted );
    SW_EXPECT_EQUAL( 3, accepted._sentCount );
    SW_EXPECT_TRUE( accepted._sentBytes <= 3 * static_cast<int32>( response.size() ) );

    // 닫힌 연결에 1 초 동안 쏟는다(클라이언트는 더 돌지 않는다 — 가로챈 패킷을 위조한 주소로 다시 보내는 것과 같다).
    server.disconnect( 0, NetLinger::none() );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ server }.takeEvents( listEvent );
    serverTransport.clear();
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        time += kFrame;
        NetTestUtil::sendRaw( *pClient, payload, 5 );
        server.update( time );
    }
    const test::RecordingTransport::Traffic closed = serverTransport.getTraffic( pClient->getLocalAddress() );
    SW_EXPECT_TRUE( closed._sentCount > 0 );
    SW_EXPECT_TRUE( closed._sentCount <= static_cast<int32>( 1.0 / settings._connectRetryInterval.toSeconds() ) + 1 );
    SW_EXPECT_TRUE( closed._sentBytes <= closed._receivedBytes );
    const vector<uint8> disconnectPacket = serverTransport.findLastSent( PacketType::Disconnect );
    SW_REQUIRE_TRUE( disconnectPacket.empty() == false );
    SW_EXPECT_TRUE( disconnectPacket.size() <= payload.size() ); // 한가한 상대의 가장 작은 데이터 패킷에도 알릴 수 있다
    // 연결 값까지만 든 13 바이트 패킷은 알림보다 작다 — 몇 개를 쏟아도 답하지 않는다.
    serverTransport.clear();
    for ( int32 frame = 0; frame < 60; ++frame )
    {
        time += kFrame;
        NetTestUtil::sendRaw( *pClient, NetTestUtil::resizePacket( payload, 13 ), 5 );
        server.update( time );
    }
    SW_EXPECT_EQUAL( 0, serverTransport.getTraffic( pClient->getLocalAddress() )._sentCount );
}

/**
 * @brief [NetEndpointTest] 닫기 전에 비울 시간을 주면 방금 보낸 신뢰 메시지가 손실 속에서도 닿은 뒤 닫히고, 상대가 사라졌으면 기한에 닫힌다 — 비우는 동안은 새로 보내지 못한다
 */
SW_TEST_CASE( NetEndpointTest, LingerDeliversReliableMessagesBeforeClosing )
{
    NetEndpointDesc settings;
    settings._debugHold = NetDebugHold::Off;
    test::LoopbackCluster cluster( 91u );
    NetTestUtil::addServerAndClient( cluster, settings );
    SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
    NetEmulationConditions conditions;
    conditions._latency  = Duration::fromSeconds( 0.03 );
    conditions._lossRate = 0.4f;
    cluster.setConditions( conditions );
    const vector<uint8> bytes( 3000, uint8{ 0x5A } ); // 조각 셋
    SW_REQUIRE_TRUE( cluster.getServer().send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, bytes ) );
    cluster.getServer().disconnect( 0, NetLinger::waitUpTo( Duration::fromSeconds( 10 ) ) );
    SW_EXPECT_TRUE( cluster.getServer().getConnectionState( 0 ) == NetConnectionState::Disconnecting );
    SW_EXPECT_FALSE( cluster.getServer().send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, bytes ) );
    SecretBuffer received;
    bool         bReceived = false;
    for ( int32 step = 0; step < 600 && bReceived == false; ++step )
    {
        cluster.step( 1.0 / 60.0 );
        int32          connectionID = -1;
        NetChannelType channel      = NetChannelType::Unreliable;
        bReceived                   = test::NetInboundReader{ cluster.getClient( 0 ) }.tryReadMessage( connectionID, channel, received );
    }
    SW_EXPECT_TRUE( bReceived );
    SW_EXPECT_TRUE( NetTestUtil::copyBytes( received ) == bytes );
    cluster.run( 3.0 );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ cluster.getServer() }.takeEvents( listEvent );
    SW_REQUIRE_TRUE( listEvent.empty() == false );
    SW_EXPECT_TRUE( listEvent.back()._type == NetEndpointEvent::Type::Disconnected );
    SW_EXPECT_TRUE( listEvent.back()._reason == NetDisconnectReason::Requested );

    // 상대에게 하나도 닿지 않으면 기한에 닫는다.
    test::LoopbackCluster lost( 92u );
    NetTestUtil::addServerAndClient( lost, settings );
    SW_REQUIRE_TRUE( lost.connectClients( 30 ) );
    conditions._lossRate = 1.0f;
    lost.setConditions( conditions );
    SW_REQUIRE_TRUE( lost.getServer().send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, bytes ) );
    lost.getServer().disconnect( 0, NetLinger::waitUpTo( Duration::fromMilliseconds( 500 ) ) );
    lost.run( 0.3 );
    SW_EXPECT_TRUE( lost.getServer().getConnectionState( 0 ) == NetConnectionState::Disconnecting );
    lost.run( 0.4 );
    SW_EXPECT_TRUE( lost.getServer().getConnectionState( 0 ) == NetConnectionState::Disconnected );
}

/**
 * @brief [NetEndpointTest] 상대가 신뢰 메시지를 보낸 뒤 끊으면, 그사이 한 번도 꺼내지 않은 쪽도 메시지를 먼저 받고 끊김은 그다음에 안다
 * @details 받은 메시지는 연결 객체의 줄에 있다가 게임 스레드가 꺼낸다. 닫으며 그 줄을 버리면, 확인 응답까지 한 신뢰 메시지가 끊김 알림과 함께 두 꺼내기 사이에 닿았을 때
 *          게임에 닿지 않는다(보낸 쪽은 전달된 것으로 알고 비우기를 끝냈다). LingerDeliversReliableMessagesBeforeClosing 은 걸음마다 꺼내 이 틈을 지나지 않는다.
 *          게임이 스스로 끊은 연결은 받아 둔 것을 넘기지 않는다.
 */
SW_TEST_CASE( NetEndpointTest, MessagesReceivedBeforeARemoteCloseSurviveUntilPolled )
{
    NetEndpointDesc settings;
    settings._debugHold = NetDebugHold::Off;
    const vector<uint8> bytes( 3000, uint8{ 0x5A } ); // 조각 셋

    // 메시지가 먼저 나오고, 끊김 사건은 다음 꺼내기로 미룬다(사건을 메시지보다 먼저 처리하는 쪽이 끊긴 연결의 메시지로 읽지 않게).
    {
        test::LoopbackCluster cluster( 93u );
        NetTestUtil::addServerAndClient( cluster, settings );
        SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
        NetInbound inbound;
        cluster.getClient( 0 ).pollInbound( inbound ); // 연결 사건을 비운다
        SW_REQUIRE_TRUE( cluster.getServer().send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, bytes ) );
        cluster.getServer().disconnect( 0, NetLinger::waitUpTo( Duration::fromSeconds( 10 ) ) );
        cluster.run( 3.0 ); // 클라이언트는 그동안 한 번도 꺼내지 않는다
        SW_REQUIRE_TRUE( cluster.getClient( 0 ).getConnectionState( 0 ) == NetConnectionState::Disconnected );

        cluster.getClient( 0 ).pollInbound( inbound );
        SW_EXPECT_TRUE( inbound._listEvent.empty() );
        SW_REQUIRE_EQUAL( size_t( 1 ), inbound._listMessage.size() );
        const NetInboundMessage& message = inbound._listMessage[0];
        SW_EXPECT_EQUAL( 0, message._connectionID );
        SW_EXPECT_TRUE( message._channel == NetChannelType::ReliableOrdered );
        const uint8* const pFirst = inbound._bytes.data() + message._offset;
        SW_EXPECT_TRUE( vector<uint8>( pFirst, pFirst + message._size ) == bytes );

        cluster.getClient( 0 ).pollInbound( inbound );
        SW_EXPECT_TRUE( inbound._listMessage.empty() );
        SW_REQUIRE_EQUAL( size_t( 1 ), inbound._listEvent.size() );
        SW_EXPECT_TRUE( inbound._listEvent[0]._type == NetEndpointEvent::Type::Disconnected );
        SW_EXPECT_TRUE( inbound._listEvent[0]._reason == NetDisconnectReason::Remote );
        cluster.getClient( 0 ).pollInbound( inbound ); // 미룬 사건은 한 번만 나온다
        SW_EXPECT_TRUE( inbound._listEvent.empty() );
    }

    // 게임이 스스로 끊은 연결: 받아 두고 꺼내지 않은 메시지는 넘기지 않고, 끊김 사건이 바로 나온다.
    {
        test::LoopbackCluster cluster( 95u );
        NetTestUtil::addServerAndClient( cluster, settings );
        SW_REQUIRE_TRUE( cluster.connectClients( 30 ) );
        NetInbound inbound;
        cluster.getClient( 0 ).pollInbound( inbound );
        SW_REQUIRE_TRUE( cluster.getServer().send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, bytes ) );
        cluster.run( 0.5 );
        cluster.getClient( 0 ).disconnect( 0, NetLinger::none() );
        cluster.getClient( 0 ).pollInbound( inbound );
        SW_EXPECT_TRUE( inbound._listMessage.empty() );
        SW_REQUIRE_EQUAL( size_t( 1 ), inbound._listEvent.size() );
        SW_EXPECT_TRUE( inbound._listEvent[0]._type == NetEndpointEvent::Type::Disconnected );
        SW_EXPECT_TRUE( inbound._listEvent[0]._reason == NetDisconnectReason::Requested );
    }
}

/**
 * @brief [NetEndpointTest] 엿본 챌린지 응답을 옛 주소로 되풀이해도 멈춘 클라이언트의 슬롯은 타임아웃에 닫히고, 같은 응답으로 다시 열리지 않는다
 * @details 수락은 다시 보내지만(수락을 잃은 클라이언트) 슬롯 수명은 늘리지 않는다. 응답은 인증 없는 평문이라 수명을 늘리면 경로 위 관찰자가 슬롯을 붙잡는다.
 */
SW_TEST_CASE( NetEndpointTest, ReplayedChallengeResponseNeitherKeepsNorReopensASlot )
{
    using PacketType = NetEndpoint::PacketType;
    NetEndpointDesc settings;
    settings._debugHold = NetDebugHold::Off;
    LoopbackNetwork             network;
    test::RecordingTransport    serverTransport( network.createEndpoint( 4000 ) );
    LoopbackNetwork::Transport* pClient = network.createEndpoint( 5000 );
    test::RecordingTransport    clientTransport( pClient );
    NetEndpoint                 server;
    NetEndpoint                 client;
    SW_REQUIRE_TRUE( server.initialize( &serverTransport, settings ) );
    SW_REQUIRE_TRUE( client.initialize( &clientTransport, settings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    MonotonicNanoseconds time = kStart;
    for ( int32 frame = 0; frame < 30; ++frame )
    {
        time += kFrame;
        client.update( time );
        server.update( time );
    }
    SW_REQUIRE_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    const vector<uint8> response = clientTransport.findLastSent( PacketType::ChallengeResponse );
    SW_REQUIRE_TRUE( response.empty() == false );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ server }.takeEvents( listEvent );

    // 클라이언트는 멈췄다. 챌린지 값이 유효한 10 초를 넘도록 엿본 응답만 되풀이한다.
    serverTransport.clear();
    int32 reopenedCount = 0;
    for ( int32 frame = 0; frame < 60 * 15; ++frame )
    {
        time += kFrame;
        NetTestUtil::sendRaw( *pClient, response, 1 );
        server.update( time );
        listEvent.clear();
        test::NetInboundReader{ server }.takeEvents( listEvent );
        for ( const NetEndpointEvent& event : listEvent )
        {
            reopenedCount += event._type == NetEndpointEvent::Type::Connected ? 1 : 0;
        }
    }
    SW_EXPECT_TRUE( serverTransport.sumSent( PacketType::Accepted )._sentCount > 0 ); // 살아 있는 동안은 수락을 다시 보낸다
    SW_EXPECT_EQUAL( 0, reopenedCount );
    SW_EXPECT_EQUAL( 0, server.getConnectedCount() );
}

/** @brief [NetEndpointTest] 비신뢰 나이 상한이 0 이하인 설정은 거절한다 — 포화된 연결의 비신뢰 줄이 끝없이 자란다. 변이: 검사를 빼면 initialize 가 true 라 진다 */
SW_TEST_CASE( NetEndpointTest, NonPositiveUnreliableAgeIsRefused )
{
    NetEndpoint     endpoint;
    NetEndpointDesc desc;
    desc._maxUnreliableAge = Duration::zero();
    SW_EXPECT_LOG( "NetEndpoint.MaxUnreliableAgeInvalid" );
    SW_EXPECT_FALSE( endpoint.initialize( nullptr, desc ) );
    desc._maxUnreliableAge = NetConnection::kDefaultMaxUnreliableAge;
    SW_EXPECT_TRUE( endpoint.initialize( nullptr, desc ) );
}

/** @brief [NetEndpointTest] 보내는 쪽 신뢰 시한이 0 이하인 설정은 거절한다 — 붙자마자 모든 신뢰 메시지가 시한을 넘긴다 */
SW_TEST_CASE( NetEndpointTest, NonPositiveReliableTimeoutIsRefused )
{
    NetEndpoint     endpoint;
    NetEndpointDesc desc;
    desc._reliableTimeout = Duration::zero();
    SW_EXPECT_LOG( "NetEndpoint.ReliableTimeoutInvalid" );
    SW_EXPECT_FALSE( endpoint.initialize( nullptr, desc ) );
}

/** @brief [NetEndpointTest] 패킷은 계속 오는데 신뢰 메시지를 확인하지 않는 연결(한 방향 손실)은 보내는 쪽 시한에 끊는다. 받는 시한은 이 연결을 끊지 못한다. */
SW_TEST_CASE( NetEndpointTest, UnacknowledgedReliableMessageClosesTheConnection )
{
    NetEndpointDesc clientSettings;
    clientSettings._reliableTimeout = Duration::fromSeconds( 1 );
    LoopbackNetwork       network;
    NetEmulationTransport clientLink( network.createEndpoint( 5000 ) );
    NetEndpoint           server;
    NetEndpoint           client;
    SW_REQUIRE_TRUE( server.initialize( network.createEndpoint( 4000 ), NetEndpointDesc{} ) );
    SW_REQUIRE_TRUE( client.initialize( &clientLink, clientSettings ) );
    SW_REQUIRE_TRUE( server.listen() );
    SW_REQUIRE_TRUE( client.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    MonotonicNanoseconds time          = kStart;
    const auto           runForSeconds = [&]( float64 seconds )
    {
        for ( int32 frameIndex = 0; static_cast<float64>( frameIndex ) / 60.0 < seconds; ++frameIndex )
        {
            time += kFrame;
            server.update( time );
            client.update( time );
        }
    };
    runForSeconds( 0.3 );
    SW_REQUIRE_TRUE( client.getConnectionState( 0 ) == NetConnectionState::Connected );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ client }.takeEvents( listEvent );
    listEvent.clear();

    NetEmulationConditions conditions;
    conditions._lossRate = 1.0f; // 클라이언트 → 서버만 잃는다
    clientLink.setDefaultConditions( conditions );
    const vector<uint8> message = NetTestUtil::makeMessage( 1 );
    SW_REQUIRE_TRUE( client.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, message ) );
    runForSeconds( 2.0 );
    test::NetInboundReader{ client }.takeEvents( listEvent );
    SW_REQUIRE_TRUE( listEvent.empty() == false );
    SW_EXPECT_TRUE( listEvent.back()._reason == NetDisconnectReason::ReliableTimeout );
}

/** @brief [NetEndpointTest] 고정 챌린지 시드는 개발 정책이 허락할 때만 받는다 — 배포 구성에서 시드를 받으면 설정 한 칸으로 챌린지 값을 맞힌다 */
SW_TEST_CASE( NetEndpointTest, FixedChallengeSeedNeedsTheDevelopmentPolicy )
{
    NetChallenge challenge;
    SW_EXPECT_FALSE( challenge.initialize( 7u, false ) );
    SW_EXPECT_TRUE( challenge.initialize( 0u, false ) );
    SW_EXPECT_TRUE( challenge.initialize( 7u, true ) );
}

/** @brief [NetEndpointTest] 주소당 연결 상한은 포트를 빼고 센다 — 포트만 바꾼 한 호스트의 살아 있는 슬롯이 한 주소로 잡히고, 닫은 슬롯은 빠진다 */
SW_TEST_CASE( NetEndpointTest, SlotTableCountsLiveSlotsPerRemoteHost )
{
    NetSlotTable     table;
    const NetAddress hostA = NetAddress::makeIpv4( 0x0A000001u, 5000 );
    const NetAddress hostB = NetAddress::makeIpv4( 0x0A000002u, 5000 );
    table.reset( 4 );
    table.bindAddress( 0, hostA );
    table.open( 0, NetConnectionState::Connected );
    table.bindAddress( 1, NetAddress::makeIpv4( 0x0A000001u, 5001 ) );
    table.open( 1, NetConnectionState::Connected );
    table.bindAddress( 2, hostB );
    table.open( 2, NetConnectionState::Connected );
    SW_EXPECT_EQUAL( 2, table.countLiveFromRemote( NetAddress::makeIpv4( 0x0A000001u, 6000 ) ) );
    SW_EXPECT_EQUAL( 1, table.countLiveFromRemote( hostB ) );
    table.unbindAddress( 0 );
    table.close( 0, false );
    SW_EXPECT_EQUAL( 1, table.countLiveFromRemote( hostA ) );
}

SW_TEST_FILE_END()

// ShardedNetPeers — 엔드포인트 둘을 연결 목록 하나로 묶을 때의 연결 ID 접기 · 보내기 대상 고르기 · 받은 메시지 옮기기 · 끊기, 잘못된 샤드 목록 거절.
#include "pch.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Connection/ShardedNetPeers.h"
#include "Foundation/Network/Transport/Datagram/INetTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/NetInboundReader.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestShardedNetPeers )

using namespace sw;

namespace
{
    /** @struct ShardedNetPeersTestAccess @brief `ShardedNetPeers` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShardedNetPeersTestAccess
    {
        static constexpr const utf8* kGetShardCount = "getShardCount";

        static int32 getShardCount( const ShardedNetPeers& self ) { return test::ReflectedMethod<int32()>::call( self, kGetShardCount ); }
    };
} // namespace

using test::NetTestUtil;

namespace
{
    constexpr Duration kFrame = Duration::fromSeconds( 1 ) / 60; ///< 게임 프레임 한 번

    /** @brief 샤드 둘(포트 4000 · 4001, 샤드마다 자리 하나)과 클라이언트 셋을 손 시각으로 돌립니다. */
    struct ShardedNetPeersFixture
    {
        LoopbackNetwork      _network{}; ///< 엔드포인트보다 먼저 선언한다(전송을 소유한다)
        NetEndpoint          _firstShard{};
        NetEndpoint          _secondShard{};
        NetEndpoint          _firstClient{};
        NetEndpoint          _secondClient{};
        NetEndpoint          _lateClient{};
        ShardedNetPeers      _peers{};
        NetEndpointDesc      _settings{};
        MonotonicNanoseconds _time{};

        void start()
        {
            _settings._maxConnections = 1;
            _settings._debugHold      = NetDebugHold::Off;
            SW_REQUIRE_TRUE( _firstShard.initialize( _network.createEndpoint( 4000 ), _settings ) );
            SW_REQUIRE_TRUE( _secondShard.initialize( _network.createEndpoint( 4001 ), _settings ) );
            SW_REQUIRE_TRUE( _firstClient.initialize( _network.createEndpoint( 5001 ), _settings ) );
            SW_REQUIRE_TRUE( _secondClient.initialize( _network.createEndpoint( 5002 ), _settings ) );
            SW_REQUIRE_TRUE( _lateClient.initialize( _network.createEndpoint( 5003 ), _settings ) );
            SW_REQUIRE_TRUE( _firstShard.listen() );
            SW_REQUIRE_TRUE( _secondShard.listen() );
            const vector<NetEndpoint*> listShard = { &_firstShard, &_secondShard };
            SW_REQUIRE_TRUE( _peers.initialize( listShard, _settings._maxConnections ) );
            SW_REQUIRE_TRUE( _firstClient.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
            SW_REQUIRE_TRUE( _secondClient.connect( NetConnectDesc{ NetAddress::makeLoopback( 4001 ) } ) );
            run( 30 );
            SW_REQUIRE_EQUAL( 2, _peers.getConnectedCount() );
        }

        void run( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                _time += kFrame;
                for ( NetEndpoint* pEndpoint : { &_firstShard, &_secondShard, &_firstClient, &_secondClient, &_lateClient } )
                {
                    pEndpoint->update( _time );
                }
            }
        }

        /** @brief @p client 가 받은 메시지의 값을 모두 꺼냅니다. */
        static vector<int32> takeValues( NetEndpoint& client )
        {
            vector<int32>  listValue;
            int32          connectionID = -1;
            NetChannelType channel      = NetChannelType::Unreliable;
            SecretBuffer   buffer;
            test::NetInboundReader clientReader{ client };
            while ( clientReader.tryReadMessage( connectionID, channel, buffer ) )
            {
                listValue.push_back( NetTestUtil::readMessageValue( buffer ) );
            }
            return listValue;
        }
    };
} // namespace

/** @brief [ShardedNetPeersTest] 연결 ID 는 샤드 번호 × 간격 + 샤드 안의 ID 이고, 묻기 · 모으기가 그 ID 를 쓴다. 한 샤드가 가득 차도 다른 샤드의 연결은 그대로다 */
SW_TEST_CASE( ShardedNetPeersTest, ConnectionIDsFoldTheShardIndex )
{
    ShardedNetPeersFixture fixture;
    fixture.start();
    SW_EXPECT_EQUAL( 2, ShardedNetPeersTestAccess::getShardCount( fixture._peers ) );
    SW_EXPECT_TRUE( fixture._peers.isServer() );
    SW_EXPECT_EQUAL( fixture._settings._maxConnections, fixture._peers.makeConnectionID( 1, 0 ) );
    SW_EXPECT_TRUE( fixture._peers.findShardIndex( 0 ) == optional<int32>{ 0 } );
    SW_EXPECT_TRUE( fixture._peers.findShardIndex( 1 ) == optional<int32>{ 1 } );
    SW_EXPECT_FALSE( fixture._peers.findShardIndex( 2 ).has_value() );
    SW_EXPECT_FALSE( fixture._peers.findShardIndex( -1 ).has_value() );
    vector<int32> listConnection;
    fixture._peers.collectConnected( listConnection );
    SW_EXPECT_TRUE( listConnection == ( vector<int32>{ 0, 1 } ) );
    SW_EXPECT_TRUE( fixture._peers.getConnectionAddress( 1 ) == NetAddress::makeLoopback( 5002 ) );
    SW_EXPECT_TRUE( fixture._peers.getConnectionState( 2 ) == NetConnectionState::Disconnected );
    SW_EXPECT_FALSE( fixture._peers.getClientIndex().has_value() ); // 샤드 여럿은 서버라 자기 번호가 없다

    SW_REQUIRE_TRUE( fixture._lateClient.connect( NetConnectDesc{ NetAddress::makeLoopback( 4000 ) } ) );
    fixture.run( 30 );
    vector<NetEndpointEvent> listEvent;
    test::NetInboundReader{ fixture._lateClient }.takeEvents( listEvent );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._reason == NetDisconnectReason::ServerFull );
    SW_EXPECT_EQUAL( 2, fixture._peers.getConnectedCount() );

    // 첫 샤드가 찬 채로 둘째 샤드의 빈자리는 새 접속을 받는다.
    fixture._peers.disconnect( 1, NetLinger::none() );
    fixture.run( 30 );
    NetInbound inbound;
    fixture._peers.pollInbound( inbound ); // 끊김을 꺼내야 그 번호가 다시 쓰인다
    SW_EXPECT_EQUAL( 1, fixture._peers.getConnectedCount() );
    SW_REQUIRE_TRUE( fixture._lateClient.connect( NetConnectDesc{ NetAddress::makeLoopback( 4001 ) } ) );
    fixture.run( 30 );
    SW_EXPECT_TRUE( fixture._lateClient.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_TRUE( fixture._peers.getConnectionAddress( 1 ) == NetAddress::makeLoopback( 5003 ) );
}

/** @brief [ShardedNetPeersTest] 보내기는 ID 가 고른 샤드의 연결만 받고, 모두에게 보내기는 뺄 연결을 그 샤드에서만 뺀다 */
SW_TEST_CASE( ShardedNetPeersTest, SendReachesTheShardOfTheConnection )
{
    ShardedNetPeersFixture fixture;
    fixture.start();
    const vector<uint8> single    = NetTestUtil::makeMessage( 11 );
    const vector<uint8> broadcast = NetTestUtil::makeMessage( 22 );
    const vector<uint8> partial  = NetTestUtil::makeMessage( 33 );
    SW_EXPECT_EQUAL( 1, fixture._peers.send( NetSendTarget::connection( 1 ), NetChannelType::ReliableOrdered, single.data(), static_cast<int32>( single.size() ) ) );
    SW_EXPECT_EQUAL( 0, fixture._peers.send( NetSendTarget::connection( 2 ), NetChannelType::ReliableOrdered, single ) ); // 어느 샤드에도 없는 ID
    SW_EXPECT_EQUAL( 2, fixture._peers.send( NetSendTarget::all(), NetChannelType::ReliableOrdered, broadcast ) );
    SW_EXPECT_EQUAL( 1, fixture._peers.send( NetSendTarget::all( 0 ), NetChannelType::ReliableOrdered, partial ) );
    fixture.run( 30 );
    SW_EXPECT_TRUE( ShardedNetPeersFixture::takeValues( fixture._firstClient ) == ( vector<int32>{ 22 } ) );
    SW_EXPECT_TRUE( ShardedNetPeersFixture::takeValues( fixture._secondClient ) == ( vector<int32>{ 11, 22, 33 } ) );
}

/** @brief [ShardedNetPeersTest] 꺼낸 사건과 메시지의 연결 ID 는 접은 값이고, 둘째 샤드 메시지의 바이트 범위도 합친 버퍼를 가리킨다. 끊기는 그 연결 하나만 끊는다 */
SW_TEST_CASE( ShardedNetPeersTest, InboundAndDisconnectUseFoldedIDs )
{
    ShardedNetPeersFixture fixture;
    fixture.start();
    const vector<uint8> firstMessage  = NetTestUtil::makeMessage( 101 );
    const vector<uint8> secondMessage = NetTestUtil::makeMessage( 202 );
    SW_REQUIRE_EQUAL( 1, fixture._firstClient.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, firstMessage ) );
    SW_REQUIRE_EQUAL( 1, fixture._secondClient.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, secondMessage ) );
    fixture.run( 30 );
    NetInbound inbound;
    fixture._peers.pollInbound( inbound );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), inbound._listEvent.size() ); // 접속 둘
    SW_EXPECT_EQUAL( 0, inbound._listEvent[0]._connectionID );
    SW_EXPECT_EQUAL( 1, inbound._listEvent[1]._connectionID );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), inbound._listMessage.size() );
    const int32 arrExpected[] = { 101, 202 };
    for ( int32 index = 0; index < 2; ++index )
    {
        const NetInboundMessage& message = inbound._listMessage[static_cast<size_t>( index )];
        SW_EXPECT_EQUAL( index, message._connectionID );
        SW_REQUIRE_TRUE( message._size == 4 && static_cast<size_t>( message._offset + message._size ) <= inbound._bytes.size() );
        const vector<uint8> bytes( inbound._bytes.data() + message._offset, inbound._bytes.data() + message._offset + message._size );
        SW_EXPECT_EQUAL( arrExpected[index], NetTestUtil::readMessageValue( bytes ) );
    }

    fixture._peers.disconnect( 1, NetLinger::none() );
    fixture.run( 30 );
    SW_EXPECT_TRUE( fixture._firstClient.getConnectionState( 0 ) == NetConnectionState::Connected );
    SW_EXPECT_TRUE( fixture._secondClient.getConnectionState( 0 ) == NetConnectionState::Disconnected );
    SW_EXPECT_EQUAL( 1, fixture._peers.getConnectedCount() );
}

/** @brief [ShardedNetPeersTest] 샤드가 없거나 간격이 1 보다 작거나 ID 가 int32 를 넘거나 nullptr 샤드가 있으면 거절하고 묶음은 빈 채로 남는다 */
SW_TEST_CASE( ShardedNetPeersTest, InvalidShardListsAreRejected )
{
    SW_EXPECT_LOG( "ShardedNetPeers.ShardConnectionStride" );
    SW_EXPECT_LOG( "ShardedNetPeers.ShardXStride" );
    SW_EXPECT_LOG( "ShardedNetPeers.ShardHostMissing" );
    NetEndpoint                first;
    NetEndpoint                second;
    const vector<NetEndpoint*> listShard = { &first, &second };
    ShardedNetPeers            peers;
    SW_EXPECT_FALSE( peers.initialize( {}, 1 ) );
    SW_EXPECT_FALSE( peers.initialize( listShard, 0 ) );
    SW_EXPECT_FALSE( peers.initialize( listShard, MathUtil::kMaxInt32 ) );
    SW_REQUIRE_TRUE( peers.initialize( listShard, 1 ) );
    SW_EXPECT_FALSE( peers.initialize( { &first, nullptr }, 1 ) ); // 앞에 세운 묶음도 비운다
    SW_EXPECT_EQUAL( 0, ShardedNetPeersTestAccess::getShardCount( peers ) );
    SW_EXPECT_FALSE( peers.findShardIndex( 0 ).has_value() );
}

SW_TEST_FILE_END()

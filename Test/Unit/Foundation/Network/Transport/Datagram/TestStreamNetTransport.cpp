#include "pch.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Transport/Datagram/StreamNetTransport.h"
#include "Foundation/Network/Transport/Stream/WebSocketAcceptTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Network/NetInboundReader.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestStreamNetTransport )

// 스트림 위의 데이터그램 전송(브라우저 게임 세션의 길). 루프백 스트림 망(I/O 스레드 없이 pollIO 라 결정적)에서 서버는 운영과 같은 WebSocketAcceptTransport 로 감싼다.
// 주소당 상한 · 핸드셰이크 기한은 플랫폼 전송이 재므로(루프백 망은 흉내 내지 않는다) 그 테스트만 실제 루프백 소켓으로 돈다.

using namespace sw;

namespace
{
    /** @struct StreamNetTransportTestAccess @brief `StreamNetTransport` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StreamNetTransportTestAccess
    {
        static constexpr const utf8* kStreamField = "_pStream";
        static constexpr const utf8* kClose = "close";

        static int32 pollIO( StreamNetTransport& self, int32 timeoutMilli )
        {
            return test::ReflectedFieldRead::edit<unique_ptr<IStreamTransport>>( self, kStreamField ) != nullptr ? test::ReflectedFieldRead::edit<unique_ptr<IStreamTransport>>( self, kStreamField )->pollIO( timeoutMilli ) : 0;
        }
        static void close( StreamNetTransport& self ) { test::ReflectedMethod<void()>::call( self, kClose ); }
    };

    struct StreamNetFixture
    {
        unique_ptr<LoopbackStreamNetwork> _network{ make_unique<LoopbackStreamNetwork>( 7u ) };
        unique_ptr<StreamNetTransport>    _server{};
        unique_ptr<StreamNetTransport>    _client{};
        NetAddress                        _serverAddress{};

        static StreamTransportDesc makeConfig()
        {
            StreamTransportDesc settings;
            settings._ioThreadCount           = 0;
            settings._maxConnectionsPerRemote = 4;
            settings._handshakeTimeout        = Duration::fromSeconds( 5 );
            return settings;
        }

        bool start()
        {
            LoopbackStreamConditions conditions;
            conditions._maxChunkBytes = 5; // 프레임 경계와 어긋나게 쪼갠다
            _network->setConditions( conditions );
            _server = make_unique<StreamNetTransport>( make_unique<WebSocketAcceptTransport>( _network->createTransport() ) );
            if ( _server->listen( NetAddress::makeLoopback( 0 ), makeConfig() ) == false )
                return false;
            _serverAddress = _server->getLocalAddress();
            _client        = makeClient();
            return _client != nullptr;
        }

        unique_ptr<StreamNetTransport> makeClient() const
        {
            unique_ptr<StreamNetTransport> client = make_unique<StreamNetTransport>( _network->createTransport() );
            if ( client->connect( _serverAddress, makeConfig() ) == false )
                return nullptr;
            return client;
        }

        void pollAll() const
        {
            for ( int32 round = 0; round < 64; ++round )
            {
                (void)StreamNetTransportTestAccess::pollIO( *_server, 0 );
                (void)StreamNetTransportTestAccess::pollIO( *_client, 0 );
            }
        }
    };
} // namespace

/** @brief [StreamNetTransportTest] 데이터그램의 경계 · 보낸 주소가 양쪽으로 지켜지고, 크기가 틀린 것은 보내지 않는다 */
SW_TEST_CASE( StreamNetTransportTest, DatagramKeepsItsBoundariesBothWays )
{
    StreamNetFixture fixture;
    SW_REQUIRE_TRUE( fixture.start() );
    fixture.pollAll();

    vector<uint8> largest( static_cast<size_t>( kNetMaxPacketSize ), 0xABu );
    const uint8   arrSmall[] = { 1, 2, 3 };
    SW_REQUIRE_TRUE( fixture._client->send( fixture._serverAddress, arrSmall, 3 ) );
    SW_REQUIRE_TRUE( fixture._client->send( fixture._serverAddress, largest.data(), kNetMaxPacketSize ) );
    SW_EXPECT_FALSE( fixture._client->send( fixture._serverAddress, arrSmall, 0 ) );
    largest.push_back( 0u );
    SW_EXPECT_FALSE( fixture._client->send( fixture._serverAddress, largest.data(), kNetMaxPacketSize + 1 ) );
    SW_EXPECT_FALSE( fixture._client->send( NetAddress::makeLoopback( 1 ), arrSmall, 3 ) ); // 걸지 않은 상대
    fixture.pollAll();

    NetAddress   from;
    SecretBuffer buffer;
    SW_REQUIRE_TRUE( fixture._server->receive( from, buffer ) );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( buffer.size() ) );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( buffer.data()[2] ) );
    SW_REQUIRE_TRUE( fixture._server->receive( from, buffer ) );
    SW_EXPECT_EQUAL( kNetMaxPacketSize, static_cast<int32>( buffer.size() ) );
    SW_EXPECT_FALSE( fixture._server->receive( from, buffer ) );

    SW_REQUIRE_TRUE( fixture._server->send( from, arrSmall, 2 ) ); // 받은 주소로 답한다
    fixture.pollAll();
    NetAddress answeredFrom;
    SW_REQUIRE_TRUE( fixture._client->receive( answeredFrom, buffer ) );
    SW_EXPECT_TRUE( answeredFrom == fixture._serverAddress );
    SW_EXPECT_EQUAL( 2, static_cast<int32>( buffer.size() ) );
}

/**
 * @brief [StreamNetTransportTest] 한 연결이 몰아 보내도 편지함의 제 몫(256)만 차지한다 — 다른 연결의 데이터그램은 버려지지 않는다
 * @details 고치기 전에는 편지함 상한(4096)을 연결들이 나눠 써, 먼저 5000 개를 보낸 연결이 편지함을 채우면 뒤 연결의 데이터그램이 버려졌다(`quietCount` 가 0).
 */
SW_TEST_CASE( StreamNetTransportTest, OneConnectionCannotFillTheInbox )
{
    constexpr int32 kFloodCount = 5000;
    StreamNetFixture    fixture;
    SW_REQUIRE_TRUE( fixture.start() );
    unique_ptr<StreamNetTransport> quiet = fixture.makeClient();
    SW_REQUIRE_TRUE( quiet != nullptr );
    const auto pollEverything = [&]()
    {
        for ( int32 round = 0; round < 64; ++round )
        {
            (void)StreamNetTransportTestAccess::pollIO( *fixture._server, 0 );
            (void)StreamNetTransportTestAccess::pollIO( *fixture._client, 0 );
            (void)StreamNetTransportTestAccess::pollIO( *quiet, 0 );
        }
    };
    const uint8 arrByte[] = { 1 };
    (void)fixture._client->send( fixture._serverAddress, arrByte, 1 ); // 첫 보내기가 연결을 건다(버려진다)
    (void)quiet->send( fixture._serverAddress, arrByte, 1 );
    pollEverything();
    NetAddress   from;
    SecretBuffer buffer;
    while ( fixture._server->receive( from, buffer ) )
    {
    }
    for ( int32 index = 0; index < kFloodCount; ++index )
    {
        SW_REQUIRE_TRUE( fixture._client->send( fixture._serverAddress, arrByte, 1 ) );
    }
    pollEverything();
    const uint8 arrQuiet[] = { 2 };
    SW_REQUIRE_TRUE( quiet->send( fixture._serverAddress, arrQuiet, 1 ) );
    pollEverything();

    int32 floodCount = 0;
    int32 quietCount = 0;
    while ( fixture._server->receive( from, buffer ) )
    {
        if ( buffer.data()[0] == 2 )
            ++quietCount;
        else
            ++floodCount;
    }
    SW_EXPECT_EQUAL( 1, quietCount );
    SW_EXPECT_EQUAL( 256, floodCount ); // 연결 몫 — 넘는 것은 그 연결의 것만 버렸다
}

/** @brief [StreamNetTransportTest] 깨진 프레임을 보낸 연결은 닫히고 그 앞까지만 닿는다. 클라이언트의 다음 보내기가 다시 건다 */
SW_TEST_CASE( StreamNetTransportTest, MalformedStreamClosesAndClientReconnects )
{
    class Ignore final : public IStreamHandler
    {
    public:
        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)remote;
            (void)origin;
            _handle = handle;
        }
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override
        {
            (void)handle;
            (void)pData;
            (void)size;
        }
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)handle;
            (void)reason;
            ++_closedCount;
        }

        StreamConnectionHandle _handle{};
        int32                  _closedCount{ 0 };
    };

    StreamNetFixture fixture;
    SW_REQUIRE_TRUE( fixture.start() );
    Ignore                       stranger;
    unique_ptr<IStreamTransport> raw = fixture._network->createTransport();
    SW_REQUIRE_TRUE( raw->initialize( &stranger, StreamNetFixture::makeConfig() ) );
    SW_REQUIRE_TRUE( raw->connect( fixture._serverAddress ).isValid() );
    (void)raw->pollIO( 0 );
    const uint8 arrTooLong[] = { 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00 }; // 몸 65533 바이트 — 패킷 상한을 넘는다
    SW_EXPECT_TRUE( raw->send( stranger._handle, arrTooLong, static_cast<int32>( sizeof( arrTooLong ) ) ) == StreamSendResult::Queued );
    for ( int32 round = 0; round < 16; ++round )
    {
        fixture.pollAll();
        (void)raw->pollIO( 0 );
    }
    SW_EXPECT_EQUAL( 1, stranger._closedCount );
    NetAddress   from;
    SecretBuffer buffer;
    SW_EXPECT_FALSE( fixture._server->receive( from, buffer ) );

    // 서버가 내려갔다 다시 뜬다 — 끊긴 클라이언트의 첫 보내기는 버려지고(다시 건다) 열린 뒤의 보내기가 닿는다.
    const uint16 port = fixture._serverAddress._port;
    StreamNetTransportTestAccess::close( *fixture._server );
    (void)StreamNetTransportTestAccess::pollIO( *fixture._client, 0 );
    fixture._server = make_unique<StreamNetTransport>( make_unique<WebSocketAcceptTransport>( fixture._network->createTransport() ) );
    SW_REQUIRE_TRUE( fixture._server->listen( NetAddress::makeLoopback( port ), StreamNetFixture::makeConfig() ) );
    const uint8 arrByte[] = { 9 };
    SW_EXPECT_FALSE( fixture._client->send( fixture._serverAddress, arrByte, 1 ) );
    fixture.pollAll();
    SW_REQUIRE_TRUE( fixture._client->send( fixture._serverAddress, arrByte, 1 ) );
    fixture.pollAll();
    SW_EXPECT_TRUE( fixture._server->receive( from, buffer ) );
}

/**
 * @brief [StreamNetTransportTest] 게임 서버 스트림 포트에서 바이트를 보내지 않는 반쯤 연 연결은 핸드셰이크 기한에 끊기고, 엔드포인트 접속을 마친 연결은 기한을 넘겨도 산다.
 * @details 실제 루프백 소켓(플랫폼 전송, I/O 스레드 없이 pollIO)이다. 접속을 마친 연결을 먼저 열어, 반쯤 연 연결이 끊길 때는 그 연결의 기한도 이미 지났다.
 *          상한 · 기한이 빈 설정으로는 리슨이 열리지 않는다.
 */
SW_TEST_CASE( StreamNetTransportTest, PlatformHalfOpenConnectionClosesAtHandshakeTimeout )
{
    class CloseCounter final : public IStreamHandler
    {
    public:
        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)handle;
            (void)remote;
            (void)origin;
        }
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override
        {
            (void)handle;
            (void)pData;
            (void)size;
        }
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)handle;
            (void)reason;
            scoped_lock<mutex> lock{ _mutex };
            ++_closedCount;
        }
        int32 getClosedCount() const
        {
            scoped_lock<mutex> lock{ _mutex };
            return _closedCount;
        }

    private:
        mutable mutex _mutex;
        int32         _closedCount{ 0 };
    };

    StreamTransportDesc settings;
    settings._ioThreadCount = 0;
    StreamNetTransport server{ make_unique<WebSocketAcceptTransport>( StreamTransportFactory::createPlatformTransport() ) };
    SW_EXPECT_FALSE( server.listen( NetAddress::makeLoopback( 0 ), settings ) ); // 상한 · 기한 없이는 열지 않는다
    settings._maxConnectionsPerRemote = 4;
    // 실제 시계라 정상 연결의 핸드셰이크도 이 기한 안에 끝나야 한다 — ASan · 병렬 ctest 에서 200 ms 는 가끔 넘었다. 반쯤 연결은 runUntil(10 s) 안에 닫히면 된다.
    settings._handshakeTimeout = Duration::fromSeconds( 1 );
    SW_REQUIRE_TRUE( server.listen( NetAddress::makeLoopback( 0 ), settings ) );
    const NetAddress   serverAddress = server.getLocalAddress();
    StreamNetTransport client{ StreamTransportFactory::createPlatformTransport() };
    SW_REQUIRE_TRUE( client.connect( serverAddress, settings ) );

    NetEndpoint serverHost;
    NetEndpoint clientHost;
    SW_REQUIRE_TRUE( serverHost.initialize( &server, NetEndpointDesc{} ) );
    SW_REQUIRE_TRUE( clientHost.initialize( &client, NetEndpointDesc{} ) );
    SW_REQUIRE_TRUE( serverHost.listen() );
    const TaskFuture<NetConnectResult> future = clientHost.connectAsync( NetConnectDesc{ serverAddress } );

    // 전송의 기한이 실제 시계로 재므로 엔드포인트도 같은 시계로 돈다(가상 시각을 밀면 기다리는 동안 엔드포인트 시한이 먼저 찬다).
    const auto                 stepOnce = [&]()
    {
        clientHost.update( MonotonicClock::now() );
        (void)StreamNetTransportTestAccess::pollIO( client, 0 );
        (void)StreamNetTransportTestAccess::pollIO( server, 0 );
        serverHost.update( MonotonicClock::now() );
        (void)StreamNetTransportTestAccess::pollIO( server, 0 );
        (void)StreamNetTransportTestAccess::pollIO( client, 0 );
    };
    auto runUntil = [&]( auto&& predicate )
    {
        return test::TestRunner::waitUntil( [&]()
        {
            if ( predicate() )
                return true;
            stepOnce();
            return predicate();
        } );
    };
    SW_REQUIRE_TRUE( runUntil( [&]()
    { return future.isReady(); } ) );
    SW_REQUIRE_TRUE( future.get().isConnected() );

    CloseCounter                 halfOpenHandler;
    unique_ptr<IStreamTransport> halfOpen = StreamTransportFactory::createPlatformTransport();
    SW_REQUIRE_TRUE( halfOpen->initialize( &halfOpenHandler, settings ) );
    SW_REQUIRE_TRUE( halfOpen->connect( serverAddress ).isValid() ); // 바이트를 보내지 않는다
    SW_REQUIRE_TRUE( runUntil( [&]()
    {
        (void)halfOpen->pollIO( 0 );
        return halfOpenHandler.getClosedCount() == 1;
    } ) );

    SW_REQUIRE_TRUE( clientHost.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, vector<uint8>( 1, 7u ) ) );
    int32          connectionID = -1;
    NetChannelType channel      = NetChannelType::Unreliable;
    SecretBuffer   buffer;
    SW_EXPECT_TRUE( runUntil( [&]()
    { return test::NetInboundReader{ serverHost }.tryReadMessage( connectionID, channel, buffer ); } ) );
    SW_EXPECT_EQUAL( 1, serverHost.getCounters()._connectedCount );
    halfOpen->shutdown();
}

/** @brief [StreamNetTransportTest] 엔드포인트가 UDP 와 같은 길로 붙고 신뢰 메시지가 순서대로 닿는다 */
SW_TEST_CASE( StreamNetTransportTest, EndpointConnectsOverStream )
{
    StreamNetFixture fixture;
    SW_REQUIRE_TRUE( fixture.start() );
    NetEndpoint server;
    NetEndpoint client;
    SW_REQUIRE_TRUE( server.initialize( fixture._server.get(), NetEndpointDesc{} ) );
    SW_REQUIRE_TRUE( client.initialize( fixture._client.get(), NetEndpointDesc{} ) );
    SW_REQUIRE_TRUE( server.listen() );
    const TaskFuture<NetConnectResult> future = client.connectAsync( NetConnectDesc{ fixture._serverAddress } );

    MonotonicNanoseconds now      = MonotonicNanoseconds{};
    const auto           stepOnce = [&]()
    {
        now += Duration::fromSeconds( 1 ) / 60;
        client.update( now );
        fixture.pollAll();
        server.update( now );
        fixture.pollAll();
    };
    for ( int32 step = 0; step < 300 && future.isReady() == false; ++step )
    {
        stepOnce();
    }
    SW_REQUIRE_TRUE( future.isReady() );
    SW_REQUIRE_TRUE( future.get().isConnected() );

    for ( int32 index = 0; index < 8; ++index )
    {
        SW_REQUIRE_TRUE( client.send( NetSendTarget::connection( 0 ), NetChannelType::ReliableOrdered, vector<uint8>( 1, static_cast<uint8>( index ) ) ) );
    }
    int32          received     = 0;
    int32          connectionID = -1;
    NetChannelType channel      = NetChannelType::Unreliable;
    SecretBuffer   buffer;
    for ( int32 step = 0; step < 300 && received < 8; ++step )
    {
        stepOnce();
        test::NetInboundReader serverReader{ server };
        while ( serverReader.tryReadMessage( connectionID, channel, buffer ) )
        {
            SW_EXPECT_EQUAL( received, static_cast<int32>( buffer.data()[0] ) );
            ++received;
        }
    }
    SW_EXPECT_EQUAL( 8, received );
}

SW_TEST_FILE_END()

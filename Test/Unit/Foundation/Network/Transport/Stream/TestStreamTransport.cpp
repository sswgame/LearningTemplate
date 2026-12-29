#include "pch.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Transport/Stream/DelayedStreamTransport.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Foundation/Network/Transport/Stream/ProxyProtocolAcceptTransport.h"
#include "Foundation/Network/Transport/Stream/StreamConnectionState.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Network/NetTestUtil.h"
#include "Unit/Foundation/Network/Transport/Stream/StreamSendQueueTestAccess.h"
#include "Unit/Foundation/Network/Transport/Stream/StreamTransportPair.h"

SW_TEST_FILE_BEGIN( TestStreamTransport )

// 스트림 전송의 계약 — 열기 · 순서대로 받기 · 우아한 종료(양쪽 닫힘 까닭) · 끊기(Reset) · 연결 실패 · 낡은 핸들 · 보낼 줄 물금 · 상한 · 읽기 멈춤 뒤 다시 받기.
// 루프백 전송(I/O 스레드 없이 pollIO 로 돈다 — 결정적)이 지난다. 플랫폼 전송(IOCP · epoll)은 읽기 예산 · 핸드셰이크 기한 · 주소당 상한(PROXY 뒤)을 실제 루프백 소켓으로 본다(역시 I/O 스레드 없이 pollIO).

using namespace sw;

namespace
{
    /** @brief 공용 전송 쌍에 루프백 망 만들기를 더합니다. */
    struct StreamFixture : test::StreamTransportPair
    {
        static bool makeLoopback( StreamFixture& outRig, const StreamTransportDesc& baseSettings, const LoopbackStreamConditions& conditions )
        {
            outRig._network = make_unique<LoopbackStreamNetwork>( 7u );
            outRig._network->setConditions( conditions );
            outRig._server               = outRig._network->createTransport();
            outRig._client               = outRig._network->createTransport();
            StreamTransportDesc settings = baseSettings;
            settings._ioThreadCount      = 0;
            return outRig._server->initialize( &outRig._serverRecorder, settings ) && outRig._client->initialize( &outRig._clientRecorder, settings );
        }
    };

    vector<uint8> makePattern( int32 size, uint32 seed )
    {
        vector<uint8> bytes( static_cast<size_t>( size ) );
        for ( int32 index = 0; index < size; ++index )
        {
            seed                                = seed * 1664525u + 1013904223u;
            bytes[static_cast<size_t>( index )] = static_cast<uint8>( seed >> 24 );
        }
        return bytes;
    }

    // ---- 계약 본문 ----

    void runOpenSendGracefulClose( StreamFixture& fixture )
    {
        SW_REQUIRE_TRUE( fixture._server->listen( NetAddress::makeLoopback( 0 ) ) );
        const StreamConnectionHandle clientHandle = fixture._client->connect( NetAddress::makeLoopback( fixture._server->getListenPort() ) );
        SW_REQUIRE_TRUE( clientHandle.isValid() );
        SW_REQUIRE_TRUE( fixture.runUntil( [&]()
        { return fixture._serverRecorder.getOpenedCount() == 1 && fixture._clientRecorder.getOpenedCount() == 1; } ) );

        // 세 덩어리(작은 것 · 64 KB 경계를 넘는 것 · 중간)가 순서 그대로 한 줄로 온다.
        const vector<uint8> payload = makePattern( 150000, 3u );
        SW_EXPECT_TRUE( fixture._client->send( clientHandle, payload.data(), 10 ) != StreamSendResult::Closed );
        SW_EXPECT_TRUE( fixture._client->send( clientHandle, payload.data() + 10, 100000 ) != StreamSendResult::Closed );
        SW_EXPECT_TRUE( fixture._client->send( clientHandle, payload.data() + 100010, 49990 ) != StreamSendResult::Closed );
        SW_REQUIRE_TRUE( fixture.runUntil( [&]()
        { return fixture._serverRecorder.getReceivedCount() == 150000; } ) );
        SW_EXPECT_TRUE( fixture._serverRecorder.copyReceived() == payload );

        // 서버의 답과 클라이언트의 우아한 종료 — 답은 닫힘 전에 다 닿는다.
        const StreamConnectionHandle serverHandle = fixture._serverRecorder.getOpened( 0 );
        SW_EXPECT_TRUE( fixture._server->send( serverHandle, payload.data(), 5000 ) != StreamSendResult::Closed );
        fixture._client->close( clientHandle, StreamCloseMode::Graceful );
        SW_EXPECT_TRUE( fixture._client->send( clientHandle, payload.data(), 1 ) == StreamSendResult::Closed ); // 닫는 중에는 더 쌓지 않는다
        SW_REQUIRE_TRUE( fixture.runUntil( [&]()
        { return fixture._serverRecorder.getClosedCount() == 1 && fixture._clientRecorder.getClosedCount() == 1; } ) );
        SW_EXPECT_EQUAL( 5000, fixture._clientRecorder.getReceivedCount() );
        SW_EXPECT_TRUE( fixture._clientRecorder.getClosedReason( 0 ) == StreamCloseReason::LocalClose );
        SW_EXPECT_TRUE( fixture._serverRecorder.getClosedReason( 0 ) == StreamCloseReason::RemoteClose );

        // 낡은 핸들은 아무것도 가리키지 않는다.
        SW_EXPECT_TRUE( fixture._client->send( clientHandle, payload.data(), 1 ) == StreamSendResult::Closed );
        fixture.shutdown();
    }

    void runAbortResetsPeer( StreamFixture& fixture )
    {
        SW_REQUIRE_TRUE( fixture._server->listen( NetAddress::makeLoopback( 0 ) ) );
        const StreamConnectionHandle clientHandle = fixture._client->connect( NetAddress::makeLoopback( fixture._server->getListenPort() ) );
        SW_REQUIRE_TRUE( fixture.runUntil( [&]()
        { return fixture._serverRecorder.getOpenedCount() == 1 && fixture._clientRecorder.getOpenedCount() == 1; } ) );
        fixture._client->close( clientHandle, StreamCloseMode::Abort );
        SW_REQUIRE_TRUE( fixture.runUntil( [&]()
        { return fixture._serverRecorder.getClosedCount() == 1 && fixture._clientRecorder.getClosedCount() == 1; } ) );
        SW_EXPECT_TRUE( fixture._clientRecorder.getClosedReason( 0 ) == StreamCloseReason::LocalClose );
        SW_EXPECT_TRUE( fixture._serverRecorder.getClosedReason( 0 ) == StreamCloseReason::Reset );
        fixture.shutdown();
    }

    void runConnectToClosedPortFails( StreamFixture& fixture )
    {
        // 리슨을 내린 서버의 포트 — 루프백 레지스트리에 없다.
        SW_REQUIRE_TRUE( fixture._server->listen( NetAddress::makeLoopback( 0 ) ) );
        const uint16 port = fixture._server->getListenPort();
        fixture._server->shutdown();
        const StreamConnectionHandle handle = fixture._client->connect( NetAddress::makeLoopback( port ) );
        SW_REQUIRE_TRUE( handle.isValid() );
        SW_REQUIRE_TRUE( fixture.runUntil( [&]()
        { return fixture._clientRecorder.getClosedCount() == 1; }, 12000 ) );
        SW_EXPECT_TRUE( fixture._clientRecorder.getClosedReason( 0 ) == StreamCloseReason::ConnectFailed );
        SW_EXPECT_EQUAL( 0, fixture._clientRecorder.getOpenedCount() );
        fixture._client->shutdown();
    }

    /** @brief 받는 쪽이 읽기를 멈추면 보낸 쪽 줄이 높은 물금 → 상한(QueueFull)까지 차고, 다시 읽으면 낮은 물금 아래에서 `onStreamWritable` 이 온다. */
    void runBackpressure( StreamFixture& fixture )
    {
        SW_REQUIRE_TRUE( fixture._server->listen( NetAddress::makeLoopback( 0 ) ) );
        const StreamConnectionHandle clientHandle = fixture._client->connect( NetAddress::makeLoopback( fixture._server->getListenPort() ) );
        SW_REQUIRE_TRUE( fixture.runUntil( [&]()
        { return fixture._serverRecorder.getOpenedCount() == 1 && fixture._clientRecorder.getOpenedCount() == 1; } ) );
        const StreamConnectionHandle serverHandle = fixture._serverRecorder.getOpened( 0 );
        fixture._server->setReceivePaused( serverHandle, true );

        // 상한까지 쌓을 때까지 보내며 돈다.
        const vector<uint8> chunk     = makePattern( 32 * 1024, 9u );
        int32               sentBytes = 0;
        bool                bSawHigh  = false;
        const bool          bSawFull  = test::TestRunner::waitUntil( [&]()
        {
            const StreamSendResult result = fixture._client->send( clientHandle, chunk.data(), static_cast<int32>( chunk.size() ) );
            if ( result == StreamSendResult::QueueFull )
                return true;
            sentBytes += static_cast<int32>( chunk.size() );
            bSawHigh = bSawHigh || result == StreamSendResult::QueuedAboveHighWatermark;
            (void)fixture._server->pollIO( 0 ); // 한 바퀴
            (void)fixture._client->pollIO( 0 );
            return false;
        } );
        SW_EXPECT_TRUE( bSawHigh );
        SW_REQUIRE_TRUE( bSawFull );

        fixture._server->setReceivePaused( serverHandle, false );
        SW_REQUIRE_TRUE( fixture.runUntil( [&]()
        { return fixture._serverRecorder.getReceivedCount() == sentBytes; }, 20000 ) );
        SW_EXPECT_TRUE( fixture._clientRecorder.getWritableCount() >= 1 );
        fixture.shutdown();
    }

    /** @brief 양쪽을 지연 장식자(`DelayedStreamTransport`, 시계 @p clock)로 감싼 루프백 한 쌍을 세우고 연결을 엽니다. 연결 핸들을 돌려줍니다. */
    StreamConnectionHandle openDelayedLink( StreamFixture& fixture, const IClock& clock, Duration clientDelay, Duration serverDelay )
    {
        fixture._network = make_unique<LoopbackStreamNetwork>( 7u );
        fixture._server  = make_unique<DelayedStreamTransport>( fixture._network->createTransport(), serverDelay, clock );
        fixture._client  = make_unique<DelayedStreamTransport>( fixture._network->createTransport(), clientDelay, clock );
        StreamTransportDesc settings;
        settings._ioThreadCount = 0; // 수동 판 — `pollIO` 가 때가 된 보내기를 안쪽에 넘긴다
        if ( fixture._server->initialize( &fixture._serverRecorder, settings ) == false || fixture._client->initialize( &fixture._clientRecorder, settings ) == false )
            return StreamConnectionHandle{};
        if ( fixture._server->listen( NetAddress::makeLoopback( 0 ) ) == false )
            return StreamConnectionHandle{};
        const StreamConnectionHandle handle = fixture._client->connect( NetAddress::makeLoopback( fixture._server->getListenPort() ) );
        const bool                   bOpen  = fixture.runUntil( [&]()
        { return fixture._serverRecorder.getOpenedCount() == 1 && fixture._clientRecorder.getOpenedCount() == 1; } );
        return bOpen ? handle : StreamConnectionHandle{};
    }
} // namespace

SW_TEST_CASE( StreamTransportTest, LoopbackOpensSendsInOrderAndClosesGracefully )
{
    StreamFixture fixture;
    SW_REQUIRE_TRUE( StreamFixture::makeLoopback( fixture, StreamTransportDesc{}, LoopbackStreamConditions{ 777, 0 } ) ); // 1..777 조각으로 쪼개 받는다
    runOpenSendGracefulClose( fixture );
}

SW_TEST_CASE( StreamTransportTest, LoopbackAbortResetsPeer )
{
    StreamFixture fixture;
    SW_REQUIRE_TRUE( StreamFixture::makeLoopback( fixture, StreamTransportDesc{}, LoopbackStreamConditions{} ) );
    runAbortResetsPeer( fixture );
}

SW_TEST_CASE( StreamTransportTest, LoopbackConnectToClosedPortFails )
{
    StreamFixture fixture;
    SW_REQUIRE_TRUE( StreamFixture::makeLoopback( fixture, StreamTransportDesc{}, LoopbackStreamConditions{} ) );
    runConnectToClosedPortFails( fixture );
}

// 한쪽 전송을 먼저 내리고 없앤 뒤 다른 쪽을 내려도 없앤 전송을 건드리지 않는다(링크가 그 주소를 들고 있으면 안 된다 — Debug 경합 검출기 · ASAN 이 잡는다).
SW_TEST_CASE( StreamTransportTest, LoopbackShutsDownAfterThePeerTransportIsDestroyed )
{
    LoopbackStreamNetwork        network{ 21u };
    test::StreamTestRecorder              serverRecorder;
    test::StreamTestRecorder              clientRecorder;
    StreamTransportDesc          settings;
    unique_ptr<IStreamTransport> server = network.createTransport();
    settings._ioThreadCount             = 0;
    SW_REQUIRE_TRUE( server->initialize( &serverRecorder, settings ) );
    SW_REQUIRE_TRUE( server->listen( NetAddress::makeLoopback( 0 ) ) );
    {
        unique_ptr<IStreamTransport> client = network.createTransport();
        SW_REQUIRE_TRUE( client->initialize( &clientRecorder, settings ) );
        SW_REQUIRE_TRUE( client->connect( NetAddress::makeLoopback( server->getListenPort() ) ).isValid() );
        (void)server->pollIO( 0 );
        (void)client->pollIO( 0 );
        SW_REQUIRE_EQUAL( 1, serverRecorder.getOpenedCount() );
        client->shutdown();
    }
    server->shutdown();
    SW_EXPECT_EQUAL( 1, serverRecorder.getClosedCount() );
}

SW_TEST_CASE( StreamTransportTest, LoopbackBackpressureFillsThenDrains )
{
    StreamTransportDesc settings;
    settings._sendHighWatermarkBytes = 64 * 1024;
    settings._sendLowWatermarkBytes  = 16 * 1024;
    settings._maxQueuedSendBytes     = 256 * 1024;
    StreamFixture fixture;
    SW_REQUIRE_TRUE( StreamFixture::makeLoopback( fixture, settings, LoopbackStreamConditions{ 0, 8 * 1024 } ) );
    runBackpressure( fixture );
}

/**
 * @brief [StreamTransportTest] 플랫폼 전송의 읽기 예산 — 한 `pollIO` 차례에 한 연결에서 `_maxReadBytesPerEvent` 를 넘게 넘기지 않고, 남은 바이트는 새 데이터 없이도 다음 차례들이 마저 읽는다.
 * @details epoll 은 에지 트리거라 예산에서 멈춘 연결을 준비 목록에 올리지 않으면 남은 바이트가 다음 에지까지 묶인다(이 테스트는 시한에 걸린다). IOCP 는 완료 하나가 읽기 한 번이다.
 */
SW_TEST_CASE( StreamTransportTest, PlatformReadBudgetSplitsABurstAcrossRounds )
{
    StreamTransportDesc settings;
    settings._ioThreadCount        = 0;
    settings._receiveChunkBytes    = 1024;
    settings._maxReadsPerEvent     = 2;
    settings._maxReadBytesPerEvent = 2048;
    StreamFixture fixture;
    fixture._server = StreamTransportFactory::createPlatformTransport();
    fixture._client = StreamTransportFactory::createPlatformTransport();
    SW_REQUIRE_TRUE( fixture._server->initialize( &fixture._serverRecorder, settings ) );
    SW_REQUIRE_TRUE( fixture._client->initialize( &fixture._clientRecorder, settings ) );
    SW_REQUIRE_TRUE( fixture._server->listen( NetAddress::makeLoopback( 0 ) ) );
    const StreamConnectionHandle clientHandle = fixture._client->connect( NetAddress::makeLoopback( fixture._server->getListenPort() ) );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._serverRecorder.getOpenedCount() == 1 && fixture._clientRecorder.getOpenedCount() == 1; } ) );

    const int32         totalBytes = 64 * 1024;
    const vector<uint8> payload    = makePattern( totalBytes, 11u );
    SW_REQUIRE_TRUE( fixture._client->send( clientHandle, payload.data(), totalBytes ) != StreamSendResult::Closed );
    int32 maxRoundBytes = 0;
    (void)test::TestRunner::waitUntil( [&]()
    {
        if ( fixture._serverRecorder.getReceivedCount() >= totalBytes )
            return true;
        (void)fixture._client->pollIO( 0 );
        const int32 before = fixture._serverRecorder.getReceivedCount();
        (void)fixture._server->pollIO( 0 );
        const int32 roundBytes = fixture._serverRecorder.getReceivedCount() - before;
        maxRoundBytes          = roundBytes > maxRoundBytes ? roundBytes : maxRoundBytes;
        return fixture._serverRecorder.getReceivedCount() >= totalBytes;
    } );
    SW_REQUIRE_EQUAL( totalBytes, fixture._serverRecorder.getReceivedCount() );
    SW_EXPECT_TRUE( fixture._serverRecorder.copyReceived() == payload );
    SW_EXPECT_TRUE( maxRoundBytes <= settings._maxReadBytesPerEvent );
    fixture.shutdown();
}

/** @brief [StreamTransportTest] 읽기 예산이 읽기 단위보다 작거나 횟수가 0 이면 플랫폼 전송이 열리지 않는다(고쳐 쓰지 않는다). */
SW_TEST_CASE( StreamTransportTest, PlatformRejectsAReadBudgetBelowOneChunk )
{
    SW_EXPECT_LOG( "StreamTransportDesc.InvalidReadBudget" );
    test::StreamTestRecorder     recorder;
    StreamTransportDesc settings;
    settings._ioThreadCount                = 0;
    settings._maxReadBytesPerEvent         = settings._receiveChunkBytes - 1;
    unique_ptr<IStreamTransport> transport = StreamTransportFactory::createPlatformTransport();
    SW_EXPECT_FALSE( transport->initialize( &recorder, settings ) );
    settings._maxReadBytesPerEvent = settings._receiveChunkBytes;
    settings._maxReadsPerEvent     = 0;
    SW_EXPECT_FALSE( transport->initialize( &recorder, settings ) );
}

/**
 * @brief [StreamTransportTest] 받은 연결이 핸드셰이크 기한 안에 `markHandshakeComplete` 를 받지 못하면 플랫폼 전송이 `HandshakeTimeout` 으로 끊는다. 받은 연결은 기한을 넘겨도 산다.
 * @details 끝낸 연결을 먼저 열어, 반쯤 연 연결이 끊길 때는 끝낸 연결의 기한도 이미 지났다(같은 시한 점검이 두 슬롯을 본다).
 */
SW_TEST_CASE( StreamTransportTest, PlatformHandshakeTimeoutClosesAHalfOpenConnection )
{
    StreamTransportDesc settings;
    settings._ioThreadCount    = 0;
    settings._handshakeTimeout = Duration::fromMilliseconds( 200 );
    StreamFixture fixture;
    fixture._server = StreamTransportFactory::createPlatformTransport();
    fixture._client = StreamTransportFactory::createPlatformTransport();
    SW_REQUIRE_TRUE( fixture._server->initialize( &fixture._serverRecorder, settings ) );
    SW_REQUIRE_TRUE( fixture._client->initialize( &fixture._clientRecorder, settings ) );
    SW_REQUIRE_TRUE( fixture._server->listen( NetAddress::makeLoopback( 0 ) ) );
    const NetAddress             serverAddress = NetAddress::makeLoopback( fixture._server->getListenPort() );
    const StreamConnectionHandle completed     = fixture._client->connect( serverAddress );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._serverRecorder.getOpenedCount() == 1; } ) );
    fixture._server->markHandshakeComplete( fixture._serverRecorder.getOpened( 0 ) );

    (void)fixture._client->connect( serverAddress ); // 바이트를 보내지 않는 반쯤 연 연결
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._serverRecorder.getClosedCount() == 1; } ) );
    SW_EXPECT_TRUE( fixture._serverRecorder.getClosedReason( 0 ) == StreamCloseReason::HandshakeTimeout );

    const uint8 arrByte[3]{ 1, 2, 3 };
    SW_REQUIRE_TRUE( fixture._client->send( completed, arrByte, 3 ) != StreamSendResult::Closed );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._serverRecorder.getReceivedCount() == 3; } ) );
    SW_EXPECT_EQUAL( 1, fixture._serverRecorder.getClosedCount() );
    fixture.shutdown();
}

/**
 * @brief [StreamTransportTest] 접속이 들어오는 도중에 내려도 플랫폼 전송은 연 연결을 모두 닫고 돌아온다
 * @details 수락은 멈춤 깃발을 읽은 뒤에 연결을 표에 올린다. `shutdown` 이 그 연결을 세지 못하면 소켓 · 칸이 새며 닫힘 콜백이 빠지고(열린 수와 닫힌 수가 다르다),
 *          아무도 닫지 않으면 IOCP 는 시한 뒤 Error 로그(`IocpStreamTransportShutdownTimedOut`)를 남겨 지고 epoll 은 합류에서 멈춘다.
 *          두 스레드의 순서에 달린 틈이라 I/O 스레드 둘로 여러 판을 돌린다(고침 없이도 판마다 지지는 않는다).
 */
SW_TEST_CASE( StreamTransportTest, PlatformShutdownDuringAcceptsClosesEveryOpenedConnection )
{
    constexpr int32     kRoundCount   = 20;
    constexpr int32     kConnectCount = 24;
    StreamTransportDesc settings;
    settings._ioThreadCount = 2;
    for ( int32 round = 0; round < kRoundCount; ++round )
    {
        test::StreamTestRecorder     serverRecorder; // 전송보다 먼저 선언 — 전송이 먼저 죽으며 닫힘을 알린다
        test::StreamTestRecorder     clientRecorder;
        unique_ptr<IStreamTransport> server = StreamTransportFactory::createPlatformTransport();
        unique_ptr<IStreamTransport> client = StreamTransportFactory::createPlatformTransport();
        SW_REQUIRE_TRUE( server->initialize( &serverRecorder, settings ) );
        SW_REQUIRE_TRUE( client->initialize( &clientRecorder, settings ) );
        SW_REQUIRE_TRUE( server->listen( NetAddress::makeLoopback( 0 ) ) );
        const NetAddress serverAddress = NetAddress::makeLoopback( server->getListenPort() );
        for ( int32 index = 0; index < kConnectCount; ++index )
        {
            (void)client->connect( serverAddress );
        }
        // 첫 연결이 열린 때 내린다 — 나머지 수락이 돌아오는 도중이다.
        SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&serverRecorder]()
        { return serverRecorder.getOpenedCount() > 0; } ) );
        server->shutdown();
        SW_EXPECT_EQUAL( serverRecorder.getOpenedCount(), serverRecorder.getClosedCount() );
        client->shutdown();
    }
}

/**
 * @brief [StreamTransportTest] PROXY 장식자 뒤에서는 주소당 상한을 머리가 알려 준 원래 주소로 센다 — 같은 원래 주소의 둘째 연결은 위로 알리지 않고 닫고, 다른 원래 주소는 연다.
 * @details 세 연결 모두 같은 프록시 주소(127.0.0.1)에서 오므로 상한 1 을 프록시 주소로 셌다면 둘째부터 막혔다.
 */
SW_TEST_CASE( StreamTransportTest, PlatformProxyCountsTheOriginalAddressPerRemote )
{
    SW_EXPECT_LOG( "ProxyProtocolAcceptTransport.RemoteLimit" );
    constexpr NetAddress kClient      = NetAddress::make( 203, 0, 113, 7, 40000 );
    constexpr NetAddress kOtherClient = NetAddress::make( 198, 51, 100, 9, 40000 );
    StreamTransportDesc  settings;
    settings._ioThreadCount           = 0;
    settings._maxConnectionsPerRemote = 1;
    StreamFixture fixture;
    fixture._server = make_unique<ProxyProtocolAcceptTransport>( StreamTransportFactory::createPlatformTransport(), vector<uint32>{ NetAddress::makeLoopback( 0 ).getIpv4() } );
    fixture._client = StreamTransportFactory::createPlatformTransport();
    SW_REQUIRE_TRUE( fixture._server->initialize( &fixture._serverRecorder, settings ) );
    SW_REQUIRE_TRUE( fixture._client->initialize( &fixture._clientRecorder, settings ) );
    SW_REQUIRE_TRUE( fixture._server->listen( NetAddress::makeLoopback( 0 ) ) );
    const NetAddress serverAddress = NetAddress::makeLoopback( fixture._server->getListenPort() );
    auto             connectAs     = [&]( const NetAddress& client )
    {
        vector<uint8> header;
        test::NetTestUtil::appendProxyProtocolIpv4( header, client, serverAddress );
        const StreamConnectionHandle handle = fixture._client->connect( serverAddress );
        (void)fixture._client->send( handle, header.data(), static_cast<int32>( header.size() ) ); // 연결 중에 쌓은 바이트는 열린 뒤에 나간다
    };

    connectAs( kClient );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._serverRecorder.getOpenedCount() == 1; } ) );
    connectAs( kClient );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._clientRecorder.getClosedCount() == 1; } ) );
    SW_EXPECT_EQUAL( 1, fixture._serverRecorder.getOpenedCount() );
    SW_EXPECT_EQUAL( 0, fixture._serverRecorder.getClosedCount() ); // 열지 않은 연결의 닫힘은 위로 알리지 않는다
    SW_EXPECT_EQUAL( uint64{ 1 }, fixture._server->getStats()._arrTotal[StreamTransportStat::RejectedPerRemoteCount] ); // 위로 알리지 않은 연결도 통계에는 남는다
    connectAs( kOtherClient );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._serverRecorder.getOpenedCount() == 2; } ) );
    fixture.shutdown();
}

/**
 * @brief [StreamTransportTest] 느린 상대 — 읽기를 멈춘 상대에게 보내던 플랫폼 전송은 보낼 줄이 멈춤 시한 동안 줄지 않으면 `SendStalled` 로 끊는다. 읽는 다른 연결은 그대로 산다.
 * @details 받기 쉼 시한은 꺼서(0) 보내기 멈춤만 본다. 줄이 차서 `QueueFull` 이 나와도 계속 보낸다 — 쌓지 않을 뿐이고, 멈춤은 줄에서 나간 바이트로만 잰다.
 *          고치기 전에는 닫는 것이 없어 이 케이스가 시한에 걸렸다(상한 아래의 보낼 줄이 끝없이 남는다).
 */
SW_TEST_CASE( StreamTransportTest, PlatformSendStallClosesAPeerThatStopsReading )
{
    StreamTransportDesc settings;
    settings._ioThreadCount    = 0;
    settings._idleTimeout      = Duration::zero();
    settings._sendStallTimeout = Duration::fromMilliseconds( 200 );
    StreamFixture fixture;
    fixture._server = StreamTransportFactory::createPlatformTransport();
    fixture._client = StreamTransportFactory::createPlatformTransport();
    SW_REQUIRE_TRUE( fixture._server->initialize( &fixture._serverRecorder, settings ) );
    SW_REQUIRE_TRUE( fixture._client->initialize( &fixture._clientRecorder, settings ) );
    SW_REQUIRE_TRUE( fixture._server->listen( NetAddress::makeLoopback( 0 ) ) );
    const NetAddress             serverAddress = NetAddress::makeLoopback( fixture._server->getListenPort() );
    const StreamConnectionHandle readingClient = fixture._client->connect( serverAddress );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._serverRecorder.getOpenedCount() == 1 && fixture._clientRecorder.getOpenedCount() == 1; } ) );
    const StreamConnectionHandle stalledClient = fixture._client->connect( serverAddress );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._serverRecorder.getOpenedCount() == 2 && fixture._clientRecorder.getOpenedCount() == 2; } ) );
    SW_REQUIRE_TRUE( readingClient.isValid() );
    const StreamConnectionHandle readingServer = fixture._serverRecorder.getOpened( 0 );
    const StreamConnectionHandle stalledServer = fixture._serverRecorder.getOpened( 1 );
    fixture._client->setReceivePaused( stalledClient, true ); // 이 상대는 더 읽지 않는다

    // 커널 버퍼가 찰 때까지 보낸다. 그 뒤로는 줄에서 한 바이트도 나가지 않아 멈춤 시한이 흐른다.
    const vector<uint8> chunk   = makePattern( 64 * 1024, 13u );
    const bool          bClosed = test::TestRunner::waitUntil( [&]()
    {
        for ( int32 index = 0; index < 4; ++index )
        {
            (void)fixture._server->send( stalledServer, chunk.data(), static_cast<int32>( chunk.size() ) );
        }
        (void)fixture._server->pollIO( 0 );
        (void)fixture._client->pollIO( 0 );
        return fixture._serverRecorder.getClosedCount() == 1;
    }, Duration::fromSeconds( 30 ) );
    SW_REQUIRE_TRUE( bClosed );
    SW_EXPECT_TRUE( fixture._serverRecorder.getClosedReason( 0 ) == StreamCloseReason::SendStalled );

    // 읽는 연결은 그대로다 — 끊긴 연결이 닫힘을 볼 때까지 돌린 뒤(멈춘 받기를 풀어야 끊김을 읽는다) 세 바이트를 더 받는다.
    fixture._client->setReceivePaused( stalledClient, false );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._clientRecorder.getClosedCount() == 1; } ) );
    const int32 receivedBefore = fixture._clientRecorder.getReceivedCount();
    const uint8 arrByte[3]{ 1, 2, 3 };
    SW_REQUIRE_TRUE( fixture._server->send( readingServer, arrByte, 3 ) != StreamSendResult::Closed );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._clientRecorder.getReceivedCount() == receivedBefore + 3; } ) );
    SW_EXPECT_EQUAL( 1, fixture._serverRecorder.getClosedCount() );
    fixture.shutdown();
}

/**
 * @brief [StreamTransportTest] 과부하 — 연결 상한을 넘게 몰려온 연결은 위로 알리지 않고 닫되 센다(`RejectedAtCapacityCount`). 열린 연결은 그대로이고, 자리가 나면 다시 받는다.
 * @details 고치기 전에는 받지 않은 수락이 통계에 없었다(지표로는 서버가 찼는지 알 수 없었다). 상한 판정은 슬롯 표가 잠금 안에서 한다.
 */
SW_TEST_CASE( StreamTransportTest, PlatformCountsAcceptsRefusedAtTheConnectionLimit )
{
    constexpr int32     kConnectCount = 5;
    StreamTransportDesc clientSettings;
    clientSettings._ioThreadCount      = 0;
    StreamTransportDesc serverSettings = clientSettings;
    serverSettings._maxConnections     = 2;
    StreamFixture fixture;
    fixture._server = StreamTransportFactory::createPlatformTransport();
    fixture._client = StreamTransportFactory::createPlatformTransport();
    SW_REQUIRE_TRUE( fixture._server->initialize( &fixture._serverRecorder, serverSettings ) );
    SW_REQUIRE_TRUE( fixture._client->initialize( &fixture._clientRecorder, clientSettings ) );
    SW_REQUIRE_TRUE( fixture._server->listen( NetAddress::makeLoopback( 0 ) ) );
    const NetAddress serverAddress = NetAddress::makeLoopback( fixture._server->getListenPort() );
    for ( int32 index = 0; index < kConnectCount; ++index )
    {
        SW_REQUIRE_TRUE( fixture._client->connect( serverAddress ).isValid() );
    }
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._server->getStats()._arrTotal[StreamTransportStat::RejectedAtCapacityCount] == 3 && fixture._clientRecorder.getClosedCount() == 3; } ) );
    const StreamTransportStats stats = fixture._server->getStats();
    SW_EXPECT_EQUAL( uint64{ 2 }, stats._arrTotal[StreamTransportStat::AcceptedCount] );
    SW_EXPECT_EQUAL( 2, stats._openCount );
    SW_EXPECT_EQUAL( 2, fixture._serverRecorder.getOpenedCount() );
    SW_EXPECT_EQUAL( 0, fixture._serverRecorder.getClosedCount() ); // 받지 않은 연결은 위로 알리지 않는다

    // 자리가 나면 다시 받는다.
    fixture._server->close( fixture._serverRecorder.getOpened( 0 ), StreamCloseMode::Abort );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._serverRecorder.getClosedCount() == 1; } ) );
    SW_REQUIRE_TRUE( fixture._client->connect( serverAddress ).isValid() );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._serverRecorder.getOpenedCount() == 3; } ) );
    SW_EXPECT_EQUAL( uint64{ 3 }, fixture._server->getStats()._arrTotal[StreamTransportStat::RejectedAtCapacityCount] );
    fixture.shutdown();
}

/**
 * @brief [StreamTransportTest] 보낼 줄 — 64 KB 덩어리 경계를 넘는 쌓기 · 구간 꺼내기 · 물금 판정(넘을 때 · 내려올 때 한 번) · 상한
 */
SW_TEST_CASE( StreamTransportTest, SendQueueTracksWatermarksAcrossChunks )
{
    StreamSendQueue queue;
    queue.configure( 100000, 20000, 200000, Duration::zero() );
    const vector<uint8> bytes = makePattern( 70000, 1u );
    SW_EXPECT_TRUE( queue.append( bytes.data(), 70000 ) == StreamSendResult::Queued );
    SW_EXPECT_TRUE( queue.append( bytes.data(), 70000 ) == StreamSendResult::QueuedAboveHighWatermark );
    SW_EXPECT_TRUE( queue.append( bytes.data(), 70000 ) == StreamSendResult::QueueFull ); // 210 000 > 200 000 — 쌓지 않는다
    SW_EXPECT_EQUAL( 140000, StreamSendQueueTestAccess::getQueuedBytes( queue ) );

    StreamSendSpan arrSpan[4];
    const int32    spanCount = queue.collectSpans( arrSpan, 4, 1 << 30 );
    int32          total     = 0;
    for ( int32 index = 0; index < spanCount; ++index )
    {
        total += arrSpan[index]._size;
    }
    SW_EXPECT_EQUAL( 140000, total );
    SW_EXPECT_TRUE( arrSpan[0]._pData[0] == bytes[0] && arrSpan[1]._pData[0] == bytes[static_cast<size_t>( StreamSendQueue::kChunkBytes )] );

    SW_EXPECT_FALSE( queue.consume( 100000 ) ); // 40 000 — 아직 낮은 물금 위
    SW_EXPECT_TRUE( queue.consume( 25000 ) );   // 15 000 — 내려왔다(한 번)
    SW_EXPECT_FALSE( queue.consume( 15000 ) );
    SW_EXPECT_TRUE( queue.isEmpty() );

    // 다 보낸 덩이는 지운 채 돌려놓았다가 다시 쓴다 — 새로 쌓은 바이트가 그대로 나온다
    const vector<uint8> again = makePattern( 70000, 2u );
    SW_EXPECT_TRUE( queue.append( again.data(), 70000 ) == StreamSendResult::Queued );
    SW_REQUIRE_EQUAL( 2, queue.collectSpans( arrSpan, 4, 1 << 30 ) );
    const int32 tailBytes = 70000 - StreamSendQueue::kChunkBytes;
    SW_REQUIRE_EQUAL( StreamSendQueue::kChunkBytes, arrSpan[0]._size );
    SW_REQUIRE_EQUAL( tailBytes, arrSpan[1]._size );
    SW_EXPECT_TRUE( Memory::compare( arrSpan[0]._pData, again.data(), static_cast<size_t>( StreamSendQueue::kChunkBytes ) ) == 0 );
    SW_EXPECT_TRUE( Memory::compare( arrSpan[1]._pData, again.data() + StreamSendQueue::kChunkBytes, static_cast<size_t>( tailBytes ) ) == 0 );
}

/**
 * @brief [StreamTransportBenchTest] 보낼 줄에 덩이(64 KB) 하나를 쌓고 다 보내기(`append` · `consume`)를 1 만 번 하는 비용입니다. 다 보낸 덩이를 지워 돌려놓는 값이 들어간다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=StreamTransportBenchTest.*` 5 번, 중앙값. 값은 덩이 하나의 ns 다(`StreamTransportBenchTest.SendQueueChunkCost`).
 */
SW_TEST_CASE( StreamTransportBenchTest, SendQueueChunkCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32 kRoundCount = 10000;
    const vector<uint8>    chunk       = makePattern( StreamSendQueue::kChunkBytes, 5u );
    StreamSendQueue        queue;
    uint64                 checksum = 0;
    const Stopwatch        watch;
    for ( int32 round = 0; round < kRoundCount; ++round )
    {
        (void)queue.append( chunk.data(), StreamSendQueue::kChunkBytes );
        checksum += static_cast<uint64>( StreamSendQueueTestAccess::getQueuedBytes( queue ) );
        (void)queue.consume( StreamSendQueue::kChunkBytes );
    }
    SW_LOG_INFO_ID( "StreamTransportBenchTest.SendQueueChunkCost", "Stream send queue: append + consume of one %# B chunk %# ns (checksum %#)", StreamSendQueue::kChunkBytes,
                    watch.getElapsed().toNanoseconds() / kRoundCount, checksum );
    SW_EXPECT_EQUAL( checksum, static_cast<uint64>( kRoundCount ) * static_cast<uint64>( StreamSendQueue::kChunkBytes ) );
    SW_EXPECT_TRUE( queue.isEmpty() );
}

/** @brief [StreamTransportTest] 지연 장식자는 지연이 지나기 전에는 바이트도 닫기도 안쪽에 넘기지 않는다(시계를 밀지 않는다). */
SW_TEST_CASE( StreamTransportTest, DelayedSendHoldsBytesAndCloseUntilDue )
{
    ManualClock                  clock{ MonotonicMilliseconds{ 1000 } };
    StreamFixture                fixture;
    const StreamConnectionHandle handle = openDelayedLink( fixture, clock, Duration::fromMilliseconds( 50 ), Duration::zero() );
    SW_REQUIRE_TRUE( handle.isValid() );
    const vector<uint8> payload = makePattern( 300, 5u );
    SW_EXPECT_TRUE( fixture._client->send( handle, payload.data(), 300 ) == StreamSendResult::Queued );
    fixture._client->close( handle, StreamCloseMode::Graceful );
    for ( int32 round = 0; round < 50; ++round )
    {
        (void)fixture._server->pollIO( 0 );
        (void)fixture._client->pollIO( 0 );
    }
    SW_EXPECT_EQUAL( 0, fixture._serverRecorder.getReceivedCount() );
    SW_EXPECT_EQUAL( 0, fixture._serverRecorder.getClosedCount() );
    fixture.shutdown(); // 지연 중인 보내기는 버린다
}

/** @brief [StreamTransportTest] 지연 0 이면 다음 `pollIO` 에 보낸 순서대로 넘기고, 닫기는 앞서 보낸 바이트를 앞지르지 않는다. */
SW_TEST_CASE( StreamTransportTest, DelayedSendKeepsOrderAndClosesAfterBytes )
{
    ManualClock                  clock{ MonotonicMilliseconds{ 1000 } };
    StreamFixture                fixture;
    const StreamConnectionHandle handle = openDelayedLink( fixture, clock, Duration::zero(), Duration::zero() );
    SW_REQUIRE_TRUE( handle.isValid() );
    const vector<uint8> payload = makePattern( 5000, 9u );
    SW_EXPECT_TRUE( fixture._client->send( handle, payload.data(), 1000 ) == StreamSendResult::Queued );
    SW_EXPECT_TRUE( fixture._client->send( handle, payload.data() + 1000, 4000 ) == StreamSendResult::Queued );
    fixture._client->close( handle, StreamCloseMode::Graceful );
    SW_REQUIRE_TRUE( fixture.runUntil( [&]()
    { return fixture._serverRecorder.getClosedCount() == 1; } ) );
    SW_EXPECT_TRUE( fixture._serverRecorder.copyReceived() == payload );
    fixture.shutdown();
}

/**
 * @brief [StreamTransportTest] 양쪽에 지연 D 를 건 링크의 왕복(보내기 → 상대가 되돌려 보내기 → 받기)은 2D 다(서버 링크 지연 `ServerCacheEntry::_linkDelay` 의 계약).
 * @details 가짜 시계를 틱마다 밀고 그 틱 안에서 두 전송을 몇 번 돌린다. 틱 크기만큼의 오차까지 받는다.
 */
SW_TEST_CASE( StreamTransportTest, DelayedLinkRoundTripIsTwiceTheDelay )
{
    const Duration               delay = Duration::fromMilliseconds( 40 );
    const Duration               tick  = Duration::fromMilliseconds( 5 );
    ManualClock                  clock{ MonotonicMilliseconds{ 1000 } };
    StreamFixture                fixture;
    const StreamConnectionHandle clientHandle = openDelayedLink( fixture, clock, delay, delay );
    SW_REQUIRE_TRUE( clientHandle.isValid() );
    const StreamConnectionHandle serverHandle = fixture._serverRecorder.getOpened( 0 );

    const vector<uint8>        ping   = makePattern( 64, 3u );
    const MonotonicNanoseconds sentAt = clock.now();
    SW_REQUIRE_TRUE( fixture._client->send( clientHandle, ping.data(), 64 ) == StreamSendResult::Queued );
    bool                 bReplied = false;
    MonotonicNanoseconds receivedAt{};
    for ( int32 tickIndex = 0; tickIndex < 200 && fixture._clientRecorder.getReceivedCount() < 64; ++tickIndex )
    {
        clock.advance( tick );
        for ( int32 round = 0; round < 8; ++round )
        {
            (void)fixture._server->pollIO( 0 );
            (void)fixture._client->pollIO( 0 );
            if ( bReplied == false && fixture._serverRecorder.getReceivedCount() == 64 )
            {
                const vector<uint8> received = fixture._serverRecorder.copyReceived();
                bReplied                     = fixture._server->send( serverHandle, received.data(), 64 ) == StreamSendResult::Queued;
            }
        }
        receivedAt = clock.now();
    }
    SW_REQUIRE_TRUE( fixture._clientRecorder.copyReceived() == ping );
    const Duration roundTrip = receivedAt - sentAt;
    SW_EXPECT_TRUE( roundTrip >= delay + delay );
    SW_EXPECT_TRUE( roundTrip <= delay + delay + tick );
    fixture.shutdown();
}

SW_TEST_FILE_END()

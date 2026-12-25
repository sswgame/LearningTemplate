#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Time/IClock.h"

#include "Foundation/Network/Message/StreamMessageEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Network/Message/StreamEndpointPair.h"

SW_TEST_FILE_BEGIN( TestStreamEndpoint )

// 스트림 엔드포인트 — 조각나 들어와도 메시지 경계 · 순서, 깨진 프레임은 ProtocolError 로 끊기, 받은 줄 상한에서 읽기 멈춤 → poll 뒤 다시, 핑 RTT, 연결 실패도 닫힘 한 번

using namespace sw;

namespace
{
    struct StreamEndpointTestRecord final : public IStreamEndpointListener
    {
        vector<StreamConnectionHandle> _listOpened{};
        vector<vector<uint8>>          _listMessage{};
        vector<StreamFrameKind>        _listKind{};
        vector<StreamCloseReason>      _listClosedReason{};

        void onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)remote;
            (void)origin;
            _listOpened.push_back( handle );
        }
        void onEndpointFrame( StreamConnectionHandle handle, StreamFrameKind kind, const uint8* pBody, int32 bodySize ) override
        {
            (void)handle;
            _listKind.push_back( kind );
            _listMessage.emplace_back( pBody, pBody + bodySize );
        }
        void onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)handle;
            _listClosedReason.push_back( reason );
        }
    };
} // namespace

SW_TEST_CASE( StreamEndpointTest, MessagesKeepBoundariesAndOrderAcrossChunks )
{
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, StreamEndpointDesc{}, LoopbackStreamConditions{ 5, 0 } ); // 1..5 바이트 조각
    SW_REQUIRE_TRUE( pair._bReady );
    pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listOpened.size() ) );
    for ( int32 index = 0; index < 50; ++index )
    {
        const vector<uint8> body( static_cast<size_t>( index * 7 ), static_cast<uint8>( index ) );
        SW_EXPECT_TRUE( pair._client.sendMessage( pair._clientHandle, body.data(), static_cast<int32>( body.size() ) ) != StreamSendResult::Closed );
    }
    pair.step( 4000 );
    SW_REQUIRE_EQUAL( 50, static_cast<int32>( serverRecord._listMessage.size() ) );
    for ( int32 index = 0; index < 50; ++index )
    {
        const vector<uint8>& message = serverRecord._listMessage[static_cast<size_t>( index )];
        SW_EXPECT_EQUAL( index * 7, static_cast<int32>( message.size() ) );
        SW_EXPECT_TRUE( message.empty() || message.back() == static_cast<uint8>( index ) );
        SW_EXPECT_TRUE( serverRecord._listKind[static_cast<size_t>( index )] == StreamFrameKind::Message );
    }
}

SW_TEST_CASE( StreamEndpointTest, MalformedFrameClosesWithProtocolError )
{
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, StreamEndpointDesc{}, LoopbackStreamConditions{} );
    SW_REQUIRE_TRUE( pair._bReady );
    pair.step( 2 );
    // 엔드포인트를 거치지 않고 전송에 직접 깨진 머리를 쓴다(모르는 종류 0x7F).
    const uint8 arrWire[6] = { 0x02, 0x00, 0x00, 0x00, 0x7F, 0x00 };
    SW_EXPECT_LOG( "Stream.ClosedForError" ); // 서버 엔드포인트가 끊는 까닭을 남긴다
    (void)pair._clientTransport->send( pair._clientHandle, arrWire, 6 );
    pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listClosedReason.size() ) );
    SW_EXPECT_TRUE( serverRecord._listClosedReason[0] == StreamCloseReason::ProtocolError );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( clientRecord._listClosedReason.size() ) );
    SW_EXPECT_TRUE( clientRecord._listClosedReason[0] == StreamCloseReason::Reset );
}

/**
 * @brief [StreamEndpointTest] 받은 줄이 상한을 넘으면 읽기를 멈춘다 — poll 하지 않는 동안 보낸 쪽 줄이 쌓이고, poll 하면 다시 흐른다
 */
SW_TEST_CASE( StreamEndpointTest, PendingReceiveCapPausesTransportUntilPolled )
{
    StreamEndpointDesc settings;
    settings._maxPendingReceiveBytes = 4096;
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, settings, LoopbackStreamConditions{ 0, 2048 } ); // 한 pollIO 가 2 KB 씩 — 멈춤이 걸릴 틈을 준다
    SW_REQUIRE_TRUE( pair._bReady );
    pair.step( 2 );
    const vector<uint8> body( 1000, 0x42 );
    for ( int32 index = 0; index < 40; ++index )
    {
        (void)pair._client.sendMessage( pair._clientHandle, body.data(), 1000 );
    }
    for ( int32 index = 0; index < 20; ++index ) // 서버는 poll 하지 않고 전송만 돈다
    {
        (void)pair._serverTransport->pollIO( 0 );
        (void)pair._clientTransport->pollIO( 0 );
    }
    SW_EXPECT_TRUE( pair._clientTransport->getStats()._arrTotal[StreamTransportStat::SentBytes] > 0 );
    // 멈췄으면 클라이언트 쪽 보낼 줄(아직 넘겨받지 않은 바이트)이 남아 있다 — 서버가 받은 것은 상한 + 한 덩어리 근처.
    SW_EXPECT_TRUE( pair._serverTransport->getStats()._arrTotal[StreamTransportStat::ReceivedBytes] < uint64{ 40 } * 1006u );
    pair.step( 200 );
    SW_EXPECT_EQUAL( 40, static_cast<int32>( serverRecord._listMessage.size() ) );
}

/**
 * @brief [StreamEndpointTest] 빈 프레임도 받은 줄 상한에 든다 — 몸이 0 인 프레임만 몰아 보내도 읽기가 멈춘다
 * @details 고치기 전에는 셈이 본문 바이트뿐이라 빈 프레임 4000 개(24000 바이트)를 받는 동안 셈이 0 이었고, 서버가 바이트를 모두 받았다(아래 `_receivedBytes` 가 진다).
 */
SW_TEST_CASE( StreamEndpointTest, EmptyFramesCountTowardThePendingReceiveCap )
{
    constexpr int32    kFrameCount = 4000;
    StreamEndpointDesc settings;
    settings._maxPendingReceiveBytes = 4096;
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, settings, LoopbackStreamConditions{ 0, 2048 } ); // 한 pollIO 가 2 KB 씩
    SW_REQUIRE_TRUE( pair._bReady );
    pair.step( 2 );
    for ( int32 index = 0; index < kFrameCount; ++index )
    {
        (void)pair._client.sendMessage( pair._clientHandle, nullptr, 0 );
    }
    for ( int32 index = 0; index < 20; ++index ) // 서버는 poll 하지 않고 전송만 돈다 — 20 x 2 KB 면 멈추지 않을 때 다 받는다
    {
        (void)pair._serverTransport->pollIO( 0 );
        (void)pair._clientTransport->pollIO( 0 );
    }
    const uint64 wireBytes = static_cast<uint64>( kFrameCount ) * static_cast<uint64>( StreamFrameView::kHeaderSize );
    SW_EXPECT_TRUE( pair._serverTransport->getStats()._arrTotal[StreamTransportStat::ReceivedBytes] < wireBytes );
    pair.step( 400 );
    SW_EXPECT_EQUAL( kFrameCount, static_cast<int32>( serverRecord._listMessage.size() ) );
}

SW_TEST_CASE( StreamEndpointTest, PingMeasuresRoundTripAndFailedConnectStillCloses )
{
    StreamEndpointDesc settings;
    settings._pingInterval      = Duration::fromMilliseconds( 1 );
    settings._maxPingsPerSecond = 1000000; // 1 ms 간격으로 서로 핑한다 — 빈도 상한은 아래 케이스가 본다
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, settings, LoopbackStreamConditions{} );
    SW_REQUIRE_TRUE( pair._bReady );
    // 시한은 멈춘 실행을 잡는 그물이고, 판정은 왕복 시간을 잰 값이다.
    SW_EXPECT_TRUE( test::waitUntil( [&pair]()
    {
        pair.step( 1 );
        return pair._client.getRoundTripSeconds( pair._clientHandle ) >= 0.0;
    } ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( clientRecord._listMessage.size() ) ); // 핑 · 퐁은 리스너에 오지 않는다

    const StreamConnectionHandle failed = pair._client.connect( NetAddress::makeLoopback( 1 ) ); // 아무도 듣지 않는 포트
    SW_EXPECT_TRUE( failed.isValid() );
    pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( clientRecord._listClosedReason.size() ) );
    SW_EXPECT_TRUE( clientRecord._listClosedReason[0] == StreamCloseReason::ConnectFailed );
}

/**
 * @brief [StreamEndpointTest] 핑 몫(몰아서 초당 상한만큼)까지는 답하고 넘으면 ProtocolError 로 끊는다. 시각 8 바이트보다 큰 핑도 끊는다(퐁 반사 증폭)
 */
SW_TEST_CASE( StreamEndpointTest, PingFloodAndOversizedPingClose )
{
    StreamEndpointDesc settings;
    settings._pingInterval      = Duration::zero(); // 엔드포인트 스스로의 핑은 끈다 — 케이스가 보낸 핑만 센다
    settings._maxPingsPerSecond = 4;
    const uint8 arrBody[8]      = {};
    {
        StreamEndpointTestRecord serverRecord;
        StreamEndpointTestRecord clientRecord;
        test::StreamEndpointPair pair( serverRecord, clientRecord, settings, LoopbackStreamConditions{} );
        SW_REQUIRE_TRUE( pair._bReady );
        pair.step( 2 );
        for ( int32 index = 0; index < 4; ++index ) // 상한과 같은 수는 받는다
        {
            (void)pair._client.sendFrame( pair._clientHandle, StreamFrameKind::Ping, arrBody, 8 );
        }
        pair.step( 4 );
        SW_EXPECT_TRUE( serverRecord._listClosedReason.empty() );
        SW_EXPECT_LOG( "Stream.ClosedForError" );
        for ( int32 index = 0; index < 5; ++index ) // 창이 넘어갔어도 한 묶음 5 개는 상한(4)을 넘는다
        {
            (void)pair._client.sendFrame( pair._clientHandle, StreamFrameKind::Ping, arrBody, 8 );
        }
        pair.step( 4 );
        SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listClosedReason.size() ) );
        SW_EXPECT_TRUE( serverRecord._listClosedReason[0] == StreamCloseReason::ProtocolError );
    }
    {
        StreamEndpointTestRecord serverRecord;
        StreamEndpointTestRecord clientRecord;
        test::StreamEndpointPair pair( serverRecord, clientRecord, settings, LoopbackStreamConditions{} );
        SW_REQUIRE_TRUE( pair._bReady );
        pair.step( 2 );
        const uint8 arrLargeBody[9] = {};
        SW_EXPECT_LOG( "Stream.ClosedForError" );
        (void)pair._client.sendFrame( pair._clientHandle, StreamFrameKind::Ping, arrLargeBody, 9 );
        pair.step( 4 );
        SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listClosedReason.size() ) );
        SW_EXPECT_TRUE( serverRecord._listClosedReason[0] == StreamCloseReason::ProtocolError );
    }
}

/**
 * @brief [StreamEndpointTest] 퐁 없이 보낸 핑이 상한을 넘으면 IdleTimeout 으로 끊는다 — 클라이언트 전송을 돌리지 않아 핑을 받지도 답하지도 않는 상대를 만든다
 */
SW_TEST_CASE( StreamEndpointTest, OutstandingPingsCloseWithIdleTimeout )
{
    StreamEndpointDesc serverSettings;
    serverSettings._pingInterval        = Duration::fromMilliseconds( 1 );
    serverSettings._maxOutstandingPings = 3;
    StreamEndpointDesc clientSettings;
    clientSettings._pingInterval = Duration::zero();
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, clientSettings, LoopbackStreamConditions{} );
    SW_REQUIRE_TRUE( pair._bReady );
    pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listOpened.size() ) );
    SW_EXPECT_LOG( "Stream.ClosedForError" );
    // 시한은 멈춘 실행을 잡는 그물이고, 판정은 닫힘 사건이다.
    (void)test::waitUntil( [&pair, &serverRecord]()
    {
        (void)pair._serverTransport->pollIO( 0 );
        (void)pair._server.poll( serverRecord );
        return serverRecord._listClosedReason.empty() == false;
    } );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listClosedReason.size() ) );
    SW_EXPECT_TRUE( serverRecord._listClosedReason[0] == StreamCloseReason::IdleTimeout );
}

/**
 * @brief [StreamEndpointTest] 끄면 꺼내지 않은 사건도 버린다 — 다시 켠 뒤의 첫 poll 이 옛 연결의 메시지 · 닫힘을 알리지 않는다(감사 N)
 * @details 받은 줄이 남으면 다시 켠 엔드포인트가 옛 전송의 메시지를 새 전송의 것처럼 넘긴다.
 */
SW_TEST_CASE( StreamEndpointTest, ShutdownDropsUnpolledEvents )
{
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, StreamEndpointDesc{}, LoopbackStreamConditions{} );
    SW_REQUIRE_TRUE( pair._bReady );
    pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listOpened.size() ) );

    const vector<uint8> body( 16, 0x5A );
    SW_EXPECT_TRUE( pair._client.sendMessage( pair._clientHandle, body.data(), 16 ) != StreamSendResult::Closed );
    for ( int32 index = 0; index < 4; ++index ) // 서버는 poll 하지 않고 전송만 돈다 — 메시지가 받은 줄에 남는다
    {
        (void)pair._clientTransport->pollIO( 0 );
        (void)pair._serverTransport->pollIO( 0 );
    }
    pair._serverTransport->shutdown(); // 소유자가 전송을 먼저 내린다
    pair._server.shutdown();

    SW_REQUIRE_TRUE( pair._server.initialize( pair._serverTransport.get(), StreamEndpointDesc{} ) );
    SW_EXPECT_EQUAL( 0, pair._server.poll( serverRecord ) );
    SW_EXPECT_TRUE( serverRecord._listMessage.empty() );
    SW_EXPECT_TRUE( serverRecord._listClosedReason.empty() );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( serverRecord._listOpened.size() ) );
}

SW_TEST_FILE_END()

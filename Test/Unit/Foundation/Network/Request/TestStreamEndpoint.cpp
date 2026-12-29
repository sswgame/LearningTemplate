#include "pch.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/Container/vector.h"
#include "Core/Time/IClock.h"

#include "Foundation/Network/Request/StreamMessageEndpoint.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Stream/StreamTransportDesc.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Network/Request/StreamEndpointPair.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <initializer_list>

SW_TEST_FILE_BEGIN( TestStreamEndpoint )

// 스트림 엔드포인트 — 조각나 들어와도 메시지 경계 · 순서, 깨진 프레임은 ProtocolError 로 끊기, 받은 줄 상한(연결 · 전체)에서 읽기 멈춤 → poll 뒤 다시, 핑 RTT, 연결 실패도 닫힘 한 번,
// 큰 메시지 뒤 연결 버퍼 놓기, TLS(가짜 세션) 연결의 열림 시점 · close_notify · 실패

using namespace sw;

namespace
{
    /** @struct StreamMessageEndpointTestAccess @brief `StreamMessageEndpoint` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StreamMessageEndpointTestAccess
    {
        static constexpr const utf8* kGetRoundTripSeconds = "getRoundTripSeconds";

        static float64 getRoundTripSeconds( const StreamMessageEndpoint& self, StreamConnectionHandle handle ) { return test::ReflectedMethod<float64( StreamConnectionHandle )>::call( self, kGetRoundTripSeconds, handle ); }
    };

    struct StreamEndpointTestRecord final : public IStreamEndpointListener
    {
        vector<StreamConnectionHandle> _listOpened{};
        vector<vector<uint8>>          _listMessage{};
        vector<StreamFrameType>        _listType{};
        vector<StreamCloseReason>      _listClosedReason{};

        void onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)remote;
            (void)origin;
            _listOpened.push_back( handle );
        }
        void onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize ) override
        {
            (void)handle;
            _listType.push_back( type );
            _listMessage.emplace_back( pBody, pBody + bodySize );
        }
        void onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)handle;
            _listClosedReason.push_back( reason );
        }
    };

    /**
     * @brief 연결 @p listClient 마다 번호 실은 메시지 @p messageCount 개를 돌아가며 보냅니다(몸의 첫 바이트 = 연결 번호, 둘째 = 그 연결 안의 순번).
     * @details 받는 쪽은 연결을 가리지 않고 한 줄로 받으므로, 몸에 실은 번호로 연결마다의 순서를 본다(`expectOrderedPerConnection`).
     */
    void sendNumberedMessages( StreamMessageEndpoint& client, const vector<StreamConnectionHandle>& listClient, int32 messageCount, int32 bodySize )
    {
        for ( int32 messageIndex = 0; messageIndex < messageCount; ++messageIndex )
        {
            for ( size_t connectionIndex = 0; connectionIndex < listClient.size(); ++connectionIndex )
            {
                vector<uint8> body( static_cast<size_t>( bodySize ), static_cast<uint8>( connectionIndex ) );
                body[1] = static_cast<uint8>( messageIndex );
                SW_EXPECT_TRUE( IStreamTransport::isQueued( client.sendMessage( listClient[connectionIndex], body.data(), bodySize ) ) );
            }
        }
    }

    /** @brief 받은 메시지가 연결마다 보낸 순서 그대로이고 빠진 것이 없는지 봅니다. */
    void expectOrderedPerConnection( const vector<vector<uint8>>& listMessage, int32 connectionCount, int32 messageCount, int32 bodySize )
    {
        SW_REQUIRE_EQUAL( connectionCount * messageCount, static_cast<int32>( listMessage.size() ) );
        vector<int32> listNextIndex( static_cast<size_t>( connectionCount ), 0 );
        for ( const vector<uint8>& message : listMessage )
        {
            SW_REQUIRE_EQUAL( bodySize, static_cast<int32>( message.size() ) );
            SW_REQUIRE_TRUE( message[0] < connectionCount );
            int32& nextIndex = listNextIndex[message[0]];
            SW_EXPECT_EQUAL( nextIndex, static_cast<int32>( message[1] ) );
            ++nextIndex;
        }
    }

    /**
     * @brief 암호 없는 가짜 TLS 세션입니다. 레코드는 `[종류 1]` 이고 데이터만 `[길이 2][몸 ^ kMask]` 가 붙는다. 핸드셰이크는 Hello 를 한 번씩 주고받으면 끝난다.
     * @details 클라이언트는 Hello 를 받으면 Finished 를 내놓는다 — 상대가 이미 닫은 연결에서 세션이 보낼 레코드를 가진 경우를 만든다.
     */
    class FakeTLSSession final : public ITLSSession
    {
    public:
        static constexpr uint8 kHello       = 0x01;
        static constexpr uint8 kFinished    = 0x02;
        static constexpr uint8 kData        = 0x03;
        static constexpr uint8 kCloseNotify = 0x04;
        static constexpr uint8 kMask        = 0x5A;

        explicit FakeTLSSession( NetPeerRole role, TLSSessionState state = TLSSessionState::Handshaking )
            : _role{ role }
            , _state{ state }
        {
            if ( _role == NetPeerRole::Client && _state == TLSSessionState::Handshaking )
                _outBytes.push_back( kHello );
        }

        TLSSessionState getState() const override { return _state; }
        bool            feedCiphertext( const uint8* pData, int32 size ) override
        {
            _inBytes.insert( _inBytes.end(), pData, pData + size );
            size_t offset = 0;
            while ( offset < _inBytes.size() )
            {
                const uint8 type = _inBytes[offset];
                if ( type == kData )
                {
                    if ( _inBytes.size() - offset < 3 )
                        break;
                    const size_t bodySize = static_cast<size_t>( _inBytes[offset + 1] ) | static_cast<size_t>( _inBytes[offset + 2] ) << 8;
                    if ( _inBytes.size() - offset - 3 < bodySize )
                        break;
                    for ( size_t index = 0; index < bodySize; ++index )
                    {
                        _plainBytes.appendByte( static_cast<uint8>( _inBytes[offset + 3 + index] ^ kMask ) );
                    }
                    offset += 3 + bodySize;
                    continue;
                }
                ++offset;
                if ( type == kHello )
                {
                    _outBytes.push_back( _role == NetPeerRole::Server ? kHello : kFinished );
                    _state = TLSSessionState::Established;
                    if ( _pendingBytes.empty() == false )
                        appendData( _pendingBytes.data(), static_cast<int32>( _pendingBytes.size() ) );
                    _pendingBytes.secureZero();
                }
                else if ( type == kCloseNotify )
                {
                    _bPeerClosed = SW_TRUE;
                }
                else if ( type != kFinished )
                {
                    _state = TLSSessionState::Failed;
                    return false;
                }
            }
            _inBytes.erase( _inBytes.begin(), _inBytes.begin() + static_cast<ptrdiff_t>( offset ) );
            return true;
        }
        bool readPlaintext( SecretBuffer& outBytes ) override
        {
            outBytes.append( _plainBytes.data(), _plainBytes.size() );
            _plainBytes.secureZero();
            if ( _bPeerClosed == SW_TRUE )
                _state = TLSSessionState::Closed;
            return true;
        }
        bool writePlaintext( const uint8* pData, int32 size ) override
        {
            if ( _state == TLSSessionState::Handshaking )
                _pendingBytes.append( pData, static_cast<size_t>( size ) );
            else if ( _state == TLSSessionState::Established )
                appendData( pData, size );
            else
                return false;
            return true;
        }
        void takeCiphertext( vector<uint8>& outBytes ) override
        {
            outBytes.insert( outBytes.end(), _outBytes.begin(), _outBytes.end() );
            _outBytes.clear();
        }
        void close() override
        {
            _outBytes.push_back( kCloseNotify );
            _state = TLSSessionState::Closed;
        }
        const utf8* getFailureText() const override { return "fake record type"; }
        string      getNegotiatedProtocol() const override { return string(); }

    private:
        void appendData( const uint8* pData, int32 size )
        {
            _outBytes.push_back( kData );
            _outBytes.push_back( static_cast<uint8>( size & 0xFF ) );
            _outBytes.push_back( static_cast<uint8>( size >> 8 ) );
            for ( int32 index = 0; index < size; ++index )
            {
                _outBytes.push_back( static_cast<uint8>( pData[index] ^ kMask ) );
            }
        }

    private:
        vector<uint8>   _inBytes{};
        vector<uint8>   _outBytes{};
        SecretBuffer    _plainBytes{};
        SecretBuffer    _pendingBytes{};
        NetPeerRole     _role;
        TLSSessionState _state;
        uint8           _bPeerClosed{ SW_FALSE };
    };

    /** @brief `FakeTLSSession` 을 만드는 컨텍스트입니다. 처음부터 실패한 세션이나 nullptr 을 주게 할 수 있다(라이브러리가 세션을 만들지 못한 경우). */
    class FakeTLSContext final : public ITLSContext
    {
    public:
        explicit FakeTLSContext( NetPeerRole role, TLSSessionState firstState = TLSSessionState::Handshaking, uint8 bCreatesSession = SW_TRUE )
            : _role{ role }
            , _firstState{ firstState }
            , _bCreatesSession{ bCreatesSession }
        {
        }

        unique_ptr<ITLSSession> createSession() override
        {
            if ( _bCreatesSession == SW_FALSE )
                return nullptr;
            return make_unique<FakeTLSSession>( _role, _firstState );
        }

    private:
        NetPeerRole     _role;
        TLSSessionState _firstState;
        uint8           _bCreatesSession;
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
        SW_EXPECT_TRUE( serverRecord._listType[static_cast<size_t>( index )] == StreamFrameType::Message );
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
    SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&pair]()
    {
        pair.step( 1 );
        return StreamMessageEndpointTestAccess::getRoundTripSeconds( pair._client, pair._clientHandle ) >= 0.0;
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
            (void)pair._client.sendFrame( pair._clientHandle, StreamFrameType::Ping, arrBody, 8 );
        }
        pair.step( 4 );
        SW_EXPECT_TRUE( serverRecord._listClosedReason.empty() );
        SW_EXPECT_LOG( "Stream.ClosedForError" );
        for ( int32 index = 0; index < 5; ++index ) // 창이 넘어갔어도 한 묶음 5 개는 상한(4)을 넘는다
        {
            (void)pair._client.sendFrame( pair._clientHandle, StreamFrameType::Ping, arrBody, 8 );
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
        (void)pair._client.sendFrame( pair._clientHandle, StreamFrameType::Ping, arrLargeBody, 9 );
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
    (void)test::TestRunner::waitUntil( [&pair, &serverRecord]()
    {
        (void)pair._serverTransport->pollIO( 0 );
        (void)pair._server.poll( serverRecord );
        return serverRecord._listClosedReason.empty() == false;
    } );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listClosedReason.size() ) );
    SW_EXPECT_TRUE( serverRecord._listClosedReason[0] == StreamCloseReason::IdleTimeout );
}

/**
 * @brief [StreamEndpointTest] 과부하 — 연결마다의 상한에는 못 미쳐도 모든 연결의 받은 줄 합이 전체 예산을 넘으면 읽기를 멈춘다. poll 하면 연결마다 순서대로 모두 받는다
 * @details 연결 8 개가 60 KB 씩 보낸다(연결 상한 1 MiB 에는 닿지 않는다). 고치기 전에는 poll 하지 않는 동안 서버가 480 KB 를 모두 받아 쌓았다 —
 *          받은 줄이 연결 수 × 연결 상한까지 자란다. 이제는 예산(16 KiB)에 연결마다 프레임 하나와 읽기 한 번 몫을 더한 만큼에서 멈춘다.
 */
SW_TEST_CASE( StreamEndpointTest, TotalPendingBudgetBoundsTheBacklogAcrossConnections )
{
    constexpr int32    kConnectionCount = 8;
    constexpr int32    kMessageCount    = 60;
    constexpr int32    kBodySize        = 1000;
    constexpr int32    kBytesPerPoll    = 2048;
    StreamEndpointDesc serverSettings;
    serverSettings._maxPendingReceiveBytes      = 1024 * 1024;
    serverSettings._maxTotalPendingReceiveBytes = 16 * 1024;
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, StreamEndpointDesc{}, LoopbackStreamConditions{ 0, kBytesPerPoll } );
    SW_REQUIRE_TRUE( pair._bReady );
    vector<StreamConnectionHandle> listClient{ pair._clientHandle };
    while ( static_cast<int32>( listClient.size() ) < kConnectionCount )
    {
        listClient.push_back( pair._client.connect( NetAddress::makeLoopback( pair._serverTransport->getListenPort() ) ) );
    }
    pair.step( 2 );
    SW_REQUIRE_EQUAL( kConnectionCount, static_cast<int32>( serverRecord._listOpened.size() ) );
    sendNumberedMessages( pair._client, listClient, kMessageCount, kBodySize );

    // 서버는 poll 하지 않고 전송만 돈다 — 400 x 2 KB 면 멈추지 않을 때 보낸 것을 다 받는다.
    for ( int32 round = 0; round < 400; ++round )
    {
        (void)pair._serverTransport->pollIO( 0 );
        (void)pair._clientTransport->pollIO( 0 );
    }
    const uint64 receivedBytes = pair._serverTransport->getStats()._arrTotal[StreamTransportStat::ReceivedBytes];
    const uint64 backlogLimit  = static_cast<uint64>( serverSettings._maxTotalPendingReceiveBytes ) + static_cast<uint64>( 2 * kConnectionCount * kBytesPerPoll );
    SW_EXPECT_TRUE( receivedBytes > 0 );
    SW_EXPECT_TRUE( receivedBytes <= backlogLimit );
    SW_EXPECT_TRUE( serverRecord._listMessage.empty() ); // 아직 poll 하지 않았다

    pair.step( 800 );
    expectOrderedPerConnection( serverRecord._listMessage, kConnectionCount, kMessageCount, kBodySize );
    SW_EXPECT_TRUE( serverRecord._listClosedReason.empty() );
}

/**
 * @brief [StreamEndpointTest] 잘린 패킷 + 과부하 — 프레임이 1..7 바이트 조각으로 잘려 오고 전체 예산이 거듭 넘쳐도, 멈췄다 풀리기를 되풀이하며 연결마다 순서대로 모두 받는다
 * @details 예산이 넘친 때 프레임의 앞 조각만 받은 연결은 줄에 프레임이 없어 멈추지 않는다(멈추면 풀 계기가 없다). 나머지 조각이 와 프레임이 되면 멈추고,
 *          그 프레임이 poll 로 나가면 다시 읽는다. 한 연결이라도 멈춘 채 남으면 메시지 수가 모자라 진다.
 */
SW_TEST_CASE( StreamEndpointTest, TruncatedFramesUnderTotalPendingPressureStillArriveInOrder )
{
    constexpr int32    kConnectionCount = 4;
    constexpr int32    kMessageCount    = 20;
    constexpr int32    kBodySize        = 300;
    StreamEndpointDesc serverSettings;
    serverSettings._maxPendingReceiveBytes      = 1024 * 1024;
    serverSettings._maxTotalPendingReceiveBytes = 1024; // 프레임 셋이면 넘친다
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, StreamEndpointDesc{}, LoopbackStreamConditions{ 7, 512 } ); // 1..7 바이트 조각, pollIO 한 번에 512 바이트
    SW_REQUIRE_TRUE( pair._bReady );
    vector<StreamConnectionHandle> listClient{ pair._clientHandle };
    while ( static_cast<int32>( listClient.size() ) < kConnectionCount )
    {
        listClient.push_back( pair._client.connect( NetAddress::makeLoopback( pair._serverTransport->getListenPort() ) ) );
    }
    pair.step( 2 );
    SW_REQUIRE_EQUAL( kConnectionCount, static_cast<int32>( serverRecord._listOpened.size() ) );
    sendNumberedMessages( pair._client, listClient, kMessageCount, kBodySize );

    // poll 을 다섯 번에 한 번만 한다 — 그 사이 예산이 넘쳐 멈추고, poll 뒤에 풀리기를 되풀이한다.
    for ( int32 round = 0; round < 2000 && static_cast<int32>( serverRecord._listMessage.size() ) < kConnectionCount * kMessageCount; ++round )
    {
        (void)pair._serverTransport->pollIO( 0 );
        (void)pair._clientTransport->pollIO( 0 );
        if ( round % 5 == 4 )
            (void)pair._server.poll( serverRecord );
    }
    expectOrderedPerConnection( serverRecord._listMessage, kConnectionCount, kMessageCount, kBodySize );
    SW_EXPECT_TRUE( serverRecord._listClosedReason.empty() );
}

/**
 * @brief [StreamEndpointTest] 예산은 프레임마다 본다 — 한 번에 온 바이트에 프레임이 여럿 들어도 예산을 넘긴 프레임에서 멈추고, 남은 프레임은 poll 이 줄을 비우며 순서대로 잇는다
 * @details 고치기 전에는 받은 바이트를 다 자른 뒤에 한 번 보아서 첫 poll 에 20 개가 모두 나왔다.
 */
SW_TEST_CASE( StreamEndpointTest, FramesInOneReadStopAtTheTotalPendingBudget )
{
    constexpr int32    kMessageCount = 20;
    constexpr int32    kBodySize     = 1000;
    StreamEndpointDesc serverSettings;
    serverSettings._maxTotalPendingReceiveBytes = 4096; // 프레임 넷(4 x 1064)이면 넘친다
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, StreamEndpointDesc{}, LoopbackStreamConditions{} ); // 쌓인 것을 한 덩어리로 넘긴다
    SW_REQUIRE_TRUE( pair._bReady );
    pair.step( 2 );
    sendNumberedMessages( pair._client, { pair._clientHandle }, kMessageCount, kBodySize );
    (void)pair._serverTransport->pollIO( 0 );
    SW_EXPECT_EQUAL( 4, pair._server.poll( serverRecord ) );
    pair.step( 40 );
    expectOrderedPerConnection( serverRecord._listMessage, 1, kMessageCount, kBodySize );
    SW_EXPECT_TRUE( serverRecord._listClosedReason.empty() );
}

/**
 * @brief [StreamEndpointTest] 단단한 상한 — 줄이 빈 연결마다 큰 프레임 하나씩 쌓여 합이 상한에 닿으면, 그 프레임을 쌓지 않고 연결을 ReceiveOverflow 로 끊는다. 남은 연결은 계속 받는다
 * @details 프레임이 여러 조각으로 와서 다 올 때까지 해독기에 있다(받은 줄이 비어 읽기를 멈추지 않는다). 고치기 전에는 여덟 프레임이 모두 쌓여 합이 연결 수 × 프레임 크기로 자랐다.
 *          상한은 4 x ( 4096 + 64 ) = 16640 바이트라 넷까지 든다. 둘째 묶음의 넷이 모두 닿는 것이 끊긴 프레임의 예약을 되돌렸다는 증거다.
 */
SW_TEST_CASE( StreamEndpointTest, LargeFramesPastTheHardReceiveLimitCloseTheirConnections )
{
    constexpr int32    kConnectionCount = 8;
    constexpr int32    kFittingCount    = 4;
    constexpr int32    kBodySize        = 4096;
    StreamEndpointDesc serverSettings;
    serverSettings._maxFrameBodySize            = kBodySize;
    serverSettings._maxTotalPendingReceiveBytes = 1024;
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, StreamEndpointDesc{}, LoopbackStreamConditions{ 512, 0 } ); // 1..512 바이트 조각
    SW_REQUIRE_TRUE( pair._bReady );
    vector<StreamConnectionHandle> listClient{ pair._clientHandle };
    while ( static_cast<int32>( listClient.size() ) < kConnectionCount )
    {
        listClient.push_back( pair._client.connect( NetAddress::makeLoopback( pair._serverTransport->getListenPort() ) ) );
    }
    pair.step( 2 );
    SW_REQUIRE_EQUAL( kConnectionCount, static_cast<int32>( serverRecord._listOpened.size() ) );

    SW_EXPECT_LOG( "Stream.ClosedForError" );
    sendNumberedMessages( pair._client, listClient, 1, kBodySize );
    for ( int32 round = 0; round < 4; ++round ) // 서버는 poll 하지 않고 전송만 돈다
    {
        (void)pair._serverTransport->pollIO( 0 );
        (void)pair._clientTransport->pollIO( 0 );
    }
    SW_EXPECT_EQUAL( kFittingCount, pair._server.poll( serverRecord ) );
    SW_REQUIRE_EQUAL( kFittingCount, static_cast<int32>( serverRecord._listMessage.size() ) );
    SW_REQUIRE_EQUAL( kConnectionCount - kFittingCount, static_cast<int32>( serverRecord._listClosedReason.size() ) );
    for ( const StreamCloseReason reason : serverRecord._listClosedReason )
    {
        SW_EXPECT_TRUE( reason == StreamCloseReason::ReceiveOverflow );
    }

    // 살아남은 연결(몸의 첫 바이트가 연결 번호다)이 상한을 꼭 채우는 묶음을 한 번 더 보낸다.
    vector<StreamConnectionHandle> listSurvivor;
    for ( const vector<uint8>& message : serverRecord._listMessage )
    {
        SW_REQUIRE_TRUE( message[0] < kConnectionCount );
        listSurvivor.push_back( listClient[message[0]] );
    }
    serverRecord._listMessage.clear();
    sendNumberedMessages( pair._client, listSurvivor, 1, kBodySize );
    for ( int32 round = 0; round < 4; ++round )
    {
        (void)pair._serverTransport->pollIO( 0 );
        (void)pair._clientTransport->pollIO( 0 );
    }
    pair.step( 4 );
    expectOrderedPerConnection( serverRecord._listMessage, kFittingCount, 1, kBodySize );
    SW_EXPECT_EQUAL( kConnectionCount - kFittingCount, static_cast<int32>( serverRecord._listClosedReason.size() ) );
}

/**
 * @brief [StreamEndpointTest] 예산을 채운 채 끊긴 연결은 제 몫을 돌려준다 — 쌓인 프레임은 poll 로 나가고, 멈춘 채 남긴 프레임은 버리며, 다른 연결은 이어서 받는다
 */
SW_TEST_CASE( StreamEndpointTest, ConnectionClosedWhilePausedReturnsItsBudget )
{
    constexpr int32    kBodySize = 1000;
    StreamEndpointDesc serverSettings;
    serverSettings._maxTotalPendingReceiveBytes = 4096;
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, StreamEndpointDesc{}, LoopbackStreamConditions{} );
    SW_REQUIRE_TRUE( pair._bReady );
    const StreamConnectionHandle otherClient = pair._client.connect( NetAddress::makeLoopback( pair._serverTransport->getListenPort() ) );
    pair.step( 2 );
    SW_REQUIRE_EQUAL( 2, static_cast<int32>( serverRecord._listOpened.size() ) );
    sendNumberedMessages( pair._client, { pair._clientHandle }, 20, kBodySize );
    (void)pair._serverTransport->pollIO( 0 ); // 넷을 쌓고 멈춘다
    pair._client.close( pair._clientHandle, StreamCloseMode::Abort );
    (void)pair._serverTransport->pollIO( 0 );
    SW_EXPECT_EQUAL( 4, pair._server.poll( serverRecord ) );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listClosedReason.size() ) );

    serverRecord._listMessage.clear();
    sendNumberedMessages( pair._client, { otherClient }, 12, kBodySize );
    pair.step( 40 );
    expectOrderedPerConnection( serverRecord._listMessage, 1, 12, kBodySize );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( serverRecord._listClosedReason.size() ) );
}

/**
 * @brief [StreamEndpointTest] 큰 메시지 앞뒤의 작은 메시지가 그대로 닿는다 — 연결의 보낼 프레임 버퍼와 받는 해독기 버퍼가 큰 메시지 뒤에 블록을 놓고 다시 잡아도 바이트가 섞이지 않는다
 * @details 블록을 놓는 규칙 자체는 `StreamLimit::releaseScratch`(StreamConnectionStateTest) · `SecretReceiveBuffer`(SecretBufferTest)가 용량으로 본다. 여기서는 그 길을
 *          양쪽 방향으로 지난 뒤에도(조각나 온 것 포함) 메시지 경계 · 순서 · 몸이 그대로인지 본다.
 */
SW_TEST_CASE( StreamEndpointTest, MessagesAroundALargeOneArriveIntactInBothDirections )
{
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, StreamEndpointDesc{}, LoopbackStreamConditions{ 4096, 0 } ); // 1..4096 바이트 조각 — 큰 메시지가 여러 조각으로 온다
    SW_REQUIRE_TRUE( pair._bReady );
    pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listOpened.size() ) );
    const StreamConnectionHandle serverHandle = serverRecord._listOpened[0];
    const vector<uint8>          small( 100, uint8{ 0x62 } );
    const vector<uint8>          large( static_cast<size_t>( 200 * 1024 ), uint8{ 0x61 } );
    for ( const vector<uint8>* pBody : { &small, &large, &small, &large, &small } )
    {
        SW_REQUIRE_TRUE( IStreamTransport::isQueued( pair._client.sendMessage( pair._clientHandle, pBody->data(), static_cast<int32>( pBody->size() ) ) ) );
        SW_REQUIRE_TRUE( IStreamTransport::isQueued( pair._server.sendMessage( serverHandle, pBody->data(), static_cast<int32>( pBody->size() ) ) ) );
    }
    pair.step( 400 );
    for ( const StreamEndpointTestRecord* pRecord : { &serverRecord, &clientRecord } )
    {
        SW_REQUIRE_EQUAL( 5, static_cast<int32>( pRecord->_listMessage.size() ) );
        SW_EXPECT_TRUE( pRecord->_listMessage[0] == small );
        SW_EXPECT_TRUE( pRecord->_listMessage[1] == large );
        SW_EXPECT_TRUE( pRecord->_listMessage[2] == small );
        SW_EXPECT_TRUE( pRecord->_listMessage[3] == large );
        SW_EXPECT_TRUE( pRecord->_listMessage[4] == small );
    }
}

/**
 * @brief [StreamEndpointTest] 프레임과 닫힘을 넘기지 못한 채 내린 엔드포인트는 다시 띄웠을 때 지난 연결의 사건을 넘기지 않는다
 * @details 고치기 전에는 `shutdown` 이 연결 표만 비워, 다시 띄운 뒤의 첫 poll 이 옛 프레임 하나와 옛 닫힘을 새로 연 것처럼 넘겼다.
 */
SW_TEST_CASE( StreamEndpointTest, RestartedEndpointDropsEventsOfThePreviousRun )
{
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, StreamEndpointDesc{}, LoopbackStreamConditions{} );
    SW_REQUIRE_TRUE( pair._bReady );
    pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listOpened.size() ) );
    const uint8 arrBody[4]{ 1, 2, 3, 4 };
    SW_REQUIRE_TRUE( IStreamTransport::isQueued( pair._client.sendMessage( pair._clientHandle, arrBody, 4 ) ) );
    (void)pair._serverTransport->pollIO( 0 ); // 프레임이 엔드포인트의 받은 줄까지 왔다 — poll 은 하지 않는다

    pair._serverTransport->shutdown(); // 닫힘도 받은 줄에 쌓인다
    pair._server.shutdown();
    StreamTransportDesc transportSettings;
    transportSettings._ioThreadCount = 0;
    SW_REQUIRE_TRUE( pair._server.initialize( pair._serverTransport.get(), StreamEndpointDesc{} ) );
    SW_REQUIRE_TRUE( pair._serverTransport->initialize( &pair._server, transportSettings ) );
    SW_EXPECT_EQUAL( 0, pair._server.poll( serverRecord ) );
    SW_EXPECT_TRUE( serverRecord._listMessage.empty() );
    SW_EXPECT_TRUE( serverRecord._listClosedReason.empty() );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( serverRecord._listOpened.size() ) ); // 옛 열림도 다시 알리지 않는다
}

/**
 * @brief [StreamEndpointTest] TLS 연결은 핸드셰이크가 끝난 뒤에 열림을 알리고, 그 전에 보낸 메시지는 모았다가 닿는다
 */
SW_TEST_CASE( StreamEndpointTest, TLSConnectionOpensAfterTheHandshakeAndDeliversEarlyMessages )
{
    FakeTLSContext     serverContext( NetPeerRole::Server );
    FakeTLSContext     clientContext( NetPeerRole::Client );
    StreamEndpointDesc serverSettings;
    StreamEndpointDesc clientSettings;
    serverSettings._pTLSContext = &serverContext;
    clientSettings._pTLSContext = &clientContext;
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, clientSettings, LoopbackStreamConditions{ 3, 0 } ); // 1..3 바이트 조각
    SW_REQUIRE_TRUE( pair._bReady );
    pair.step( 1 ); // 전송은 열렸고 Hello 가 아직 닿지 않았다
    SW_EXPECT_TRUE( serverRecord._listOpened.empty() );
    SW_EXPECT_TRUE( clientRecord._listOpened.empty() );
    const vector<uint8> body( 200, uint8{ 0x33 } );
    SW_REQUIRE_TRUE( IStreamTransport::isQueued( pair._client.sendMessage( pair._clientHandle, body.data(), 200 ) ) );
    pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listOpened.size() ) );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( clientRecord._listOpened.size() ) );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listMessage.size() ) );
    SW_EXPECT_TRUE( serverRecord._listMessage[0] == body );
    SW_REQUIRE_TRUE( IStreamTransport::isQueued( pair._server.sendMessage( serverRecord._listOpened[0], body.data(), 200 ) ) );
    pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( clientRecord._listMessage.size() ) );
    SW_EXPECT_TRUE( clientRecord._listMessage[0] == body );
}

/**
 * @brief [StreamEndpointTest] 핸드셰이크의 끝 · 마지막 메시지 · close_notify · FIN 이 한 번에 와도 열림 → 메시지 → 닫힘을 모두 알린다
 * @details 이때 세션은 읽고 나면 벌써 `Closed` 이고, 세션이 내놓은 Finished 는 닫히는 연결이라 싣지 못한다. 둘 다 받은 프레임을 버릴 까닭이 아니다.
 */
SW_TEST_CASE( StreamEndpointTest, TLSHandshakeEndArrivingWithCloseNotifyStillDeliversTheMessage )
{
    FakeTLSContext     serverContext( NetPeerRole::Server );
    FakeTLSContext     clientContext( NetPeerRole::Client );
    StreamEndpointDesc serverSettings;
    StreamEndpointDesc clientSettings;
    serverSettings._pTLSContext = &serverContext;
    clientSettings._pTLSContext = &clientContext;
    StreamEndpointTestRecord serverRecord;
    StreamEndpointTestRecord clientRecord;
    test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, clientSettings, LoopbackStreamConditions{} );
    SW_REQUIRE_TRUE( pair._bReady );
    pair.step( 1 );
    (void)pair._serverTransport->pollIO( 0 ); // 서버가 Hello 를 받아 핸드셰이크를 끝냈다. 답은 아직 망에 있다
    (void)pair._server.poll( serverRecord );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listOpened.size() ) );
    const vector<uint8> body( 100, uint8{ 0x44 } );
    SW_REQUIRE_TRUE( IStreamTransport::isQueued( pair._server.sendMessage( serverRecord._listOpened[0], body.data(), 100 ) ) );
    pair._server.close( serverRecord._listOpened[0], StreamCloseMode::Graceful );
    pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( clientRecord._listOpened.size() ) );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( clientRecord._listMessage.size() ) );
    SW_EXPECT_TRUE( clientRecord._listMessage[0] == body );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( clientRecord._listClosedReason.size() ) );
    SW_EXPECT_TRUE( clientRecord._listClosedReason[0] == StreamCloseReason::RemoteClose );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listClosedReason.size() ) );
    SW_EXPECT_TRUE( serverRecord._listClosedReason[0] == StreamCloseReason::LocalClose );
}

/**
 * @brief [StreamEndpointTest] 세션을 만들지 못했거나(nullptr) 만들자마자 실패한 연결 · 깨진 레코드는 열림 없이 SecurityFailure 로 닫힌다(평문으로 물러서지 않는다)
 */
SW_TEST_CASE( StreamEndpointTest, TLSFailureClosesWithoutOpening )
{
    FakeTLSContext       missingContext( NetPeerRole::Server, TLSSessionState::Handshaking, SW_FALSE );
    FakeTLSContext       failedContext( NetPeerRole::Server, TLSSessionState::Failed );
    FakeTLSContext       workingContext( NetPeerRole::Server );
    FakeTLSContext* const arrContext[] = { &missingContext, &failedContext, &workingContext };
    for ( FakeTLSContext* const pContext : arrContext )
    {
        StreamEndpointDesc serverSettings;
        serverSettings._pTLSContext = pContext;
        StreamEndpointTestRecord serverRecord;
        StreamEndpointTestRecord clientRecord;
        SW_EXPECT_LOG( "Stream.ClosedForError" );
        if ( pContext == &workingContext )
            SW_EXPECT_LOG( "Stream.TLSFailed" );
        test::StreamEndpointPair pair( serverRecord, clientRecord, serverSettings, StreamEndpointDesc{}, LoopbackStreamConditions{} );
        SW_REQUIRE_TRUE( pair._bReady );
        pair.step( 1 );
        const uint8 arrWire[1] = { 0xFF }; // 가짜 세션이 모르는 레코드
        (void)pair._clientTransport->send( pair._clientHandle, arrWire, 1 );
        pair.step( 3 );
        SW_EXPECT_TRUE( serverRecord._listOpened.empty() );
        SW_REQUIRE_EQUAL( 1, static_cast<int32>( serverRecord._listClosedReason.size() ) );
        SW_EXPECT_TRUE( serverRecord._listClosedReason[0] == StreamCloseReason::SecurityFailure );
    }
}

SW_TEST_FILE_END()

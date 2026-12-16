#include "pch.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Network/Transport/WebSocketAcceptTransport.h"
#include "Foundation/Network/Transport/WebSocketProtocol.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"

SW_TEST_FILE_BEGIN( TestWebSocketAcceptTransport )

// WebSocket 수락 장식자 — 업그레이드 응답(RFC 6455 의 예시 키) · 가린 클라이언트 프레임의 몸만 위로 · 서버 보내기는 이진 프레임 · 원시 스트림은 그대로 · 잘못된 요청은 400.
// 루프백 망(I/O 스레드 없이 pollIO — 결정적)에서 "클라이언트" 는 감싸지 않은 전송이 바이트를 손으로 짠다(브라우저가 보낼 모양).

using namespace sw;

namespace
{
    class ByteRecorder final : public IStreamHandler
    {
    public:
        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            ScopedLock<mutex> lock{ _mutex };
            (void)remote;
            (void)origin;
            _listOpened.push_back( handle );
        }
        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override
        {
            ScopedLock<mutex> lock{ _mutex };
            (void)handle;
            _received.insert( _received.end(), pData, pData + size );
        }
        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            ScopedLock<mutex> lock{ _mutex };
            (void)handle;
            (void)reason;
            ++_closedCount;
        }

        int32 getOpenedCount() const
        {
            ScopedLock<mutex> lock{ _mutex };
            return static_cast<int32>( _listOpened.size() );
        }
        StreamConnectionHandle getOpened( int32 index ) const
        {
            ScopedLock<mutex> lock{ _mutex };
            return _listOpened[static_cast<size_t>( index )];
        }
        vector<uint8> copyReceived() const
        {
            ScopedLock<mutex> lock{ _mutex };
            return _received;
        }
        int32 getClosedCount() const
        {
            ScopedLock<mutex> lock{ _mutex };
            return _closedCount;
        }

    private:
        mutable mutex                  _mutex;
        vector<StreamConnectionHandle> _listOpened;
        vector<uint8>                  _received;
        int32                          _closedCount{ 0 };
    };

    struct WebSocketRig
    {
        ByteRecorder                      _serverRecorder{};
        ByteRecorder                      _clientRecorder{};
        unique_ptr<LoopbackStreamNetwork> _network{ make_unique<LoopbackStreamNetwork>( 11u ) };
        unique_ptr<IStreamTransport>      _server{};
        unique_ptr<IStreamTransport>      _client{};
        StreamConnectionHandle            _clientHandle{};

        bool start()
        {
            _server                      = make_unique<WebSocketAcceptTransport>( _network->createTransport() );
            _client                      = _network->createTransport();
            StreamTransportDesc settings = {};
            settings._ioThreadCount      = 0;
            if ( _server->initialize( &_serverRecorder, settings ) == false || _client->initialize( &_clientRecorder, settings ) == false )
                return false;
            if ( _server->listen( NetAddress::makeLoopback( 0 ) ) == false )
                return false;
            _clientHandle = _client->connect( NetAddress::makeLoopback( _server->getListenPort() ) );
            return runUntil( [this]()
            { return _serverRecorder.getOpenedCount() == 1 && _clientRecorder.getOpenedCount() == 1; } );
        }

        template <typename TPredicate>
        bool runUntil( TPredicate&& predicate )
        {
            const Deadline deadline = Deadline::after( SystemMonotonicClock::get(), Duration::fromMilliseconds( 10000 ) ); // 멈춘 실행을 잡는 그물 — 판정은 조건이다(느린 구성 · 동시 실행에도 넉넉하게)
            while ( predicate() == false )
            {
                if ( deadline.isExpired() )
                    return false;
                (void)_server->pollIO( 0 );
                (void)_client->pollIO( 0 );
            }
            return true;
        }

        void sendText( string_view text ) const { (void)_client->send( _clientHandle, reinterpret_cast<const uint8*>( text.data() ), static_cast<int32>( text.size() ) ); }

        /** @brief 브라우저가 보내는 가린 클라이언트 프레임(FIN)입니다. */
        void sendMaskedFrame( WebSocketFrameKind kind, const vector<uint8>& payload, bool bFinal = true ) const
        {
            const uint8   arrMask[4] = { 0x37, 0xFA, 0x21, 0x3D };
            vector<uint8> frame;
            frame.push_back( static_cast<uint8>( ( bFinal ? 0x80u : 0u ) | static_cast<uint8>( kind ) ) );
            SW_ASSERT( payload.size() < 126 );
            frame.push_back( static_cast<uint8>( 0x80u | payload.size() ) );
            frame.insert( frame.end(), arrMask, arrMask + 4 );
            for ( size_t index = 0; index < payload.size(); ++index )
            {
                frame.push_back( static_cast<uint8>( payload[index] ^ arrMask[index % 4] ) );
            }
            (void)_client->send( _clientHandle, frame.data(), static_cast<int32>( frame.size() ) );
        }
    };

    string toText( const vector<uint8>& bytes )
    {
        return string{ reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() };
    }

    constexpr const utf8* kUpgradeRequest = "GET /chat HTTP/1.1\r\nHost: server.example.com\r\nUpgrade: websocket\r\nConnection: keep-alive, Upgrade\r\n"
                                            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nOrigin: http://example.com\r\nSec-WebSocket-Version: 13\r\n\r\n";
} // namespace

/** @brief [WebSocketProtocolTest] 수락 키는 RFC 6455 1.3 의 예시 값이다(SHA-1 · base64 를 함께 확인). 판 · Upgrade 가 빠진 요청은 거절한다. */
SW_TEST_CASE( WebSocketProtocolTest, AcceptKeyAndUpgradeRequest )
{
    SW_EXPECT_TRUE( WebSocketProtocol::makeAcceptKey( "dGhlIHNhbXBsZSBub25jZQ==" ) == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=" );
    string clientKey;
    SW_EXPECT_TRUE( WebSocketProtocol::parseUpgradeRequest( kUpgradeRequest, clientKey ) );
    SW_EXPECT_TRUE( clientKey == "dGhlIHNhbXBsZSBub25jZQ==" );
    SW_EXPECT_FALSE( WebSocketProtocol::parseUpgradeRequest( "GET / HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n", clientKey ) );
    SW_EXPECT_FALSE( WebSocketProtocol::parseUpgradeRequest( "GET / HTTP/1.1\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n", clientKey ) );
    // Host 는 한 줄이어야 한다(RFC 6455 4.2.1 · RFC 9112 3.2). 나머지가 다 맞아도 없거나 비었거나 두 줄이면 거절한다.
    constexpr string_view kRest = "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
    for ( const string_view hostLines : { string_view{ "" }, string_view{ "Host:\r\n" }, string_view{ "Host: a.test\r\nHost: b.test\r\n" } } )
    {
        string request = "GET / HTTP/1.1\r\n";
        request.append( hostLines.data(), hostLines.size() );
        request.append( kRest.data(), kRest.size() );
        SW_EXPECT_TRUE_MSG( WebSocketProtocol::parseUpgradeRequest( request, clientKey ) == false, request.c_str() );
    }
    string withHost = "GET / HTTP/1.1\r\nHost: a.test\r\n";
    withHost.append( kRest.data(), kRest.size() );
    SW_EXPECT_TRUE( WebSocketProtocol::parseUpgradeRequest( withHost, clientKey ) ); // 음성 대조: 같은 요청에 Host 만 있으면 받는다
}

/** @brief [WebSocketProtocolTest] 해독기는 가리지 않은 클라이언트 프레임 · 조각난 제어 프레임 · 상한을 넘는 길이를 거절하고, 둘로 나뉘어 온 프레임은 기다렸다 읽는다. */
SW_TEST_CASE( WebSocketProtocolTest, DecoderRejectsMalformedFrames )
{
    WebSocketFrameView frame;
    {
        WebSocketFrameDecoder decoder;
        const uint8           arrUnmasked[] = { 0x82, 0x01, 0x41 };
        decoder.append( arrUnmasked, 3 );
        SW_EXPECT_TRUE( decoder.next( frame ) == FrameDecodeResult::Malformed );
    }
    {
        WebSocketFrameDecoder decoder;
        const uint8           arrFragmentedPing[] = { 0x09, 0x80, 0, 0, 0, 0 };
        decoder.append( arrFragmentedPing, 6 );
        SW_EXPECT_TRUE( decoder.next( frame ) == FrameDecodeResult::Malformed );
    }
    {
        WebSocketFrameDecoder decoder{ 100 };
        const uint8           arrLong[] = { 0x82, 0xFE, 0x01, 0x00 }; // 256 바이트 — 상한 100
        decoder.append( arrLong, 4 );
        SW_EXPECT_TRUE( decoder.next( frame ) == FrameDecodeResult::Malformed );
    }
    {
        WebSocketFrameDecoder decoder;
        const uint8           arrMasked[] = { 0x82, 0x82, 1, 2, 3, 4, static_cast<uint8>( 'h' ^ 1 ), static_cast<uint8>( 'i' ^ 2 ) };
        decoder.append( arrMasked, 5 );
        SW_EXPECT_TRUE( decoder.next( frame ) == FrameDecodeResult::NeedMore );
        decoder.append( arrMasked + 5, 3 );
        SW_REQUIRE_TRUE( decoder.next( frame ) == FrameDecodeResult::Frame );
        SW_EXPECT_EQUAL( 2, frame._payloadSize );
        SW_EXPECT_TRUE( frame._pPayload[0] == 'h' && frame._pPayload[1] == 'i' );
    }
}

/**
 * @brief [WebSocketProtocolTest] 한 번에 온 여러 프레임을 차례로 읽고, 앞 프레임을 읽은 뒤 반쪽만 남은 프레임은 한 바이트씩 더 받아도 그대로 이어 읽는다.
 *        읽은 앞부분을 덜어 내는 시점(받기마다가 아니라 절반을 넘을 때)이 바뀌어도 몸이 어긋나지 않는지 본다.
 */
SW_TEST_CASE( WebSocketProtocolTest, DecoderReadsManyFramesAndTrickle )
{
    const uint8   arrMask[4] = { 0x11, 0x22, 0x33, 0x44 };
    vector<uint8> stream;
    for ( uint8 value = 0; value < 6; ++value )
    {
        stream.push_back( static_cast<uint8>( 0x82 ) );
        stream.push_back( static_cast<uint8>( 0x80 | 3 ) );
        stream.insert( stream.end(), arrMask, arrMask + 4 );
        for ( uint8 index = 0; index < 3; ++index )
        {
            stream.push_back( static_cast<uint8>( ( value * 10 + index ) ^ arrMask[index] ) );
        }
    }
    static constexpr size_t kFrameSize = 9;
    WebSocketFrameDecoder   decoder;
    WebSocketFrameView      frame;
    // 앞 세 프레임 + 넷째 프레임의 머리 두 바이트를 한 번에 준다.
    const size_t firstChunk = kFrameSize * 3 + 2;
    decoder.append( stream.data(), static_cast<int32>( firstChunk ) );
    for ( uint8 value = 0; value < 3; ++value )
    {
        SW_REQUIRE_TRUE( decoder.next( frame ) == FrameDecodeResult::Frame );
        SW_REQUIRE_EQUAL( 3, frame._payloadSize );
        SW_EXPECT_TRUE( frame._pPayload[0] == value * 10 && frame._pPayload[2] == value * 10 + 2 );
    }
    SW_EXPECT_TRUE( decoder.next( frame ) == FrameDecodeResult::NeedMore );
    // 나머지는 한 바이트씩 — 프레임이 끝나는 바이트에서만 Frame 이다.
    uint8 expectedValue = 3;
    for ( size_t offset = firstChunk; offset < stream.size(); ++offset )
    {
        decoder.append( stream.data() + offset, 1 );
        const FrameDecodeResult result = decoder.next( frame );
        if ( ( offset + 1 ) % kFrameSize != 0 )
        {
            SW_EXPECT_TRUE( result == FrameDecodeResult::NeedMore );
            continue;
        }
        SW_REQUIRE_TRUE( result == FrameDecodeResult::Frame );
        SW_EXPECT_TRUE( frame._pPayload[0] == expectedValue * 10 && frame._pPayload[1] == expectedValue * 10 + 1 && frame._pPayload[2] == expectedValue * 10 + 2 );
        ++expectedValue;
    }
    SW_EXPECT_EQUAL( 6, static_cast<int32>( expectedValue ) );
}

/** @brief [WebSocketProtocolTest] 서버 프레임 머리의 길이는 125 까지 한 바이트, 65535 까지 126 + 16 비트, 그 위는 127 + 64 비트(네트워크 순서)다(RFC 6455 5.2). */
SW_TEST_CASE( WebSocketProtocolTest, AppendFrameWritesExtendedLengths )
{
    const vector<uint8> payload( 70000, static_cast<uint8>( 0x5A ) );
    SecretBuffer        frame;
    WebSocketProtocol::appendFrame( frame, WebSocketFrameKind::Binary, payload.data(), 200 );
    SW_REQUIRE_EQUAL( size_t( 4 + 200 ), frame.size() );
    SW_EXPECT_TRUE( frame.data()[0] == 0x82 && frame.data()[1] == 126 && frame.data()[2] == 0x00 && frame.data()[3] == 0xC8 );
    frame.secureZero();
    WebSocketProtocol::appendFrame( frame, WebSocketFrameKind::Binary, payload.data(), 70000 );
    SW_REQUIRE_EQUAL( size_t( 10 + 70000 ), frame.size() );
    const uint8 arrExpectedHead[10] = { 0x82, 127, 0, 0, 0, 0, 0, 0x01, 0x11, 0x70 };
    SW_EXPECT_TRUE( Memory::compare( frame.data(), arrExpectedHead, sizeof( arrExpectedHead ) ) == 0 );
    SW_EXPECT_TRUE( frame.data()[10] == 0x5A && frame.data()[frame.size() - 1] == 0x5A );
}

/**
 * @brief [WebSocketBenchTest] 서버 프레임 1 만 개 쓰기(재사용 버퍼에 `appendFrame`)와 가린 클라이언트 프레임 1 만 개 읽기(조각 4 개씩 나눠 `append` · `next`)의 비용입니다. 값을 로그(`WebSocketBenchTest.FrameCodecCost`)로 남긴다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=WebSocketBenchTest.*` 5 번, 중앙값. 값은 프레임 1000 개의 ns 다.
 */
SW_TEST_CASE( WebSocketBenchTest, FrameCodecCost, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr int32 kFrameCount   = 10000;
    static constexpr int32 kRoundCount   = 20;
    static constexpr int32 kPayloadSize  = 64;
    static constexpr int32 kChunkPerSend = 4;
    vector<uint8>          payload( static_cast<size_t>( kPayloadSize ), static_cast<uint8>( 0x5A ) );
    uint64                 checksum = 0;

    // 보내기마다 새 버퍼(옛 `sendFrameLocked`)와 연결의 재사용 버퍼(지금 — 보낸 뒤 지운다)를 같은 실행에서 견준다.
    const Stopwatch freshWatch;
    for ( int32 round = 0; round < kRoundCount; ++round )
    {
        for ( int32 index = 0; index < kFrameCount; ++index )
        {
            SecretBuffer fresh;
            WebSocketProtocol::appendFrame( fresh, WebSocketFrameKind::Binary, payload.data(), kPayloadSize );
            checksum += fresh.size();
        }
    }
    const int64     freshNanos = freshWatch.getElapsed().toNanoseconds();
    SecretBuffer    frame;
    const Stopwatch reusedWatch;
    for ( int32 round = 0; round < kRoundCount; ++round )
    {
        for ( int32 index = 0; index < kFrameCount; ++index )
        {
            WebSocketProtocol::appendFrame( frame, WebSocketFrameKind::Binary, payload.data(), kPayloadSize );
            checksum += frame.size();
            frame.secureZero();
        }
    }
    const int64 reusedNanos = reusedWatch.getElapsed().toNanoseconds();

    const uint8   arrMask[4] = { 0x37, 0xFA, 0x21, 0x3D };
    vector<uint8> stream;
    for ( int32 index = 0; index < kFrameCount; ++index )
    {
        stream.push_back( static_cast<uint8>( 0x82 ) );
        stream.push_back( static_cast<uint8>( 0x80u | kPayloadSize ) );
        stream.insert( stream.end(), arrMask, arrMask + 4 );
        for ( int32 byte = 0; byte < kPayloadSize; ++byte )
        {
            stream.push_back( static_cast<uint8>( payload[static_cast<size_t>( byte )] ^ arrMask[byte % 4] ) );
        }
    }
    const int32     frameBytes = 2 + 4 + kPayloadSize;
    const int32     chunkBytes = frameBytes * kChunkPerSend + frameBytes / 2; // 받기 한 번이 프레임 경계에서 끝나지 않게 반쪽을 걸친다
    const Stopwatch decodeWatch;
    for ( int32 round = 0; round < kRoundCount; ++round )
    {
        WebSocketFrameDecoder decoder;
        WebSocketFrameView    view;
        for ( size_t offset = 0; offset < stream.size(); offset += static_cast<size_t>( chunkBytes ) )
        {
            const size_t remaining = stream.size() - offset;
            decoder.append( stream.data() + offset, static_cast<int32>( remaining < static_cast<size_t>( chunkBytes ) ? remaining : static_cast<size_t>( chunkBytes ) ) );
            while ( decoder.next( view ) == FrameDecodeResult::Frame )
            {
                checksum += static_cast<uint64>( view._payloadSize );
            }
        }
    }
    const uint64 opCount = static_cast<uint64>( kFrameCount ) * kRoundCount;
    SW_LOG_INFO_ID( "WebSocketBenchTest.FrameCodecCost", "WebSocket frame: encode fresh vector %# / reused buffer %# / decode %# ns per 1000 frames (checksum %#)",
                    freshNanos * 1000 / static_cast<int64>( opCount ), reusedNanos * 1000 / static_cast<int64>( opCount ),
                    decodeWatch.getElapsed().toNanoseconds() * 1000 / static_cast<int64>( opCount ), checksum );
    SW_EXPECT_EQUAL( checksum, opCount * static_cast<uint64>( ( 2 + kPayloadSize ) * 2 + kPayloadSize ) );
}

/**
 * @brief [WebSocketAcceptTransportTest] 업그레이드한 연결: 위 층은 수락 때 열림을 받고, 업그레이드 전에 보낸 것은 101 뒤 이진 프레임으로 나가며,
 *        가린 이진 · 이어 붙임 프레임의 몸만 순서대로 올라오고, Ping 에는 Pong 으로 답한다.
 */
SW_TEST_CASE( WebSocketAcceptTransportTest, UpgradesAndUnwrapsFrames )
{
    WebSocketRig rig;
    SW_REQUIRE_TRUE( rig.start() );
    const StreamConnectionHandle serverHandle = rig._serverRecorder.getOpened( 0 );
    const uint8                  arrEarly[]   = { 'o', 'k' };
    SW_EXPECT_TRUE( rig._server->send( serverHandle, arrEarly, 2 ) == StreamSendResult::Queued ); // 갈래가 정해지기 전 — 쌓아 둔다

    rig.sendText( kUpgradeRequest );
    rig.sendMaskedFrame( WebSocketFrameKind::Binary, { 1, 2, 3 }, false );
    rig.sendMaskedFrame( WebSocketFrameKind::Continuation, { 4, 5 } );
    rig.sendMaskedFrame( WebSocketFrameKind::Ping, { 9 } );
    SW_REQUIRE_TRUE( rig.runUntil( [&]()
    { return rig._serverRecorder.copyReceived().size() == 5; } ) );
    SW_EXPECT_TRUE( rig._serverRecorder.copyReceived() == ( vector<uint8>{ 1, 2, 3, 4, 5 } ) );

    SecretBuffer expectedBytes;
    expectedBytes.append( WebSocketProtocol::makeUpgradeResponse( "dGhlIHNhbXBsZSBub25jZQ==" ) );
    WebSocketProtocol::appendFrame( expectedBytes, WebSocketFrameKind::Binary, arrEarly, 2 );
    const uint8 arrPing[] = { 9 };
    WebSocketProtocol::appendFrame( expectedBytes, WebSocketFrameKind::Pong, arrPing, 1 );
    const vector<uint8> expected( expectedBytes.data(), expectedBytes.data() + expectedBytes.size() );
    SW_REQUIRE_TRUE( rig.runUntil( [&]()
    { return rig._clientRecorder.copyReceived().size() >= expected.size(); } ) );
    SW_EXPECT_TRUE( rig._clientRecorder.copyReceived() == expected );
    SW_EXPECT_TRUE( toText( rig._clientRecorder.copyReceived() ).find( "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=" ) != string::npos );
    rig._client->shutdown();
    rig._server->shutdown();
}

/** @brief [WebSocketAcceptTransportTest] `GET ` 으로 시작하지 않는 연결은 원시 스트림이다 — 받은 바이트 · 쌓아 둔 보내기가 그대로 지난다. */
SW_TEST_CASE( WebSocketAcceptTransportTest, RawStreamPassesThrough )
{
    WebSocketRig rig;
    SW_REQUIRE_TRUE( rig.start() );
    const StreamConnectionHandle serverHandle = rig._serverRecorder.getOpened( 0 );
    const uint8                  arrEarly[]   = { 7, 8 };
    SW_EXPECT_TRUE( rig._server->send( serverHandle, arrEarly, 2 ) == StreamSendResult::Queued );
    rig.sendText( "GX" ); // 첫 글자는 같아도 둘째에서 갈린다
    SW_REQUIRE_TRUE( rig.runUntil( [&]()
    { return rig._serverRecorder.copyReceived().size() == 2 && rig._clientRecorder.copyReceived().size() == 2; } ) );
    SW_EXPECT_TRUE( toText( rig._serverRecorder.copyReceived() ) == "GX" );
    SW_EXPECT_TRUE( rig._clientRecorder.copyReceived() == ( vector<uint8>{ 7, 8 } ) );
    rig._client->shutdown();
    rig._server->shutdown();
}

/** @brief [WebSocketAcceptTransportTest] 키 · 판이 없는 업그레이드 요청은 400 으로 답하고 닫는다 — 위 층은 아무 바이트도 받지 않는다. */
SW_TEST_CASE( WebSocketAcceptTransportTest, RejectsBadUpgrade )
{
    WebSocketRig rig;
    SW_REQUIRE_TRUE( rig.start() );
    rig.sendText( "GET / HTTP/1.1\r\nUpgrade: websocket\r\n\r\n" );
    SW_REQUIRE_TRUE( rig.runUntil( [&]()
    { return rig._serverRecorder.getClosedCount() == 1 && rig._clientRecorder.getClosedCount() == 1; } ) );
    SW_EXPECT_TRUE( rig._serverRecorder.copyReceived().empty() );
    SW_EXPECT_TRUE( toText( rig._clientRecorder.copyReceived() ).find( "400 Bad Request" ) != string::npos );
}

/**
 * @brief [WebSocketAcceptTransportTest] 거절한 연결은 받기를 멈춘다 — 위 층의 보내기는 쌓지 않고 Closed 이고, 거절 뒤에도 보내는 상대는 끊는다
 * @details 고치기 전에는 거절해도 갈래가 Handshake 로 남아 위 층의 보내기가 Queued 로 쌓였고(아무도 흘리지 않는다), 뒤에 오는 바이트를 머리 줄에 계속 붙였다.
 */
SW_TEST_CASE( WebSocketAcceptTransportTest, RejectedConnectionStopsReceivingAndSending )
{
    WebSocketRig rig;
    SW_REQUIRE_TRUE( rig.start() );
    const StreamConnectionHandle serverHandle = rig._serverRecorder.getOpened( 0 );
    rig.sendText( "GET / HTTP/1.1\r\nUpgrade: websocket\r\n\r\n" );
    for ( int32 index = 0; index < 4; ++index ) // 서버만 돌린다 — 거절은 했고 닫힘은 클라이언트가 FIN 을 주고받아야 끝난다
    {
        (void)rig._server->pollIO( 0 );
    }
    const uint8 arrLate[] = { 1, 2 };
    SW_EXPECT_TRUE( rig._server->send( serverHandle, arrLate, 2 ) == StreamSendResult::Closed );
    rig.sendText( "more bytes after the rejection" );
    SW_REQUIRE_TRUE( rig.runUntil( [&]()
    { return rig._serverRecorder.getClosedCount() == 1 && rig._clientRecorder.getClosedCount() == 1; } ) );
    SW_EXPECT_TRUE( rig._serverRecorder.copyReceived().empty() );
}

/**
 * @brief [WebSocketAcceptTransportTest] Ping 을 몫(몰아서 4 번)보다 많이 몰아 보내면 끊는다 — 몫 안의 Ping 은 Pong 으로 답한다
 * @details 고치기 전에는 Ping 마다 Pong 을 되돌려 끊지 않았다(서버 닫힘 수가 0 이라 `runUntil` 이 시한에 진다).
 */
SW_TEST_CASE( WebSocketAcceptTransportTest, PingFloodCloses )
{
    WebSocketRig rig;
    SW_REQUIRE_TRUE( rig.start() );
    rig.sendText( kUpgradeRequest );
    for ( int32 index = 0; index < 20; ++index )
    {
        rig.sendMaskedFrame( WebSocketFrameKind::Ping, { static_cast<uint8>( index ) } );
    }
    SW_REQUIRE_TRUE( rig.runUntil( [&]()
    { return rig._serverRecorder.getClosedCount() == 1; } ) );
    rig._client->shutdown();
    rig._server->shutdown();
}

SW_TEST_FILE_END()

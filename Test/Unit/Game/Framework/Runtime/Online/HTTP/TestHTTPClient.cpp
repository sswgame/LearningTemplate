// HTTPClientTest — 응답을 기다리는 `waitForProgress` 는 쌓인 응답에 바로 돌아오고, 가장 가까운 요청 시한을 넘겨 잠들지 않는다. 핸드셰이크에 답하지 않는 상대의 연결을 버리고 다음 요청이 새 연결을 맺는다.
// HTTP/2 연결(`h2` 를 협상한 연결)의 요청 부호화와 제어 프레임 상한도 여기서 본다. 시계는 가짜(`ManualClock`)이고 전송은 루프백 망이다. 깨우지 못하는 결함이면 긴 대기가 케이스 시한에 걸린다(nogpu).
#include "pch.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/IClock.h"

#include "Engine/Network/HTTP/HTTPServer.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Engine/Network/HTTP/HTTPClient.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Stream/StreamTransportDesc.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Network/Transport/Stream/StreamTransportPair.h"
#include "Unit/Engine/Network/HTTP/HTTPClientTestAccess.h"

SW_TEST_FILE_BEGIN( TestHTTPClient )

using namespace sw;

namespace
{
    constexpr Duration kLongWait = Duration::fromSeconds( 3600 ); ///< 사건이나 시한이 깨우지 않으면 케이스 시한에 걸리는 길이

    /** @brief 서버 처리기입니다. 케이스가 서버의 `update` 를 돌리지 않으므로 불리지 않고, 요청은 끝나지 않은 채 남는다. */
    void answerOk( const HTTPServerRequest&, HTTPServerResponse& outResponse )
    {
        outResponse._statusCode = HTTPConstant::kStatusOk;
    }

    /** @brief 연결은 받지만 아무 답도 하지 않는 서버입니다. */
    class SilentServer final : public IStreamHandler
    {
    public:
        static constexpr uint16 kPort = 8443;

        unique_ptr<IStreamTransport> _transport{};
        int32                        _openedCount{ 0 };
        int32                        _closedCount{ 0 };

        void start( LoopbackStreamNetwork& network ) { test::StreamTransportTestUtil::listenLoopback( network, *this, kPort, _transport ); }

        void onStreamOpened( StreamConnectionHandle /*handle*/, const NetAddress& /*remote*/, StreamOpenOrigin /*origin*/ ) override { ++_openedCount; }
        void onStreamReceived( StreamConnectionHandle /*handle*/, const uint8* /*pData*/, int32 /*size*/ ) override {}
        void onStreamClosed( StreamConnectionHandle /*handle*/, StreamCloseReason /*reason*/ ) override { ++_closedCount; }
    };

    /** @brief 온라인 서버 설정 파일이 주는 HTTP/2 연결 상한입니다. */
    HTTP2ConnectionDesc makeConnectionSettings( int32 maxControlRepliesPerSecond )
    {
        HTTP2ConnectionDesc settings;
        settings._maxControlRepliesPerSecond = maxControlRepliesPerSecond;
        return settings;
    }

    /** @brief 본문 없이 프레임 머리 하나를 씁니다(CONTINUATION 처럼 쓰는 함수가 없는 꼴). */
    void appendFrameHeader( HTTP2FrameType type, uint8 flags, uint32 streamID, uint32 length, SecretBuffer& outBytes )
    {
        HTTP2FrameHeader header;
        header._length   = length;
        header._type     = static_cast<uint8>( type );
        header._flags    = flags;
        header._streamID = streamID;
        SW_EXPECT_TRUE( HTTP2FrameHeader::writeHeader( header, outBytes ) );
    }
} // namespace

/** @brief [HTTPClientTest] 쌓인 응답이 있으면 바로 돌아오고, 시한이 지난 요청은 1 ms 안에 깨어 `update` 가 전송 실패로 끝낸다 */
SW_TEST_CASE( HTTPClientTest, WaitForProgressWakesOnResponseAndDeadline )
{
    LoopbackStreamNetwork network{ 7u };
    ManualClock           clock{ MonotonicMilliseconds{ 0 } };
    HTTPServer            server{ clock };
    HTTPClient            client{ clock };
    StreamTransportDesc   transportSettings;
    transportSettings._ioThreadCount = 0;
    HTTPServer::Desc serverSettings;
    serverSettings._requestTimeout = Duration::fromSeconds( 60 );
    SW_REQUIRE_TRUE( server.initialize( network.createTransport(), transportSettings, serverSettings, SW_DELEGATE_FUNCTION( HTTPRequestFunction, &answerOk ) ) );
    SW_REQUIRE_TRUE( client.initialize( network.createTransport(), transportSettings, HTTPClientDesc{}, HTTP2ConnectionDesc::makeGameClient() ) );

    vector<HTTPClientResponse> listResponse;
    (void)client.submitRequest( HTTPClientRequest{} ); // 주소가 없어 바로 실패가 쌓인다
    client.waitForProgress( kLongWait );
    SW_EXPECT_EQUAL( 1, client.pollResponses( listResponse ) );

    HTTPClientRequest                       request;
    StringBuilder<constant::buffer::kMax64> url;
    url.appendFormat( "http://127.0.0.1:%#/never", static_cast<int32>( server.getListenPort() ) );
    request._url     = SecureURL::parseFromConfig( url.view() ).value();
    request._timeout = Duration::fromMilliseconds( 5 );
    (void)client.submitRequest( request );
    clock.advance( Duration::fromMilliseconds( 10 ) );
    client.waitForProgress( kLongWait );
    client.update();
    listResponse.clear();
    SW_REQUIRE_EQUAL( 1, client.pollResponses( listResponse ) );
    SW_EXPECT_TRUE( listResponse[0].getType() == HTTPResponseType::TransportFailed );

    client.shutdown();
    server.shutdown();
}

/** @brief [HTTPClientTest] 전송의 보낼 줄 상한(4 MiB)보다 큰 본문도 줄이 비는 만큼 나눠 실어 끝까지 간다. 크래시 덤프 묶음이 수십 MB 다 */
SW_TEST_CASE( HTTPClientTest, BodyOverTheSendQueueLimitIsSentInSlices )
{
    LoopbackStreamNetwork network{ 7u };
    ManualClock           clock{ MonotonicMilliseconds{ 0 } };
    HTTPServer            server{ clock };
    HTTPClient            client{ clock };
    StreamTransportDesc   transportSettings;
    transportSettings._ioThreadCount = 0;
    const int32    bodyBytes         = transportSettings._maxQueuedSendBytes * 2 + 1;
    HTTPServer::Desc serverSettings;
    serverSettings._maxRequestBodyBytes = bodyBytes;
    serverSettings._requestTimeout      = Duration::fromSeconds( 60 );
    SW_REQUIRE_TRUE( server.initialize( network.createTransport(), transportSettings, serverSettings, SW_DELEGATE_FUNCTION( HTTPRequestFunction, &answerOk ) ) );
    SW_REQUIRE_TRUE( client.initialize( network.createTransport(), transportSettings, HTTPClientDesc{}, HTTP2ConnectionDesc::makeGameClient() ) );

    HTTPClientRequest                       request;
    StringBuilder<constant::buffer::kMax64> url;
    url.appendFormat( "http://127.0.0.1:%#/crash", static_cast<int32>( server.getListenPort() ) );
    request._method = HTTPMethod::Post;
    request._url    = SecureURL::parseFromConfig( url.view() ).value();
    (void)request._bodyBytes.resetForWrite( static_cast<size_t>( bodyBytes ) );
    (void)client.submitRequest( request );

    vector<HTTPClientResponse> listResponse;
    for ( int32 turn = 0; turn < 1000 && listResponse.empty(); ++turn ) // 시계는 서 있다 — 이어 싣지 못하면 응답 없이 끝난다
    {
        client.update();
        server.update();
        (void)client.pollResponses( listResponse );
    }
    SW_REQUIRE_EQUAL( size_t{ 1 }, listResponse.size() );
    SW_EXPECT_TRUE( listResponse[0].isSuccess() );

    client.shutdown();
    server.shutdown();
}

/** @brief [HTTPClientTest] 이름 해석을 기다리는 요청도 동시 상한에 든다.상한 1 에서 이름 호스트 요청 둘을 맡기면 둘째는 바로 전송 실패다 */
SW_TEST_CASE( HTTPClientTest, ConcurrencyLimitCountsResolvingRequests )
{
    LoopbackStreamNetwork network{ 7u };
    ManualClock           clock{ MonotonicMilliseconds{ 0 } };
    HTTPClient            client{ clock };
    StreamTransportDesc   transportSettings;
    transportSettings._ioThreadCount = 0;
    HTTPClientDesc settings;
    settings._maxConcurrentRequests = 1;
    SW_REQUIRE_TRUE( client.initialize( network.createTransport(), transportSettings, settings, HTTP2ConnectionDesc::makeGameClient() ) );

    // `localhost` 는 숫자 주소가 아니라 해석 줄에 선다. `update` 를 부르지 않으므로 해석이 끝나도 줄에 남는다.
    HTTPClientRequest request;
    request._url = SecureURL::parseFromConfig( "http://localhost:9/a" ).value();
    (void)client.submitRequest( request );
    (void)client.submitRequest( request );

    vector<HTTPClientResponse> listResponse;
    SW_REQUIRE_EQUAL( 1, client.pollResponses( listResponse ) );
    SW_EXPECT_TRUE( listResponse[0].getType() == HTTPResponseType::TransportFailed );
    SW_EXPECT_EQUAL( 1, HTTPClientTestAccess::getPendingCount( client ) );

    client.shutdown();
}

/** @brief [HTTPClientTest] 제어 프레임 상한이 빠진 설정으로는 서지 않는다. 어느 `https://` 연결이든 HTTP/2 가 될 수 있어 상한 없이 열 수 없다 */
SW_TEST_CASE( HTTPClientTest, InitializeNeedsControlReplyLimit )
{
    LoopbackStreamNetwork network{ 7u };
    ManualClock           clock{ MonotonicMilliseconds{ 0 } };
    HTTPClient            client{ clock };
    StreamTransportDesc   transportSettings;
    transportSettings._ioThreadCount = 0;
    SW_EXPECT_LOG( "HTTPClient.MissingControlReplyLimit" );
    SW_EXPECT_FALSE( client.initialize( network.createTransport(), transportSettings, HTTPClientDesc{}, HTTP2ConnectionDesc{} ) );
}

/** @brief [HTTPClientTest] HTTP/2 만 받는 요청은 평문 주소로 보내지 않는다. 개발 빌드의 루프백도 ALPN 이 없어 `h2` 가 서지 않는다 */
SW_TEST_CASE( HTTPClientTest, RequireHTTP2RefusesPlainURL )
{
    LoopbackStreamNetwork network{ 7u };
    ManualClock           clock{ MonotonicMilliseconds{ 0 } };
    HTTPClient            client{ clock };
    StreamTransportDesc   transportSettings;
    transportSettings._ioThreadCount = 0;
    SW_REQUIRE_TRUE( client.initialize( network.createTransport(), transportSettings, HTTPClientDesc{}, HTTP2ConnectionDesc::makeGameClient() ) );

    HTTPClientRequest request;
    request._url          = SecureURL::parseFromConfig( "http://127.0.0.1:1112/push" ).value();
    request._protocolMode = HTTPProtocolMode::RequireHTTP2;
    (void)client.submitRequest( request );
    vector<HTTPClientResponse> listResponse;
    SW_REQUIRE_EQUAL( 1, client.pollResponses( listResponse ) );
    SW_EXPECT_TRUE( listResponse[0].getType() == HTTPResponseType::TransportFailed );
    SW_EXPECT_EQUAL( 0, HTTPClientTestAccess::getSessionCount( client ) );
    client.shutdown();
}

/**
 * @brief [HTTPClientTest] 핸드셰이크에 답하지 않는 연결은 기다리던 요청이 시한을 넘기면 닫히고, 다음 요청은 새 연결을 맺는다(결함: 멎은 연결이 남아 그 호스트의 뒤 요청이 모두 같은 연결에서 시한을 넘겼다)
 */
SW_TEST_CASE( HTTPClientTest, StalledHandshakeIsDroppedAfterItsRequestsTimeOut )
{
    INetSecurityProvider* const pSecurity = GameInstanceSubsystem::findSubsystem<INetSecurityProvider>();
    if ( pSecurity == nullptr )
        SW_TEST_SKIP( "no INetSecurityProvider in this run - the TLS handshake is not reached" );
    LoopbackStreamNetwork network;
    ManualClock           clock{ MonotonicMilliseconds{ 1000 } };
    SilentServer          server;
    server.start( network );
    // 실제 클라이언트 컨텍스트다. 서버가 답하지 않아 핸드셰이크가 ClientHello 에서 멈춘다.
    TLSContextDesc tlsSettings;
    SecretBuffer   privateKeyPEM;
    tlsSettings._role = NetPeerRole::Client;
    SW_REQUIRE_TRUE( pSecurity->tryMakeSelfSignedCertificate( "localhost", 1, tlsSettings._trustPEM, privateKeyPEM ) );
    expected<unique_ptr<ITLSContext>> tlsContext = pSecurity->createTLSContext( tlsSettings );
    SW_REQUIRE_TRUE( tlsContext.has_value() );
    HTTPClient          client{ clock };
    StreamTransportDesc settings;
    settings._ioThreadCount = 0;
    SW_REQUIRE_TRUE( client.initialize( network.createTransport(), settings, HTTPClientDesc{}, makeConnectionSettings( 32 ) ) );
    client.registerTLSContext( "127.0.0.1", tlsContext.value().get() );
    const auto poll = [&client, &server]()
    {
        for ( int32 round = 0; round < 4; ++round )
        {
            client.update();
            (void)server._transport->pollIO( 0 );
        }
    };

    HTTPClientRequest request;
    request._url         = SecureURL::parse( "https://127.0.0.1:8443/push" ).value();
    request._timeout     = sw::Duration::fromMilliseconds( 100 );
    const uint64 firstID = client.submitRequest( request );
    poll();
    SW_EXPECT_EQUAL( 1, server._openedCount );
    SW_EXPECT_EQUAL( 1, HTTPClientTestAccess::getPendingCount( client ) );

    clock.advance( sw::Duration::fromMilliseconds( 101 ) );
    poll();
    vector<HTTPClientResponse> listResponse;
    SW_REQUIRE_EQUAL( 1, client.pollResponses( listResponse ) );
    SW_EXPECT_EQUAL( firstID, listResponse[0]._requestID );
    SW_EXPECT_TRUE( listResponse[0].getType() == HTTPResponseType::TransportFailed );
    SW_EXPECT_EQUAL( 0, HTTPClientTestAccess::getSessionCount( client ) );
    SW_EXPECT_EQUAL( 1, server._closedCount );

    (void)client.submitRequest( request );
    poll();
    SW_EXPECT_EQUAL( 2, server._openedCount );
    client.shutdown();
    server._transport->shutdown();
}

/** @brief [HTTPClientTest] HTTP/2 요청은 맡을 때 HPACK 헤더 블록과 본문으로 쓰인다(이름은 소문자, 연결 머리는 빠지고 content-length 가 붙는다). 이름이 빈 머리는 쓰지 않는다 */
SW_TEST_CASE( HTTPClientTest, RequestIsEncodedBeforeItWaitsForTheConnection )
{
    HTTPClientRequest request;
    request._method = HTTPMethod::Post;
    request._url    = SecureURL::parse( "https://127.0.0.1:8443/3/device/abc" ).value();
    request._listHeader.push_back( HTTPHeader{ "Authorization", "bearer test-token" } );
    request._listHeader.push_back( HTTPHeader{ "Connection", "close" } );
    request._bodyBytes.append( "{}" );
    HTTP2EncodedRequest encoded;
    SW_REQUIRE_TRUE( HTTP2Connection::encodeRequest( request, request._url.getAddress(), encoded ) );
    SW_EXPECT_TRUE( encoded._bodyBytes.view() == "{}" );

    HPACKDecoder       decoder;
    vector<HTTPHeader> listHeader;
    SW_REQUIRE_TRUE( decoder.decode( encoded._listHeaderBlock.data(), encoded._listHeaderBlock.size(), listHeader ).has_value() );
    const HTTPHeader* const pAuthorization = HTTPHeader::find( listHeader, "authorization" );
    SW_REQUIRE_TRUE( pAuthorization != nullptr );
    SW_EXPECT_TRUE( pAuthorization->_value == "bearer test-token" );
    SW_EXPECT_TRUE( HTTPHeader::find( listHeader, "connection" ) == nullptr );
    const HTTPHeader* const pLength = HTTPHeader::find( listHeader, "content-length" );
    SW_REQUIRE_TRUE( pLength != nullptr );
    SW_EXPECT_TRUE( pLength->_value == "2" );

    request._listHeader.push_back( HTTPHeader{ "", "x" } );
    SW_EXPECT_FALSE( HTTP2Connection::encodeRequest( request, request._url.getAddress(), encoded ) );
}

/** @brief [HTTPClientTest] 머리 값의 줄바꿈은 어느 프로토콜로 가든 보내기 전에 거절한다(결함: HTTP/2 부호화는 빈 이름만 거절해 CR · LF 가 그대로 실렸다, RFC 9113 8.2.1) */
SW_TEST_CASE( HTTPClientTest, LineBreakInHeaderIsRefusedBeforeEncoding )
{
    HTTPClientRequest request;
    request._url = SecureURL::parse( "https://127.0.0.1:8443/push" ).value();
    request._listHeader.push_back( HTTPHeader{ "apns-topic", "a\r\nx-injected: 1" } );
    SW_EXPECT_FALSE( HTTPClientRequest::isWritable( request, request._url.getAddress() ) );
}

/**
 * @brief [HTTPClientTest] 답을 끌어내는 PING · SETTINGS 는 1 초 창에서 상한까지만 답하고, 넘으면 연결 오류다. 창이 지나면 다시 센다(결함: 상한 없이 모두 답해 상대가 쓰기 비용을 마음대로 키웠다, CVE-2019-9512 꼴)
 */
SW_TEST_CASE( HTTPClientTest, ControlFrameFloodFailsTheConnection )
{
    HTTP2Connection connection{ makeConnectionSettings( 4 ) };
    SecretBuffer    outBytes;
    connection.start( outBytes );
    const MonotonicMilliseconds start{ 1000 };
    const uint8                 arrOpaque[HTTP2Connection::kPingOpaqueSize]{};
    SecretBuffer                inBytes;
    SW_REQUIRE_TRUE( HTTP2FrameHeader::writeSettings( {}, false, inBytes ) ); // 서버 서문
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_REQUIRE_TRUE( HTTP2FrameHeader::writePing( arrOpaque, false, inBytes ) );
    }
    SW_REQUIRE_TRUE( connection.feed( inBytes.data(), inBytes.size(), start, outBytes ).has_value() ); // SETTINGS 하나 + PING 셋 = 상한

    inBytes.secureZero();
    for ( int32 index = 0; index < 4; ++index )
    {
        SW_REQUIRE_TRUE( HTTP2FrameHeader::writePing( arrOpaque, false, inBytes ) );
    }
    SW_REQUIRE_TRUE( connection.feed( inBytes.data(), inBytes.size(), start + sw::Duration::fromSeconds( 1 ), outBytes ).has_value() ); // 새 창

    inBytes.secureZero();
    SW_REQUIRE_TRUE( HTTP2FrameHeader::writeSettings( {}, false, inBytes ) );
    SW_EXPECT_FALSE( connection.feed( inBytes.data(), inBytes.size(), start + sw::Duration::fromMilliseconds( 1500 ), outBytes ).has_value() );
    SW_EXPECT_FALSE( connection.isUsable() );
}

/**
 * @brief [HTTPClientTest] 끝이 아닌 빈 CONTINUATION 은 연결 오류다. 블록을 키우지 않는 조각이라 바이트 상한으로는 수를 묶지 못한다(결함: 빈 조각을 끝없이 받았다, CVE-2024-27316 꼴)
 */
SW_TEST_CASE( HTTPClientTest, EmptyContinuationFailsTheConnection )
{
    HTTP2Connection connection{ makeConnectionSettings( 4 ) };
    SecretBuffer    outBytes;
    connection.start( outBytes );
    HTTPClientRequest request;
    request._url = SecureURL::parse( "https://127.0.0.1:8443/push" ).value();
    HTTP2EncodedRequest encoded;
    SW_REQUIRE_TRUE( HTTP2Connection::encodeRequest( request, request._url.getAddress(), encoded ) );
    connection.submit( 1, std::move( encoded ), outBytes ); // 스트림 1 이 열린다

    SecretBuffer inBytes;
    appendFrameHeader( HTTP2FrameType::Headers, 0, 1, 1, inBytes ); // END_HEADERS 없는 HEADERS
    const uint8 kIndexedStatus200 = 0x88;
    inBytes.append( &kIndexedStatus200, 1 );
    appendFrameHeader( HTTP2FrameType::Continuation, 0, 1, 0, inBytes );
    SW_EXPECT_FALSE( connection.feed( inBytes.data(), inBytes.size(), MonotonicMilliseconds{ 1000 }, outBytes ).has_value() );
    vector<HTTPClientResponse> listResponse;
    SW_REQUIRE_EQUAL( 1, connection.takeResponses( listResponse ) );
    SW_EXPECT_TRUE( listResponse[0].getType() == HTTPResponseType::TransportFailed );
}

/**
 * @brief [HTTPClientTest] 기본 설정의 헤더 블록 상한은 HTTP/1.1 응답 머리 상한(`HTTPConstant::kMaxHeaderBytes`)과 같고, 넘으면 연결 오류다(결함: h2 를 협상하면 상한이 16 KB 에서 64 KB 로 느슨해졌다)
 */
SW_TEST_CASE( HTTPClientTest, HeaderBlockOverHTTP1LimitFailsTheConnection )
{
    HTTP2Connection connection{ HTTP2ConnectionDesc::makeGameClient() };
    SecretBuffer    outBytes;
    connection.start( outBytes );
    HTTPClientRequest request;
    request._url = SecureURL::parse( "https://127.0.0.1:8443/push" ).value();
    HTTP2EncodedRequest encoded;
    SW_REQUIRE_TRUE( HTTP2Connection::encodeRequest( request, request._url.getAddress(), encoded ) );
    connection.submit( 1, std::move( encoded ), outBytes );

    SecretBuffer inBytes;
    appendFrameHeader( HTTP2FrameType::Headers, 0, 1, 1, inBytes ); // END_HEADERS 없는 HEADERS
    const uint8 kIndexedStatus200 = 0x88;
    inBytes.append( &kIndexedStatus200, 1 );
    vector<uint8> listFiller;
    listFiller.resize( static_cast<size_t>( HTTPConstant::kMaxHeaderBytes ) ); // 앞 1 바이트와 합쳐 상한을 1 넘는다. 프레임 하나는 MAX_FRAME_SIZE 안이다
    appendFrameHeader( HTTP2FrameType::Continuation, 0, 1, static_cast<uint32>( listFiller.size() ), inBytes );
    inBytes.append( listFiller.data(), listFiller.size() );
    SW_EXPECT_FALSE( connection.feed( inBytes.data(), inBytes.size(), MonotonicMilliseconds{ 1000 }, outBytes ).has_value() );
    vector<HTTPClientResponse> listResponse;
    SW_REQUIRE_EQUAL( 1, connection.takeResponses( listResponse ) );
    SW_EXPECT_TRUE( listResponse[0].getType() == HTTPResponseType::TransportFailed );
}

SW_TEST_FILE_END()

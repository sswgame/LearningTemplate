#include "pch.h"

#include "Core/Time/IClock.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/HTTP/HTTP2Client.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/HTTP/OwnedHTTP2Client.h"
#include "Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"

// HTTP2ClientTest — 루프백 망에서 HTTP/2 클라이언트의 연결 수명. 핸드셰이크에 답하지 않는 상대의 연결을 버리고 다음 요청이 새 연결을 맺는다(nogpu).

using namespace sw;

namespace
{
    /** @brief 연결은 받지만 아무 답도 하지 않는 서버입니다. */
    class SilentServer final : public IStreamHandler
    {
    public:
        static constexpr uint16 kPort = 8443;

        unique_ptr<IStreamTransport> _transport{};
        int32                        _openedCount{ 0 };
        int32                        _closedCount{ 0 };

        void start( LoopbackStreamNetwork& network )
        {
            StreamTransportDesc settings;
            settings._ioThreadCount = 0;
            _transport              = network.createTransport();
            SW_REQUIRE_TRUE( _transport->initialize( this, settings ) );
            SW_REQUIRE_TRUE( _transport->listen( NetAddress::makeLoopback( kPort ) ) );
        }

        void onStreamOpened( StreamConnectionHandle /*handle*/, const NetAddress& /*remote*/, StreamOpenOrigin /*origin*/ ) override { ++_openedCount; }
        void onStreamReceived( StreamConnectionHandle /*handle*/, const uint8* /*pData*/, int32 /*size*/ ) override {}
        void onStreamClosed( StreamConnectionHandle /*handle*/, StreamCloseReason /*reason*/ ) override { ++_closedCount; }
    };

    /** @brief 온라인 서버 설정 파일이 주는 연결 상한입니다. */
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

/**
 * @brief [HTTP2ClientTest] 핸드셰이크에 답하지 않는 연결은 기다리던 요청이 시한을 넘기면 닫히고, 다음 요청은 새 연결을 맺는다(결함: 멎은 연결이 남아 그 호스트의 뒤 요청이 모두 같은 연결에서 시한을 넘겼다)
 */
SW_TEST_CASE( HTTP2ClientTest, StalledHandshakeIsDroppedAfterItsRequestsTimeOut )
{
    LoopbackStreamNetwork network;
    ManualClock           clock{ MonotonicMilliseconds{ 1000 } };
    SilentServer          server;
    server.start( network );
    // 실제 클라이언트 컨텍스트다. 서버가 답하지 않아 핸드셰이크가 ClientHello 에서 멈춘다.
    INetSecurityProvider& security = game::getSubsystem<INetSecurityProvider>();
    TLSContextDesc        tlsSettings;
    string                privateKeyPem;
    tlsSettings._role = NetPeerRole::Client;
    SW_REQUIRE_TRUE( security.tryMakeSelfSignedCertificate( "localhost", 1, tlsSettings._trustPem, privateKeyPem ) );
    expected<unique_ptr<ITLSContext>> tlsContext = security.createTLSContext( tlsSettings );
    SW_REQUIRE_TRUE( tlsContext.has_value() );
    HTTP2Client         client{ clock };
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
    SW_EXPECT_EQUAL( 1, client.getPendingCount() );

    clock.advance( sw::Duration::fromMilliseconds( 101 ) );
    poll();
    vector<HTTPClientResponse> listResponse;
    SW_REQUIRE_EQUAL( 1, client.pollResponses( listResponse ) );
    SW_EXPECT_EQUAL( firstID, listResponse[0]._requestID );
    SW_EXPECT_TRUE( listResponse[0].getKind() == HTTPResponseKind::TransportFailed );
    SW_EXPECT_EQUAL( 0, client.getSessionCount() );
    SW_EXPECT_EQUAL( 1, server._closedCount );

    (void)client.submitRequest( request );
    poll();
    SW_EXPECT_EQUAL( 2, server._openedCount );
    client.shutdown();
    server._transport->shutdown();
}

/** @brief [HTTP2ClientTest] 요청은 맡을 때 HPACK 헤더 블록과 본문으로 쓰인다(이름은 소문자, 연결 머리는 빠지고 content-length 가 붙는다). 이름이 빈 머리는 쓰지 않는다 */
SW_TEST_CASE( HTTP2ClientTest, RequestIsEncodedBeforeItWaitsForTheConnection )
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

/** @brief [HTTP2ClientTest] TLS 등록은 담긴 주소를 받는다. 빈 주소는 건너뛰고, 개발 빌드가 담은 평문 루프백 주소는 거절한다(ALPN 없이는 h2 가 서지 않는다) */
SW_TEST_CASE( HTTP2ClientTest, OwnedClientRefusesPlainURLs )
{
    ManualClock      clock{ MonotonicMilliseconds{ 1000 } };
    OwnedHTTP2Client client{ clock };
    SW_EXPECT_TRUE( client.registerHostTLS( SecureURL{}, "", "pushTrustFile" ).has_value() );
    const SecureURL plainURL = SecureURL::parseFromConfig( "http://127.0.0.1:1112/push" ).value();
    SW_EXPECT_FALSE( client.registerHostTLS( plainURL, "trust.pem", "pushTrustFile" ).has_value() );
}

/**
 * @brief [HTTP2ClientTest] 답을 끌어내는 PING · SETTINGS 는 1 초 창에서 상한까지만 답하고, 넘으면 연결 오류다. 창이 지나면 다시 센다(결함: 상한 없이 모두 답해 상대가 쓰기 비용을 마음대로 키웠다, CVE-2019-9512 꼴)
 */
SW_TEST_CASE( HTTP2ClientTest, ControlFrameFloodFailsTheConnection )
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
 * @brief [HTTP2ClientTest] 끝이 아닌 빈 CONTINUATION 은 연결 오류다. 블록을 키우지 않는 조각이라 바이트 상한으로는 수를 묶지 못한다(결함: 빈 조각을 끝없이 받았다, CVE-2024-27316 꼴)
 */
SW_TEST_CASE( HTTP2ClientTest, EmptyContinuationFailsTheConnection )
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
    SW_EXPECT_TRUE( listResponse[0].getKind() == HTTPResponseKind::TransportFailed );
}

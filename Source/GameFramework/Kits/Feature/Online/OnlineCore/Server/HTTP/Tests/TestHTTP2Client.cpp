#include "pch.h"

#include "Core/Network/Security/INetSecurityProvider.h"
#include "Core/Network/Tests/LoopbackStreamNetwork.h"
#include "Core/TestFramework/TestCaseRegistration.h"
#include "Core/Time/IClock.h"

#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/HTTP/HTTP2Client.h"
#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/HTTP/OwnedHTTP2Client.h"

// HTTP2ClientTest — 루프백 망에서 HTTP/2 클라이언트의 연결 수명. 핸드셰이크에 답하지 않는 상대의 연결을 버리고 다음 요청이 새 연결을 맺는다(nogpu).

using namespace sw;

namespace
{
    /** @brief 핸드셰이크를 끝내지 못하는 TLS 세션입니다. 첫 레코드 한 바이트만 보냅니다. */
    class StalledTLSSession final : public ITLSSession
    {
    public:
        TLSSessionState getState() const override { return TLSSessionState::Handshaking; }
        bool            feedCiphertext( const uint8* /*pData*/, int32 /*size*/ ) override { return true; }
        bool            readPlaintext( SecretBuffer& /*outBytes*/ ) override { return true; }
        bool            writePlaintext( const uint8* /*pData*/, int32 /*size*/ ) override { return true; }
        void            takeCiphertext( vector<uint8>& outBytes ) override
        {
            if ( _bHelloSent == SW_FALSE )
                outBytes.push_back( 0x16 );
            _bHelloSent = SW_TRUE;
        }
        void        close() override {}
        const utf8* getFailureText() const override { return ""; }
        string      getNegotiatedProtocol() const override { return string{}; }

    private:
        uint8 _bHelloSent{ SW_FALSE };
    };

    class StalledTLSContext final : public ITLSContext
    {
    public:
        unique_ptr<ITLSSession> createSession() override { return make_unique<StalledTLSSession>(); }
        NetPeerRole             getRole() const override { return NetPeerRole::Client; }
    };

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
            StreamTransportConfig settings;
            settings._ioThreadCount = 0;
            _transport              = network.createTransport();
            SW_REQUIRE_TRUE( _transport->initialize( this, settings ) );
            SW_REQUIRE_TRUE( _transport->listen( NetAddress::makeLoopback( kPort ) ) );
        }

        void onStreamOpened( StreamConnectionHandle /*handle*/, const NetAddress& /*remote*/, bool /*bAccepted*/ ) override { ++_openedCount; }
        void onStreamReceived( StreamConnectionHandle /*handle*/, const uint8* /*pData*/, int32 /*size*/ ) override {}
        void onStreamClosed( StreamConnectionHandle /*handle*/, StreamCloseReason /*reason*/ ) override { ++_closedCount; }
    };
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
    StalledTLSContext     tlsContext;
    HTTP2Client           client{ clock };
    StreamTransportConfig settings;
    settings._ioThreadCount = 0;
    SW_REQUIRE_TRUE( client.initialize( network.createTransport(), settings, HTTPClientConfig{} ) );
    client.registerTLSContext( "127.0.0.1", &tlsContext );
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
    request._timeoutMs   = 100;
    const uint64 firstID = client.submitRequest( request );
    poll();
    SW_EXPECT_EQUAL( 1, server._openedCount );
    SW_EXPECT_EQUAL( 1, client.getPendingCount() );

    clock.advanceMilliseconds( 101 );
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

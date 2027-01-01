// PushProviderEndToEndTest — 설정이 고른 실제 푸시 제공자를 로컬 가짜 끝점까지 잇는다. 제공자 파일 → 환경 변수 비밀 → 발송기 → FCM(실제 HTTP/1.1 · OpenSSL 서명) · APNs(실제 HTTP/2 · TLS ALPN h2 · ES256) → 가짜 서버 → 결과.
// 키는 케이스마다 새로 만들고 실제 계정은 쓰지 않는다. APNs 는 이 파일의 가짜 서버가 처음으로 전송까지 지난다 - `TestPushProviders.cpp` 는 HTTP/2 서버가 없어 요청 만들기 · 응답 분류만 본다(nogpu).
#include "pch.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Clock.h"
#include "Core/Time/WallClock.h"

#include "Engine/Network/HTTP/HTTPServer.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushNotificationDispatcher.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/PushProviderConfig.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Engine/Network/HTTP/HPACKDecoder.h"
#include "Engine/Network/HTTP/HTTP2FrameHeader.h"
#include "Game/Framework/Runtime/Online/HTTP/OwnedHTTPClient.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IOfflinePushSink.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Foundation/Network/Transport/Stream/StreamPeer.h"
#include "Foundation/Network/Transport/Stream/StreamTransportDesc.h"
#include "Framework/ScopedEnvironmentVariable.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/HTTP/HTTPServerRequestTestAccess.h"
#include "Unit/Game/Framework/Kits/Feature/Online/LiveOps/Server/PushNotificationDispatcherTestAccess.h"
#include "Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroupTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Server/OnlineRuntimeFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Server/ProviderEndpointTestUtil.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestPushProviderEndToEnd )

using namespace sw;

namespace
{
    constexpr AccountID   kAccount   = 42;
    constexpr const utf8* kFCMEnv    = "SW_TEST_PUSH_FCM_ACCOUNT";
    constexpr const utf8* kAPNSEnv   = "SW_TEST_PUSH_APNS_KEY";
    constexpr const utf8* kAPNSToken = "abcd1234";
    constexpr const utf8* kFCMToken  = "fcm-device-token";
    constexpr const utf8* kTopic     = "com.x.game";

    /** @brief 가짜 APNs 가 받은 요청 하나입니다. */
    struct APNSRequestRecord
    {
        string _path{};
        string _authorization{};
        string _topic{};
        string _pushType{};
        string _body{};
    };

    /**
     * @brief HTTP/2 서버 쪽을 최소로 말하는 가짜 APNs 입니다(TLS 1.3 · ALPN h2). `update` 를 부른 스레드에서 답합니다.
     * @details 연결 서문과 SETTINGS 를 받고, 스트림마다 HEADERS · DATA 를 모아 END_STREAM 에서 답합니다. 쓰는 것은 제품 코드의 프레임 · HPACK 함수입니다(서버 상태 기계만 여기 있다).
     */
    class FakeAPNSServer final : public IStreamHandler
    {
    public:
        vector<APNSRequestRecord> _listRequest{};
        int32                     _status{ 200 };
        uint8                     _bOfferHTTP2{ SW_TRUE }; ///< SW_FALSE 면 ALPN 을 모르는 서버로 선다(`start` 전에 정한다)

        ~FakeAPNSServer() override
        {
            if ( _transport != nullptr )
                _transport->shutdown();
        }

        void start()
        {
            INetSecurityProvider& security = GameInstanceSubsystem::getSubsystem<INetSecurityProvider>();
            TLSContextDesc        settings;
            if ( _bOfferHTTP2 == SW_TRUE )
                settings._listALPNProtocol.push_back( HTTPClient::kHTTP2ProtocolID );
            SW_REQUIRE_TRUE( security.tryMakeSelfSignedCertificate( "localhost", 1, settings._certificatePEM, settings._privateKeyPEM ) );
            _trustFile                                = test::ProviderEndpointTestUtil::writeScratchText( "apns-trust.pem", settings._certificatePEM );
            expected<unique_ptr<ITLSContext>> context = security.createTLSContext( settings );
            SW_REQUIRE_TRUE_MSG( context.has_value(), context.has_value() ? "" : string( context.error().detail() ).c_str() );
            _tlsContext = std::move( context ).value();
            _transport  = StreamTransportFactory::createPlatformTransport();
            SW_REQUIRE_TRUE( _transport != nullptr );
            StreamTransportDesc transportSettings;
            transportSettings._ioThreadCount = 0;
            SW_REQUIRE_TRUE( _transport->initialize( this, transportSettings ) );
            SW_REQUIRE_TRUE( _transport->listen( NetAddress::makeLoopback( 0 ) ) );
        }

        void          update() { (void)_transport->pollIO( 0 ); }
        uint16        getPort() const { return _transport->getListenPort(); }
        const string& getTrustFile() const { return _trustFile; }

        void onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)remote;
            (void)origin;
            unique_ptr<Peer> peer = make_unique<Peer>();
            peer->_link           = StreamPeer::open( handle, _tlsContext.get() );
            SW_REQUIRE_TRUE( peer->_link != nullptr );
            _mapPeer[handle.getPacked()] = std::move( peer );
        }

        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override
        {
            const auto peerIt = _mapPeer.find( handle.getPacked() );
            if ( peerIt == _mapPeer.end() )
                return;
            Peer&      peer  = *peerIt->second;
            const bool bRead = peer._link->readReceived( *_transport, pData, size, peer._inBytes ) == StreamPeerReadResult::Read;
            if ( _bOfferHTTP2 == SW_FALSE && bRead == false )
                return; // ALPN 에 h2 가 없으면 HTTP/2 만 받는 클라이언트가 연결을 끊는다 — 보낼 TLS 응답이 닿지 못하는 것이 맞다
            SW_EXPECT_TRUE_MSG( bRead, peer._link->getFailureText() );
            SecretBuffer outBytes;
            processFrames( peer, outBytes );
            if ( outBytes.empty() == false )
                SW_EXPECT_TRUE( IStreamTransport::isQueued( peer._link->writePlain( *_transport, outBytes.data(), outBytes.size() ) ) );
        }

        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)reason;
            _mapPeer.erase( handle.getPacked() );
        }

    private:
        struct Stream
        {
            vector<HTTPHeader> _listHeader{};
            string             _body{};
        };

        struct Peer
        {
            unique_ptr<StreamPeer>        _link{};
            HPACKDecoder                  _decoder{};
            SecretBuffer                  _inBytes{};
            unordered_map<uint32, Stream> _mapStream{};
            uint8                         _bPrefaceRead{ SW_FALSE };
        };

        static string findHeaderValue( const vector<HTTPHeader>& listHeader, string_view name )
        {
            for ( const HTTPHeader& header : listHeader )
            {
                if ( header._name == name )
                    return header._value;
            }
            return {};
        }

        void processFrames( Peer& peer, SecretBuffer& outBytes )
        {
            const string_view preface = HTTP2FrameHeader::kConnectionPreface;
            if ( peer._bPrefaceRead == SW_FALSE )
            {
                if ( peer._inBytes.size() < preface.size() )
                    return;
                SW_EXPECT_TRUE( peer._inBytes.view().substr( 0, preface.size() ) == preface );
                peer._inBytes.consumeFront( preface.size() );
                peer._bPrefaceRead = SW_TRUE;
                SW_EXPECT_TRUE( HTTP2FrameHeader::writeSettings( {}, false, outBytes ) );
            }
            HTTP2FrameHeader header;
            while ( HTTP2FrameHeader::readHeader( peer._inBytes.data(), peer._inBytes.size(), header ) )
            {
                const size_t total = HTTP2FrameHeader::kHeaderSize + header._length;
                if ( peer._inBytes.size() < total )
                    return;
                handleFrame( peer, header, peer._inBytes.data() + HTTP2FrameHeader::kHeaderSize, outBytes );
                peer._inBytes.consumeFront( total );
            }
        }

        void handleFrame( Peer& peer, const HTTP2FrameHeader& header, const uint8* pBody, SecretBuffer& outBytes )
        {
            const HTTP2FrameType type = static_cast<HTTP2FrameType>( header._type );
            if ( type == HTTP2FrameType::Settings )
            {
                if ( ( header._flags & HTTP2FrameHeader::kFlagAck ) == 0 )
                    SW_EXPECT_TRUE( HTTP2FrameHeader::writeSettings( {}, true, outBytes ) );
                return;
            }
            if ( type == HTTP2FrameType::Ping )
            {
                uint8 arrOpaque[8] = {};
                Memory::copy( arrOpaque, pBody, sizeof( arrOpaque ) );
                SW_EXPECT_TRUE( HTTP2FrameHeader::writePing( arrOpaque, true, outBytes ) );
                return;
            }
            if ( type == HTTP2FrameType::Headers )
            {
                {
                    const expected<void> result = peer._decoder.decode( pBody, header._length, peer._mapStream[header._streamID]._listHeader );
                    SW_EXPECT_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
                }
            }
            else if ( type == HTTP2FrameType::Data )
            {
                peer._mapStream[header._streamID]._body.append( reinterpret_cast<const utf8*>( pBody ), header._length );
            }
            else
            {
                return; // WINDOW_UPDATE 와 그 밖의 프레임은 답이 없다
            }
            if ( ( header._flags & HTTP2FrameHeader::kFlagEndStream ) != 0 )
                respond( peer, header._streamID, outBytes );
        }

        void respond( Peer& peer, uint32 streamID, SecretBuffer& outBytes )
        {
            const auto streamIt = peer._mapStream.find( streamID );
            if ( streamIt == peer._mapStream.end() )
                return;
            const vector<HTTPHeader>& listHeader = streamIt->second._listHeader;
            APNSRequestRecord&        record     = _listRequest.emplace_back();
            record._path                         = findHeaderValue( listHeader, ":path" );
            record._authorization                = findHeaderValue( listHeader, "authorization" );
            record._topic                        = findHeaderValue( listHeader, "apns-topic" );
            record._pushType                     = findHeaderValue( listHeader, "apns-push-type" );
            record._body                         = streamIt->second._body;
            peer._mapStream.erase( streamIt );
            SecretBuffer block;
            SW_EXPECT_TRUE( HPACKEncoder::encode( {
                                                      HTTPHeader{ ":status", to_string( _status ) }
            },
                                                  block ) );
            SW_EXPECT_TRUE( HTTP2FrameHeader::writeHeaders( streamID, block, true, HTTP2FrameHeader::kDefaultMaxFrameSize, outBytes ) );
        }

    private:
        unordered_map<uint64, unique_ptr<Peer>> _mapPeer{};
        unique_ptr<ITLSContext>                 _tlsContext{};
        unique_ptr<IStreamTransport>            _transport{};
        string                                  _trustFile{};
    };

    /** @brief 가짜 FCM(토큰 주소와 보내기 주소)입니다. 평문 루프백이라 개발 빌드의 설정 읽기(`SecureURL::parseFromConfig`)만 받는다 - TLS 길은 APNs 와 영수증 끝단이 지난다. */
    struct FakeFCMEndpoint
    {
        HTTPServer           _server{ ClockReference::realTime() }; ///< 실제 소켓을 기다린다
        vector<string> _listAuthorization{};
        vector<string> _listSendBody{};
        int32          _tokenRequestCount{ 0 };

        void start()
        {
            StreamTransportDesc transportSettings;
            transportSettings._ioThreadCount = 0;
            HTTPServer::Desc serverSettings;
            serverSettings._requestTimeout = Duration::fromMilliseconds( 60000 );
            SW_REQUIRE_TRUE( _server.initialize( StreamTransportFactory::createPlatformTransport(), transportSettings, serverSettings, SW_DELEGATE_METHOD( HTTPRequestFunction, &FakeFCMEndpoint::onRequest, this ) ) );
        }

        string makeBaseURL() const
        {
            StringBuilder<constant::buffer::kMax64> url;
            url.appendFormat( "http://127.0.0.1:%#", static_cast<int32>( _server.getListenPort() ) );
            return url.toString();
        }

        void onRequest( const HTTPServerRequest& request, HTTPServerResponse& outResponse )
        {
            string body;
            if ( request._path == "/token" )
            {
                ++_tokenRequestCount;
                body = R"({"access_token":"fcm-token","expires_in":3600})";
            }
            else
            {
                const HTTPHeader* const pAuthorization = request.findHeader( "Authorization" );
                _listAuthorization.push_back( pAuthorization != nullptr ? pAuthorization->_value : string() );
                _listSendBody.emplace_back( HTTPServerRequestTestAccess::getBodyText( request ) );
                body = R"({"name":"projects/proj/messages/1"})";
            }
            outResponse._bodyBytes.assign( body.begin(), body.end() );
        }
    };

    /** @brief 제공자 파일 → 제공자 묶음 → 발송기 → 가짜 서버 둘입니다. 선언 순서가 수명이다 - 발송기가 묶음보다, 묶음이 끝점보다 먼저 내려간다. */
    struct PushEndToEndTest
    {
        FakeAPNSServer                              _apns{};
        FakeFCMEndpoint                             _fcm{};
        unique_ptr<test::ScopedEnvironmentVariable> _fcmEnv{};
        unique_ptr<test::ScopedEnvironmentVariable> _apnsEnv{};
        MemoryServiceDatabase                       _database{};
        MemoryServiceStore                          _store{ &_database };
        MemoryCacheDatabase                         _cacheDatabase{ ClockReference::realTime() };
        MemoryCacheStore                            _cacheStore{ &_cacheDatabase };
        CacheStoreRouter                            _router{}; ///< 계정마다 알림 한도를 센다. 발송기보다 먼저 만들어 나중에 내려간다
        OnlineProviderGroup<PushProviderConfig>     _providers{};
        PushNotificationDispatcher                  _dispatcher{};

        PushEndToEndTest()
        {
            _apns.start();
            _fcm.start();
            INetSecurityProvider& security = GameInstanceSubsystem::getSubsystem<INetSecurityProvider>();
            string                fcmKey;
            string                apnsKey;
            NetPublicKey          publicKey;
            SW_REQUIRE_TRUE( security.tryMakeSigningKeyPair( NetSignatureAlgorithm::RsaPkcs1SHA256, fcmKey, publicKey ) );
            SW_REQUIRE_TRUE( security.tryMakeSigningKeyPair( NetSignatureAlgorithm::EcdsaP256Sha256, apnsKey, publicKey ) );
            StringBuilder<constant::buffer::kMax4096> fcmJSON;
            fcmJSON.appendFormat( R"({"project_id":"proj","client_email":"a@b","private_key":"%#"})", test::ProviderEndpointTestUtil::escapeJSONText( fcmKey ) );
            _fcmEnv  = make_unique<test::ScopedEnvironmentVariable>( kFCMEnv, fcmJSON.view() );
            _apnsEnv = make_unique<test::ScopedEnvironmentVariable>( kAPNSEnv, apnsKey );
        }

        ~PushEndToEndTest() { _providers.shutdown(); }

        [[nodiscard]] string writeProvidersFile()
        {
            const string                             fcmURL = _fcm.makeBaseURL();
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( R"({"providers":[
                {"type":"fcm","serviceAccountEnvironment":"%#","tokenUrl":"%#/token","sendUrl":"%#"},
                {"type":"apns","keyEnvironment":"%#","keyId":"key","teamId":"team","topic":"%#","tokenRefreshMin":1200,"sendUrl":"https://localhost:%#"}
            ]})",
                                      kFCMEnv, fcmURL, fcmURL, kAPNSEnv, kTopic, _apns.getPort() );
            const string text{ textBuilder.view() };
            return test::ProviderEndpointTestUtil::writeScratchText( "push.json", text );
        }

        /** @brief 운영의 라이브 운영 키트 조립과 같은 순서로 파일에서 제공자를 세워 발송기에 올립니다. */
        [[nodiscard]] expected<void> assemble()
        {
            const optional<AbsolutePath> providersFile = AbsolutePath::tryMake( writeProvidersFile() );
            const optional<AbsolutePath> trustFile     = AbsolutePath::tryMake( _apns.getTrustFile() );
            HTTP2ConnectionDesc          http2Settings;
            http2Settings._maxControlRepliesPerSecond = 32; // 온라인 서버 설정 파일의 값
            expected<void> providers                  = OnlineProviderGroupTestAccess::initialize( _providers, providersFile, trustFile, ClockReference::realTime(), http2Settings );
            if ( providers.has_value() == false )
                return providers;
            LiveOpsKitConfig dispatcherConfig;
            dispatcherConfig._pushMaxDevicePerAccount   = 10;
            dispatcherConfig._pushMaxRetry              = 5;
            dispatcherConfig._pushFirstBackoff          = Duration::fromMilliseconds( 1000 );
            dispatcherConfig._pushAccountBurst          = 6;
            dispatcherConfig._pushAccountRefillInterval = Duration::fromMilliseconds( 600000 );
            SW_EXPECT_TRUE( _dispatcher.initialize( &_store, dispatcherConfig ) );
            _router.initialize( _cacheStore );
            _dispatcher.attachCache( _router );
            for ( int32 index = 0; index < _providers.getProviderCount(); ++index )
            {
                SW_EXPECT_TRUE( _dispatcher.registerProvider( _providers.getProvider( index ) ) );
            }
            return {};
        }

        void poll()
        {
            (void)_router.poll(); // 계정 한도 셈이 끝나야 기기를 읽는다
            while ( _store.pollCompletions() > 0 )
            {
            }
            _dispatcher.update( WallClock::nowUnixMilliseconds() );
            _apns.update();
            _fcm._server.update();
        }

        void addDevice( string_view providerID, string_view token )
        {
            PushDeviceRegistration registration;
            registration._providerID   = string( providerID );
            registration._token        = string( token );
            registration._locale       = "ko-KR";
            registration._registeredMs = WallClock::nowUnixMilliseconds();
            _dispatcher.registerDevice( kAccount, registration, 0 );
            SW_EXPECT_TRUE( test::ProviderEndpointTestUtil::pollUntil( [this]()
            { poll(); }, [this]()
            { return PushNotificationDispatcherTestAccess::getPendingJobCount( _dispatcher ) == 0; } ) );
        }

        /** @brief 계정에 알림 하나를 보내고 맡긴 배달이 모두 끝날 때까지 돌립니다. */
        void notifyAndWait()
        {
            PushNotificationMessage message;
            message._titleKey = "title.key";
            message._bodyKey  = "body.key";
            message._deepLink = "mailbox";
            _dispatcher.notifyAccount( kAccount, message, WallClock::nowUnixMilliseconds() );
            SW_EXPECT_TRUE( _dispatcher.getOpenJobCount() > 0 ); // 결함: 드레인이 발송기를 세지 않아 보내는 중인 알림을 두고 서버가 내려갔다
            SW_EXPECT_TRUE( test::ProviderEndpointTestUtil::pollUntil( [this]()
            { poll(); }, [this]()
            { return _dispatcher.getOpenJobCount() == 0; } ) );
        }
    };

    /** @brief 가짜 APNs 에 @p protocolMode 묶음의 클라이언트로 요청 하나를 보내고 응답을 받습니다. 제공자와 같은 길(`OwnedHTTPClient` · 플랫폼 전송 · 신뢰 파일)이다. */
    HTTPClientResponse sendToFakeAPNS( FakeAPNSServer& server, HTTPProtocolMode protocolMode )
    {
        OwnedHTTPClient            client{ ClockReference::realTime(), protocolMode };
        SW_EXPECT_TRUE( client.initialize( HTTPClientDesc{}, HTTP2ConnectionDesc::makeGameClient() ) );
        StringBuilder<constant::buffer::kMax64> url;
        url.appendFormat( "https://localhost:%#/3/device/%#", static_cast<int32>( server.getPort() ), kAPNSToken );
        HTTPClientRequest request;
        request._method       = HTTPMethod::Post;
        request._url          = SecureURL::parse( url.view() ).value();
        request._protocolMode = protocolMode;
        request._bodyBytes.append( "{}" );
        SW_EXPECT_TRUE( client.registerHostTLS( request._url, server.getTrustFile(), "pushTrustFile" ).has_value() );
        (void)client.get().submitRequest( request );
        vector<HTTPClientResponse> listResponse;
        SW_EXPECT_TRUE( test::ProviderEndpointTestUtil::pollUntil( [&client, &server, &listResponse]()
        {
            client.get().update();
            server.update();
            (void)client.get().pollResponses( listResponse );
        }, [&listResponse]()
        { return listResponse.empty() == false; } ) );
        client.shutdown();
        return listResponse.empty() ? HTTPClientResponse{} : std::move( listResponse.front() );
    }
} // namespace

/** @brief [PushEndToEndTest] 파일이 고른 두 제공자가 기기마다 실제 전송으로 닿는다: FCM 은 서명으로 받은 토큰, APNs 는 HTTP/2 스트림에 ES256 제공자 토큰 · 토픽 · 경로를 싣는다 */
SW_TEST_CASE_F( PushEndToEndTest, ProvidersReachTheirEndpoints )
{
    {
        const expected<void> assembled = assemble();
        SW_REQUIRE_TRUE_MSG( assembled.has_value(), assembled.has_value() ? string_view{} : assembled.error().message() );
    }
    SW_EXPECT_EQUAL( 2, _providers.getProviderCount() );
    addDevice( "fcm", kFCMToken );
    addDevice( "apns", kAPNSToken );
    notifyAndWait();

    SW_EXPECT_EQUAL( uint64( 2 ), PushNotificationDispatcherTestAccess::getStats( _dispatcher )._deliveredCount );
    SW_EXPECT_EQUAL( 1, _fcm._tokenRequestCount );
    SW_REQUIRE_EQUAL( size_t( 1 ), _fcm._listSendBody.size() );
    SW_EXPECT_EQUAL( string( "Bearer fcm-token" ), _fcm._listAuthorization[0] );
    JSONDocument document;
    SW_REQUIRE_TRUE( document.tryParse( _fcm._listSendBody[0] ) );
    string fcmDeviceToken;
    SW_EXPECT_TRUE( document.getRoot().tryGetPathText( "message.token", fcmDeviceToken ) );
    SW_EXPECT_EQUAL( string( kFCMToken ), fcmDeviceToken );

    SW_REQUIRE_EQUAL( size_t( 1 ), _apns._listRequest.size() );
    const APNSRequestRecord&               request = _apns._listRequest[0];
    fixed_string<constant::buffer::kMax64> expectedPath;
    formatstring( expectedPath, "/3/device/%#", kAPNSToken );
    SW_EXPECT_EQUAL( expectedPath.toString(), request._path );
    SW_EXPECT_EQUAL( string( kTopic ), request._topic );
    SW_EXPECT_EQUAL( string( "alert" ), request._pushType );
    SW_EXPECT_TRUE( StringUtil::startsWith( request._authorization, "Bearer " ) ); // 방식 이름은 대소문자를 가리지 않는다(RFC 9110 11.1)
    SW_EXPECT_TRUE( request._body.find( "body.key" ) != string::npos );
}

/** @brief [PushEndToEndTest] APNs 410 이 전송을 지나 돌아오면 기기를 지워 다음 알림은 그 기기에 가지 않는다 */
SW_TEST_CASE_F( PushEndToEndTest, APNSGoneRemovesTheDevice )
{
    {
        const expected<void> assembled = assemble();
        SW_REQUIRE_TRUE_MSG( assembled.has_value(), assembled.has_value() ? string_view{} : assembled.error().message() );
    }
    addDevice( "apns", kAPNSToken );
    _apns._status = 410;
    notifyAndWait();
    SW_EXPECT_EQUAL( uint64( 1 ), PushNotificationDispatcherTestAccess::getStats( _dispatcher )._invalidTokenCount );
    SW_EXPECT_EQUAL( size_t( 1 ), _apns._listRequest.size() );

    notifyAndWait();
    SW_EXPECT_EQUAL( size_t( 1 ), _apns._listRequest.size() );
}

/**
 * @brief [PushEndToEndTest] APNs 403 뒤에는 최소 간격(`tokenRefreshMin`)이 지나기 전에 다시 서명하지 않는다 — 다음 배달은 보내지 않고 기다림(RateLimited)으로 남는다.
 *        예전에는 403 마다 곧바로 다시 서명해 APNs 가 잦은 갱신을 429 로 막았다(감사 O-18)
 */
SW_TEST_CASE_F( PushEndToEndTest, APNSForbiddenWaitsBeforeSigningAgain )
{
    {
        const expected<void> assembled = assemble();
        SW_REQUIRE_TRUE_MSG( assembled.has_value(), assembled.has_value() ? string_view{} : assembled.error().message() );
    }
    SW_EXPECT_LOG( "ApnsPushProvider.APNsRejectedProviderToken" ); // 403 거절과 그 배달의 버림이 이 테스트가 보려는 동작이다
    SW_EXPECT_LOG( "PushNotificationDispatcher.PushDispatcherProviderRejectedNotification" );
    addDevice( "apns", kAPNSToken );
    _apns._status = 403;
    notifyAndWait();
    SW_EXPECT_EQUAL( uint64( 1 ), PushNotificationDispatcherTestAccess::getStats( _dispatcher )._droppedCount );
    SW_REQUIRE_EQUAL( size_t( 1 ), _apns._listRequest.size() );

    _apns._status = 200;
    PushNotificationMessage message;
    message._titleKey = "title.key";
    _dispatcher.notifyAccount( kAccount, message, WallClock::nowUnixMilliseconds() );
    SW_EXPECT_TRUE( test::ProviderEndpointTestUtil::pollUntil( [this]()
    { poll(); }, [this]()
    { return PushNotificationDispatcherTestAccess::getPendingJobCount( _dispatcher ) == 0 && PushNotificationDispatcherTestAccess::getInFlightCount( _dispatcher ) == 1; } ) );
    for ( int32 index = 0; index < 8; ++index ) // 제공자 답(RateLimited)이 발송기에 닿을 틈
    {
        poll();
    }
    SW_EXPECT_EQUAL( size_t( 1 ), _apns._listRequest.size() );                                   // 다시 서명하지 않아 보내지도 않았다
    SW_EXPECT_EQUAL( 1, PushNotificationDispatcherTestAccess::getInFlightCount( _dispatcher ) ); // 버리지 않고 간격 뒤에 다시 보낸다
    SW_EXPECT_EQUAL( 1, _dispatcher.getOpenJobCount() );                                         // 재시도를 기다리는 배달도 드레인이 기다린다
    SW_EXPECT_EQUAL( uint64( 0 ), PushNotificationDispatcherTestAccess::getStats( _dispatcher )._deliveredCount );
}

/** @brief [PushEndToEndTest] 비밀 환경 변수가 없으면 가짜로 대신 뜨지 않고 묶음 전체가 실패한다 */
SW_TEST_CASE_F( PushEndToEndTest, BadSettingsStopAssembly )
{
    SW_EXPECT_LOG( "Server.SecretNotSet" );
    _apnsEnv.reset();
    const expected<void> failed1 = assemble();
    SW_REQUIRE_FALSE( failed1.has_value() );
    StringBuilder<constant::buffer::kMax512> error1Builder;
    error1Builder.appendFormat( "%#", failed1.error() );
    const sw::string error1( error1Builder.view() );
    SW_EXPECT_TRUE( error1.find( kAPNSEnv ) != string::npos );
    SW_EXPECT_EQUAL( 0, _providers.getProviderCount() );
}

/**
 * @brief [HTTPClientALPNTest] HTTP/2 만 받는 요청(APNs)은 ALPN 이 `h2` 로 끝나지 않으면 보내지 않고 전송 실패다. 서버가 ALPN 을 몰라도 HTTP/1.1 로 내려가지 않는다
 */
SW_TEST_CASE( HTTPClientALPNTest, RequireHTTP2FailsWithoutNegotiatedH2 )
{
    FakeAPNSServer server;
    server._bOfferHTTP2 = SW_FALSE;
    server.start();
    const HTTPClientResponse response = sendToFakeAPNS( server, HTTPProtocolMode::RequireHTTP2 );
    SW_EXPECT_TRUE( response.getType() == HTTPResponseType::TransportFailed );
    SW_EXPECT_EQUAL( string( "server did not negotiate h2" ), response.getFailureText() );
    SW_EXPECT_EQUAL( size_t( 0 ), server._listRequest.size() );
}

/** @brief [HTTPClientALPNTest] 프로토콜을 협상하는 클라이언트는 `h2` · `http/1.1` 을 제시하고, `h2` 를 고른 서버와는 HTTP/2 로 주고받는다 */
SW_TEST_CASE( HTTPClientALPNTest, NegotiatedClientUsesHTTP2WhenTheServerPicksIt )
{
    FakeAPNSServer server;
    server.start();
    const HTTPClientResponse response = sendToFakeAPNS( server, HTTPProtocolMode::Negotiated );
    SW_EXPECT_EQUAL( 200, response.getStatusCode() );
    SW_REQUIRE_EQUAL( size_t( 1 ), server._listRequest.size() );
    SW_EXPECT_EQUAL( string( "{}" ), server._listRequest[0]._body );
}

/** @brief [PushKitAssemblyTest] 라이브 운영 키트 조립: 설정 옵션이 고른 제공자로 서버가 서고 오프라인 푸시 창을 내놓는다. 신뢰 파일이 빠지면 서지 않는다 */
SW_TEST_CASE( PushKitAssemblyTest, KitParamsSelectTheProviders )
{
    FakeAPNSServer apns;
    apns.start();
    string       apnsKey;
    NetPublicKey publicKey;
    SW_REQUIRE_TRUE( GameInstanceSubsystem::getSubsystem<INetSecurityProvider>().tryMakeSigningKeyPair( NetSignatureAlgorithm::EcdsaP256Sha256, apnsKey, publicKey ) );
    const test::ScopedEnvironmentVariable    apnsEnv{ kAPNSEnv, apnsKey };
    StringBuilder<constant::buffer::kMax256> textBuilder2;
    textBuilder2.appendFormat( R"({"providers":[{"type":"apns","keyEnvironment":"%#","keyId":"key","teamId":"team","topic":"%#","tokenRefreshMin":1200,"sendUrl":"https://localhost:%#"}]})", kAPNSEnv, kTopic, apns.getPort() );
    const string providersFile = test::ProviderEndpointTestUtil::writeScratchText( "kit-push.json", textBuilder2.toString() );

    constexpr const utf8* kServerJSON    = R"({ "_mapStore": { "local": { "_driver": "memory" } }, "_mapCache": { "local": { "_driver": "memory" } } })";
    const auto            makeOnlineJSON = [&providersFile]( string_view trustOption )
    {
        StringBuilder<constant::buffer::kMax2048> resultBuilder; // 경로 두 개가 붙는다. 잘리면 JSON 이 깨진다
        resultBuilder.appendFormat( R"({ "_storeName": "local", "_cacheName": "local", "_mapKit": { "liveops": { "_pushMaxDevicePerAccount": 10, "_pushMaxRetry": 5, "_pushFirstBackoff": 1000, "_eventReloadPeriod": 30000, "_eventStartGrace": 600000, "_pushAccountBurst": 6, "_pushAccountRefillInterval": 600000, "_pushClaimTTL": { "_expireAfterDays": 30, "_maxScanPerSweep": 100, "_maxDeletePerSweep": 100 }, "_endedEventTTL": { "_expireAfterDays": 30, "_maxScanPerSweep": 100, "_maxDeletePerSweep": 100 }, "_pushProvidersFile": "%#"%# } } })", providersFile, trustOption );
        return test::OnlineRuntimeFixture::withBaseSettings( resultBuilder.view() );
    };
    const UnixMilliseconds now = WallClock::nowUnixMilliseconds();

    {
        test::OnlineRuntimeFixture noTrust;
        const expected<void>       failed1 = noTrust.fromConfig( test::OnlineRuntimeFixture::withServerBaseSettings( kServerJSON ), makeOnlineJSON( "" ), now );
        SW_REQUIRE_FALSE( failed1.has_value() );
        StringBuilder<constant::buffer::kMax512> error1Builder;
        error1Builder.appendFormat( "%#", failed1.error() );
        const sw::string error1( error1Builder.view() );
        SW_EXPECT_TRUE( error1.find( "pushTrustFile" ) != string::npos );
    }

    test::OnlineRuntimeFixture               fixture;
    StringBuilder<constant::buffer::kMax256> textBuilder;
    textBuilder.appendFormat( R"(, "_pushTrustFile": "%#")", apns.getTrustFile() );
    {
        const expected<void> started = fixture.fromConfig( test::OnlineRuntimeFixture::withServerBaseSettings( kServerJSON ), makeOnlineJSON( textBuilder.toString() ), now );
        SW_REQUIRE_TRUE_MSG( started.has_value(), started.has_value() ? string_view{} : started.error().message() );
    }
    SW_EXPECT_TRUE( fixture._runtime.getKitScope().find<IOfflinePushSink>() != nullptr );
}

/** @brief [PushKitAssemblyTest] 저장소에 든 견본(`Hub.push.json`)이 같은 읽기를 지난다 - 견본이 코드와 어긋나 낡지 않게 한다 */
SW_TEST_CASE( PushKitAssemblyTest, ExternalSampleConfigReads )
{
    const optional<AbsolutePath> providersFile = AbsolutePath::tryResolve( "Config/Server/Online/Providers/Hub.push.json", ProcessRoots::get()._project );
    SW_REQUIRE_TRUE( providersFile.has_value() );
    vector<PushProviderConfig> listConfig;
    const expected<void>       read = OnlineProviderFile::read<PushProviderConfig>( providersFile, sw::nullopt, "pushProvidersFile", "pushTrustFile", &PushProviderConfig::readEntry, listConfig );
    SW_REQUIRE_TRUE_MSG( read.has_value(), read.has_value() ? string_view{} : read.error().message() );
    SW_EXPECT_EQUAL( size_t( 2 ), listConfig.size() );
}

SW_TEST_FILE_END()

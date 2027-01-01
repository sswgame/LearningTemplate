#include "pch.h"

#include "Core/Log/LogRecord.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Time/Clock.h"

#include "Game/Framework/Runtime/Online/Bus/Server/LocalServerBus.h"
#include "Game/Framework/Runtime/Online/Cache/Server/MemoryCacheStore.h"
#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Foundation/Network/Request/NetRequestClient.h"
#include "Foundation/Network/Request/StreamMessageEndpoint.h"
#include "Foundation/Network/Transport/Stream/StreamTransportDesc.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Log/LogContextTestAccess.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouterTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/CacheStoreTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Cache/Server/MemoryCacheFixture.h"
#include "Unit/Game/Framework/Runtime/Online/Identity/Server/FakeAccountBlockList.h"
#include "Unit/Game/Framework/Runtime/Online/Service/OnlineServiceClientTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestOnlineServiceHost )

// OnlineServiceHostTest — 서비스 틀: 루프백 스트림 위 호스트 + 클라이언트(한 스레드, 결정적). Hello 전 요청 거절 · 스키마 해시 불일치 · 로그인 확인(익명 메서드는 통과) ·
// 몸 상한 · 주소 도배 제한 · 캐시가 없거나 세지 못하면 거절 · 두 호스트가 계정 창 하나를 나눔 · 비싼 메서드는 계정 창에서 무게만큼 셈 · 늦은 답(토큰) · 닫힌 뒤 답은 버림 · 계정 떼기 → 모든 서비스에 떠남 · 알림은 그 계정에만 · 모두에게 알림 · 보낸 계정을 막은 계정에게는 초대 알림이 가지 않음 · 멱등 재시도 ·
// 캐시 답과 버스 메시지는 맡긴 · 구독한 서비스로만 · 공유 엔드포인트 클라이언트 둘 · 요청 추적 id 가 서비스의 로그 문맥까지 · GM 리슨이 서비스의 노출대로 리슨을 가른다 ·
// 영역 등록 거절(겹침 · 영역 기준이 아님 · 호스트 영역)(nogpu).

using namespace sw;

namespace
{
    constexpr uint16 kRangeA = OnlineMethodRange::kGame + OnlineMethodRange::kSize; ///< kGame 은 테스트 로그인(`OnlineHostTestUtil`) 몫이다
    constexpr uint16 kRangeB = OnlineMethodRange::kGame + 2 * OnlineMethodRange::kSize;

    // 메서드(영역 + n)
    constexpr uint16 kEcho                       = 1; ///< 익명 — 몸을 그대로 돌려준다
    constexpr uint16 kLogin                      = 2; ///< 익명 — varuint 계정 id 를 이 연결에 붙인다
    constexpr uint16 kSecure                     = 3; ///< 로그인 필요
    constexpr uint16 kOnlineServiceHostTestLate  = 4; ///< 로그인 필요 — 다음 서비스 틱에 답한다
    constexpr uint16 kOnlineServiceHostTestCount = 5; ///< 로그인 필요 — 처리기를 센다(멱등)
    constexpr uint16 kFail                       = 6; ///< 로그인 필요 — 서비스의 `_failErrorCode` 로 오류 응답한다(멱등 오류 보존)

    /** @brief 메서드 이름이 있는 표입니다. 요청 무게 설정은 메서드를 이름으로 가리킨다(첫 줄이 `kEcho`). */
    struct ServiceHostTestProtocol
    {
        using Table = OnlineProtocolTable<ServiceHostTestProtocol, kRangeA, OnlineMethodList<OnlineMethodDesc<struct ServiceHostTestEchoMethod, OnlineNoBody, OnlineNoBody, OnlineMethodFlag::ReadOnly>>, OnlinePushList<>>;
    };

    // 가짜 키트의 프로토콜 항목이다. 항목은 만들면 레지스트리에 오르므로 이름 공간 범위에 둔다.
    const OnlineProtocolEntry kProtocolA{ "OnlineServiceHostTest.A", ServiceHostTestProtocol::Table{} };
    const OnlineProtocolEntry kProtocolB{ "OnlineServiceHostTest.B", test::TestEmptyProtocolTable<kRangeB>{} };
    // 영역 등록 거절용 항목이다(같은 영역 · 영역 기준이 아님 · 호스트 영역).
    const OnlineProtocolEntry kSameRangeProtocol{ "OnlineServiceHostTest.SameRange", test::TestEmptyProtocolTable<kRangeA>{} };
    const OnlineProtocolEntry kNotABaseProtocol{ "OnlineServiceHostTest.NotABase", test::TestEmptyProtocolTable<kRangeA + 0x10>{} };
    const OnlineProtocolEntry kHostRangeProtocol{ "OnlineServiceHostTest.HostRange", test::TestEmptyProtocolTable<OnlineMethodRange::kHost>{} };

    /** @brief 가짜 서비스 — 받은 것을 모두 적는다. */
    class FakeOnlineService final : public IOnlineServerService
    {
    public:
        vector<NetRequestToken>    _listLateToken{};
        vector<uint8>              _listLateAnswer{};
        vector<AccountID>          _listJoinedAccount{};
        vector<AccountID>          _listLeftAccount{};
        vector<ServerBusMessage>   _listBusMessage{};
        vector<CacheReply>         _listCacheReply{};
        string                     _cacheKeyToRead{};
        Subscription               _cacheReplyOwner{}; ///< 캐시 답의 주인 몫(틱에서 읽을 때 연다)
        LogContext                 _lastLogContext{};  ///< 마지막 요청을 처리할 때의 로그 문맥
        LogTraceID                 _lastTraceID{};     ///< 마지막 요청의 추적 id
        const OnlineProtocolEntry* _pProtocol;
        uint16                     _range;
        OnlineServiceExposure      _exposure{ OnlineServiceExposure::Player }; ///< 테스트가 바꾼다(GM 리슨 테스트)
        int32                      _handledCount{ 0 };
        int32                      _hostShutdownCount{ 0 };
        uint16                     _failErrorCode{ OnlineError::kUnavailable }; ///< `kFail` 메서드가 내는 오류(테스트가 바꾼다)
        int32                      _cacheReplyCountAtHostShutdown{ -1 };        ///< 호스트가 내려간다고 알릴 때 이미 받은 캐시 답 수(-1 = 아직 안 알림)
        uint8                      _bReadCacheOnTick : 1;
        uint8                      _bHoldLateAnswers : 1; ///< 켜면 늦은 요청에 답하지 않고 토큰만 든다
        explicit FakeOnlineService( const OnlineProtocolEntry& protocol )
            : _pProtocol{ &protocol }
            , _range{ protocol.getMethodRange() }
            , _bReadCacheOnTick{ SW_FALSE }
            , _bHoldLateAnswers{ SW_FALSE }
        {
        }

        const OnlineProtocolEntry& getProtocol() const override { return *_pProtocol; }
        OnlineServiceExposure      getExposure() const override { return _exposure; }
        bool                       isAnonymousMethod( uint16 method ) const override
        {
            const uint16 offset = static_cast<uint16>( method - _range );
            return offset == kEcho || offset == kLogin;
        }

        void onServiceRequest( OnlineServiceHost& host, const OnlineCallContext& context, BitReader& body ) override
        {
            ++_handledCount;
            _lastTraceID    = context._traceID;
            _lastLogContext = LogContext::getCurrent();
            BitWriter answer;
            switch ( static_cast<uint16>( context._method - _range ) )
            {
                case kEcho:
                {
                    answer.writeVarUint( body.readVarUint() );
                    (void)host.respondOk( context._token, answer, NetResponseRetention::Keep );
                    break;
                }
                case kLogin:
                {
                    const AccountID accountID = body.readVarUint();
                    if ( host.linkAccount( context._connection, accountID ) == AccountLinkResult::Linked )
                        (void)host.respondOk( context._token, answer, NetResponseRetention::Keep );
                    else
                        (void)host.respondError( context._token, OnlineError::kConflict );
                    break;
                }
                case kOnlineServiceHostTestLate:
                {
                    _listLateToken.push_back( context._token );
                    break;
                }
                case kFail:
                {
                    (void)host.respondError( context._token, _failErrorCode );
                    break;
                }
                default:
                {
                    answer.writeVarUint( context._accountID );
                    (void)host.respondOk( context._token, answer, NetResponseRetention::Keep );
                    break;
                }
            }
        }

        void onServiceTick( OnlineServiceHost& host, UnixMilliseconds now ) override
        {
            (void)now;
            if ( _bHoldLateAnswers )
                return;
            for ( const NetRequestToken& token : _listLateToken )
            {
                _listLateAnswer.push_back( host.respondOk( token, BitWriter{}, NetResponseRetention::Keep ) ? SW_TRUE : SW_FALSE );
            }
            _listLateToken.clear();
            if ( _bReadCacheOnTick )
            {
                _bReadCacheOnTick = SW_FALSE;
                _cacheReplyOwner  = host.getCacheRouter().createReplySubscription();
                host.getCacheRouter().submit( CacheRequest::makeGet( _cacheKeyToRead ),
                                              _cacheReplyOwner, [this]( const CacheReply& reply )
                { onCacheReply( reply ); } );
            }
        }

        void onAccountJoined( OnlineServiceHost& host, AccountID accountID ) override
        {
            (void)host;
            _listJoinedAccount.push_back( accountID );
        }

        void onAccountLeft( OnlineServiceHost& host, AccountID accountID ) override
        {
            (void)host;
            _listLeftAccount.push_back( accountID );
        }

        void onServerBusMessage( OnlineServiceHost& host, const ServerBus& bus, const ServerBusMessage& message ) override
        {
            (void)host;
            (void)bus;
            _listBusMessage.push_back( message );
        }

        void onHostShutdown( OnlineServiceHost& host ) override
        {
            (void)host;
            ++_hostShutdownCount;
            _cacheReplyCountAtHostShutdown = static_cast<int32>( _listCacheReply.size() );
        }

        void onCacheReply( const CacheReply& reply ) { _listCacheReply.push_back( CacheStoreTestAccess::copyReply( reply ) ); }
    };

    /** @brief 클라이언트 쪽 가짜 키트 — 알림을 적는다. */
    class FakeClientService final : public OnlineClientService
    {
    public:
        vector<uint16>             _listPushType{};
        const OnlineProtocolEntry* _pProtocol;
        int32                      _readyCount{ 0 };
        explicit FakeClientService( const OnlineProtocolEntry& protocol )
            : _pProtocol{ &protocol }
        {
        }

        const OnlineProtocolEntry& getProtocol() const override { return *_pProtocol; }
        void                       onClientAccountChanged( OnlineServiceClient& /*client*/ ) override {}
        void                       onServicePush( uint16 type, BitReader& body ) override
        {
            (void)body;
            _listPushType.push_back( type );
        }
        void onClientReady( OnlineServiceClient& client ) override
        {
            (void)client;
            ++_readyCount;
        }
    };

    /** @brief 응답 하나를 적는 곳입니다. */
    struct ResponseRecord
    {
        vector<uint8>    _bodyBytes{};
        uint16           _errorCode{ 0 };
        NetRequestStatus _status{ NetRequestStatus::Ok };
        bool             _bAnswered{ false };

        void onResponse( const OnlineServiceClient::Response& response )
        {
            _bodyBytes.assign( response._pBody, response._pBody + response._bodySize );
            _errorCode = response._errorCode;
            _status    = response._status;
            _bAnswered = true;
        }
    };

    /** @brief 클라이언트 하나 — 자기 엔드포인트 모드. */
    struct ClientSide
    {
        unique_ptr<IStreamTransport> _transport;
        FakeClientService            _serviceA;
        FakeClientService            _serviceB;
        OnlineServiceClient          _client;

        ClientSide( LoopbackStreamNetwork& network, uint16 port, OnlineServiceClientDesc::RetryPolicy retryPolicy = OnlineServiceClientDesc::RetryPolicy::none() )
            : _transport{ network.createTransport() }
            , _serviceA{ kProtocolA }
            , _serviceB{ kProtocolB }
            , _client{}
        {
            SW_EXPECT_TRUE( _client.registerClientService( &_serviceA ) );
            SW_EXPECT_TRUE( _client.registerClientService( &_serviceB ) );
            OnlineServiceClientDesc settings{ OnlineClientSecurity::plaintextLoopback(), retryPolicy };
            settings._transportSettings._ioThreadCount = 0;
            settings._serverAddress                    = NetAddress::makeLoopback( port );
            settings._gameBuild                        = "test-1";
            {
                const expected<void> result = _client.initialize( _transport.get(), settings );
                SW_EXPECT_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
            }
        }
    };

    /**
     * @brief 호스트 하나 + 가짜 서비스 둘.
     * @details 호스트는 캐시 없이 기동하지 않는다(요청 도배 창을 캐시에 센다). 캐시는 테스트마다 새로 만들어 셈이 섞이지 않고, 시계를 손으로 밀어 창이 벽시계로 닫히지 않는다.
     *          호스트는 `_cache._store` 만 빌리고 자기 라우터를 둔다. 리그의 라우터는 `poll` 하지 않아 답을 가져가지 않는다.
     */
    struct HostFixture
    {
        LoopbackStreamNetwork        _network;
        unique_ptr<IStreamTransport> _hostTransport;
        unique_ptr<IStreamTransport> _adminTransport; ///< `bAdminListener` 일 때 GM 리슨의 전송
        FakeOnlineService            _serviceA;
        FakeOnlineService            _serviceB;
        test::MemoryCacheFixture     _cache; ///< 설정이 캐시를 주지 않으면 쓴다. 호스트보다 먼저 만들어 나중에 사라진다
        OnlineServiceHost            _host;
        vector<ClientSide*>          _listClient;
        test::OnlineTestClock        _clock;

        explicit HostFixture( OnlineServiceHost::Desc settings = makeSettings(), bool bAdminListener = false )
            : _network{ 13u }
            , _hostTransport{ _network.createTransport() }
            , _adminTransport{ bAdminListener ? _network.createTransport() : nullptr }
            , _serviceA{ kProtocolA }
            , _serviceB{ kProtocolB }
            , _cache{}
            , _host{}
            , _listClient{}
            , _clock{ UnixMilliseconds{ 1000 } }
        {
            SW_EXPECT_TRUE( _host.registerServerService( &_serviceA ) );
            SW_EXPECT_TRUE( _host.registerServerService( &_serviceB ) );
            settings._pAdminTransport = _adminTransport.get();
            if ( settings._pCacheStore == nullptr )
                settings._pCacheStore = &_cache._store;
            {
                const expected<void> result = _host.initialize( _hostTransport.get(), settings );
                SW_EXPECT_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
            }
        }

        static OnlineServiceHost::Desc makeSettings()
        {
            OnlineServiceHost::Desc settings;
            settings._transportSettings._ioThreadCount           = 0;
            settings._transportSettings._maxConnectionsPerRemote = 64; // 루프백 전송은 세지 않는다 — 필수 칸만 채운다(셈은 TestStreamTransport)
            settings._transportSettings._handshakeTimeout        = Duration::fromSeconds( 5 );
            settings._listenAddress                              = NetAddress::makeLoopback( 0 );
            settings._requestBurstPerRemote                      = 1000000; // 테스트 클라이언트는 모두 127.0.0.1 — 도배 제한 테스트만 낮춘다
            settings._requestBurstPerAccount                     = 1000000;
            settings._maxPendingCallsPerService                  = 100000;
            return settings;
        }

        uint16 getPort() const { return _host.getListenPort(); }

        void step( int32 count = 6 )
        {
            for ( int32 index = 0; index < count; ++index )
            {
                _clock.advance( Duration::fromMilliseconds( 10 ) );
                for ( ClientSide* pClient : _listClient )
                {
                    pClient->_client.update( _clock._clientTime );
                }
                _host.update( _clock._serverTime );
            }
        }

        /** @brief 요청 하나를 보내고 답이 올 때까지 돕니다. */
        ResponseRecord call( ClientSide& client, uint16 method, uint64 value, const OnlineServiceClient::RequestParams& params = OnlineServiceClient::RequestParams{} )
        {
            ResponseRecord record;
            BitWriter      body;
            body.writeVarUint( value );
            (void)client._client.sendRequest( method, body, params, SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &ResponseRecord::onResponse, &record ) );
            for ( int32 attempt = 0; attempt < 50 && record._bAnswered == false; ++attempt )
            {
                step( 1 );
            }
            SW_EXPECT_TRUE( record._bAnswered );
            return record;
        }
    };

    /** @brief 서비스 틀을 모르는 맨 요청 클라이언트(Hello 전 요청 · 손으로 지은 Hello). */
    struct RawClientSide final : public IStreamEndpointListener
    {
        unique_ptr<IStreamTransport> _transport;
        StreamMessageEndpoint        _endpoint;
        NetRequestClient             _requestClient;
        StreamConnectionHandle       _handle;
        NetResponse                  _lastResponse;
        vector<uint8>                _lastBodyBytes;
        bool                         _bAnswered; ///< NOLINT(sw-bool-flag): 집합체다(중괄호 · 지정 초기화로 만든다) — C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않는다

        RawClientSide( LoopbackStreamNetwork& network, uint16 port )
            : _transport{ network.createTransport() }
            , _endpoint{}
            , _requestClient{}
            , _handle{}
            , _lastResponse{}
            , _lastBodyBytes{}
            , _bAnswered{ false }
        {
            StreamTransportDesc transportSettings;
            transportSettings._ioThreadCount = 0;
            SW_EXPECT_TRUE( _endpoint.initialize( _transport.get(), StreamEndpointDesc{} ) );
            SW_EXPECT_TRUE( _transport->initialize( &_endpoint, transportSettings ) );
            _requestClient.initialize( &_endpoint );
            _handle = _endpoint.connect( NetAddress::makeLoopback( port ) );
        }

        ~RawClientSide() override
        {
            _transport->shutdown();
            _endpoint.shutdown();
        }

        void poll()
        {
            (void)_transport->pollIO( 0 );
            (void)_endpoint.poll( *this );
        }

        void send( uint16 method, const BitWriter& body ) { sendBytes( method, body.getBytes().data(), body.getByteCount() ); }

        void sendBytes( uint16 method, const uint8* pBody, int32 bodySize )
        {
            _bAnswered = false;
            (void)_requestClient.sendRequest( _handle, method, pBody, bodySize, NetRequestParams{},
                                              SW_DELEGATE_METHOD( Delegate<void( const NetResponse& )>, &RawClientSide::onResponse, this ) );
        }

        /** @brief 답이 올 때까지 이 쪽과 @p fixture 를 번갈아 돌립니다(최대 6 번). */
        void waitAnswer( HostFixture& fixture )
        {
            for ( int32 index = 0; index < 6 && _bAnswered == false; ++index )
            {
                poll();
                fixture.step( 1 );
                poll();
            }
        }

        /** @brief `[스키마 해시 u64][빈 게임 빌드][플랫폼 0]` 모양의 Hello 를 보냅니다. */
        void sendHello( uint64 schemaHash )
        {
            BitWriter rest;
            rest.writeBlob( nullptr, 0 );
            rest.writeBits( 0, 8 );
            vector<uint8> helloBytes;
            ByteOrderCodec::appendUint64( helloBytes, schemaHash );
            helloBytes.insert( helloBytes.end(), rest.getBytes().begin(), rest.getBytes().begin() + rest.getByteCount() );
            sendBytes( OnlineMethodRange::kHello, helloBytes.data(), static_cast<int32>( helloBytes.size() ) );
        }

        uint16 getErrorCode() const { return _lastBodyBytes.size() >= 2 ? static_cast<uint16>( _lastBodyBytes[0] | ( _lastBodyBytes[1] << 8 ) ) : 0; }

        void onResponse( const NetResponse& response )
        {
            _lastResponse = response;
            _lastBodyBytes.assign( response._pBody, response._pBody + response._bodySize );
            _bAnswered = true;
        }

        void onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)handle;
            (void)remote;
            (void)origin;
        }
        void onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize ) override
        {
            (void)_requestClient.handleFrame( handle, type, pBody, bodySize );
        }
        void onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)reason;
            _requestClient.onConnectionClosed( handle );
        }
    };

    /** @brief 공유 엔드포인트 — 엔드포인트 · 요청 클라이언트 하나에 연결 둘(부하 테스트 봇 모양). 리스너가 응답은 요청 클라이언트로, 나머지는 그 연결의 클라이언트로. */
    struct SharedEndpointBots final : public IStreamEndpointListener
    {
        unique_ptr<IStreamTransport> _transport;
        StreamMessageEndpoint        _endpoint;
        NetRequestClient             _requestClient;
        FakeClientService            _arrService[2]{ FakeClientService{ kProtocolA }, FakeClientService{ kProtocolA } };
        OnlineServiceClient          _arrClient[2]{};
        StreamConnectionHandle       _arrHandle[2]{};

        SharedEndpointBots( LoopbackStreamNetwork& network, uint16 port )
            : _transport{ network.createTransport() }
            , _endpoint{}
            , _requestClient{}
        {
            StreamTransportDesc transportSettings;
            transportSettings._ioThreadCount = 0;
            SW_EXPECT_TRUE( _endpoint.initialize( _transport.get(), StreamEndpointDesc{} ) );
            SW_EXPECT_TRUE( _transport->initialize( &_endpoint, transportSettings ) );
            _requestClient.initialize( &_endpoint );
            for ( int32 index = 0; index < 2; ++index )
            {
                SW_EXPECT_TRUE( _arrClient[index].registerClientService( &_arrService[index] ) );
                _arrHandle[index] = _endpoint.connect( NetAddress::makeLoopback( port ) );
            }
        }

        ~SharedEndpointBots() override
        {
            for ( OnlineServiceClient& client : _arrClient )
            {
                client.shutdown();
            }
            _requestClient.shutdown();
            _transport->shutdown();
            _endpoint.shutdown();
        }

        void poll()
        {
            (void)_transport->pollIO( 0 );
            (void)_endpoint.poll( *this );
            _requestClient.update();
        }

        void onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)remote;
            (void)origin;
            for ( int32 index = 0; index < 2; ++index )
            {
                if ( _arrHandle[index] == handle )
                    SW_EXPECT_TRUE( _arrClient[index].initializeOnSharedEndpoint( &_endpoint, &_requestClient, handle, OnlineServiceClientDesc{ OnlineClientSecurity::sharedEndpoint(), OnlineServiceClientDesc::RetryPolicy::none() } ) );
            }
        }
        void onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize ) override
        {
            if ( _requestClient.handleFrame( handle, type, pBody, bodySize ) )
                return;
            for ( int32 index = 0; index < 2; ++index )
            {
                if ( _arrHandle[index] == handle )
                    _arrClient[index].handleFrame( type, pBody, bodySize );
            }
        }
        void onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            _requestClient.onConnectionClosed( handle );
            for ( int32 index = 0; index < 2; ++index )
            {
                if ( _arrHandle[index] == handle )
                    _arrClient[index].handleClosed( reason );
            }
        }
    };
} // namespace

/**
 * @brief [OnlineServiceHostTest] 서비스 영역은 영역 기준(0x100 배수)이고 호스트 영역이 아니며 겹치지 않아야 한다 — 어긴 등록은 오류 로그와 함께 거절되고 아무것도 오르지 않는다
 */
SW_TEST_CASE( OnlineServiceHostTest, RegisterRefusesOverlappingMisalignedAndHostRanges )
{
    OnlineServiceHost host;
    FakeOnlineService first( kProtocolA );
    FakeOnlineService sameRange( kSameRangeProtocol );
    FakeOnlineService notABase( kNotABaseProtocol );
    FakeOnlineService hostRange( kHostRangeProtocol );
    SW_EXPECT_TRUE( host.registerServerService( &first ) );
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    SW_EXPECT_LOG( "OnlineHost.RangeNotABase" );
    SW_EXPECT_FALSE( host.registerServerService( &sameRange ) );
    SW_EXPECT_FALSE( host.registerServerService( &notABase ) );
    SW_EXPECT_FALSE( host.registerServerService( &hostRange ) );
}

/**
 * @brief [OnlineServiceHostTest] Hello 전 요청은 거절되고, 스키마 해시가 다른 Hello 는 다른 바이트를 읽기 전에 서버 해시와 함께 거절된다
 * @details 거절 몸은 B 가 아닌 고정 형식 `[kVersionMismatch u16][서버 해시 u64]` 이다. 거절한 뒤 서버는 연결을 닫는다.
 */
SW_TEST_CASE( OnlineServiceHostTest, RequestsBeforeHelloAreRefusedAndSchemaHashIsComparedFirst )
{
    HostFixture   fixture;
    RawClientSide raw( fixture._network, fixture.getPort() );
    for ( int32 index = 0; index < 4; ++index )
    {
        raw.poll();
        fixture.step( 1 );
    }
    BitWriter echo;
    echo.writeVarUint( 5u );
    raw.send( kRangeA + kEcho, echo );
    raw.waitAnswer( fixture );
    SW_REQUIRE_TRUE( raw._bAnswered );
    SW_EXPECT_TRUE( raw._lastResponse._status == NetRequestStatus::ApplicationError );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, raw.getErrorCode() );
    SW_EXPECT_EQUAL( 0, fixture._serviceA._handledCount );

    // 다른 빌드의 해시는 서버 해시를 실은 kVersionMismatch 로 거절된다
    const uint64 schemaHash = OnlineProtocolRegistry::computeSchemaHash();
    raw.sendHello( schemaHash + 1 );
    raw.waitAnswer( fixture );
    SW_REQUIRE_TRUE( raw._bAnswered );
    SW_EXPECT_TRUE( raw._lastResponse._status == NetRequestStatus::ApplicationError );
    SW_EXPECT_EQUAL( OnlineError::kVersionMismatch, raw.getErrorCode() );
    SW_REQUIRE_EQUAL( raw._lastBodyBytes.size(), size_t( 2 + OnlineProtocolConstant::kSchemaHashSize ) );
    SW_EXPECT_EQUAL( schemaHash, ByteReader( raw._lastBodyBytes.data() + 2, raw._lastBodyBytes.size() - 2 ).readUint64() );
    for ( int32 index = 0; index < 6; ++index )
    {
        raw.poll();
        fixture.step( 1 );
    }
    SW_EXPECT_EQUAL( 0, fixture._host.getConnectionCount() ); // 거절한 연결은 서버가 닫았다
}

/**
 * @brief [OnlineServiceHostTest] Hello 는 고정 해시 칸만 먼저 읽는다. 8 바이트보다 짧거나 해시가 다르면 뒤가 깨져도 kVersionMismatch 이고, 해시가 같고 뒤가 깨지면 kInvalidRequest 다
 * @details 세 경우 모두 서버는 답한 뒤 연결을 닫는다.
 */
SW_TEST_CASE( OnlineServiceHostTest, HelloRefusalsReadOnlyTheFixedHashFieldFirst )
{
    HostFixture   fixture;
    const uint64  schemaHash = OnlineProtocolRegistry::computeSchemaHash();
    RawClientSide shortHello( fixture._network, fixture.getPort() );
    RawClientSide wrongHashBrokenRest( fixture._network, fixture.getPort() );
    RawClientSide sameHashBrokenRest( fixture._network, fixture.getPort() );
    for ( int32 index = 0; index < 4; ++index ) // 세 연결이 열릴 때까지
    {
        shortHello.poll();
        wrongHashBrokenRest.poll();
        sameHashBrokenRest.poll();
        fixture.step( 1 );
    }

    // 8 바이트보다 짧다(옛 형식의 varuint 몸 같은 것)
    const uint8 arrShortBody[4] = { 1, 2, 3, 4 };
    shortHello.sendBytes( OnlineMethodRange::kHello, arrShortBody, 4 );
    shortHello.waitAnswer( fixture );
    SW_REQUIRE_TRUE( shortHello._bAnswered );
    SW_EXPECT_EQUAL( OnlineError::kVersionMismatch, shortHello.getErrorCode() );
    SW_REQUIRE_EQUAL( shortHello._lastBodyBytes.size(), size_t( 2 + OnlineProtocolConstant::kSchemaHashSize ) );
    SW_EXPECT_EQUAL( schemaHash, ByteReader( shortHello._lastBodyBytes.data() + 2, shortHello._lastBodyBytes.size() - 2 ).readUint64() );

    // 해시가 다르고 뒤(게임 빌드, 플랫폼)가 없다. 뒤를 읽기 전에 해시로 거절된다
    vector<uint8> wrongHashBytes;
    ByteOrderCodec::appendUint64( wrongHashBytes, schemaHash + 1 );
    wrongHashBrokenRest.sendBytes( OnlineMethodRange::kHello, wrongHashBytes.data(), static_cast<int32>( wrongHashBytes.size() ) );
    wrongHashBrokenRest.waitAnswer( fixture );
    SW_REQUIRE_TRUE( wrongHashBrokenRest._bAnswered );
    SW_EXPECT_EQUAL( OnlineError::kVersionMismatch, wrongHashBrokenRest.getErrorCode() );

    // 해시는 같고 뒤가 없다
    vector<uint8> sameHashBytes;
    ByteOrderCodec::appendUint64( sameHashBytes, schemaHash );
    sameHashBrokenRest.sendBytes( OnlineMethodRange::kHello, sameHashBytes.data(), static_cast<int32>( sameHashBytes.size() ) );
    sameHashBrokenRest.waitAnswer( fixture );
    SW_REQUIRE_TRUE( sameHashBrokenRest._bAnswered );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, sameHashBrokenRest.getErrorCode() );

    for ( int32 index = 0; index < 6; ++index )
    {
        shortHello.poll();
        wrongHashBrokenRest.poll();
        sameHashBrokenRest.poll();
        fixture.step( 1 );
    }
    SW_EXPECT_EQUAL( 0, fixture._host.getConnectionCount() ); // 세 연결 모두 서버가 닫았다
}

/**
 * @brief [OnlineServiceHostTest] Hello 는 연결마다 한 번이다. 통과한 연결이 Hello 를 다시 보내면 kInvalidRequest 로 답하고 연결을 닫는다
 * @details Hello 는 요청 창(계정 · 주소)을 거치지 않으므로, 두 번째 Hello 에도 답하면 한 연결이 창 밖 요청을 끝없이 보낼 수 있었다.
 */
SW_TEST_CASE( OnlineServiceHostTest, RepeatedHelloClosesTheConnection )
{
    HostFixture   fixture;
    RawClientSide raw( fixture._network, fixture.getPort() );
    for ( int32 index = 0; index < 4; ++index )
    {
        raw.poll();
        fixture.step( 1 );
    }
    const uint64 schemaHash = OnlineProtocolRegistry::computeSchemaHash();
    raw.sendHello( schemaHash );
    raw.waitAnswer( fixture );
    SW_REQUIRE_TRUE( raw._bAnswered );
    SW_REQUIRE_TRUE( raw._lastResponse._status == NetRequestStatus::Ok );

    raw.sendHello( schemaHash );
    raw.waitAnswer( fixture );
    SW_REQUIRE_TRUE( raw._bAnswered );
    SW_EXPECT_TRUE( raw._lastResponse._status == NetRequestStatus::ApplicationError );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, raw.getErrorCode() );
    for ( int32 index = 0; index < 6; ++index )
    {
        raw.poll();
        fixture.step( 1 );
    }
    SW_EXPECT_EQUAL( 0, fixture._host.getConnectionCount() );
}

/**
 * @brief [OnlineServiceHostTest] 해시가 같으면 Hello 가 통과하고 키트 일부만 올린 클라이언트도 서버와 같은 해시를 쓴다
 * @details 해시는 빌드에 올라온 프로토콜 항목 전부에서 나오므로 클라이언트가 올린 키트 수와 상관없다.
 */
SW_TEST_CASE( OnlineServiceHostTest, SameSchemaHashConnects )
{
    HostFixture fixture;
    ClientSide  client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    client._client.unregisterClientService( &client._serviceB ); // 서버가 맡은 키트 둘 가운데 하나만 쓴다
    fixture.step( 10 );
    SW_REQUIRE_TRUE( client._client.isReady() );
    SW_EXPECT_EQUAL( 1, client._serviceA._readyCount );
}

/**
 * @brief [OnlineServiceHostTest] 스키마 해시가 다르면 클라이언트는 "업데이트 필요" 상태가 되고, 서버가 연결을 닫아도 다시 접속하지 않는다
 * @details 클라이언트 빌드에만 있는 키트 프로토콜 항목을 하나 더 올려 해시를 바꾼다. 서버 해시는 호스트 `initialize` 때 이미 정했다.
 */
SW_TEST_CASE( OnlineServiceHostTest, SchemaHashMismatchStopsTheClientWithoutReconnecting )
{
    HostFixture               fixture;
    const OnlineProtocolEntry clientOnlyProtocol{ "OnlineServiceHostTest.ClientOnly", test::TestEmptyProtocolTable<kRangeB + OnlineMethodRange::kSize>{} };
    ClientSide                client( fixture._network, fixture.getPort() ); // 이 클라이언트의 해시에는 위 항목이 섞인다
    fixture._listClient.push_back( &client );
    SW_EXPECT_LOG( "OnlineClient.SchemaMismatch" ); // 클라이언트가 업데이트가 필요하다고 알린다
    fixture.step( 10 );
    SW_EXPECT_TRUE( client._client.getState() == OnlineClientState::VersionMismatch );
    SW_EXPECT_EQUAL( 0, client._serviceA._readyCount );

    // 물러남 상한(5 초)보다 오래 돌려도 다시 접속하지 않는다
    for ( int32 index = 0; index < 20; ++index )
    {
        fixture.step( 1 );
        fixture._clock.advance( Duration::fromSeconds( 1 ) );
    }
    SW_EXPECT_TRUE( client._client.getState() == OnlineClientState::VersionMismatch );
    SW_EXPECT_EQUAL( 0, fixture._host.getConnectionCount() );
    SW_EXPECT_EQUAL( uint64( 1 ), fixture._hostTransport->getStats()._arrTotal[StreamTransportStat::AcceptedCount] ); // 서버가 받은 연결은 처음 하나뿐이다
    const ResponseRecord record = fixture.call( client, kRangeA + kEcho, 1 );
    SW_EXPECT_EQUAL( OnlineError::kVersionMismatch, record._errorCode );
}

SW_TEST_CASE( OnlineServiceHostTest, AnonymousMethodsPassAndOthersNeedALogin )
{
    HostFixture fixture;
    ClientSide  client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    SW_REQUIRE_TRUE( client._client.isReady() );
    SW_EXPECT_EQUAL( 1, client._serviceA._readyCount );

    const ResponseRecord echo = fixture.call( client, kRangeA + kEcho, 42 );
    SW_REQUIRE_TRUE( echo._status == NetRequestStatus::Ok );
    BitReader echoBody( echo._bodyBytes.data(), static_cast<int32>( echo._bodyBytes.size() ) );
    SW_EXPECT_EQUAL( uint64( 42 ), echoBody.readVarUint() );

    SW_EXPECT_EQUAL( OnlineError::kUnauthenticated, fixture.call( client, kRangeB + kSecure, 0 )._errorCode );
    SW_EXPECT_TRUE( fixture.call( client, kRangeA + kLogin, 77 )._status == NetRequestStatus::Ok );
    const ResponseRecord secure = fixture.call( client, kRangeB + kSecure, 0 ); // 다른 영역 — 라우팅
    SW_REQUIRE_TRUE( secure._status == NetRequestStatus::Ok );
    BitReader secureBody( secure._bodyBytes.data(), static_cast<int32>( secure._bodyBytes.size() ) );
    SW_EXPECT_EQUAL( uint64( 77 ), secureBody.readVarUint() ); // 호출자 문맥의 계정
    SW_EXPECT_EQUAL( 1, fixture._serviceB._handledCount );
}

/**
 * @brief [OnlineServiceHostTest] GM 리슨이 있으면 GM 서비스는 GM 포트에서만, 플레이어 서비스는 플레이어 포트에서만 받고, 두 리슨 모두인 서비스는 둘 다에서 받는다
 * @details 맞지 않는 리슨의 요청은 없는 메서드와 같은 `kInvalidRequest` 이고 서비스는 부르지 않는다. GM 포트에서 로그인한 연결도 같은 계정 표에 붙는다.
 */
SW_TEST_CASE( OnlineServiceHostTest, AdminListenerSplitsServicesByExposure )
{
    HostFixture fixture( HostFixture::makeSettings(), true );
    fixture._serviceB._exposure = OnlineServiceExposure::Admin;
    SW_REQUIRE_TRUE( fixture._host.getAdminListenPort() != 0 );
    SW_EXPECT_TRUE( fixture._host.getAdminListenPort() != fixture.getPort() );
    ClientSide player( fixture._network, fixture.getPort() );
    ClientSide admin( fixture._network, fixture._host.getAdminListenPort() );
    fixture._listClient.push_back( &player );
    fixture._listClient.push_back( &admin );
    fixture.step( 10 );
    SW_REQUIRE_TRUE( player._client.isReady() ); // Hello 는 두 리슨 모두
    SW_REQUIRE_TRUE( admin._client.isReady() );

    SW_EXPECT_TRUE( fixture.call( player, kRangeA + kEcho, 1 )._status == NetRequestStatus::Ok );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.call( player, kRangeB + kEcho, 1 )._errorCode );
    SW_EXPECT_EQUAL( 0, fixture._serviceB._handledCount );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.call( admin, kRangeA + kEcho, 1 )._errorCode );
    SW_EXPECT_EQUAL( 1, fixture._serviceA._handledCount );

    SW_EXPECT_TRUE( fixture.call( admin, kRangeB + kLogin, 42 )._status == NetRequestStatus::Ok );
    const ResponseRecord secure = fixture.call( admin, kRangeB + kSecure, 0 );
    SW_REQUIRE_TRUE( secure._status == NetRequestStatus::Ok );
    BitReader secureBody( secure._bodyBytes.data(), static_cast<int32>( secure._bodyBytes.size() ) );
    SW_EXPECT_EQUAL( uint64( 42 ), secureBody.readVarUint() ); // GM 포트의 연결이 계정 표에 붙었다
    StreamConnectionHandle adminConnection;
    SW_EXPECT_TRUE( fixture._host.tryGetConnection( 42, adminConnection ) );

    fixture._serviceA._exposure = OnlineServiceExposure::PlayerAndAdmin;
    SW_EXPECT_TRUE( fixture.call( admin, kRangeA + kEcho, 1 )._status == NetRequestStatus::Ok );
    SW_EXPECT_TRUE( fixture.call( player, kRangeA + kEcho, 1 )._status == NetRequestStatus::Ok );
}

/**
 * @brief [OnlineServiceHostTest] GM 리슨 없이 GM 서비스를 올리면 기동이 멈추고, 기동한 뒤의 등록도 거절한다. 플레이어 포트가 GM 서비스를 받는 숨은 폴백은 없다
 * @details 노출이 기동 뒤에 바뀌어도(가짜 서비스) 플레이어 포트의 연결은 GM 서비스를 받지 못한다.
 */
SW_TEST_CASE( OnlineServiceHostTest, AdminServiceWithoutAnAdminListenerFailsToStart )
{
    LoopbackStreamNetwork        network{ 13u };
    unique_ptr<IStreamTransport> startTransport = network.createTransport();
    unique_ptr<IStreamTransport> lateTransport  = network.createTransport();
    FakeOnlineService            adminService{ kProtocolB };
    adminService._exposure = OnlineServiceExposure::Admin;
    test::MemoryCacheFixture cache;
    OnlineServiceHost::Desc  settings = HostFixture::makeSettings();
    settings._pCacheStore             = &cache._store;
    {
        OnlineServiceHost host;
        SW_REQUIRE_TRUE( host.registerServerService( &adminService ) );
        const expected<void> started = host.initialize( startTransport.get(), settings );
        SW_REQUIRE_FALSE( started.has_value() );
        SW_EXPECT_FALSE( started.error().message().empty() );
    }
    {
        FakeOnlineService playerService{ kProtocolA };
        OnlineServiceHost host;
        SW_REQUIRE_TRUE( host.registerServerService( &playerService ) );
        {
            const expected<void> result = host.initialize( lateTransport.get(), settings );
            SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
        }
        SW_EXPECT_LOG( "OnlineHost.ExposureRefused" ); // GM 리슨이 없는 호스트는 GM 전용 서비스를 받지 않는다
        SW_EXPECT_FALSE( host.registerServerService( &adminService ) );
    }

    HostFixture fixture;
    fixture._serviceB._exposure = OnlineServiceExposure::Admin;
    ClientSide client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    SW_REQUIRE_TRUE( client._client.isReady() );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, fixture.call( client, kRangeB + kEcho, 1 )._errorCode );
    SW_EXPECT_EQUAL( 0, fixture._serviceB._handledCount );
}

/** @brief [OnlineServiceHostTest] Hello 뒤에 상한을 넘는 몸을 보낸 연결은 거절 답을 받고 닫힌다. 이 답은 요청 창에 세지 않아 닫지 않으면 끝없이 보낼 수 있다 */
SW_TEST_CASE( OnlineServiceHostTest, OversizedBodyIsRefusedAndClosesTheConnection )
{
    HostFixture   fixture;
    RawClientSide raw( fixture._network, fixture.getPort() );
    for ( int32 index = 0; index < 4; ++index )
    {
        raw.poll();
        fixture.step( 1 );
    }
    raw.sendHello( OnlineProtocolRegistry::computeSchemaHash() );
    raw.waitAnswer( fixture );
    SW_REQUIRE_TRUE( raw._bAnswered );
    SW_REQUIRE_TRUE( raw._lastResponse._status == NetRequestStatus::Ok );

    const vector<uint8> bytes( static_cast<size_t>( OnlineLimitSettings{}._maxRequestBytes ) + 1, 7 );
    raw.sendBytes( kRangeA + kEcho, bytes.data(), static_cast<int32>( bytes.size() ) );
    raw.waitAnswer( fixture );
    SW_REQUIRE_TRUE( raw._bAnswered );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, raw.getErrorCode() );
    SW_EXPECT_EQUAL( 0, fixture._serviceA._handledCount );
    for ( int32 index = 0; index < 6; ++index )
    {
        raw.poll();
        fixture.step( 1 );
    }
    SW_EXPECT_EQUAL( 0, fixture._host.getConnectionCount() );
}

/** @brief [OnlineServiceHostTest] 서버 설정의 바이트 상한이 Hello 답으로 클라이언트에 간다. 클라이언트는 그 값까지 보내고, 넘는 요청은 보내지 않고 끝내 연결을 지킨다 */
SW_TEST_CASE( OnlineServiceHostTest, ServerLimitsReachTheClientInHello )
{
    OnlineServiceHost::Desc settings = HostFixture::makeSettings();
    settings._limit._maxRequestBytes = 200 * 1024;
    settings._limit._maxReceiptBytes = 32 * 1024;
    HostFixture fixture( settings );
    ClientSide  client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    SW_EXPECT_EQUAL( OnlineLimitSettings{}._maxRequestBytes, client._client.getLimits()._maxRequestBytes );
    ResponseRecord early; // Hello 전에 맡긴 요청도 서버의 값으로 잰다
    const auto     sendBytes = [&client]( int32 byteCount, ResponseRecord& outRecord )
    {
        const vector<uint8> bytes( static_cast<size_t>( byteCount ), 1 );
        BitWriter           body;
        body.writeBytes( bytes.data(), byteCount );
        (void)client._client.sendRequest( kRangeA + kEcho, body, OnlineServiceClient::RequestParams{}, SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &ResponseRecord::onResponse, &outRecord ) );
    };
    sendBytes( settings._limit._maxRequestBytes, early );
    for ( int32 attempt = 0; attempt < 50 && early._bAnswered == false; ++attempt )
    {
        fixture.step( 1 );
    }
    SW_REQUIRE_TRUE( client._client.isReady() );
    SW_EXPECT_EQUAL( settings._limit._maxRequestBytes, client._client.getLimits()._maxRequestBytes );
    SW_EXPECT_EQUAL( settings._limit._maxReceiptBytes, client._client.getLimits()._maxReceiptBytes );
    SW_EXPECT_TRUE( early._bAnswered && early._status == NetRequestStatus::Ok );
    SW_EXPECT_EQUAL( 1, fixture._serviceA._handledCount );

    SW_EXPECT_LOG( "OnlineClient.RequestTooLarge" );
    ResponseRecord tooLarge;
    sendBytes( settings._limit._maxRequestBytes + 1, tooLarge );
    SW_EXPECT_TRUE( tooLarge._bAnswered && tooLarge._status == NetRequestStatus::TooLarge );
    SW_EXPECT_EQUAL( OnlineError::kInvalidRequest, tooLarge._errorCode );
    fixture.step();
    SW_EXPECT_EQUAL( 1, fixture._serviceA._handledCount );
    SW_EXPECT_TRUE( client._client.isReady() );
}

SW_TEST_CASE( OnlineServiceHostTest, FloodsAreRefused )
{
    OnlineServiceHost::Desc settings         = HostFixture::makeSettings();
    settings._requestBurstPerRemote          = 6; // 서버 전체 창은 3 개 · 30 초다(`SharedWindowLimit::fromBucket`)
    settings._requestRefillIntervalPerRemote = Duration::fromSeconds( 10 );
    HostFixture fixture( settings );
    ClientSide  client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    SW_REQUIRE_TRUE( client._client.isReady() );

    for ( int32 index = 0; index < 3; ++index )
    {
        SW_EXPECT_TRUE( fixture.call( client, kRangeA + kEcho, 1 )._status == NetRequestStatus::Ok );
    }
    const ResponseRecord limited = fixture.call( client, kRangeA + kEcho, 1 );
    SW_REQUIRE_EQUAL( OnlineError::kRateLimited, limited._errorCode );
    BitReader retry( limited._bodyBytes.data(), static_cast<int32>( limited._bodyBytes.size() ) );
    SW_EXPECT_TRUE( retry.readVarUint() > 0 ); // 기다릴 ms
}

SW_TEST_CASE( OnlineServiceHostTest, LateAnswersUseTheTokenAndAnswersAfterCloseAreDropped )
{
    HostFixture fixture;
    ClientSide  client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    (void)fixture.call( client, kRangeA + kLogin, 5 );
    const ResponseRecord late = fixture.call( client, kRangeA + kOnlineServiceHostTestLate, 0 );
    SW_EXPECT_TRUE( late._status == NetRequestStatus::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._serviceA._listLateAnswer.size() );
    SW_EXPECT_EQUAL( SW_TRUE, fixture._serviceA._listLateAnswer[0] );

    // 답하기 전에 연결이 닫히면 그 답은 버려진다.
    fixture._serviceA._bHoldLateAnswers = SW_TRUE;
    ResponseRecord orphan;
    (void)client._client.sendRequest( kRangeA + kOnlineServiceHostTestLate, BitWriter{}, OnlineServiceClient::RequestParams{}, SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &ResponseRecord::onResponse, &orphan ) );
    fixture.step( 6 );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._serviceA._listLateToken.size() );
    const NetRequestToken held = fixture._serviceA._listLateToken[0];
    fixture._listClient.clear();
    client._client.shutdown();
    fixture.step( 4 );
    SW_EXPECT_EQUAL( 0, fixture._host.getConnectionCount() );
    SW_EXPECT_TRUE( fixture._host.respondOk( held, BitWriter{}, NetResponseRetention::Keep ) );  // 처리는 끝났다(멱등 기억은 남는다) — 닫힌 연결이라 엔드포인트가 보내지 않는다
    SW_EXPECT_FALSE( fixture._host.respondOk( held, BitWriter{}, NetResponseRetention::Keep ) ); // 한 번만
    SW_EXPECT_TRUE( orphan._bAnswered && orphan._status == NetRequestStatus::Cancelled );        // 클라이언트는 내릴 때 끝냈다
}

SW_TEST_CASE( OnlineServiceHostTest, UnbindAccountClosesTheConnectionAndTellsEveryService )
{
    HostFixture fixture;
    ClientSide  client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    (void)fixture.call( client, kRangeA + kLogin, 9 );
    (void)fixture.call( client, kRangeA + kLogin, 9 ); // 같은 계정을 다시 붙여도 다시 알리지 않는다
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._serviceA._listJoinedAccount.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._serviceB._listJoinedAccount.size() );
    SW_EXPECT_EQUAL( AccountID( 9 ), fixture._serviceB._listJoinedAccount[0] );
    StreamConnectionHandle connection;
    SW_REQUIRE_TRUE( fixture._host.tryGetConnection( 9, connection ) );
    fixture._host.unlinkAccount( 9 );
    SW_EXPECT_FALSE( fixture._host.tryGetConnection( 9, connection ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._serviceA._listLeftAccount.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._serviceB._listLeftAccount.size() );
    SW_EXPECT_EQUAL( AccountID( 9 ), fixture._serviceB._listLeftAccount[0] );
    fixture.step( 6 );
    SW_EXPECT_TRUE( client._client.isReady() == false || OnlineServiceClientTestAccess::getConnection( client._client ) != connection ); // 닫혔다(다시 걸 수는 있다)
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._serviceA._listLeftAccount.size() );                                                           // 닫힘이 또 알리지 않는다
}

SW_TEST_CASE( OnlineServiceHostTest, PushReachesOnlyTheBoundAccountAndPushToAllEveryBoundAccount )
{
    HostFixture fixture;
    ClientSide  first( fixture._network, fixture.getPort() );
    ClientSide  second( fixture._network, fixture.getPort() );
    ClientSide  anonymous( fixture._network, fixture.getPort() );
    fixture._listClient = { &first, &second, &anonymous };
    fixture.step( 10 );
    (void)fixture.call( first, kRangeA + kLogin, 1 );
    (void)fixture.call( second, kRangeA + kLogin, 2 );
    SW_EXPECT_FALSE( fixture.call( anonymous, kRangeA + kLogin, 1 )._status == NetRequestStatus::Ok ); // 붙은 계정

    BitWriter body;
    body.writeVarUint( 3u );
    SW_EXPECT_TRUE( fixture._host.sendPush( 1, kRangeA + 0x80, body ) );
    SW_EXPECT_FALSE( fixture._host.sendPush( 3, kRangeA + 0x80, body ) );
    fixture.step( 6 );
    SW_REQUIRE_EQUAL( size_t( 1 ), first._serviceA._listPushType.size() );
    SW_EXPECT_EQUAL( uint16( kRangeA + 0x80 ), first._serviceA._listPushType[0] );
    SW_EXPECT_TRUE( second._serviceA._listPushType.empty() );

    SW_EXPECT_EQUAL( 2, fixture._host.sendPushToAll( kRangeB + 0x81, body ) );
    fixture.step( 6 );
    SW_EXPECT_EQUAL( size_t( 1 ), first._serviceB._listPushType.size() );
    SW_EXPECT_EQUAL( size_t( 1 ), second._serviceB._listPushType.size() );
    SW_EXPECT_TRUE( anonymous._serviceB._listPushType.empty() );
}

SW_TEST_CASE( OnlineServiceHostTest, PushFromAnAccountHonorsTheRecipientsBlockList )
{
    // 받는 계정 1 은 2 를 막았고, 계정 3 의 관계는 아직 읽지 않았다(Unknown). 막은 사람의 초대 알림(파티 초대)이 가지 않아야 한다.
    test::FakeAccountBlockList blockList;
    blockList._listBlocked.push_back( make_pair( AccountID( 1 ), AccountID( 2 ) ) );
    blockList._listUnknownOwner.push_back( 3 );
    blockList._bReadFails = true; // 알림은 저장소 읽기를 쓰지 않는다 — 부르면 실패로 드러난다

    HostFixture fixture;
    ClientSide  first( fixture._network, fixture.getPort() );
    ClientSide  third( fixture._network, fixture.getPort() );
    fixture._listClient = { &first, &third };
    fixture.step( 10 );
    (void)fixture.call( first, kRangeA + kLogin, 1 );
    (void)fixture.call( third, kRangeA + kLogin, 3 );
    fixture._host.setBlockList( &blockList );

    BitWriter body;
    body.writeVarUint( 3u );
    SW_EXPECT_TRUE( fixture._host.sendPushFrom( 2, 1, kRangeA + 0x80, body ) );  // 막혔다 — 이 서버에 있으니 중계하지 않게 true
    SW_EXPECT_TRUE( fixture._host.sendPushFrom( 2, 3, kRangeA + 0x80, body ) );  // 관계를 모른다 — 막힌 것처럼
    SW_EXPECT_FALSE( fixture._host.sendPushFrom( 2, 4, kRangeA + 0x80, body ) ); // 이 서버에 없다 — 부르는 쪽이 중계한다
    fixture.step( 6 );
    SW_EXPECT_TRUE( first._serviceA._listPushType.empty() );
    SW_EXPECT_TRUE( third._serviceA._listPushType.empty() );

    // 음성 대조: 막지 않은 사람 · 시스템 알림(보낸 계정 없음)은 간다. 목록을 떼면 막음을 보지 않는다.
    SW_EXPECT_TRUE( fixture._host.sendPushFrom( 5, 1, kRangeA + 0x80, body ) );
    SW_EXPECT_TRUE( fixture._host.sendPushFrom( kInvalidAccountID, 3, kRangeA + 0x80, body ) );
    fixture._host.setBlockList( nullptr );
    SW_EXPECT_TRUE( fixture._host.sendPushFrom( 2, 1, kRangeA + 0x80, body ) );
    fixture.step( 6 );
    SW_EXPECT_EQUAL( size_t( 2 ), first._serviceA._listPushType.size() );
    SW_EXPECT_EQUAL( size_t( 1 ), third._serviceA._listPushType.size() );
}

SW_TEST_CASE( OnlineServiceHostTest, RetryWithTheSameIdempotencyKeyRunsTheHandlerOnce )
{
    HostFixture fixture;
    ClientSide  client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    (void)fixture.call( client, kRangeA + kLogin, 11 );
    OnlineServiceClient::RequestParams params;
    params._idempotencyKey = NetIdempotencyKey::create();
    const int32 before     = fixture._serviceB._handledCount;
    SW_EXPECT_TRUE( fixture.call( client, kRangeB + kOnlineServiceHostTestCount, 0, params )._status == NetRequestStatus::Ok );
    SW_EXPECT_TRUE( fixture.call( client, kRangeB + kOnlineServiceHostTestCount, 0, params )._status == NetRequestStatus::Ok );
    SW_EXPECT_EQUAL( before + 1, fixture._serviceB._handledCount );
}

/** @brief [OnlineServiceHostTest] 다시 시도할 공통 오류(`OnlineError::isRetryable` — 일시 장애)는 기억하지 않아 같은 키의 재시도가 서비스에 다시 닿고, 끝난 오류는 기억한다 */
SW_TEST_CASE( OnlineServiceHostTest, RetryableErrorIsNotRememberedForTheSameKey )
{
    HostFixture fixture;
    ClientSide  client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    (void)fixture.call( client, kRangeA + kLogin, 11 );
    OnlineServiceClient::RequestParams params;
    params._idempotencyKey = NetIdempotencyKey::create();
    const int32 before     = fixture._serviceB._handledCount;
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, fixture.call( client, kRangeB + kFail, 0, params )._errorCode );
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, fixture.call( client, kRangeB + kFail, 0, params )._errorCode );
    SW_EXPECT_EQUAL( before + 2, fixture._serviceB._handledCount ); // 일시 장애는 기억하지 않았다

    fixture._serviceB._failErrorCode = OnlineError::kForbidden;
    SW_EXPECT_EQUAL( OnlineError::kForbidden, fixture.call( client, kRangeB + kFail, 0, params )._errorCode );
    SW_EXPECT_EQUAL( OnlineError::kForbidden, fixture.call( client, kRangeB + kFail, 0, params )._errorCode );
    SW_EXPECT_EQUAL( before + 3, fixture._serviceB._handledCount ); // 끝난 오류는 기억한 답이다
}

SW_TEST_CASE( OnlineServiceHostTest, CacheRepliesReachOnlyTheSubmittingService )
{
    MemoryCacheDatabase     database{ ClockReference::realTime() };
    MemoryCacheStore        writer( &database );
    MemoryCacheStore        hostCache( &database );
    OnlineServiceHost::Desc settings = HostFixture::makeSettings();
    settings._pCacheStore            = &hostCache;
    HostFixture fixture( settings );
    (void)writer.submit( CacheRequest::makeSet( "a", sw::CacheStoreTestAccess::makeValue( vector<uint8>{ 1 } ), sw::Duration::zero() ) );    // 요청 id 는 쓰지 않는다 — 결과는 답(완료)으로 받는다
    (void)writer.submit( CacheRequest::makeSet( "b", sw::CacheStoreTestAccess::makeValue( vector<uint8>{ 2, 2 } ), sw::Duration::zero() ) ); // 요청 id 는 쓰지 않는다 — 결과는 답(완료)으로 받는다
    fixture._serviceA._cacheKeyToRead   = "a";
    fixture._serviceB._cacheKeyToRead   = "b";
    fixture._serviceA._bReadCacheOnTick = SW_TRUE;
    fixture._serviceB._bReadCacheOnTick = SW_TRUE;
    fixture.step( 2 );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._serviceA._listCacheReply.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._serviceB._listCacheReply.size() );
    SW_EXPECT_TRUE( sw::CacheStoreTestAccess::getBytes( fixture._serviceA._listCacheReply[0] ) == vector<uint8>{ 1 } );
    SW_EXPECT_TRUE( ( sw::CacheStoreTestAccess::getBytes( fixture._serviceB._listCacheReply[0] ) == vector<uint8>{ 2, 2 } ) );
    SW_EXPECT_EQUAL( 0, CacheStoreRouterTestAccess::getPendingCount( fixture._host.getCacheRouter() ) );
    writer.shutdown();
}

SW_TEST_CASE( OnlineServiceHostTest, ServerBusMessagesFanOutToSubscribedServices )
{
    MetricRegistry          registry;
    ServerBusReadLog        readLog( registry );
    LocalServerBusBroker    broker;
    LocalServerBus          busOfHost( &broker, 1 );
    LocalServerBus          busOfOther( &broker, 2 );
    OnlineServiceHost::Desc settings = HostFixture::makeSettings();
    settings._pServerBusTransport    = &busOfHost;
    settings._pServerBusReadLog      = &readLog;
    HostFixture        fixture( settings );
    Subscription       subscriptionA = fixture._host.subscribeServerBus( "sd.changed", &fixture._serviceA );
    const Subscription subscriptionB = fixture._host.subscribeServerBus( "sd.changed", &fixture._serviceB );
    SW_EXPECT_LOG( "OnlineHost.BusSubscribeTwice" );
    SW_EXPECT_FALSE( fixture._host.subscribeServerBus( "sd.changed", &fixture._serviceB ).isActive() ); // 두 번 — 받지 않는다(한 번만 받는다)
    const uint8 arrPayload[1] = { 4 };
    busOfOther.publish( "sd.changed", arrPayload, 1 );
    fixture.step( 1 );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._serviceA._listBusMessage.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._serviceB._listBusMessage.size() );
    SW_EXPECT_EQUAL( uint64( 2 ), fixture._serviceA._listBusMessage[0].getOriginServerID() );
    SW_REQUIRE_TRUE( fixture._host.getServerBus() != nullptr ); // 키트는 전송이 아니라 타입 있는 앞을 받는다
    SW_EXPECT_EQUAL( uint64( 1 ), fixture._host.getServerBus()->getServerID() );

    subscriptionA.reset();
    busOfOther.publish( "sd.changed", arrPayload, 1 );
    fixture.step( 1 );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._serviceA._listBusMessage.size() );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture._serviceB._listBusMessage.size() ); // 주제는 아직 열려 있다
}

/** @brief [OnlineServiceHostTest] 버스 없는 호스트에 구독을 거는 것은 조립 오류다 — 조용히 넘기면 그 주제의 다른 서버 알림이 영영 오지 않는다 */
SW_TEST_CASE( OnlineServiceHostTest, SubscribingWithoutABusTransportIsAnAssemblyError )
{
    HostFixture fixture( HostFixture::makeSettings() );
    SW_EXPECT_LOG( "OnlineHost.BusSubscribeWithoutTransport" );
    SW_EXPECT_FALSE( fixture._host.subscribeServerBus( "sd.changed", &fixture._serviceA ).isActive() ); // 빈 구독 — 부르는 쪽이 `getServerBus` 로 먼저 가른다
}

/**
 * @brief [OnlineServiceHostTest] 서비스 객체는 호스트보다 늦게 내려가도 된다 — 호스트가 내려가며 서비스마다 한 번 알리고, 알리기 전에 기다리던 캐시 요청은 Unavailable 로 끝낸다
 */
SW_TEST_CASE( OnlineServiceHostTest, ShutdownTellsEveryServiceOnceAfterPendingCacheReplies )
{
    MemoryCacheDatabase     database{ ClockReference::realTime() };
    MemoryCacheStore        hostCache( &database );
    MetricRegistry          registry;
    ServerBusReadLog        readLog( registry );
    LocalServerBusBroker    broker;
    LocalServerBus          busOfHost( &broker, 1 );
    OnlineServiceHost::Desc settings = HostFixture::makeSettings();
    settings._pCacheStore            = &hostCache;
    settings._pServerBusTransport    = &busOfHost;
    settings._pServerBusReadLog      = &readLog;
    HostFixture        fixture( settings );
    const Subscription subscription    = fixture._host.subscribeServerBus( "sd.changed", &fixture._serviceA );
    const Subscription cacheReplyOwner = fixture._host.getCacheRouter().createReplySubscription();
    fixture._host.getCacheRouter().submit( CacheRequest::makeGet( "never.pumped" ),
                                           cacheReplyOwner, [&fixture]( const CacheReply& reply )
    { fixture._serviceA.onCacheReply( reply ); } );
    fixture._host.shutdown();
    SW_EXPECT_EQUAL( 1, fixture._serviceA._hostShutdownCount );
    SW_EXPECT_EQUAL( 1, fixture._serviceB._hostShutdownCount );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._serviceA._listCacheReply.size() );
    SW_EXPECT_TRUE( fixture._serviceA._listCacheReply[0]._result == ServiceStoreResult::Unavailable );
    SW_EXPECT_EQUAL( 1, fixture._serviceA._cacheReplyCountAtHostShutdown ); // 답이 먼저
    fixture._host.shutdown();                                               // 두 번째는 아무것도 하지 않는다
    SW_EXPECT_EQUAL( 1, fixture._serviceA._hostShutdownCount );
}

SW_TEST_CASE( OnlineServiceHostTest, SharedEndpointClientsEachHelloAndGetTheirOwnPushes )
{
    HostFixture        fixture;
    SharedEndpointBots bots( fixture._network, fixture.getPort() );
    for ( int32 index = 0; index < 10; ++index )
    {
        bots.poll();
        fixture.step( 1 );
    }
    SW_REQUIRE_TRUE( bots._arrClient[0].isReady() && bots._arrClient[1].isReady() );
    ResponseRecord arrRecord[2];
    for ( int32 index = 0; index < 2; ++index )
    {
        BitWriter body;
        body.writeVarUint( 100u + static_cast<uint64>( index ) );
        (void)bots._arrClient[index].sendRequest( kRangeA + kLogin, body, OnlineServiceClient::RequestParams{},
                                                  SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &ResponseRecord::onResponse, &arrRecord[index] ) );
    }
    for ( int32 index = 0; index < 10; ++index )
    {
        bots.poll();
        fixture.step( 1 );
    }
    SW_EXPECT_TRUE( arrRecord[0]._status == NetRequestStatus::Ok && arrRecord[1]._status == NetRequestStatus::Ok );
    SW_EXPECT_TRUE( fixture._host.sendPush( 101, kRangeA + 0x90, BitWriter{} ) );
    for ( int32 index = 0; index < 4; ++index )
    {
        fixture.step( 1 );
        bots.poll();
    }
    SW_EXPECT_TRUE( bots._arrService[0]._listPushType.empty() );
    SW_EXPECT_EQUAL( size_t( 1 ), bots._arrService[1]._listPushType.size() );
}

SW_TEST_CASE( OnlineServiceHostTest, TraceIDReachesTheServiceLogContextWithTheAccount )
{
    HostFixture fixture;
    ClientSide  client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    (void)fixture.call( client, kRangeA + kLogin, 21 );
    LogContext caller;
    caller._traceID = LogTraceID{ 0x5, 0x6 };
    ResponseRecord record;
    {
        LogContext::Scope scope( caller ); // 클라이언트 쪽 문맥 — 요청 머리에 실린다
        BitWriter         body;
        body.writeVarUint( 0u );
        (void)client._client.sendRequest( kRangeA + kSecure, body, OnlineServiceClient::RequestParams{}, SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &ResponseRecord::onResponse, &record ) );
    }
    for ( int32 attempt = 0; attempt < 50 && record._bAnswered == false; ++attempt )
    {
        fixture.step( 1 ); // 문맥 밖 — 서비스의 문맥은 호스트가 건 것이다
    }
    SW_REQUIRE_TRUE( record._bAnswered );
    SW_EXPECT_TRUE( fixture._serviceA._lastTraceID == caller._traceID );
    SW_EXPECT_TRUE( fixture._serviceA._lastLogContext._traceID == caller._traceID );
    SW_EXPECT_EQUAL( fixture._serviceA._lastLogContext._principalID, uint64( 21 ) );
    SW_EXPECT_TRUE( LogContextTestAccess::isEmpty( LogContext::getCurrent() ) );
}

/** @brief [OnlineServiceHostTest] 서비스마다 기다리는 호출 상한(저장소 대기 상한, 감사 O-3)이 없으면 기동하지 않는다 — 상한 없는 대기열로 조용히 돌지 않는다 */
SW_TEST_CASE( OnlineServiceHostTest, InitializeRefusesMissingPendingCallLimit )
{
    LoopbackStreamNetwork        network{ 13u };
    unique_ptr<IStreamTransport> transport = network.createTransport();
    OnlineServiceHost::Desc      settings  = HostFixture::makeSettings();
    settings._maxPendingCallsPerService    = 0;
    OnlineServiceHost host;
    SW_EXPECT_FALSE( host.initialize( transport.get(), settings ).has_value() );
}

/** @brief [OnlineServiceHostTest] 요청 도배 창을 셀 캐시가 없거나 버스트가 2 보다 작으면(창 한도가 0) 기동하지 않는다. 서버마다 메모리에 세는 갈래로 물러나지 않는다 */
SW_TEST_CASE( OnlineServiceHostTest, InitializeRefusesMissingCacheOrBurstBelowTwo )
{
    LoopbackStreamNetwork        network{ 13u };
    unique_ptr<IStreamTransport> transport = network.createTransport();
    test::MemoryCacheFixture     cache;
    {
        OnlineServiceHost host;
        SW_EXPECT_FALSE( host.initialize( transport.get(), HostFixture::makeSettings() ).has_value() ); // 캐시 없음
    }
    {
        OnlineServiceHost::Desc settings = HostFixture::makeSettings();
        settings._pCacheStore            = &cache._store;
        settings._requestBurstPerRemote  = 1;
        OnlineServiceHost host;
        SW_EXPECT_FALSE( host.initialize( transport.get(), settings ).has_value() );
    }
    {
        OnlineServiceHost::Desc settings = HostFixture::makeSettings();
        settings._pCacheStore            = &cache._store;
        settings._requestBurstPerAccount = 1;
        OnlineServiceHost host;
        SW_EXPECT_FALSE( host.initialize( transport.get(), settings ).has_value() );
    }
}

/** @brief [OnlineServiceHostTest] 캐시가 요청을 세지 못하면 받지 않는다(fail-closed). 서비스에 닿지 않고 kUnavailable 로 답한다 */
SW_TEST_CASE( OnlineServiceHostTest, RequestsAreRefusedWhenTheCacheCannotCount )
{
    HostFixture fixture;
    ClientSide  client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    SW_REQUIRE_TRUE( client._client.isReady() );
    SW_REQUIRE_TRUE( fixture.call( client, kRangeA + kEcho, 1 )._status == NetRequestStatus::Ok );
    const int32 before = fixture._serviceA._handledCount;
    fixture._cache._store.shutdown(); // 이 뒤의 셈은 모두 Unavailable 로 돌아온다
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, fixture.call( client, kRangeA + kEcho, 1 )._errorCode );
    SW_EXPECT_EQUAL( before, fixture._serviceA._handledCount );
}

/** @brief [OnlineServiceHostTest] 한 캐시를 나눈 두 호스트는 계정 하나의 요청 창을 함께 센다. 서버를 바꿔 다시 접속해도 한도가 다시 차지 않는다 */
SW_TEST_CASE( OnlineServiceHostTest, TwoHostsShareOneAccountRequestWindow )
{
    // 서버마다 제 캐시 연결(저장소)을 두고 데이터는 하나를 나눈다. 연결 하나를 둘이 나누면 한쪽 라우터가 다른 쪽 답까지 가져간다
    ManualClock             clock{ MonotonicMilliseconds{ 1000 } };
    MemoryCacheDatabase     database{ clock };
    MemoryCacheStore        storeOfFirst( &database );
    MemoryCacheStore        storeOfSecond( &database );
    OnlineServiceHost::Desc settings = HostFixture::makeSettings();
    settings._requestBurstPerAccount = 6; // 창은 3 개 · 0.3 초다(기본 보충 간격 100 ms). 시계를 밀지 않아 창이 닫히지 않는다
    settings._pCacheStore            = &storeOfFirst;
    HostFixture first( settings );
    settings._pCacheStore = &storeOfSecond;
    HostFixture second( settings );
    ClientSide  clientOfFirst( first._network, first.getPort() );
    ClientSide  clientOfSecond( second._network, second.getPort() );
    first._listClient.push_back( &clientOfFirst );
    second._listClient.push_back( &clientOfSecond );
    first.step( 10 );
    second.step( 10 );
    SW_REQUIRE_TRUE( clientOfFirst._client.isReady() && clientOfSecond._client.isReady() );
    SW_REQUIRE_TRUE( first.call( clientOfFirst, kRangeA + kLogin, 7 )._status == NetRequestStatus::Ok ); // 로그인은 주소 창으로 센다
    SW_REQUIRE_TRUE( second.call( clientOfSecond, kRangeA + kLogin, 7 )._status == NetRequestStatus::Ok );

    SW_EXPECT_TRUE( first.call( clientOfFirst, kRangeA + kEcho, 1 )._status == NetRequestStatus::Ok );
    SW_EXPECT_TRUE( first.call( clientOfFirst, kRangeA + kEcho, 1 )._status == NetRequestStatus::Ok );
    SW_EXPECT_TRUE( second.call( clientOfSecond, kRangeA + kEcho, 1 )._status == NetRequestStatus::Ok );
    SW_EXPECT_EQUAL( OnlineError::kRateLimited, second.call( clientOfSecond, kRangeA + kEcho, 1 )._errorCode ); // 서버마다 셌다면 통과했다
    SW_EXPECT_EQUAL( OnlineError::kRateLimited, first.call( clientOfFirst, kRangeA + kEcho, 1 )._errorCode );
}

/** @brief [OnlineServiceHostTest] 무게를 적은 메서드는 계정 창에서 그만큼 센다. 적지 않은 메서드는 하나로 센다 */
SW_TEST_CASE( OnlineServiceHostTest, WeightedMethodsUseMoreOfTheAccountWindow )
{
    OnlineServiceHost::Desc settings                           = HostFixture::makeSettings();
    settings._requestBurstPerAccount                           = 8; // 창은 4 개다
    settings._mapRequestWeight["OnlineServiceHostTest.A.Echo"] = 3;
    HostFixture fixture( settings );
    ClientSide  client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    (void)fixture.call( client, kRangeA + kLogin, 7 ); // 로그인은 주소 창으로 센다
    SW_EXPECT_TRUE( fixture.call( client, kRangeA + kEcho, 1 )._status == NetRequestStatus::Ok );   // 3
    SW_EXPECT_TRUE( fixture.call( client, kRangeA + kSecure, 1 )._status == NetRequestStatus::Ok ); // 4
    SW_EXPECT_EQUAL( OnlineError::kRateLimited, fixture.call( client, kRangeA + kEcho, 1 )._errorCode );
}

/** @brief [OnlineServiceHostTest] 요청 무게의 이름이 없는 메서드거나 값이 계정 창에 맞지 않으면 기동하지 않는다. 적은 무게가 조용히 빠지지 않는다 */
SW_TEST_CASE( OnlineServiceHostTest, InitializeRefusesRequestWeightsThatCannotApply )
{
    LoopbackStreamNetwork        network{ 13u };
    unique_ptr<IStreamTransport> transport = network.createTransport();
    test::MemoryCacheFixture     cache;
    OnlineServiceHost::Desc      settings = HostFixture::makeSettings();
    settings._pCacheStore                 = &cache._store;
    settings._requestBurstPerAccount      = 8; // 창은 4 개다
    for ( const auto& [pName, weight] : { pair<const utf8*, int32>{ "OnlineServiceHostTest.A.Missing", 2 }, pair<const utf8*, int32>{ "OnlineServiceHostTest.Missing.Echo", 2 }, pair<const utf8*, int32>{ "Echo", 2 },
                                          pair<const utf8*, int32>{ "OnlineServiceHostTest.A.Echo", 0 }, pair<const utf8*, int32>{ "OnlineServiceHostTest.A.Echo", 5 } } )
    {
        settings._mapRequestWeight.clear();
        settings._mapRequestWeight[string( pName )] = weight;
        OnlineServiceHost host;
        SW_EXPECT_FALSE_MSG( host.initialize( transport.get(), settings ).has_value(), pName );
    }
}

/** @brief [OnlineServiceHostTest] 클라이언트 재시도: 적용하지 않은 거절(kBusy · kRateLimited)은 지터 백오프로 상한까지 다시 보내고, kUnavailable 은 멱등 키가 있을 때만, 끝난 오류는 다시 보내지 않는다 */
SW_TEST_CASE( OnlineServiceHostTest, ClientRetriesBusyWithBackoffUpToTheLimit )
{
    HostFixture fixture;
    ClientSide  client( fixture._network, fixture.getPort(), OnlineServiceClientDesc::RetryPolicy::make( 2 ) );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    (void)fixture.call( client, kRangeA + kLogin, 12 );

    fixture._serviceB._failErrorCode = OnlineError::kBusy;
    int32 before                     = fixture._serviceB._handledCount;
    SW_EXPECT_EQUAL( OnlineError::kBusy, fixture.call( client, kRangeB + kFail, 0 )._errorCode ); // 마지막 답으로 한 번 끝난다
    SW_EXPECT_EQUAL( before + 3, fixture._serviceB._handledCount );                               // 처음 + 다시 두 번

    fixture._serviceB._failErrorCode = OnlineError::kUnavailable;
    before                           = fixture._serviceB._handledCount;
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, fixture.call( client, kRangeB + kFail, 0 )._errorCode );
    SW_EXPECT_EQUAL( before + 1, fixture._serviceB._handledCount ); // 멱등 키가 없으면 적용됐는지 모르므로 다시 보내지 않는다
    OnlineServiceClient::RequestParams keyed;
    keyed._idempotencyKey = NetIdempotencyKey::create();
    before                = fixture._serviceB._handledCount;
    SW_EXPECT_EQUAL( OnlineError::kUnavailable, fixture.call( client, kRangeB + kFail, 0, keyed )._errorCode );
    SW_EXPECT_EQUAL( before + 3, fixture._serviceB._handledCount );

    fixture._serviceB._failErrorCode = OnlineError::kForbidden;
    before                           = fixture._serviceB._handledCount;
    SW_EXPECT_EQUAL( OnlineError::kForbidden, fixture.call( client, kRangeB + kFail, 0 )._errorCode );
    SW_EXPECT_EQUAL( before + 1, fixture._serviceB._handledCount );
}

/** @brief [OnlineServiceHostTest] 도배 제한에 걸린 요청은 서버가 답한 시간(창이 닫힐 때)만큼 기다렸다가 다시 보낸다. 백오프만 따르면 창 안에서 재시도를 다 쓴다 */
SW_TEST_CASE( OnlineServiceHostTest, ClientWaitsForTheRateLimitWindow )
{
    OnlineServiceHost::Desc settings = HostFixture::makeSettings();
    settings._requestBurstPerAccount = 6; // 창은 3 개 · 0.3 초다(기본 보충 간격 100 ms)
    HostFixture fixture( settings );
    ClientSide  client( fixture._network, fixture.getPort(), OnlineServiceClientDesc::RetryPolicy::make( 1 ) ); // 첫 백오프는 0.1 초 안이다
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    (void)fixture.call( client, kRangeA + kLogin, 12 );
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_REQUIRE_TRUE( fixture.call( client, kRangeA + kEcho, 1 )._status == NetRequestStatus::Ok );
    }

    ResponseRecord over;
    (void)client._client.sendRequest( kRangeA + kEcho, BitWriter{}, OnlineServiceClient::RequestParams{}, SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &ResponseRecord::onResponse, &over ) );
    for ( int32 index = 0; index < 60 && over._bAnswered == false; ++index )
    {
        fixture._cache._clock.advance( Duration::fromMilliseconds( 10 ) ); // 창은 캐시 시계로 닫힌다. 리그의 한 걸음과 같은 길이다
        fixture.step( 1 );
    }
    SW_REQUIRE_TRUE( over._bAnswered );
    SW_EXPECT_EQUAL( OnlineError::kOk, over._errorCode );
}

/**
 * @brief [OnlineServiceHostTest] 관측 — 호스트는 닫힌 서비스 연결을 사유마다 세고, 전송 누계(받은 수락 · 연결 상한으로 받지 않은 수락)를 지표로 올린다
 * @details 고치기 전에는 닫힘 사유를 읽지 않고 버렸고 받지 않은 수락은 로그에도 지표에도 없었다 — 쉼 · 핸드셰이크 시한이나 상한으로 끊긴 수가 운영 화면에 보이지 않았다.
 */
SW_TEST_CASE( OnlineServiceHostTest, StreamMetricsCountDisconnectsByReasonAndRefusedAccepts )
{
    MetricRegistry          registry; // 호스트보다 먼저 서고 늦게 진다(호스트가 시리즈를 빌린다)
    OnlineServiceHost::Desc settings            = HostFixture::makeSettings();
    settings._pMetricRegistry                   = &registry;
    settings._transportSettings._maxConnections = 1;
    HostFixture fixture( settings );
    const auto  readCounter = [&registry]( const utf8* pName )
    { return registry.registerCounter( pName, "" )->getValue(); };
    const auto readDisconnectCount = [&registry]( StreamCloseReason reason )
    {
        const vector<MetricRegistry::Label> listLabel{
            MetricRegistry::Label{ "reason", EnumNameCache::getEnumName( reason ) }
        };
        return registry.registerCounter( "service_stream_disconnects_total", "", listLabel )->getValue();
    };

    // 다른 빌드의 Hello 는 서버가 답한 뒤 닫는다 — 이쪽이 닫은 사유로 센다.
    {
        RawClientSide raw( fixture._network, fixture.getPort() );
        for ( int32 index = 0; index < 4; ++index )
        {
            raw.poll();
            fixture.step( 1 );
        }
        raw.sendHello( OnlineProtocolRegistry::computeSchemaHash() + 1 );
        raw.waitAnswer( fixture );
        for ( int32 index = 0; index < 6; ++index )
        {
            raw.poll();
            fixture.step( 1 );
        }
        SW_REQUIRE_EQUAL( 0, fixture._host.getConnectionCount() );
    }
    SW_EXPECT_EQUAL( uint64{ 1 }, readDisconnectCount( StreamCloseReason::LocalClose ) );
    SW_EXPECT_EQUAL( uint64{ 1 }, readCounter( "service_stream_accepted_total" ) );

    ClientSide client( fixture._network, fixture.getPort() );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    SW_REQUIRE_EQUAL( 1, fixture._host.getConnectionCount() );

    // 연결 상한(1)을 넘는 둘째 연결은 받지 않는다 — 위로 알리지 않지만 지표에는 남는다.
    {
        RawClientSide refused( fixture._network, fixture.getPort() );
        refused.poll();
        fixture.step( 2 );
    }
    SW_EXPECT_EQUAL( uint64{ 1 }, readCounter( "service_stream_rejected_at_capacity_total" ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, readCounter( "service_stream_rejected_per_remote_total" ) );
    SW_EXPECT_EQUAL( uint64{ 2 }, readCounter( "service_stream_accepted_total" ) );
    SW_EXPECT_EQUAL( 1, fixture._host.getConnectionCount() );

    // 클라이언트가 내려가면 저쪽이 닫은 사유(끊김 · 닫힘) 가운데 하나로 센다.
    fixture._listClient.clear();
    client._client.shutdown();
    fixture.step( 4 );
    SW_REQUIRE_EQUAL( 0, fixture._host.getConnectionCount() );
    SW_EXPECT_EQUAL( uint64{ 1 }, readDisconnectCount( StreamCloseReason::Reset ) + readDisconnectCount( StreamCloseReason::RemoteClose ) );
    SW_EXPECT_EQUAL( uint64{ 1 }, readDisconnectCount( StreamCloseReason::LocalClose ) );
    SW_EXPECT_TRUE( registry.registerGauge( "service_stream_open_connections", "" )->getValue() < 0.5 ); // 전송이 연 연결이 없다
}

/**
 * @brief [OnlineServiceHostTest] 관측 — 연결이 열린 채 호스트를 내리면 그 연결을 종료 사유로 세고 열린 연결 게이지를 0 으로 두며, 같은 전송 · 레지스트리로 다시 띄워도 지난 누계를 두 번 세지 않는다
 * @details 고치기 전에는 내릴 때 닫힌 연결이 어느 사유에도 없고 게이지가 1 로 남았으며, 다시 띄운 호스트의 첫 갱신이 전송의 옛 누계를 통째로 더해 수락이 2 가 됐다.
 */
SW_TEST_CASE( OnlineServiceHostTest, StreamMetricsCloseOutOnShutdownAndDoNotRecountAfterARestart )
{
    MetricRegistry          registry; // 호스트보다 먼저 서고 늦게 진다(호스트가 시리즈를 빌린다)
    OnlineServiceHost::Desc settings = HostFixture::makeSettings();
    settings._pMetricRegistry        = &registry;
    HostFixture    fixture( settings );
    ClientSide     client( fixture._network, fixture.getPort() );
    MetricCounter* pAccepted = registry.registerCounter( "service_stream_accepted_total", "" );
    MetricGauge*   pOpen     = registry.registerGauge( "service_stream_open_connections", "" );
    fixture._listClient.push_back( &client );
    fixture.step( 10 );
    SW_REQUIRE_EQUAL( 1, fixture._host.getConnectionCount() );
    SW_EXPECT_EQUAL( uint64{ 1 }, pAccepted->getValue() );
    SW_EXPECT_TRUE( pOpen->getValue() > 0.5 );

    fixture._listClient.clear();
    fixture._host.shutdown();
    const vector<MetricRegistry::Label> listShutdownLabel{
        MetricRegistry::Label{ "reason", EnumNameCache::getEnumName( StreamCloseReason::Shutdown ) }
    };
    SW_EXPECT_EQUAL( uint64{ 1 }, registry.registerCounter( "service_stream_disconnects_total", "", listShutdownLabel )->getValue() );
    SW_EXPECT_TRUE( pOpen->getValue() < 0.5 );
    SW_EXPECT_EQUAL( uint64{ 1 }, pAccepted->getValue() );

    settings._pCacheStore = &fixture._cache._store;
    OnlineServiceHost    restarted;
    const expected<void> result = restarted.initialize( fixture._hostTransport.get(), settings );
    SW_REQUIRE_TRUE( result.has_value() );
    restarted.update( fixture._clock._serverTime );
    SW_EXPECT_EQUAL( uint64{ 1 }, pAccepted->getValue() );
    SW_EXPECT_TRUE( pOpen->getValue() < 0.5 );
}

SW_TEST_FILE_END()

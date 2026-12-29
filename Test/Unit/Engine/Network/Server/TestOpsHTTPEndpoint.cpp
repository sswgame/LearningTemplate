#include "pch.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/TimePointFwd.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Diagnostics/Observability/MetricRegistry.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Network/HTTP/HTTPMessageParser.h"
#include "Engine/Network/Server/OpsHTTPEndpoint.h"
#include "Engine/Network/Server/ServiceHealthRegistry.h"

#include "Foundation/Network/Transport/Datagram/UDPNetTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestOpsHTTPEndpoint )

// 운영 HTTP — 경로 셋 · 405 · 404 · 400 · Content-Length(전송 없이), 루프백 위 /metrics · 머리 상한 431 · 조각난 머리 · 요청 마감 408, 실제 소켓(이 기계 주소)의 /healthz,
// 게임 UDP 포트(NetSessionSubsystem)의 샤드 지표가 /metrics 에 보인다(감사 N-7).

using namespace sw;

namespace
{
    /** @struct OpsHTTPEndpointTestAccess @brief `OpsHTTPEndpoint` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct OpsHTTPEndpointTestAccess
    {
        static constexpr const utf8* kServerField = "_server";
        static constexpr const utf8* kMakeResponse = "makeResponse";
        static constexpr const utf8* kRespond = "respond";

        static uint16 getListenPort( const OpsHTTPEndpoint& self )
        {
            return test::ReflectedFieldRead::readReference<HTTPServer>( self, kServerField ).getListenPort();
        }
        static int32 makeResponse( string_view requestHead, const MetricRegistry& metricRegistry, const ServiceHealthRegistry* pHealthRegistry, MonotonicNanoseconds now, const SecretText& bearerToken, string& outResponse ) { return test::ReflectedMethod<int32( string_view, const MetricRegistry&, const ServiceHealthRegistry*, MonotonicNanoseconds, const SecretText&, string& )>::callStatic<OpsHTTPEndpoint>( kMakeResponse, requestHead, metricRegistry, pHealthRegistry, now, bearerToken, outResponse ); }
        static void  respond( const HTTPServerRequest& request, const NetAddress& bindAddress, const MetricRegistry& metricRegistry, const ServiceHealthRegistry* pHealthRegistry, MonotonicNanoseconds now, const SecretText& bearerToken, HTTPServerResponse& outResponse ) { test::ReflectedMethod<void( const HTTPServerRequest&, const NetAddress&, const MetricRegistry&, const ServiceHealthRegistry*, MonotonicNanoseconds, const SecretText&, HTTPServerResponse& )>::callStatic<OpsHTTPEndpoint>( kRespond, request, bindAddress, metricRegistry, pHealthRegistry, now, bearerToken, outResponse ); }
    };

    /** @brief 받은 바이트와 닫힘을 모으는 클라이언트입니다. 실제 전송에서는 I/O 스레드가 쓴다. */
    class OpsHTTPTestClient final : public IStreamHandler
    {
    public:
        atomic<bool>           _bOpened{ false };
        atomic<bool>           _bClosed{ false };
        mutex                  _mutex{};
        string                 _received{};
        StreamConnectionHandle _handle{};
        void                   onStreamOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)remote;
            (void)origin;
            scoped_lock<mutex> lock{ _mutex };
            _handle = handle;
            _bOpened.store( true, std::memory_order_release );
        }

        void onStreamReceived( StreamConnectionHandle handle, const uint8* pData, int32 size ) override
        {
            (void)handle;
            scoped_lock<mutex> lock{ _mutex };
            _received.append( reinterpret_cast<const utf8*>( pData ), static_cast<size_t>( size ) );
        }

        void onStreamClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)handle;
            (void)reason;
            _bClosed.store( true, std::memory_order_release );
        }

        string getReceived()
        {
            scoped_lock<mutex> lock{ _mutex };
            return _received;
        }

        StreamConnectionHandle getHandle()
        {
            scoped_lock<mutex> lock{ _mutex };
            return _handle;
        }
    };

    /** @brief 루프백 망 위의 엔드포인트 + 클라이언트 하나(한 스레드, 결정적). */
    struct OpsLoopbackFixture
    {
        LoopbackStreamNetwork        _network{ 3u };
        unique_ptr<IStreamTransport> _serverTransport{ _network.createTransport() };
        unique_ptr<IStreamTransport> _clientTransport{ _network.createTransport() };
        IStreamTransport*            _pServerTransport{ _serverTransport.get() }; ///< 엔드포인트가 넘겨받은 뒤에도 이 픽스처가 돌린다(I/O 스레드 없음)
        MetricRegistry               _metrics{};
        ServiceHealthRegistry        _health{ Duration::fromSeconds( 10 ) };
        ManualClock                  _clock{ MonotonicMilliseconds{ 0 } }; ///< 요청 마감은 이 시계를 밀어 넘긴다
        OpsHTTPEndpoint              _endpoint{ _clock };
        OpsHTTPTestClient                 _probe{};

        static constexpr Duration kRequestTimeout = Duration::fromMilliseconds( 5000 );

        ~OpsLoopbackFixture()
        {
            _endpoint.shutdown();
            _clientTransport->shutdown();
        }

        bool start()
        {
            StreamTransportDesc settings;
            settings._ioThreadCount = 0;
            OpsHTTPEndpointDesc opsSettings;
            opsSettings._bindAddress    = NetAddress::makeLoopback( 0 );
            opsSettings._requestTimeout = kRequestTimeout;
            const bool bEndpoint        = _endpoint.initialize( std::move( _serverTransport ), settings, opsSettings, _metrics, &_health );
            const bool bClient          = _clientTransport->initialize( &_probe, settings );
            if ( bEndpoint == false || bClient == false )
                return false;
            (void)_clientTransport->connect( NetAddress::makeLoopback( OpsHTTPEndpointTestAccess::getListenPort( _endpoint ) ) );
            poll( 20 );
            return _probe._bOpened.load( std::memory_order_acquire );
        }

        void poll( int32 roundCount ) const
        {
            for ( int32 round = 0; round < roundCount; ++round )
            {
                (void)_pServerTransport->pollIO( 0 );
                (void)_clientTransport->pollIO( 0 );
            }
        }

        void send( string_view text )
        {
            (void)_clientTransport->send( _probe.getHandle(), reinterpret_cast<const uint8*>( text.data() ), static_cast<int32>( text.size() ) );
        }
    };
} // namespace

SW_TEST_CASE( OpsHTTPEndpointTest, RoutesAndStatusCodes )
{
    MetricRegistry        metrics;
    ServiceHealthRegistry health{ Duration::fromSeconds( 10 ) };
    metrics.registerCounter( "probe_total", "Probe" )->add( 2 );
    string response;
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /metrics HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, {}, response ), 200 );
    SW_EXPECT_TRUE( StringUtil::startsWith( response, "HTTP/1.1 200 OK\r\n" ) );
    SW_EXPECT_TRUE( response.find( "Content-Type: text/plain; version=0.0.4" ) != string::npos );
    SW_EXPECT_TRUE( response.find( "probe_total 2\n" ) != string::npos );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /healthz HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, {}, response ), 503 ); // 틱 없음
    health.markTick( MonotonicNanoseconds{} );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /healthz?verbose=1 HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, {}, response ), 200 );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "POST /metrics HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, {}, response ), 405 );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /nothing HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, {}, response ), 404 );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "garbage", metrics, &health, MonotonicNanoseconds{}, {}, response ), 400 );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /metrics HTTP/1.1\r\nHost: localhost\r\nContent-Length: 1\r\nTransfer-Encoding: chunked", metrics, &health, MonotonicNanoseconds{}, {}, response ),
                     400 );                                                                                                                                                                            // 밀반입 꼴
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /metrics HTTP/1.1\r\nHost: localhost\r\n Authorization: Bearer x", metrics, &health, MonotonicNanoseconds{}, {}, response ), 400 ); // 접힌 줄
    const int32 store = health.registerCheck( "service_store", true );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /readyz HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, {}, response ), 503 ); // 필수 검사 미확인
    health.setCheck( store, HealthState::Ok, "" );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /readyz HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, {}, response ), 200 );
    SW_EXPECT_TRUE( response.find( "check service_store ok\n" ) != string::npos );
    health.setDraining( true );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /readyz HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, {}, response ), 503 );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /healthz HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, {}, response ), 200 ); // 비우는 중에도 살아 있다
}

/**
 * @brief [OpsHTTPEndpointTest] HTTP/1.1 요청은 Host 가 한 줄 있어야 하고(400), 루프백 바인드는 이 기계 이름이 아닌 Host 에 421 로 답한다(DNS 리바인딩)
 * @details 음성 대조: 사설 주소 바인드는 이름으로 적은 스크레이프 대상을 받는다. 421 은 인증 앞이라 토큰이 있어도 같다.
 */
SW_TEST_CASE( OpsHTTPEndpointTest, HostMustNameThisMachineOnALoopbackBind )
{
    MetricRegistry        metrics;
    ServiceHealthRegistry health{ Duration::fromSeconds( 10 ) };
    health.markTick( MonotonicNanoseconds{} );
    metrics.registerCounter( "probe_total", "Probe" )->add( 1 );
    string response;
    for ( const string_view local : { string_view{ "GET /healthz HTTP/1.1\r\nHost: localhost:9100" }, string_view{ "GET /healthz HTTP/1.1\r\nHost: 127.0.0.1:9100" },
                                      string_view{ "GET /healthz HTTP/1.1\r\nHost: [::1]:9100" }, string_view{ "GET /healthz HTTP/1.1\r\nHost: LOCALHOST" },
                                      string_view{ "GET /healthz HTTP/1.0" } } )
    {
        SW_EXPECT_TRUE_MSG( OpsHTTPEndpointTestAccess::makeResponse( local, metrics, &health, MonotonicNanoseconds{}, {}, response ) == 200, string( local ).c_str() );
    }
    for ( const string_view rebound : { string_view{ "GET /metrics HTTP/1.1\r\nHost: attacker.example" }, string_view{ "GET /metrics HTTP/1.1\r\nHost: attacker.example:9100" },
                                        string_view{ "GET /metrics HTTP/1.1\r\nHost: 10.0.0.5:9100" }, string_view{ "GET /metrics HTTP/1.0\r\nHost: localhost.attacker.example" } } )
    {
        SW_EXPECT_TRUE_MSG( OpsHTTPEndpointTestAccess::makeResponse( rebound, metrics, &health, MonotonicNanoseconds{}, {}, response ) == 421, string( rebound ).c_str() );
        SW_EXPECT_TRUE( response.find( "probe_total" ) == string::npos );
    }
    SW_EXPECT_TRUE( StringUtil::startsWith( response, "HTTP/1.1 421 Misdirected Request\r\n" ) );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /metrics HTTP/1.1\r\nHost: attacker.example\r\nAuthorization: Bearer s3cret", metrics, &health, MonotonicNanoseconds{}, "s3cret", response ), 421 );
    for ( const string_view bad : { string_view{ "GET /metrics HTTP/1.1" }, string_view{ "GET /metrics HTTP/1.1\r\nHost: localhost\r\nHost: localhost" },
                                    string_view{ "GET /metrics HTTP/1.1\r\nHost: local host" } } )
    {
        SW_EXPECT_TRUE_MSG( OpsHTTPEndpointTestAccess::makeResponse( bad, metrics, &health, MonotonicNanoseconds{}, {}, response ) == 400, string( bad ).c_str() );
    }

    HTTPServerRequest request;
    request._method          = HTTPMethod::Get;
    request._path            = "/healthz";
    HTTPHeader& host         = request._listHeader.emplace_back();
    host._name               = "Host";
    host._value              = "gameserver.internal:9100";
    HTTPServerResponse privateBind;
    OpsHTTPEndpointTestAccess::respond( request, NetAddress::make( 10, 1, 2, 3, 9100 ), metrics, &health, MonotonicNanoseconds{}, {}, privateBind );
    SW_EXPECT_EQUAL( HTTPConstant::kStatusOk, privateBind._statusCode );
    HTTPServerResponse loopbackBind;
    OpsHTTPEndpointTestAccess::respond( request, NetAddress::makeLoopback( 9100 ), metrics, &health, MonotonicNanoseconds{}, {}, loopbackBind );
    SW_EXPECT_EQUAL( HTTPConstant::kStatusMisdirectedRequest, loopbackBind._statusCode );
}

/**
 * @brief [OpsHTTPEndpointTest] 토큰이 있으면 지표는 Bearer 가 같아야 하고, 탐침은 상태 코드만 받는다 · 토큰 없이는 루프백 · 사설 바인드만 받는다
 */
SW_TEST_CASE( OpsHTTPEndpointTest, BearerTokenGuardsMetricsAndPublicBinds )
{
    MetricRegistry        metrics;
    ServiceHealthRegistry health{ Duration::fromSeconds( 10 ) };
    health.markTick( MonotonicNanoseconds{} );
    const int32 store = health.registerCheck( "service_store", true );
    health.setCheck( store, HealthState::Ok, "" );
    string response;
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /metrics HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, "s3cret", response ), 401 );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /metrics HTTP/1.1\r\nHost: localhost\r\nAuthorization: Bearer wrong", metrics, &health, MonotonicNanoseconds{}, "s3cret", response ), 401 );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /metrics HTTP/1.1\r\nHost: localhost\r\nauthorization: Bearer s3cret", metrics, &health, MonotonicNanoseconds{}, "s3cret", response ), 200 );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /healthz HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, "s3cret", response ), 200 );
    SW_EXPECT_EQUAL( OpsHTTPEndpointTestAccess::makeResponse( "GET /readyz HTTP/1.1\r\nHost: localhost", metrics, &health, MonotonicNanoseconds{}, "s3cret", response ), 200 );
    SW_EXPECT_TRUE( response.find( "service_store" ) == string::npos ); // 서비스별 보고는 토큰이 있어야 보인다

    SW_EXPECT_TRUE( OpsHTTPEndpoint::isBindAllowedWithoutToken( NetAddress::makeLoopback( 9100 ) ) );
    SW_EXPECT_TRUE( OpsHTTPEndpoint::isBindAllowedWithoutToken( NetAddress::make( 10, 1, 2, 3, 9100 ) ) );
    SW_EXPECT_TRUE( OpsHTTPEndpoint::isBindAllowedWithoutToken( NetAddress::make( 172, 31, 0, 1, 9100 ) ) );
    SW_EXPECT_TRUE( OpsHTTPEndpoint::isBindAllowedWithoutToken( NetAddress::make( 192, 168, 0, 1, 9100 ) ) );
    SW_EXPECT_FALSE( OpsHTTPEndpoint::isBindAllowedWithoutToken( NetAddress::make( 172, 32, 0, 1, 9100 ) ) );
    SW_EXPECT_FALSE( OpsHTTPEndpoint::isBindAllowedWithoutToken( NetAddress::makeAnyInterface( 9100 ) ) );
    SW_EXPECT_FALSE( OpsHTTPEndpoint::isBindAllowedWithoutToken( NetAddress::make( 8, 8, 8, 8, 9100 ) ) );
}

SW_TEST_CASE( OpsHTTPEndpointTest, ContentLengthMatchesTheBody )
{
    MetricRegistry metrics;
    metrics.registerGauge( "g", "G" )->set( 1.5 );
    string response;
    SW_REQUIRE_EQUAL( 200, OpsHTTPEndpointTestAccess::makeResponse( "GET /metrics HTTP/1.1\r\nHost: localhost", metrics, nullptr, MonotonicNanoseconds{}, {}, response ) );
    const size_t headEnd = response.find( "\r\n\r\n" );
    SW_REQUIRE_TRUE( headEnd != string::npos );
    const string                           body = response.substr( headEnd + 4 );
    fixed_string<constant::buffer::kMax64> expected;
    formatstring( expected, "Content-Length: %#\r\n", body.size() );
    SW_EXPECT_TRUE( response.find( expected.c_str() ) != string::npos );
    SW_EXPECT_TRUE( response.find( "Connection: close\r\n" ) != string::npos );
}

SW_TEST_CASE( OpsHTTPEndpointTest, ServesMetricsOverLoopbackAndCloses )
{
    OpsLoopbackFixture fixture;
    SW_REQUIRE_TRUE( fixture.start() );
    fixture._metrics.registerCounter( "loop_total", "Loop" )->add( 5 );
    fixture.send( "GET /metr" ); // 머리가 조각나 와도 빈 줄까지 모은다
    fixture.poll( 5 );
    SW_EXPECT_TRUE( fixture._probe.getReceived().empty() );
    fixture.send( "ics HTTP/1.1\r\nHost: localhost\r\n\r\n" );
    fixture.poll( 50 );
    const string received = fixture._probe.getReceived();
    SW_EXPECT_TRUE_MSG( StringUtil::startsWith( received, "HTTP/1.1 200 OK\r\n" ), received.c_str() );
    SW_EXPECT_TRUE( received.find( "loop_total 5\n" ) != string::npos );
    SW_EXPECT_TRUE( fixture._probe._bClosed.load( std::memory_order_acquire ) );
}

SW_TEST_CASE( OpsHTTPEndpointTest, OversizedHeadIsRefusedWith431 )
{
    OpsLoopbackFixture fixture;
    SW_REQUIRE_TRUE( fixture.start() );
    const string junk( 9000, 'a' ); // 빈 줄 없이 8 KB 를 넘는다
    fixture.send( junk );
    fixture.poll( 50 );
    const string received = fixture._probe.getReceived();
    SW_EXPECT_TRUE_MSG( StringUtil::startsWith( received, "HTTP/1.1 431 " ), received.c_str() );
    SW_EXPECT_TRUE( fixture._probe._bClosed.load( std::memory_order_acquire ) );
}

/**
 * @brief [OpsHTTPEndpointTest] 머리를 끝내지 않는 연결은 마감 전에는 기다리고, 마감 뒤 `update` 에서 408 을 받고 닫힌다(slowloris)
 */
SW_TEST_CASE( OpsHTTPEndpointTest, UnfinishedHeadGets408AfterTheDeadline )
{
    OpsLoopbackFixture fixture;
    SW_REQUIRE_TRUE( fixture.start() );
    fixture.send( "GET /metrics HTTP/1.1\r\nHost: localhost" ); // 빈 줄이 오지 않는다
    fixture.poll( 5 );
    fixture._clock.advance( OpsLoopbackFixture::kRequestTimeout - Duration::fromMilliseconds( 1 ) );
    fixture._endpoint.update();
    fixture.poll( 5 );
    SW_EXPECT_TRUE( fixture._probe.getReceived().empty() );
    fixture._clock.advance( Duration::fromMilliseconds( 1 ) );
    fixture._endpoint.update();
    fixture.poll( 50 );
    const string received = fixture._probe.getReceived();
    SW_EXPECT_TRUE_MSG( StringUtil::startsWith( received, "HTTP/1.1 408 Request Timeout\r\n" ), received.c_str() );
    SW_EXPECT_TRUE( fixture._probe._bClosed.load( std::memory_order_acquire ) );
}

/**
 * @brief [OpsHTTPEndpointTest] 바이트를 조금씩 흘려 idle 시한을 되살리는 연결도 마감 뒤 받는 바이트에서 408 을 받는다(`update` 없이)
 */
SW_TEST_CASE( OpsHTTPEndpointTest, TricklingHeadGets408OnTheNextBytes )
{
    OpsLoopbackFixture fixture;
    SW_REQUIRE_TRUE( fixture.start() );
    fixture.send( "GET /met" );
    fixture.poll( 5 );
    fixture._clock.advance( OpsLoopbackFixture::kRequestTimeout );
    fixture.send( "rics HTTP/1.1\r\nHost: localhost\r\n\r\n" ); // 마감 뒤에 끝난 머리는 처리기로 가지 않는다
    fixture.poll( 50 );
    const string received = fixture._probe.getReceived();
    SW_EXPECT_TRUE_MSG( StringUtil::startsWith( received, "HTTP/1.1 408 " ), received.c_str() );
    SW_EXPECT_TRUE( fixture._probe._bClosed.load( std::memory_order_acquire ) );
}

SW_TEST_CASE( OpsHTTPEndpointTest, ServesHealthOverARealSocketOnThisMachine )
{
    unique_ptr<IStreamTransport> serverTransport = StreamTransportFactory::createPlatformTransport();
    unique_ptr<IStreamTransport> clientTransport = StreamTransportFactory::createPlatformTransport();
    SW_REQUIRE_TRUE( serverTransport != nullptr && clientTransport != nullptr );
    MetricRegistry        metrics;
    ServiceHealthRegistry health{ Duration::fromSeconds( 10 ) };
    const SystemMonotonicClock clock{}; // 실제 소켓을 기다린다
    OpsHTTPEndpoint            endpoint{ clock };
    OpsHTTPTestClient          testClient;
    OpsHTTPEndpointDesc   opsSettings;
    SW_EXPECT_TRUE( opsSettings._bindAddress == NetAddress::makeLoopback( 9100 ) ); // 기본은 이 기계만
    opsSettings._bindAddress    = NetAddress::makeLoopback( 0 );
    opsSettings._requestTimeout = OpsLoopbackFixture::kRequestTimeout;
    StreamTransportDesc transportSettings;
    transportSettings._maxConnections = 8;
    health.markTick( MonotonicClock::now() );
    SW_REQUIRE_TRUE( endpoint.initialize( std::move( serverTransport ), transportSettings, opsSettings, metrics, &health ) );
    SW_REQUIRE_TRUE( clientTransport->initialize( &testClient, transportSettings ) );
    SW_REQUIRE_TRUE( clientTransport->connect( NetAddress::makeLoopback( OpsHTTPEndpointTestAccess::getListenPort( endpoint ) ) ).isValid() );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&testClient]()
    { return testClient._bOpened.load( std::memory_order_acquire ); } ) );
    const string request = "GET /healthz HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
    (void)clientTransport->send( testClient.getHandle(), reinterpret_cast<const uint8*>( request.data() ), static_cast<int32>( request.size() ) );
    (void)test::TestRunner::waitUntil( [&testClient]()
    { return testClient._bClosed.load( std::memory_order_acquire ); } ); // 닫힘은 아래에서 단언한다 — 받은 글을 먼저 보인다
    const string received = testClient.getReceived();
    SW_EXPECT_TRUE_MSG( StringUtil::startsWith( received, "HTTP/1.1 200 OK\r\n" ), received.c_str() );
    SW_EXPECT_TRUE( received.find( "\r\n\r\nok\n" ) != string::npos );
    SW_EXPECT_TRUE( testClient._bClosed.load( std::memory_order_acquire ) ); // 답한 뒤 서버가 닫는다
    endpoint.shutdown();
    clientTransport->shutdown();
}

/**
 * @brief [OpsHTTPEndpointTest] 게임 UDP 포트의 샤드 지표(연결 수 · 거절 · 끊김 사유)가 /metrics 에 보인다 — 깨진 데이터그램 하나가 거절 1 이 된다(감사 N-7)
 */
SW_TEST_CASE( OpsHTTPEndpointTest, NetSessionMetricsReachTheMetricsPath )
{
    MetricRegistry      metrics;
    NetSessionSubsystem session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() };
    session.setRunWireContent( NetSessionWireContent{} );
    session.linkMetricRegistry( metrics );
    NetSessionParams params;
    params._role = NetSessionRole::Server; // 포트 0 — 운영체제가 고른다
    SW_REQUIRE_TRUE( session.initialize( params ) );

    UDPNetTransport stranger; // 다른 게임 · 위조 — 헤더의 프로토콜 ID 가 맞지 않는다
    SW_REQUIRE_TRUE( stranger.open( 0, true ) );
    const uint8 arrJunk[16] = {};
    SW_REQUIRE_TRUE( stranger.send( NetAddress::makeLoopback( session.getListenPort() ), arrJunk, static_cast<int32>( sizeof( arrJunk ) ) ) );

    string     response;
    const bool bRejectedSeen = test::TestRunner::waitUntil( [&session, &metrics, &response]()
    {
        session.update(); // 네트워크 스레드가 센 것을 게임 스레드가 지표로 옮긴다
        (void)OpsHTTPEndpointTestAccess::makeResponse( "GET /metrics HTTP/1.1\r\nHost: localhost", metrics, nullptr, MonotonicNanoseconds{}, {}, response );
        return response.find( "net_rejected_packets_total{shard=\"0\"} 1\n" ) != string::npos;
    } );
    SW_EXPECT_TRUE_MSG( bRejectedSeen, response.c_str() );
    SW_EXPECT_TRUE( response.find( "net_connections{shard=\"0\"} 0\n" ) != string::npos );
    SW_EXPECT_TRUE( response.find( "net_authentication_failures_total{shard=\"0\"} 0\n" ) != string::npos );
    SW_EXPECT_TRUE( response.find( "net_replay_rejected_packets_total{shard=\"0\"} 0\n" ) != string::npos );
    SW_EXPECT_TRUE( response.find( "net_disconnects_total{shard=\"0\",reason=\"Timeout\"} 0\n" ) != string::npos ); // 사유마다 시리즈가 열거에서 선다
    SW_EXPECT_TRUE( response.find( "reason=\"None\"" ) == string::npos );                                           // None 은 끊김 사유가 아니다

    session.unlinkMetricRegistry(); // 레지스트리보다 세션이 늦게 닫힌다(전용 서버와 같은 순서)
    session.shutdown();
}

SW_TEST_FILE_END()

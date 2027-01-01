#include "pch.h"

#include "Core/Base/PassKey.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Log/LogRecord.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/Clock.h"

#include "Foundation/Network/Request/NetRequestClient.h"
#include "Foundation/Network/Request/NetRequestServer.h"
#include "Foundation/Network/Request/StreamMessageEndpoint.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/Log/LogContextTestAccess.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Foundation/Network/Request/StreamEndpointPair.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestNetRequestClient )

// 서비스 요청-응답 — 응답 · 모르는 메서드, 시한(늦은 응답은 무시), 취소, 재접속 뒤 같은 멱등 키는 한 번만 처리, 처리 중인 같은 키는 첫 응답을 같이,
// 연결별 처리 중 상한(Overloaded) · 연결 끊김(ConnectionLost), 요청 머리의 추적 id 와 처리기의 로그 문맥. 루프백 위의 두 엔드포인트를 한 스레드로 돈다.

using namespace sw;

namespace
{
    /** @struct NetRequestClientTestAccess @brief `NetRequestClient` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetRequestClientTestAccess
    {
        static constexpr const utf8* kMutexField      = "_mutex";
        static constexpr const utf8* kMapPendingField = "_mapPending";

        static int32 getPendingCount( const NetRequestClient& self )
        {
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kMutexField ) ) };
            return static_cast<int32>( test::ReflectedFieldRead::readReference<unordered_map<uint64, NetRequestClient::Pending>>( self, kMapPendingField ).size() );
        }
    };

    struct RequestFixture;

    /** @brief `RequestFixture::makeLog` 만 만든다 — 테스트 지역 변수로 둔 기록은 fixture 보다 먼저 죽어, 연결 닫힘이 부르는 콜백이 죽은 기록에 썼다. */
    class ResponseLogKey : public PassKey
    {
        friend struct RequestFixture;
        explicit ResponseLogKey() = default;
    };

    struct ResponseLog
    {
        vector<NetRequestStatus> _listStatus{};
        vector<vector<uint8>>    _listBody{};

        explicit ResponseLog( const ResponseLogKey& ) {}

        void onResponse( const NetResponse& response )
        {
            _listStatus.push_back( response._status );
            _listBody.emplace_back( response._pBody, response._pBody + response._bodySize );
        }

        Delegate<void( const NetResponse& )> makeCallback() { return SW_DELEGATE_METHOD( Delegate<void( const NetResponse& )>, &ResponseLog::onResponse, this ); }
    };

    /** @brief 메서드 1 = 바로 메아리, 2 = 토큰을 들고 나중에(테스트가 respond). 처리 횟수를 센다. */
    struct EchoService
    {
        vector<NetRequestToken> _listDeferred{};
        vector<LogTraceID>      _listTraceID{};        ///< 요청 머리의 추적 id(받은 순)
        vector<LogContext>      _listHandlerContext{}; ///< 처리기 안의 로그 문맥(받은 순)
        int32                   _callCount{ 0 };

        void onNetRequest( NetRequestServer& server, const NetRequestContext& context )
        {
            ++_callCount;
            _listTraceID.push_back( context._traceID );
            _listHandlerContext.push_back( LogContext::getCurrent() );
            if ( context._token._method == 1 )
                (void)server.respond( context._token, NetRequestStatus::Ok, context._pBody, context._bodySize );
            else
                _listDeferred.push_back( context._token );
        }
    };

    /** @brief 서버 쪽 리스너 — 프레임은 `NetRequestServer`, 닫힘은 `onConnectionClosed`. 열린 연결에 주체를 붙일 수 있다. */
    struct ServerSide final : public IStreamEndpointListener
    {
        ManualClock                    _clock{ MonotonicMilliseconds{ 1000 } }; ///< `_server` 가 빌리므로 먼저 선언한다 — 처리 중 시한 · 기억 수명을 잠들지 않고 넘긴다
        NetRequestServer               _server{ _clock };
        vector<StreamConnectionHandle> _listOpened{};
        uint64                         _principalID{ 0 };

        void onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)remote;
            (void)origin;
            _listOpened.push_back( handle );
            if ( _principalID != 0 )
                _server.setPrincipal( handle, _principalID );
        }
        void onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize ) override
        {
            (void)_server.handleFrame( handle, type, pBody, bodySize );
        }
        void onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)reason;
            _server.onConnectionClosed( handle );
        }
    };

    /** @brief 클라이언트 쪽 리스너 — 프레임은 `NetRequestClient`, 닫힘은 `onConnectionClosed`. 요청 시한은 손으로 미는 시계로 잰다(잠들지 않는다). */
    struct ClientSide final : public IStreamEndpointListener
    {
        ManualClock      _clock{ MonotonicMilliseconds{ 1000 } }; ///< `_client` 가 빌리므로 먼저 선언한다
        NetRequestClient _client{ _clock };
        int32            _openedCount{ 0 };

        void onEndpointOpened( StreamConnectionHandle handle, const NetAddress& remote, StreamOpenOrigin origin ) override
        {
            (void)handle;
            (void)remote;
            (void)origin;
            ++_openedCount;
        }
        void onEndpointFrame( StreamConnectionHandle handle, StreamFrameType type, const uint8* pBody, int32 bodySize ) override
        {
            (void)_client.handleFrame( handle, type, pBody, bodySize );
        }
        void onEndpointClosed( StreamConnectionHandle handle, StreamCloseReason reason ) override
        {
            (void)reason;
            _client.onConnectionClosed( handle );
        }
    };

    /** @brief 요청 서버 · 클라이언트를 엔드포인트 한 쌍에 묶습니다. 리스너와 응답 기록이 엔드포인트 쌍보다 먼저 선언되어 오래 산다. */
    struct RequestFixture
    {
        vector<unique_ptr<ResponseLog>> _listLog{}; ///< 쌍이 닫히며 부르는 콜백이 닿으므로 맨 먼저 선언한다
        EchoService                     _echo{};
        ServerSide                      _serverSide{};
        ClientSide                      _clientSide{};
        test::StreamEndpointPair        _pair;

        explicit RequestFixture( const NetRequestServerDesc& serverSettings = NetRequestServerDesc{}, uint64 principalID = 0 )
            : _pair{ _serverSide, _clientSide, StreamEndpointDesc{}, LoopbackStreamConditions{} }
        {
            _serverSide._principalID = principalID;
            _serverSide._server.initialize( &_pair._server, serverSettings );
            SW_EXPECT_TRUE( _serverSide._server.registerMethod( 1, SW_DELEGATE_METHOD( NetRequestFunction, &EchoService::onNetRequest, &_echo ) ) );
            SW_EXPECT_TRUE( _serverSide._server.registerMethod( 2, SW_DELEGATE_METHOD( NetRequestFunction, &EchoService::onNetRequest, &_echo ) ) );
            _clientSide._client.initialize( &_pair._client );
            SW_EXPECT_TRUE( _pair._bReady );
            _pair.step( 2 );
        }

        ResponseLog& makeLog()
        {
            _listLog.push_back( make_unique<ResponseLog>( ResponseLogKey{} ) );
            return *_listLog.back();
        }

        uint64 send( StreamConnectionHandle handle, uint16 method, const vector<uint8>& bodyBytes, const NetRequestParams& params, ResponseLog& log )
        {
            return _clientSide._client.sendRequest( handle, method, bodyBytes.data(), static_cast<int32>( bodyBytes.size() ), params, log.makeCallback() );
        }
    };
} // namespace

SW_TEST_CASE( NetRequestTest, ResponseMatchesRequestAndUnknownMethodIsRefused )
{
    RequestFixture fixture;
    SW_REQUIRE_EQUAL( 1, fixture._clientSide._openedCount );
    ResponseLog& echoLog    = fixture.makeLog();
    ResponseLog& unknownLog = fixture.makeLog();
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 1, vector<uint8>{ 1, 2, 3 }, NetRequestParams{}, echoLog ) != 0 );
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 9, vector<uint8>{ 4 }, NetRequestParams{}, unknownLog ) != 0 );
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( echoLog._listStatus.size() ) );
    SW_EXPECT_TRUE( echoLog._listStatus[0] == NetRequestStatus::Ok );
    SW_EXPECT_TRUE( echoLog._listBody[0] == ( vector<uint8>{ 1, 2, 3 } ) );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( unknownLog._listStatus.size() ) );
    SW_EXPECT_TRUE( unknownLog._listStatus[0] == NetRequestStatus::UnknownMethod );
    SW_EXPECT_EQUAL( 0, NetRequestClientTestAccess::getPendingCount( fixture._clientSide._client ) );
}

SW_TEST_CASE( NetRequestTest, DeadlineEndsRequestAndLateResponseIsIgnored )
{
    RequestFixture   fixture;
    ResponseLog&     log = fixture.makeLog();
    NetRequestParams params;
    params._timeout = Duration::fromMilliseconds( 20 );
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 2, vector<uint8>{ 5 }, params, log ) != 0 );
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( fixture._echo._listDeferred.size() ) );
    fixture._clientSide._clock.advance( sw::Duration::fromMilliseconds( 30 ) ); // 시한(20 ms)을 넘긴다 — 실제로 자지 않는다
    fixture._clientSide._client.update();
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( log._listStatus.size() ) );
    SW_EXPECT_TRUE( log._listStatus[0] == NetRequestStatus::DeadlineExceeded );

    SW_EXPECT_TRUE( fixture._serverSide._server.respond( fixture._echo._listDeferred[0], NetRequestStatus::Ok, nullptr, 0 ) );
    fixture._pair.step( 4 );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( log._listStatus.size() ) ); // 늦은 응답은 콜백을 다시 부르지 않는다
}

/**
 * @brief [NetRequestTest] 요청 머리의 시한이 서버 상한을 넘거나 int64 나노초를 넘기면 처리기를 부르지 않는다 — 상한과 같은 시한은 받는다
 */
SW_TEST_CASE( NetRequestTest, RequestTimeoutAboveServerLimitIsRefused )
{
    NetRequestServerDesc serverSettings;
    serverSettings._maxRequestTimeout = Duration::fromSeconds( 10 );
    RequestFixture   fixture( serverSettings );
    ResponseLog&     atLimitLog = fixture.makeLog();
    ResponseLog&     overLog    = fixture.makeLog();
    NetRequestParams params;
    params._timeout = Duration::fromSeconds( 10 );
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 1, vector<uint8>{ 1 }, params, atLimitLog ) != 0 );
    params._timeout = Duration::fromMilliseconds( 10001 );
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 1, vector<uint8>{ 2 }, params, overLog ) != 0 );
    // 클라이언트 API 로는 못 만드는 와이어 값 — 시한 칸이 uint64 최댓값이다(밀리초를 나노초로 곱하면 감긴다).
    BitWriter writer;
    writer.writeVarUint( uint64{ 77 } );
    writer.writeBits( 1, 16 );
    writer.writeVarUint( ~uint64{ 0 } );
    writer.writeBool( false );
    writer.writeBool( false );
    writer.alignToByte();
    SW_EXPECT_TRUE( fixture._pair._client.sendFrame( fixture._pair._clientHandle, StreamFrameType::Request, writer.getBytes().data(), writer.getByteCount() ) != StreamSendResult::Closed );
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( atLimitLog._listStatus.size() ) );
    SW_EXPECT_TRUE( atLimitLog._listStatus[0] == NetRequestStatus::Ok );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( overLog._listStatus.size() ) );
    SW_EXPECT_TRUE( overLog._listStatus[0] == NetRequestStatus::Malformed );
    SW_EXPECT_EQUAL( 1, fixture._echo._callCount ); // 넘친 두 요청은 처리기에 닿지 않았다
}

SW_TEST_CASE( NetRequestTest, CancelCompletesLocallyAndMarksServerRequest )
{
    RequestFixture fixture;
    ResponseLog&   log       = fixture.makeLog();
    const uint64   requestID = fixture.send( fixture._pair._clientHandle, 2, vector<uint8>{}, NetRequestParams{}, log );
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( fixture._echo._listDeferred.size() ) );
    SW_EXPECT_TRUE( fixture._clientSide._client.cancel( requestID ) );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( log._listStatus.size() ) );
    SW_EXPECT_TRUE( log._listStatus[0] == NetRequestStatus::Cancelled );
    SW_EXPECT_FALSE( fixture._clientSide._client.cancel( requestID ) ); // 이미 끝났다
    fixture._pair.step( 2 );
    SW_EXPECT_TRUE( fixture._serverSide._server.isCancelled( fixture._echo._listDeferred[0] ) );
}

/**
 * @brief [NetRequestTest] 주체가 같으면 끊고 다시 붙은 연결의 같은 멱등 키는 처리하지 않고 기억한 응답을 받는다 — 키가 없으면 다시 처리한다
 */
SW_TEST_CASE( NetRequestTest, IdempotentRetryAfterReconnectIsProcessedOnce )
{
    RequestFixture               fixture( NetRequestServerDesc{}, 42 );
    ResponseLog&                 lostLog  = fixture.makeLog();
    ResponseLog&                 retryLog = fixture.makeLog();
    ResponseLog&                 freshLog = fixture.makeLog(); // 끝까지 처리 중이라 fixture 소멸(연결 닫힘)이 ConnectionLost 콜백을 부른다
    const StreamConnectionHandle first    = fixture._pair._clientHandle;
    NetRequestParams             params;
    params._idempotencyKey = NetIdempotencyKey{ 0x1234u, 0x5678u };

    SW_EXPECT_TRUE( fixture.send( first, 2, vector<uint8>{ 9 }, params, lostLog ) != 0 );
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, fixture._echo._callCount );
    fixture._pair._client.close( first, StreamCloseMode::Abort ); // 응답 전에 끊긴다
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( lostLog._listStatus.size() ) );
    SW_EXPECT_TRUE( lostLog._listStatus[0] == NetRequestStatus::ConnectionLost );

    const uint8 arrLateBody[1] = { 7 };
    SW_EXPECT_TRUE( fixture._serverSide._server.respond( fixture._echo._listDeferred[0], NetRequestStatus::Ok, arrLateBody, 1 ) ); // 늦은 응답 — 기억된다

    const StreamConnectionHandle second = fixture._pair._client.connect( NetAddress::makeLoopback( fixture._pair._serverTransport->getListenPort() ) );
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 2, static_cast<int32>( fixture._serverSide._listOpened.size() ) );
    SW_EXPECT_TRUE( fixture.send( second, 2, vector<uint8>{ 9 }, params, retryLog ) != 0 );
    fixture._pair.step( 4 );
    SW_EXPECT_EQUAL( 1, fixture._echo._callCount );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( retryLog._listStatus.size() ) );
    SW_EXPECT_TRUE( retryLog._listStatus[0] == NetRequestStatus::Ok );
    SW_EXPECT_TRUE( retryLog._listBody[0] == ( vector<uint8>{ 7 } ) );

    SW_EXPECT_TRUE( fixture.send( second, 2, vector<uint8>{ 9 }, NetRequestParams{}, freshLog ) != 0 );
    fixture._pair.step( 2 );
    SW_EXPECT_EQUAL( 2, fixture._echo._callCount ); // 키가 없으면 다른 요청이다
}

SW_TEST_CASE( NetRequestTest, InFlightDuplicateKeyWaitsForFirstResponse )
{
    RequestFixture   fixture;
    NetRequestParams params;
    params._idempotencyKey = NetIdempotencyKey{ 7u, 8u };
    ResponseLog& firstLog  = fixture.makeLog();
    ResponseLog& secondLog = fixture.makeLog();
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 2, vector<uint8>{}, params, firstLog ) != 0 );
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 2, vector<uint8>{}, params, secondLog ) != 0 );
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, fixture._echo._callCount );
    const uint8 arrBody[2] = { 3, 4 };
    SW_EXPECT_TRUE( fixture._serverSide._server.respond( fixture._echo._listDeferred[0], NetRequestStatus::Ok, arrBody, 2 ) );
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( firstLog._listStatus.size() ) );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( secondLog._listStatus.size() ) );
    SW_EXPECT_TRUE( firstLog._listStatus[0] == NetRequestStatus::Ok && secondLog._listStatus[0] == NetRequestStatus::Ok );
    SW_EXPECT_TRUE( secondLog._listBody[0] == ( vector<uint8>{ 3, 4 } ) );
}

SW_TEST_CASE( NetRequestTest, ConnectionLossAndOverloadComplete )
{
    NetRequestServerDesc settings;
    settings._maxInFlightPerConnection = 2;
    RequestFixture fixture( settings );
    ResponseLog&   log = fixture.makeLog();
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 2, vector<uint8>{}, NetRequestParams{}, log ) != 0 );
    }
    fixture._pair.step( 4 );
    SW_EXPECT_EQUAL( 2, fixture._echo._callCount );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( log._listStatus.size() ) );
    SW_EXPECT_TRUE( log._listStatus[0] == NetRequestStatus::Overloaded );

    SW_REQUIRE_EQUAL( 1, static_cast<int32>( fixture._serverSide._listOpened.size() ) );
    fixture._pair._server.close( fixture._serverSide._listOpened[0], StreamCloseMode::Abort );
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 3, static_cast<int32>( log._listStatus.size() ) );
    SW_EXPECT_TRUE( log._listStatus[1] == NetRequestStatus::ConnectionLost && log._listStatus[2] == NetRequestStatus::ConnectionLost );
    SW_EXPECT_EQUAL( 0, NetRequestClientTestAccess::getPendingCount( fixture._clientSide._client ) );
}

/**
 * @brief [NetRequestTest] 처리기에 닿지 않는 요청도 연결마다 1 초 상한으로 센다 — 상한 안이면 답하고 시간이 지나면 다시 채워지며, 넘으면 답하지 않고 연결을 닫는다
 */
SW_TEST_CASE( NetRequestTest, FloodOfRefusedRequestsClosesTheConnection )
{
    NetRequestServerDesc settings;
    settings._maxRefusedRequestsPerSecond = 4;
    RequestFixture fixture( settings );
    ResponseLog&   withinLog = fixture.makeLog();
    ResponseLog&   floodLog  = fixture.makeLog();
    for ( int32 round = 0; round < 2; ++round )
    {
        for ( int32 index = 0; index < 4; ++index )
        {
            SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 9, vector<uint8>{}, NetRequestParams{}, withinLog ) != 0 );
        }
        fixture._pair.step( 4 );
        fixture._serverSide._clock.advance( Duration::fromSeconds( 1 ) );
    }
    SW_REQUIRE_EQUAL( 8, static_cast<int32>( withinLog._listStatus.size() ) );
    for ( const NetRequestStatus status : withinLog._listStatus )
    {
        SW_EXPECT_TRUE( status == NetRequestStatus::UnknownMethod );
    }

    for ( int32 index = 0; index < 5; ++index )
    {
        SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 9, vector<uint8>{}, NetRequestParams{}, floodLog ) != 0 );
    }
    fixture._pair.step( 6 );
    SW_REQUIRE_EQUAL( 5, static_cast<int32>( floodLog._listStatus.size() ) );
    SW_EXPECT_TRUE( floodLog._listStatus[3] == NetRequestStatus::UnknownMethod );
    SW_EXPECT_TRUE( floodLog._listStatus[4] == NetRequestStatus::ConnectionLost ); // 다섯째가 상한을 넘었다
}

SW_TEST_CASE( NetRequestTest, TraceIDTravelsInTheHeadAndWrapsTheHandler )
{
    RequestFixture fixture( NetRequestServerDesc{}, 7 );
    ResponseLog&   log = fixture.makeLog();
    LogContext     caller;
    caller._traceID = LogTraceID{ 0xAB, 0xCD };
    {
        LogContext::Scope scope( caller ); // 보내는 스레드의 문맥 — 옵션이 비면 이것이 실린다
        SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 1, vector<uint8>{ 1 }, NetRequestParams{}, log ) != 0 );
        NetRequestParams explicitParams;
        explicitParams._traceID = LogTraceID{ 0x1, 0x2 }; // 옵션에 적은 것이 이긴다
        SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 1, vector<uint8>{ 2 }, explicitParams, log ) != 0 );
    }
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 1, vector<uint8>{ 3 }, NetRequestParams{}, log ) != 0 ); // 아무 데도 없으면 서버가 만든다
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 1, vector<uint8>{ 4 }, NetRequestParams{}, log ) != 0 );
    fixture._pair.step( 4 ); // 문맥 밖에서 돈다 — 처리기의 문맥은 서버가 건 것이다
    SW_REQUIRE_EQUAL( 4, static_cast<int32>( fixture._echo._listTraceID.size() ) );
    SW_EXPECT_TRUE( fixture._echo._listTraceID[0] == caller._traceID );
    SW_EXPECT_TRUE( fixture._echo._listTraceID[1] == ( LogTraceID{ 0x1, 0x2 } ) );
    SW_EXPECT_TRUE( fixture._echo._listTraceID[2].isValid() );
    SW_EXPECT_TRUE( fixture._echo._listTraceID[2] != fixture._echo._listTraceID[3] );
    for ( int32 index = 0; index < 4; ++index )
    {
        const LogContext& handlerContext = fixture._echo._listHandlerContext[static_cast<size_t>( index )];
        SW_EXPECT_TRUE( handlerContext._traceID == fixture._echo._listTraceID[static_cast<size_t>( index )] );
        SW_EXPECT_EQUAL( handlerContext._principalID, uint64( 7 ) );
    }
    SW_EXPECT_TRUE( LogContextTestAccess::isEmpty( LogContext::getCurrent() ) );
    SW_EXPECT_EQUAL( 4, static_cast<int32>( log._listStatus.size() ) );
}

/**
 * @brief [NetRequestTest] 다시 시도할 결과(`NetResponseRetention::Discard`)는 기억하지 않는다 — 같은 키의 재시도가 처리기에 다시 닿고, 끝난 결과는 기억한다
 */
SW_TEST_CASE( NetRequestTest, ForgottenResponseLetsTheSameKeyRetry )
{
    RequestFixture   fixture;
    NetRequestParams params;
    params._idempotencyKey  = NetIdempotencyKey{ 11u, 12u };
    ResponseLog& pendingLog = fixture.makeLog();
    ResponseLog& retryLog   = fixture.makeLog();
    ResponseLog& replayLog  = fixture.makeLog();
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 2, vector<uint8>{}, params, pendingLog ) != 0 );
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, fixture._echo._callCount );
    const uint8 arrPending[1] = { 1 };
    SW_EXPECT_TRUE( fixture._serverSide._server.respond( fixture._echo._listDeferred[0], NetRequestStatus::Ok, arrPending, 1, NetResponseRetention::Discard ) );
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( pendingLog._listStatus.size() ) );

    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 2, vector<uint8>{}, params, retryLog ) != 0 );
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 2, fixture._echo._callCount ); // 기억하지 않았으니 다시 처리한다
    const uint8 arrDone[1] = { 2 };
    SW_EXPECT_TRUE( fixture._serverSide._server.respond( fixture._echo._listDeferred[1], NetRequestStatus::Ok, arrDone, 1 ) );
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( retryLog._listStatus.size() ) );

    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 2, vector<uint8>{}, params, replayLog ) != 0 );
    fixture._pair.step( 4 );
    SW_EXPECT_EQUAL( 2, fixture._echo._callCount ); // 끝난 결과는 기억한 답이다
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( replayLog._listBody.size() ) );
    SW_EXPECT_TRUE( replayLog._listBody[0] == ( vector<uint8>{ 2 } ) );
}

/**
 * @brief [NetRequestTest] 다른 스레드가 맡은 처리의 응답을 보내는 동안 서버를 꺼도, 응답은 끝점이 살아 있을 때 보내거나 버려진다(꺼진 끝점을 짚지 않는다)
 * @details 응답은 잠금 밖에서 보낸다. 끄기가 그 보내기를 기다리지 않으면 놓은 끝점을 짚는다. 겹치는 순간은 실행마다 달라 결함을 놓칠 수는 있어도 옳은 구현이 지지는 않는다.
 */
SW_TEST_CASE( NetRequestTest, ShutdownDoesNotRaceAResponseFromAnotherThread )
{
    constexpr int32 kRequestCount = 32;
    RequestFixture  fixture;
    ResponseLog&    log = fixture.makeLog();
    for ( int32 index = 0; index < kRequestCount; ++index )
    {
        SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 2, vector<uint8>{ static_cast<uint8>( index ) }, NetRequestParams{}, log ) != 0 );
    }
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( kRequestCount, static_cast<int32>( fixture._echo._listDeferred.size() ) );

    sw::atomic<bool> bStarted{ false };
    thread           responder{ ThreadTestAccess::getKey(), "TestWorker", [&fixture, &bStarted]()
    {
        for ( const NetRequestToken& token : fixture._echo._listDeferred )
        {
            bStarted.store( true );
            (void)fixture._serverSide._server.respond( token, NetRequestStatus::Ok, nullptr, 0 ); // 꺼진 뒤면 false 다
        }
    } };
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&bStarted]()
    { return bStarted.load(); } ) );
    fixture._serverSide._server.shutdown();
    responder.join();
    SW_EXPECT_FALSE( fixture._serverSide._server.respond( fixture._echo._listDeferred[0], NetRequestStatus::Ok, nullptr, 0 ) );

    // 꺼진 서버에 온 요청은 처리기에 가지 않고 버려진다(설정 · 끝점을 짚지 않는다).
    const int32 callCountBefore = fixture._echo._callCount;
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 1, vector<uint8>{ 9 }, NetRequestParams{}, log ) != 0 );
    fixture._pair.step( 4 );
    SW_EXPECT_EQUAL( callCountBefore, fixture._echo._callCount );
}

/**
 * @brief [NetRequestTest] 처리 중 키의 시한이 지나면 기다리던 같은 키 요청은 DeadlineExceeded 를 받고 새 대기는 거절된다. 처리기가 끝내 답하지 않으면 시한 + 기억 수명 뒤 키를 놓는다
 * @details 고치기 전에는 처리 중 항목이 만료 줄에 없어 대기자가 답을 받지 못했고(`waiterLog` 가 빈다), 키가 영영 처리 중이라 재시도가 처리기에 닿지 않았다.
 */
SW_TEST_CASE( NetRequestTest, ExpiredInFlightKeyAnswersWaitersAndIsReleased )
{
    NetRequestServerDesc serverSettings;
    serverSettings._idempotencyTTL = Duration::fromSeconds( 60 );
    RequestFixture               fixture( serverSettings );
    ResponseLog&                 firstLog  = fixture.makeLog();
    ResponseLog&                 waiterLog = fixture.makeLog();
    ResponseLog&                 lateLog   = fixture.makeLog();
    ResponseLog&                 retryLog  = fixture.makeLog();
    const StreamConnectionHandle handle    = fixture._pair._clientHandle;
    NetRequestParams             params;
    params._idempotencyKey = NetIdempotencyKey{ 21u, 22u };
    params._timeout        = Duration::fromSeconds( 1 );
    SW_EXPECT_TRUE( fixture.send( handle, 2, vector<uint8>{}, params, firstLog ) != 0 );
    SW_EXPECT_TRUE( fixture.send( handle, 2, vector<uint8>{}, params, waiterLog ) != 0 );
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, fixture._echo._callCount );

    fixture._serverSide._clock.advance( Duration::fromSeconds( 2 ) ); // 처리 중 요청의 시한(1 초)을 넘긴다 — 처리기는 아직 답하지 않았다
    fixture._serverSide._server.update();
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( waiterLog._listStatus.size() ) );
    SW_EXPECT_TRUE( waiterLog._listStatus[0] == NetRequestStatus::DeadlineExceeded );
    SW_EXPECT_TRUE( firstLog._listStatus.empty() ); // 첫 요청은 클라이언트 시계가 끝낸다(여기서는 밀지 않았다)

    SW_EXPECT_TRUE( fixture.send( handle, 2, vector<uint8>{}, params, lateLog ) != 0 );
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( lateLog._listStatus.size() ) );
    SW_EXPECT_TRUE( lateLog._listStatus[0] == NetRequestStatus::Overloaded ); // 시한이 지난 처리 중 키에는 줄 서지 않는다 — 처리기를 다시 돌리지도 않는다
    SW_EXPECT_EQUAL( 1, fixture._echo._callCount );

    fixture._serverSide._clock.advance( Duration::fromSeconds( 60 ) ); // 시한 + 기억 수명을 넘긴다
    SW_EXPECT_LOG( "Net.RequestAbandoned" );
    fixture._serverSide._server.update();
    SW_EXPECT_FALSE( fixture._serverSide._server.respond( fixture._echo._listDeferred[0], NetRequestStatus::Ok, nullptr, 0 ) ); // 버린 기록이다
    SW_EXPECT_TRUE( fixture.send( handle, 2, vector<uint8>{}, params, retryLog ) != 0 );
    fixture._pair.step( 2 );
    SW_EXPECT_EQUAL( 2, fixture._echo._callCount ); // 놓은 키는 처리기가 다시 받는다
}

/**
 * @brief [NetRequestTest] 한 주인(주체가 없으면 연결)이 제 몫을 넘긴 새 키는 Overloaded 로 답하고, 다른 주인의 끝난 기억을 밀어내지 않는다
 * @details 고치기 전에는 서버 전체 상한(3)만 있어 넘친 연결의 셋째 키가 처리되고 가장 오래된 다른 연결의 기억이 밀려나, 그 연결의 재시도가 처리기를 다시 돌렸다.
 */
SW_TEST_CASE( NetRequestTest, OneOwnerCannotEvictAnotherOwnersRememberedResponse )
{
    NetRequestServerDesc serverSettings;
    serverSettings._maxIdempotencyEntries         = 3;
    serverSettings._maxIdempotencyEntriesPerOwner = 2;
    RequestFixture               fixture( serverSettings ); // 주체 없음 — 멱등 범위는 연결이라 연결마다 주인이 다르다
    ResponseLog&                 victimLog = fixture.makeLog();
    ResponseLog&                 floodLog  = fixture.makeLog();
    ResponseLog&                 replayLog = fixture.makeLog();
    const StreamConnectionHandle victim    = fixture._pair._clientHandle;
    const StreamConnectionHandle attacker  = fixture._pair._client.connect( NetAddress::makeLoopback( fixture._pair._serverTransport->getListenPort() ) );
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 2, static_cast<int32>( fixture._serverSide._listOpened.size() ) );

    NetRequestParams params;
    params._idempotencyKey = NetIdempotencyKey{ 31u, 1u };
    SW_EXPECT_TRUE( fixture.send( victim, 1, vector<uint8>{ 5 }, params, victimLog ) != 0 );
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, fixture._echo._callCount );
    for ( uint64 key = 1; key <= 3; ++key )
    {
        params._idempotencyKey = NetIdempotencyKey{ 32u, key };
        SW_EXPECT_TRUE( fixture.send( attacker, 1, vector<uint8>{ 6 }, params, floodLog ) != 0 );
        fixture._pair.step( 4 );
    }
    SW_EXPECT_EQUAL( 3, fixture._echo._callCount ); // 몫(2)을 넘은 셋째 키는 처리기에 닿지 않는다
    SW_REQUIRE_EQUAL( 3, static_cast<int32>( floodLog._listStatus.size() ) );
    SW_EXPECT_TRUE( floodLog._listStatus[2] == NetRequestStatus::Overloaded );

    params._idempotencyKey = NetIdempotencyKey{ 31u, 1u };
    SW_EXPECT_TRUE( fixture.send( victim, 1, vector<uint8>{ 9 }, params, replayLog ) != 0 );
    fixture._pair.step( 4 );
    SW_EXPECT_EQUAL( 3, fixture._echo._callCount ); // 기억한 답 — 처리기를 다시 돌리지 않는다
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( replayLog._listBody.size() ) );
    SW_EXPECT_TRUE( replayLog._listBody[0] == ( vector<uint8>{ 5 } ) );
}

/**
 * @brief [NetRequestTest] 프레임 상한을 넘는 요청 · 응답은 TooLarge 로 끝나고 연결은 그대로다
 * @details 고치기 전에는 큰 요청이 QueueFull 로 돌아와 ConnectionLost 로 끝났고, 큰 응답은 서버가 버려 클라이언트가 시한까지 기다렸다(`bigResponseLog` 가 빈다).
 */
SW_TEST_CASE( NetRequestTest, OversizedRequestAndResponseEndAsTooLargeAndKeepTheConnection )
{
    RequestFixture               fixture;
    ResponseLog&                 bigRequestLog  = fixture.makeLog();
    ResponseLog&                 bigResponseLog = fixture.makeLog();
    ResponseLog&                 afterLog       = fixture.makeLog();
    const StreamConnectionHandle handle         = fixture._pair._clientHandle;
    const vector<uint8>          oversized( static_cast<size_t>( StreamFrameView::kDefaultMaxFrameSize ) + 1, 0x5A );
    SW_EXPECT_LOG( "Stream.FrameTooLarge" );
    SW_EXPECT_EQUAL( uint64{ 0 }, fixture.send( handle, 1, oversized, NetRequestParams{}, bigRequestLog ) ); // 보내지 못했다 — 콜백은 이미 불렸다
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( bigRequestLog._listStatus.size() ) );
    SW_EXPECT_TRUE( bigRequestLog._listStatus[0] == NetRequestStatus::TooLarge );

    SW_EXPECT_TRUE( fixture.send( handle, 2, vector<uint8>{}, NetRequestParams{}, bigResponseLog ) != 0 );
    fixture._pair.step( 2 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( fixture._echo._listDeferred.size() ) );
    SW_EXPECT_TRUE( fixture._serverSide._server.respond( fixture._echo._listDeferred[0], NetRequestStatus::Ok, oversized.data(), static_cast<int32>( oversized.size() ) ) );
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( bigResponseLog._listStatus.size() ) );
    SW_EXPECT_TRUE( bigResponseLog._listStatus[0] == NetRequestStatus::TooLarge );

    SW_EXPECT_TRUE( fixture.send( handle, 1, vector<uint8>{ 7 }, NetRequestParams{}, afterLog ) != 0 );
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( afterLog._listStatus.size() ) );
    SW_EXPECT_TRUE( afterLog._listStatus[0] == NetRequestStatus::Ok ); // 연결은 살아 있다
}

/**
 * @brief [NetRequestTest] 서버를 끄면 연결의 주체도 잊는다 — 다시 켠 뒤 같은 연결 핸들의 요청은 주체가 정해지기 전이다(감사 O)
 * @details 다시 켠 전송은 핸들을 처음부터 다시 낸다. 주체가 남아 있으면 새 연결이 주체를 정하기도 전에 옛 계정으로 처리기에 닿는다.
 */
SW_TEST_CASE( NetRequestTest, ServerShutdownForgetsConnectionPrincipals )
{
    RequestFixture fixture( NetRequestServerDesc{}, 7 );
    ResponseLog&   beforeLog = fixture.makeLog();
    ResponseLog&   afterLog  = fixture.makeLog();
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 1, vector<uint8>{ 1 }, NetRequestParams{}, beforeLog ) != 0 );
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( fixture._echo._listHandlerContext.size() ) );
    SW_EXPECT_EQUAL( uint64( 7 ), fixture._echo._listHandlerContext[0]._principalID );

    fixture._serverSide._server.shutdown();
    fixture._serverSide._server.initialize( &fixture._pair._server, NetRequestServerDesc{} );
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 1, vector<uint8>{ 2 }, NetRequestParams{}, afterLog ) != 0 );
    fixture._pair.step( 4 );
    SW_REQUIRE_EQUAL( 2, static_cast<int32>( fixture._echo._listHandlerContext.size() ) );
    SW_EXPECT_EQUAL( uint64( 0 ), fixture._echo._listHandlerContext[1]._principalID );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( afterLog._listStatus.size() ) );
    SW_EXPECT_TRUE( afterLog._listStatus[0] == NetRequestStatus::Ok );
}

/**
 * @brief [NetRequestTest] 끈 클라이언트는 끝점을 놓는다 — 날아가던 요청은 Cancelled 로 끝나고, 끈 뒤의 요청은 보내지 않고 바로 Overloaded 다(감사 Y)
 * @details 끝점 포인터가 남으면 끈 뒤의 요청이 주인이 이미 지운 끝점으로 나간다.
 */
SW_TEST_CASE( NetRequestTest, ShutdownClientCancelsPendingAndRefusesNewRequests )
{
    RequestFixture fixture;
    ResponseLog&   pendingLog = fixture.makeLog();
    ResponseLog&   lateLog    = fixture.makeLog();
    SW_EXPECT_TRUE( fixture.send( fixture._pair._clientHandle, 2, vector<uint8>{ 1 }, NetRequestParams{}, pendingLog ) != 0 );
    fixture._pair.step( 2 );
    fixture._clientSide._client.shutdown();
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( pendingLog._listStatus.size() ) );
    SW_EXPECT_TRUE( pendingLog._listStatus[0] == NetRequestStatus::Cancelled );

    const int32 callCountBefore = fixture._echo._callCount;
    SW_EXPECT_EQUAL( uint64{ 0 }, fixture.send( fixture._pair._clientHandle, 1, vector<uint8>{ 2 }, NetRequestParams{}, lateLog ) );
    SW_REQUIRE_EQUAL( 1, static_cast<int32>( lateLog._listStatus.size() ) );
    SW_EXPECT_TRUE( lateLog._listStatus[0] == NetRequestStatus::Overloaded );
    fixture._pair.step( 4 );
    SW_EXPECT_EQUAL( callCountBefore, fixture._echo._callCount ); // 서버에 닿지 않았다
}

SW_TEST_FILE_END()

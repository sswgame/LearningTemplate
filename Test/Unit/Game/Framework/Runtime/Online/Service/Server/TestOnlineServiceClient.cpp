#include "pch.h"

#include "Core/Time/IClock.h"

#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Game/Framework/Runtime/Online/Service/OnlineServiceClientTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"

SW_TEST_FILE_BEGIN( TestOnlineServiceClient )

// OnlineServiceClientTest — 서비스 클라이언트의 호출과 수명: 응답이 요청마다 제 델리게이트를 한 번 부른다. sendRequest 가 그 자리에서 실패를 알려도
// (초기화 전 · 끊김) 델리게이트에 닿는다(키트 클라이언트 `OnlineProtocolClient::call` 이 표에 먼저 넣고 보내는 까닭). 키트와 서비스 클라이언트는 어느 순서로
// 파괴돼도 되고, 콜백 안에서 키트가 사라져도 순회가 깨지지 않는다(nogpu).

using namespace sw;

namespace
{
    struct DoneRecorder
    {
        vector<uint16> _listErrorCode{};

        void                                  onResponse( const OnlineServiceClient::Response& response ) { _listErrorCode.push_back( response._errorCode ); }
        OnlineServiceClient::ResponseDelegate makeDelegate() { return SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &DoneRecorder::onResponse, this ); }
    };

    // 키트 항목이다. 항목은 만들면 레지스트리에 오르므로 이름 공간 범위에 둔다.
    const OnlineProtocolEntry kKillerProtocol{ "OnlineServiceClientTest.Killer", test::TestEmptyProtocolTable<OnlineMethodRange::kGame + OnlineMethodRange::kSize>{} };
    const OnlineProtocolEntry kVictimProtocol{ "OnlineServiceClientTest.Victim", test::TestEmptyProtocolTable<OnlineMethodRange::kGame + 2 * OnlineMethodRange::kSize>{} };

    /** @brief 응답을 받으면 같은 클라이언트에 새 요청을 보내는 수신자입니다(시한 알림 중 모은 목록에 다시 넣는 재진입). */
    struct ResendOnResponse
    {
        OnlineServiceClient* _pClient{ nullptr };
        DoneRecorder*        _pResendRecorder{ nullptr };
        int32                _responseCount{ 0 };

        void onResponse( const OnlineServiceClient::Response& response )
        {
            (void)response;
            ++_responseCount;
            (void)_pClient->sendRequest( OnlineMethodRange::kGame + 3, BitWriter{}, OnlineServiceClient::RequestParams{}, _pResendRecorder->makeDelegate() );
        }
        OnlineServiceClient::ResponseDelegate makeDelegate() { return SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &ResendOnResponse::onResponse, this ); }
    };

    /** @brief 수명 순서만 보는 빈 키트(테스트 로그인과 같은 영역). */
    class LifetimeClientService final : public OnlineClientService
    {
    public:
        const OnlineProtocolEntry& getProtocol() const override { return test::OnlineTestProtocolUtil::getLoginProtocol(); }
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override {}
        void                       onServicePush( uint16 type, BitReader& body ) override
        {
            (void)type;
            (void)body;
        }
    };

    /** @brief 첫 응답에서 자기 주인(@p _pOwner)이 자신을 파괴하게 하는 키트입니다. 응답 수는 키트 밖 @p _pResponseCount 에 센다. */
    class SelfDestroyingClientService final : public OnlineClientService
    {
    public:
        unique_ptr<SelfDestroyingClientService>* _pOwner{ nullptr };
        int32*                                   _pResponseCount{ nullptr };

        const OnlineProtocolEntry& getProtocol() const override { return test::OnlineTestProtocolUtil::getLoginProtocol(); }
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override {}
        void                       onServicePush( uint16 type, BitReader& body ) override
        {
            (void)type;
            (void)body;
        }

        void onResponse( const OnlineServiceClient::Response& response ) const
        {
            (void)response;
            ++*_pResponseCount;
            _pOwner->reset(); // 이 뒤로 this 를 건드리지 않는다
        }
    };

    /** @brief Ready 알림에서 다른 키트(@p _pVictim)를 파괴하는 키트입니다. */
    class DestroyOtherOnReadyClientService final : public OnlineClientService
    {
    public:
        unique_ptr<DestroyOtherOnReadyClientService>* _pVictim{ nullptr };
        int32*                                        _pReadyCount{ nullptr };
        explicit DestroyOtherOnReadyClientService( const OnlineProtocolEntry& protocol )
            : _pProtocol{ &protocol }
        {
        }

        const OnlineProtocolEntry& getProtocol() const override { return *_pProtocol; }
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override {}
        void                       onServicePush( uint16 type, BitReader& body ) override
        {
            (void)type;
            (void)body;
        }
        void onClientReady( OnlineServiceClient& client ) override
        {
            (void)client;
            ++*_pReadyCount;
            if ( _pVictim != nullptr )
                _pVictim->reset();
        }

    private:
        const OnlineProtocolEntry* _pProtocol;
    };
} // namespace

/**
 * @brief [OnlineServiceClientTest] 모은 요청을 실패로 알리는 중 응답 콜백이 키트를 파괴하면 남은 그 키트의 요청은 부르지 않는다
 * @details 예전에는 지역 목록으로 꺼낸 뒤라 cancelRequests 가 빈 멤버 목록만 훑어, 파괴된 키트의 델리게이트를 불렀다.
 */
SW_TEST_CASE( OnlineServiceClientTest, KitDestroyedWhileFailingQueuedCallsGetsNoMoreCalls )
{
    LoopbackStreamNetwork                   network( 5u );
    unique_ptr<IStreamTransport>            transport = network.createTransport();
    OnlineServiceClient                     client;
    int32                                   responseCount = 0;
    unique_ptr<SelfDestroyingClientService> kit           = make_unique<SelfDestroyingClientService>();
    kit->_pOwner                                          = &kit;
    kit->_pResponseCount                                  = &responseCount;
    SW_REQUIRE_TRUE( client.registerClientService( kit.get() ) );
    OnlineServiceClientDesc settings{ OnlineClientSecurity::plaintextLoopback(), OnlineServiceClientDesc::RetryPolicy::none() };
    settings._serverAddress                    = NetAddress::makeLoopback( 1 ); // 평문은 루프백에만 맺는다 — 서버는 없다
    settings._transportSettings._ioThreadCount = 0;                             // 루프백 전송은 IO 스레드를 두지 않는다
    {
        const expected<void> result = client.initialize( transport.get(), settings );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() ); // 서버가 없다 — 요청은 모인다
    }

    const OnlineServiceClient::ResponseDelegate onResponse = SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &SelfDestroyingClientService::onResponse, kit.get() );
    (void)client.sendRequest( OnlineMethodRange::kGame + 1, BitWriter{}, OnlineServiceClient::RequestParams{}, onResponse );
    (void)client.sendRequest( OnlineMethodRange::kGame + 2, BitWriter{}, OnlineServiceClient::RequestParams{}, onResponse );
    client.shutdown(); // 첫 실패 알림이 키트를 파괴한다

    SW_EXPECT_EQUAL( responseCount, 1 );
    SW_EXPECT_TRUE( kit == nullptr );
}

/**
 * @brief [OnlineServiceClientTest] 시한이 지난 모은 요청을 알리는 중 콜백이 새 요청을 보내도 지난 요청은 한 번씩만 알리고 새 요청은 시한 전이라 남는다
 * @details 시한 알림은 지난 요청을 목록에서 뺀 뒤 알린다. 콜백이 같은 목록에 다시 넣어도 반복이 어긋나지 않는다.
 */
SW_TEST_CASE( OnlineServiceClientTest, QueuedCallsPastDeadlineAreFailedOnceEvenWhenTheCallbackSendsAgain )
{
    DoneRecorder                 resendRecorder; // 클라이언트보다 오래 산다 — 클라이언트 소멸이 남은 요청을 이 수신자에게 실패로 알린다
    ResendOnResponse             first;
    ResendOnResponse             second;
    LoopbackStreamNetwork        network( 5u );
    unique_ptr<IStreamTransport> transport = network.createTransport();
    OnlineServiceClient          client;
    OnlineServiceClientDesc      settings{ OnlineClientSecurity::plaintextLoopback(), OnlineServiceClientDesc::RetryPolicy::none() };
    settings._serverAddress                    = NetAddress::makeLoopback( 1 ); // 서버는 없다 — 요청은 모인다
    settings._transportSettings._ioThreadCount = 0;
    {
        const expected<void> result = client.initialize( transport.get(), settings );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }

    first._pClient          = &client;
    first._pResendRecorder  = &resendRecorder;
    second._pClient         = &client;
    second._pResendRecorder = &resendRecorder;
    OnlineServiceClient::RequestParams shortParams;
    shortParams._timeout = Duration::fromSeconds( 1 );
    (void)client.sendRequest( OnlineMethodRange::kGame + 1, BitWriter{}, shortParams, first.makeDelegate() );
    (void)client.sendRequest( OnlineMethodRange::kGame + 2, BitWriter{}, shortParams, second.makeDelegate() );
    client.update( MonotonicMilliseconds{ 5000 } ); // 둘 다 시한이 지났다

    SW_EXPECT_EQUAL( first._responseCount, 1 );
    SW_EXPECT_EQUAL( second._responseCount, 1 );
    SW_EXPECT_TRUE( resendRecorder._listErrorCode.empty() ); // 콜백이 보낸 새 요청은 시한(기본 10 초) 전이라 모여 있다
}

/**
 * @brief [OnlineServiceClientTest] 시한 알림 중 콜백이 키트를 파괴하면 남은 그 키트의 지난 요청은 알리지 않는다
 * @details 지난 요청을 지역 목록으로 뺀 뒤에도 취소 표시(`_listDrainingCall`)가 닿아야 한다. 닿지 않으면 파괴된 키트의 델리게이트를 부른다.
 */
SW_TEST_CASE( OnlineServiceClientTest, KitDestroyedWhileDeadlineNotifyGetsNoMoreCalls )
{
    LoopbackStreamNetwork                   network( 5u );
    unique_ptr<IStreamTransport>            transport = network.createTransport();
    OnlineServiceClient                     client;
    int32                                   responseCount = 0;
    unique_ptr<SelfDestroyingClientService> kit           = make_unique<SelfDestroyingClientService>();
    kit->_pOwner                                          = &kit;
    kit->_pResponseCount                                  = &responseCount;
    SW_REQUIRE_TRUE( client.registerClientService( kit.get() ) );
    OnlineServiceClientDesc settings{ OnlineClientSecurity::plaintextLoopback(), OnlineServiceClientDesc::RetryPolicy::none() };
    settings._serverAddress                    = NetAddress::makeLoopback( 1 );
    settings._transportSettings._ioThreadCount = 0;
    {
        const expected<void> result = client.initialize( transport.get(), settings );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }

    const OnlineServiceClient::ResponseDelegate onResponse = SW_DELEGATE_METHOD( OnlineServiceClient::ResponseDelegate, &SelfDestroyingClientService::onResponse, kit.get() );
    OnlineServiceClient::RequestParams          shortParams;
    shortParams._timeout = Duration::fromSeconds( 1 );
    (void)client.sendRequest( OnlineMethodRange::kGame + 1, BitWriter{}, shortParams, onResponse );
    (void)client.sendRequest( OnlineMethodRange::kGame + 2, BitWriter{}, shortParams, onResponse );
    client.update( MonotonicMilliseconds{ 5000 } ); // 첫 시한 알림이 키트를 파괴한다

    SW_EXPECT_EQUAL( responseCount, 1 );
    SW_EXPECT_TRUE( kit == nullptr );
}

/**
 * @brief [OnlineServiceClientTest] Ready 알림 중 한 키트가 다른 키트를 파괴해도 순회가 깨지지 않고 파괴된 키트는 알림을 받지 않는다
 * @details 키트 소멸자가 서비스 목록에서 자기를 지우므로, 목록을 그대로 돌면 반복자가 무효가 된다.
 */
SW_TEST_CASE( OnlineServiceClientTest, KitDestroyedDuringReadyNotificationIsSkipped )
{
    test::OnlineTestFixture                      fixture;
    int32                                        readyCount = 0;
    unique_ptr<DestroyOtherOnReadyClientService> killer     = make_unique<DestroyOtherOnReadyClientService>( kKillerProtocol );
    unique_ptr<DestroyOtherOnReadyClientService> victim     = make_unique<DestroyOtherOnReadyClientService>( kVictimProtocol );
    killer->_pVictim                                        = &victim;
    killer->_pReadyCount                                    = &readyCount;
    victim->_pReadyCount                                    = &readyCount;
    const int32 clientIndex                                 = fixture._clients.connect( fixture._server._port, { killer.get(), victim.get() } );
    test::OnlineTestUtil::updateAll( { &fixture._server }, fixture._clients, test::OnlineTestClock{ UnixMilliseconds{ 0 } } );

    SW_EXPECT_TRUE( fixture._clients.getClient( clientIndex ).isReady() );
    SW_EXPECT_EQUAL( readyCount, 1 ); // 파괴한 쪽만 — 파괴된 키트는 부르지 않는다
    SW_EXPECT_TRUE( victim == nullptr );
}

/** @brief [OnlineServiceClientTest] 초기화 전의 요청은 0 이 아닌 id 를 받고 sendRequest 안에서 kUnavailable 로 델리게이트에 닿는다 */
SW_TEST_CASE( OnlineServiceClientTest, ImmediateFailureInsideSendStillReachesTheDelegate )
{
    OnlineServiceClient client;
    DoneRecorder        recorder;
    const uint64        requestID = client.sendRequest( OnlineMethodRange::kGame + 1, BitWriter{}, OnlineServiceClient::RequestParams{}, recorder.makeDelegate() );
    SW_EXPECT_TRUE( requestID != 0 );
    SW_REQUIRE_EQUAL( recorder._listErrorCode.size(), size_t( 1 ) );
    SW_EXPECT_EQUAL( recorder._listErrorCode[0], OnlineError::kUnavailable );
}

SW_TEST_CASE( OnlineServiceClientTest, ResponsesFindTheirOwnDelegateOverLoopback )
{
    test::OnlineTestFixture fixture;
    const int32             clientIndex = fixture._clients.connect( fixture._server._port, {} );
    test::OnlineTestUtil::updateAll( { &fixture._server }, fixture._clients, test::OnlineTestClock{ UnixMilliseconds{ 0 } } );
    OnlineServiceClient& client = fixture._clients.getClient( clientIndex );
    SW_REQUIRE_TRUE( client.isReady() );

    DoneRecorder goodRecorder;
    DoneRecorder badRecorder;
    BitWriter    goodBody;
    goodBody.writeVarUint( 42u );
    BitWriter badBody;
    badBody.writeVarUint( 0u ); // 계정 0 — 테스트 로그인이 거절한다
    (void)client.sendRequest( test::TestLoginLogic::kLoginMethod, badBody, OnlineServiceClient::RequestParams{}, badRecorder.makeDelegate() );
    (void)client.sendRequest( test::TestLoginLogic::kLoginMethod, goodBody, OnlineServiceClient::RequestParams{}, goodRecorder.makeDelegate() );
    test::OnlineTestUtil::updateAll( { &fixture._server }, fixture._clients, test::OnlineTestClock{ UnixMilliseconds{ 0 } } );

    SW_REQUIRE_EQUAL( badRecorder._listErrorCode.size(), size_t( 1 ) );
    SW_EXPECT_EQUAL( badRecorder._listErrorCode[0], OnlineError::kInvalidRequest );
    SW_REQUIRE_EQUAL( goodRecorder._listErrorCode.size(), size_t( 1 ) );
    SW_EXPECT_EQUAL( goodRecorder._listErrorCode[0], OnlineError::kOk );
    StreamConnectionHandle connection;
    SW_EXPECT_TRUE( fixture._server._host.tryGetConnection( 42, connection ) );
}

/** @brief [OnlineServiceClientTest] 키트 클라이언트가 응답 전에 사라진 모양 — 보낸 요청의 델리게이트 주인을 지운 뒤 응답이 오면 버려지고, 서버는 처리했다 */
SW_TEST_CASE( OnlineServiceClientTest, CancelledRequestsDropTheirAnswersWithoutCallingTheOwner )
{
    test::OnlineTestFixture fixture;
    const int32             clientIndex = fixture._clients.connect( fixture._server._port, {} );
    test::OnlineTestUtil::updateAll( { &fixture._server }, fixture._clients, test::OnlineTestClock{ UnixMilliseconds{ 0 } } );
    SW_REQUIRE_TRUE( fixture._clients.getClient( clientIndex ).isReady() );

    unique_ptr<DoneRecorder> recorder = make_unique<DoneRecorder>();
    BitWriter                body;
    body.writeVarUint( 42u );
    (void)fixture._clients.getClient( clientIndex ).sendRequest( test::TestLoginLogic::kLoginMethod, body, OnlineServiceClient::RequestParams{}, recorder->makeDelegate() );
    OnlineServiceClientTestAccess::cancelRequests( fixture._clients.getClient( clientIndex ), OnlineMethodRange::kGame );
    recorder.reset(); // 지운 주인을 부르면 ASan 이 잡는다
    test::OnlineTestUtil::updateAll( { &fixture._server }, fixture._clients, test::OnlineTestClock{ UnixMilliseconds{ 0 } } );

    StreamConnectionHandle connection;
    SW_EXPECT_TRUE( fixture._server._host.tryGetConnection( 42, connection ) ); // 서버는 처리했고 응답만 버려졌다
}

SW_TEST_CASE( OnlineServiceClientTest, KitAndServiceClientMayBeDestroyedInEitherOrder )
{
    {
        OnlineServiceClient client;
        {
            LifetimeClientService kit;
            SW_EXPECT_TRUE( client.registerClientService( &kit ) );
        } // 키트가 먼저 — 소멸자가 스스로 내린다
        LifetimeClientService nextKit;
        SW_EXPECT_TRUE( client.registerClientService( &nextKit ) ); // 같은 영역을 다시 올릴 수 있다 — 앞 키트가 목록에서 빠졌다
    }
    {
        LifetimeClientService kit;
        {
            OnlineServiceClient client;
            SW_EXPECT_TRUE( client.registerClientService( &kit ) );
        } // 서비스 클라이언트가 먼저 — 키트 소멸자가 파괴된 객체를 부르지 않는다
    }
}

/** @brief [OnlineServiceClientTest] 키트 하나는 서비스 클라이언트 하나에만 오른다 — 둘째 등록은 거절한다 */
SW_TEST_CASE( OnlineServiceClientTest, KitRegistersWithOneServiceClientOnly )
{
    LifetimeClientService kit;
    OnlineServiceClient   first;
    OnlineServiceClient   second;
    SW_EXPECT_TRUE( first.registerClientService( &kit ) );
    SW_EXPECT_FALSE( second.registerClientService( &kit ) );
}

/**
 * @brief [OnlineServiceClientTest] 평문 보안(`plaintextLoopback`)으로 루프백이 아닌 주소에 맺으려 하면 시작부터 거절한다
 * @details 평문이 기계 밖으로 나가면 토큰 · 게임 데이터가 노출 · 변조된다 — 조용히 맺지도, TLS 로 바꾸지도 않는다.
 */
SW_TEST_CASE( OnlineServiceClientTest, PlaintextToANonLoopbackAddressIsRefused )
{
    LoopbackStreamNetwork        network( 5u );
    unique_ptr<IStreamTransport> transport = network.createTransport();
    OnlineServiceClient          client;
    OnlineServiceClientDesc      settings{ OnlineClientSecurity::plaintextLoopback(), OnlineServiceClientDesc::RetryPolicy::none() };
    SW_REQUIRE_TRUE( NetAddress::parse( "203.0.113.7", 7780, settings._serverAddress ) ); // 문서용 주소(TEST-NET-3)
    settings._transportSettings._ioThreadCount = 0;
    const expected<void> failed1               = client.initialize( transport.get(), settings );
    SW_REQUIRE_FALSE( failed1.has_value() );
    StringBuilder<constant::buffer::kMax512> error1Builder;
    error1Builder.appendFormat( "%#", failed1.error() );
    const sw::string error1( error1Builder.view() );
    SW_EXPECT_TRUE( error1.find( "loopback" ) != string::npos );
}

SW_TEST_FILE_END()

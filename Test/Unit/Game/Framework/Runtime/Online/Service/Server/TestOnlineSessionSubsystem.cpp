#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/Time/TimePointFwd.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Online/Service/Server/OnlineTestFixture.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestOnlineSessionSubsystem )

// OnlineSessionSubsystemTest — 게임의 온라인 세션: 등록된 키트 클라이언트를 만들어 형식으로 찾고, 설정이 빠지면 조용히 넘어가지 않으며, 루프백 서버에 붙어 Hello 를 마치고 끊으며, 다시 붙기의 준비가 지면 지금 연결을 그대로 둔다(nogpu).

using namespace sw;

namespace
{
    /** @struct OnlineSessionSubsystemTestAccess @brief `OnlineSessionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct OnlineSessionSubsystemTestAccess
    {
        static constexpr const utf8* kConnectTo = "connectTo";
        static constexpr const utf8* kUpdateAt = "updateAt";

        static expected<void> connectTo( OnlineSessionSubsystem& self, IStreamTransport* pTransport, const OnlineClientSecurity& security, const NetAddress& address ) { return test::ReflectedMethod<expected<void>( IStreamTransport*, const OnlineClientSecurity&, const NetAddress& )>::call( self, kConnectTo, pTransport, security, address ); }
        static void           updateAt( OnlineSessionSubsystem& self, MonotonicMilliseconds now ) { test::ReflectedMethod<void( MonotonicMilliseconds )>::call( self, kUpdateAt, now ); }

        static constexpr const utf8* kListClientField = "_listClient";
        static constexpr const utf8* kClientField = "_client";

        static int32 getClientCount( const OnlineSessionSubsystem& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<vector<OnlineSessionSubsystem::ClientEntry>>( self, kListClientField ).size() ); }
        static OnlineClientState getState( const OnlineSessionSubsystem& self ) { return test::ReflectedFieldRead::readReference<OnlineServiceClient>( self, kClientField ).getState(); }
    };

    constexpr test::OnlineTestClock kClock{ UnixMilliseconds{ 1700000000000ll } };

    /** @brief 등록을 보는 가짜 키트 클라이언트입니다. 테스트 로그인과 같은 프로토콜 항목을 쓴다. */
    class SessionTestClient final : public OnlineClientService
    {
    public:
        OnlineServiceClient* _pBound{ nullptr };

        void                       initialize( OnlineServiceClient* pClient ) { _pBound = pClient; }
        const OnlineProtocolEntry& getProtocol() const override { return test::OnlineTestProtocolUtil::getLoginProtocol(); }
        void onClientAccountChanged( OnlineServiceClient& /*client*/ ) override {}
        void                       onServicePush( uint16 type, BitReader& body ) override
        {
            (void)type;
            (void)body;
        }
    };

    class UnregisteredTestClient final : public OnlineClientService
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

    struct OnlineSessionSubsystemTest
    {
        const OnlineClientAutoRegister<SessionTestClient> _autoRegister{ "SessionTestClient" };
        GameSettings                                   _settings{};
        OnlineSessionSubsystem                         _session{ _settings };

        OnlineSessionSubsystemTest() { SW_EXPECT_TRUE( _session.initializeSubsystem() == SubsystemInitResult::Succeeded ); }
        ~OnlineSessionSubsystemTest() { _session.shutdownSubsystem(); }
    };
} // namespace

/** @brief [OnlineSessionSubsystemTest] 등록된 키트 클라이언트를 만들어 서비스 클라이언트에 묶고 형식으로 찾는다. 등록하지 않은 형식은 없다 */
SW_TEST_CASE_F( OnlineSessionSubsystemTest, BuildsRegisteredClients )
{
    SessionTestClient* const pClient = _session.find<SessionTestClient>();
    SW_REQUIRE_TRUE( pClient != nullptr );
    SW_EXPECT_TRUE( pClient->_pBound == &_session.getServiceClient() );
    SW_EXPECT_TRUE( _session.find<UnregisteredTestClient>() == nullptr );
    SW_EXPECT_TRUE( OnlineSessionSubsystemTestAccess::getClientCount( _session ) >= 1 );
}

/** @brief [OnlineSessionSubsystemTest] 주소나 빌드 글이 없으면 연결하지 않고 까닭을 돌려준다 */
SW_TEST_CASE_F( OnlineSessionSubsystemTest, ConnectNeedsSettings )
{
    const expected<void> noAddress = _session.connect();
    SW_REQUIRE_FALSE( noAddress.has_value() );
    SW_EXPECT_TRUE( noAddress.error().message().find( "onlineServerAddress" ) != string_view::npos );

    _settings._onlineServerAddress = "127.0.0.1:7100";
    const expected<void> noBuild   = _session.connect();
    SW_REQUIRE_FALSE( noBuild.has_value() );
    SW_EXPECT_TRUE( noBuild.error().message().find( "onlineGameBuild" ) != string_view::npos );

    _settings._onlineGameBuild   = "1.0.0";
    const expected<void> noRetry = _session.connect(); // 재시도 상한은 기본값이 없다
    SW_REQUIRE_FALSE( noRetry.has_value() );
    SW_EXPECT_TRUE( noRetry.error().message().find( "onlineRequestRetryLimit" ) != string_view::npos );
    SW_EXPECT_TRUE( OnlineSessionSubsystemTestAccess::getState( _session ) == OnlineClientState::Disconnected );
}

/** @brief [OnlineSessionSubsystemTest] 루프백 서버에 붙어 Hello 를 마치고, 끊으면 다시 돌지 않는다 */
SW_TEST_CASE_F( OnlineSessionSubsystemTest, ConnectsAndDisconnects )
{
    // 서버 쪽 테스트 로그인이 같은 영역이므로 세션의 가짜 클라이언트와 해시가 맞다
    test::OnlineTestFixture fixture;
    _settings._onlineRequestRetryLimit     = 3;
    unique_ptr<IStreamTransport> transport = fixture._network.createTransport();
    {
        const expected<void> result = OnlineSessionSubsystemTestAccess::connectTo( _session, transport.get(), OnlineClientSecurity::plaintextLoopback(), NetAddress::makeLoopback( fixture._server._port ) );
        SW_REQUIRE_TRUE_MSG( result.has_value(), result.has_value() ? string_view{} : result.error().message() );
    }
    for ( int32 round = 0; round < 8; ++round )
    {
        OnlineSessionSubsystemTestAccess::updateAt( _session, kClock._clientTime );
        fixture._server.update( kClock._serverTime );
    }
    SW_EXPECT_TRUE( _session.isReady() );

    _session.disconnect();
    SW_EXPECT_FALSE( _session.isReady() );
    _session.update(); // 연결이 없으면 바로 돌아온다
    SW_EXPECT_FALSE( _session.isReady() );
}

/**
 * @brief [OnlineSessionSubsystemTest] 다시 붙기의 준비(TLS 믿을 파일)가 지면 지금 연결을 닫지 않는다
 * @details 예전 `connect` 는 지금 연결을 먼저 끊고 전송 · TLS 를 만들어, 믿을 파일 하나가 틀려도 살아 있던 세션을 잃었다 — 실패할 수 있는 단계를 모두 지난 뒤에 끊는다.
 */
SW_TEST_CASE_F( OnlineSessionSubsystemTest, FailedReconnectKeepsTheLiveConnection )
{
    if ( GameInstanceSubsystem::findSubsystem<INetSecurityProvider>() == nullptr )
        SW_TEST_SKIP( "no INetSecurityProvider in this run - the TLS step is not reached" );
    test::OnlineTestFixture fixture;
    _settings._onlineRequestRetryLimit     = 3;
    unique_ptr<IStreamTransport> transport = fixture._network.createTransport();
    SW_REQUIRE_TRUE( OnlineSessionSubsystemTestAccess::connectTo( _session, transport.get(), OnlineClientSecurity::plaintextLoopback(), NetAddress::makeLoopback( fixture._server._port ) ).has_value() );
    for ( int32 round = 0; round < 8; ++round )
    {
        OnlineSessionSubsystemTestAccess::updateAt( _session, kClock._clientTime );
        fixture._server.update( kClock._serverTime );
    }
    SW_REQUIRE_TRUE( _session.isReady() );

    _settings._onlineServerAddress = "127.0.0.1:7100";
    _settings._onlineGameBuild     = "1.0.0";
    // 믿을 인증서는 팩 안의 에셋이다(`DataPath` — 데이터 읽기만 값을 넣는다). 없는 에셋 id 를 넣는다
    SW_REQUIRE_TRUE( PropertySerializer::applyPropertyText( _settings, hashed_string( "_onlineTrustFile" ), "engine/missing/onlinesessionsubsystemtest_no_such_trust.pem" ) );
    const expected<void> reconnect = _session.connect();
    SW_REQUIRE_FALSE( reconnect.has_value() );
    SW_EXPECT_TRUE( reconnect.error().type() == Error::Type::NotFound );
    SW_EXPECT_TRUE( _session.isReady() );
    _session.disconnect();
}

SW_TEST_FILE_END()

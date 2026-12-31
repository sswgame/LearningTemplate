// ServerAdminChannel — 토큰 없이는 서지 않고, 틀린 토큰은 아무것도 실행하지 못하며, 허용 목록 명령이 상태 · 점검 모드 · 정상 종료로 이어진다(실제 루프백 소켓).
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Process/Process.h"
#include "Core/Time/Duration.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Diagnostics/Observability/DebugChannel.h"
#include "Engine/Network/Server/ServerAdminChannel.h"
#include "Engine/Network/Server/ServiceHealthRegistry.h"
#include "Engine/Network/Server/ShutdownSignal.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/Network/Server/ShutdownSignalTestAccess.h"

SW_TEST_FILE_BEGIN( TestServerAdminChannel )

using namespace sw;

namespace
{
    /** @brief 관리 채널을 빈 루프백 포트에 세우고, 요청하는 동안 다른 스레드가 `poll` 을 돌립니다(서버의 게임 스레드 자리). */
    class AdminChannelFixture
    {
    public:
        ServiceHealthRegistry      _health;
        ServerConfig               _config;
        ServerAdminChannel::Status _status;
        ServerAdminChannel         _channel;

        static constexpr const utf8* kTokenEnvironment = "SW_TEST_ADMIN_CHANNEL_TOKEN_7F3D";
        static constexpr const utf8* kToken            = "admin-channel-test";

        AdminChannelFixture()
            : _health{ Duration::fromSeconds( 600 ) }
            , _config{}
            , _status{ 42, 3, false }
            , _channel{}
        {
            _config._adminChannelPort             = findFreePort();
            _config._adminChannelTokenEnvironment = kTokenEnvironment;
            _config._admin._idleTimeout           = Duration::fromSeconds( 60 );
            _health.markTick( MonotonicClock::now() );
        }

        ~AdminChannelFixture()
        {
            _channel.stop();
            (void)Process::tryUnsetEnvironment( kTokenEnvironment );
        }

        [[nodiscard]] bool start()
        {
            return _channel.start( _config, _health, SW_DELEGATE_LAMBDA( ServerAdminChannel::StatusDelegate, [this]()
            { return _status; } ) );
        }

        [[nodiscard]] bool connect( DebugChannelClient& client, string_view token ) const
        {
            return client.connect( NetAddress::makeLoopback( static_cast<uint16>( _config._adminChannelPort ) ), token, Duration::fromSeconds( 10 ) );
        }

        /** @brief 한 줄을 보내고 답을 받습니다. 답은 `poll` 이 돌아야 오므로 기다리는 동안 다른 스레드가 돌립니다. */
        [[nodiscard]] DebugChannelReply request( DebugChannelClient& client, string_view line )
        {
            atomic<bool>      bDone{ false };
            thread            server( ThreadTestAccess::getKey(), "TestWorker", [this, &bDone]()
            {
                while ( bDone.load( std::memory_order_acquire ) == false )
                {
                    _channel.poll();
                    MonotonicClock::sleep( Duration::fromMilliseconds( 1 ) );
                }
            } );
            DebugChannelReply reply = client.request( line, Duration::fromSeconds( 10 ) );
            bDone.store( true, std::memory_order_release );
            server.join();
            return reply;
        }

        [[nodiscard]] bool isReady() const { return _health.isReady( MonotonicClock::now() ); }

    private:
        /** @brief OS 가 고른 빈 포트입니다. 설정의 포트 0 은 "끔" 이라 채널에 0 을 줄 수 없어, 잠깐 열어 번호만 얻는다. */
        static int32 findFreePort()
        {
            DebugChannelClient           handler; // 받는 접속이 없어 콜백은 불리지 않는다
            unique_ptr<IStreamTransport> transport = StreamTransportFactory::createPlatformTransport();
            const bool                   bOpened   = transport->initialize( &handler, StreamTransportDesc{} ) && transport->listen( NetAddress::makeLoopback( 0 ) );
            const int32                  port      = bOpened ? static_cast<int32>( transport->getListenPort() ) : 0;
            transport->shutdown();
            return port;
        }
    };
} // namespace

/** @brief 켰는데 토큰 환경 변수가 없으면 서지 않는다(토큰 없는 관리 채널로 뜨지 않는다). 꺼졌으면 토큰 없이도 성공이다. */
SW_TEST_CASE( ServerAdminChannelTest, RefusesToStartWithoutAToken )
{
    AdminChannelFixture fixture;
    SW_REQUIRE_TRUE( fixture._config._adminChannelPort > 0 );
    SW_EXPECT_LOG( "Server.AdminChannelEnabledAdminChannelPort" );
    SW_EXPECT_FALSE( fixture.start() );
    DebugChannelClient client;
    SW_EXPECT_FALSE( fixture.connect( client, AdminChannelFixture::kToken ) );

    fixture._config._adminChannelPort = 0;
    SW_EXPECT_TRUE( fixture.start() );
}

/** @brief 틀린 토큰의 줄은 실행되지 않고 연결이 거절된다. 같은 채널에서 맞는 토큰은 된다. */
SW_TEST_CASE( ServerAdminChannelTest, WrongTokenExecutesNothing )
{
    AdminChannelFixture fixture;
    SW_REQUIRE_TRUE( Process::trySetEnvironment( AdminChannelFixture::kTokenEnvironment, AdminChannelFixture::kToken ) );
    SW_REQUIRE_TRUE( fixture.start() );

    SW_EXPECT_LOG( "DebugChannel.DebugChannelRejectedConnection" );
    DebugChannelClient stranger;
    SW_REQUIRE_TRUE( fixture.connect( stranger, "wrong-token" ) );
    const DebugChannelReply refused = fixture.request( stranger, "maintenance on" );
    SW_EXPECT_FALSE( refused.has_value() );
    SW_EXPECT_TRUE( fixture.isReady() ); // 점검 모드가 켜지지 않았다

    DebugChannelClient operatorClient;
    SW_REQUIRE_TRUE( fixture.connect( operatorClient, AdminChannelFixture::kToken ) );
    const DebugChannelReply state = fixture.request( operatorClient, "maintenance state" );
    SW_REQUIRE_TRUE( state.has_value() );
    SW_EXPECT_TRUE( *state == "maintenance off" );
}

/** @brief `status` 는 서버의 틱 · 접속 · 드레인을 그대로 보이고, 점검 모드는 준비 상태를 바꾸며, 드레인 중에는 바꿀 수 없다. 모르는 명령은 거절한다. */
SW_TEST_CASE( ServerAdminChannelTest, StatusAndMaintenanceFollowTheServer )
{
    AdminChannelFixture fixture;
    SW_REQUIRE_TRUE( Process::trySetEnvironment( AdminChannelFixture::kTokenEnvironment, AdminChannelFixture::kToken ) );
    SW_REQUIRE_TRUE( fixture.start() );
    DebugChannelClient client;
    SW_REQUIRE_TRUE( fixture.connect( client, AdminChannelFixture::kToken ) );

    const DebugChannelReply before = fixture.request( client, "status" );
    SW_REQUIRE_TRUE( before.has_value() );
    SW_EXPECT_EQUAL( string( "tick 42 connections 3 maintenance off draining no" ), *before );

    SW_EXPECT_TRUE( fixture.isReady() );
    SW_EXPECT_TRUE( fixture.request( client, "maintenance on" ).has_value() );
    SW_EXPECT_FALSE( fixture.isReady() );

    fixture._status = ServerAdminChannel::Status{ 43, 1, true };
    SW_EXPECT_FALSE( fixture.request( client, "maintenance off" ).has_value() );
    const DebugChannelReply draining = fixture.request( client, "status" );
    SW_REQUIRE_TRUE( draining.has_value() );
    SW_EXPECT_EQUAL( string( "tick 43 connections 1 maintenance on draining yes" ), *draining );

    fixture._status._bDraining = false;
    SW_EXPECT_TRUE( fixture.request( client, "maintenance off" ).has_value() );
    SW_EXPECT_TRUE( fixture.isReady() );
    SW_EXPECT_FALSE( fixture.request( client, "module.reload" ).has_value() ); // 허용 목록 밖
    SW_EXPECT_FALSE( fixture.request( client, "object.set Player CameraComponent _nearZ 1" ).has_value() ); // 프로퍼티 쓰기는 개발 콘솔에만 있다
}

/** @brief `shutdown` 은 종료 신호(SIGTERM)와 같은 까닭으로 정상 종료를 요청한다. 프로세스에 하나인 깃발을 세우므로 격리로 돈다. */
SW_TEST_CASE( ServerAdminChannelTest, ShutdownRequestsAGracefulStop, ._timeout = Duration::fromSeconds( 60 ), ._bIsolated = true )
{
    AdminChannelFixture fixture;
    SW_REQUIRE_TRUE( Process::trySetEnvironment( AdminChannelFixture::kTokenEnvironment, AdminChannelFixture::kToken ) );
    SW_REQUIRE_TRUE( fixture.start() );
    DebugChannelClient client;
    SW_REQUIRE_TRUE( fixture.connect( client, AdminChannelFixture::kToken ) );
    SW_EXPECT_FALSE( ShutdownSignalTestAccess::isRequested() );
    SW_EXPECT_TRUE( fixture.request( client, "shutdown" ).has_value() );
    SW_EXPECT_TRUE( ShutdownSignal::getRequestedCause() == ShutdownCause::Terminate );
}

SW_TEST_FILE_END()

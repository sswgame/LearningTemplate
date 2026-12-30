// LoadBotGameSessionTest — 부하 봇의 게임 UDP 세션이 전용 서버와 같은 설정(접속 티켓 · 콘텐츠를 섞은 와이어 버전)의 서버에 붙는다. 서버의 검증은 그대로다: 버전이나 티켓이 틀리면 거절된다.
// 봇 모듈(`OnlineLoadBotCore`)에 들어 `UnitTests.OnlineKits` 가 돌린다(nogpu, 루프백 포트 0, 실제 암호 제공자).
#include "pch.h"

#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/System/Config/Network/ServerConfig.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Programs/OnlineLoadBot/LoadBot.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Network/Session/LoopbackServerConfig.h"
#include "Unit/Engine/Network/Session/NetSessionSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestLoadBotGameSession )

using namespace sw;

namespace
{
    constexpr uint8  kKnownToken  = 0x5A;
    constexpr uint8  kSecretByte  = 0x3C;
    constexpr uint64 kPrincipalID = 7;
    constexpr int32  kTokenSize   = 64;

    /** @brief 첫 바이트가 `kKnownToken` 인 토큰만 아는 인증기입니다. */
    class OneTokenAuthenticator final : public INetConnectAuthenticator
    {
    public:
        NetAuthenticationResult authenticate( const uint8* pToken, int32 tokenSize, NetSessionSecret& outSecret, uint64& outPrincipal ) override
        {
            if ( tokenSize != kTokenSize || pToken[0] != kKnownToken )
                return NetAuthenticationResult::Rejected;
            for ( uint8& byte : outSecret._arrByte )
            {
                byte = kSecretByte;
            }
            outPrincipal = kPrincipalID;
            return NetAuthenticationResult::Accepted;
        }
    };

    /** @brief 콘텐츠 해시 · 복제 스키마가 있는(와이어 버전이 0 이 아닌) 티켓 서버입니다. 저장소의 전용 허브 서버와 같은 모양이다. */
    class TicketServer
    {
    public:
        TicketServer()
            : _session{ engine::EngineScopeUtil::getSubsystem<AssetComposition>() }
            , _authenticator{}
            , _content{}
            , _bRegistered{ SW_FALSE }
        {
            _content._contentConfigHash    = 0x1122334455667788ull;
            _content._replicatedSchemaHash = 0x99AABBCCDDEEFF00ull;
            _session.setRunWireContent( _content );
        }
        ~TicketServer()
        {
            _session.shutdown();
            if ( _bRegistered == SW_TRUE )
                _session.getConnectSecurity().unregisterAuthenticator( &_authenticator );
        }

        TicketServer( const TicketServer& )            = delete;
        TicketServer& operator=( const TicketServer& ) = delete;

        [[nodiscard]] bool open()
        {
            _session.getConnectSecurity().setProvider( &GameInstanceSubsystem::getSubsystem<INetSecurityProvider>() );
            ServerConfig config        = test::LoopbackServerConfig::make();
            config._bGameConnectTicket = true;
            const optional<NetSessionParams> params = NetSessionParams::tryMakeServer( config, _session.getConnectSecurity() );
            if ( params.has_value() == false || _session.initialize( *params ) == false )
                return false;
            if ( _session.getConnectSecurity().registerAuthenticator( &_authenticator ) == false )
                return false;
            _bRegistered = SW_TRUE;
            return _session.startListening();
        }

        /** @brief 첫 바이트가 @p tokenByte 인 티켓과 @p wireVersion 으로 붙는 봇의 연결 인자입니다. */
        [[nodiscard]] optional<NetSessionParams> makeBotParams( uint8 tokenByte, uint32 wireVersion )
        {
            NetConnectCredentials credentials;
            credentials._arrToken[0] = tokenByte;
            credentials._tokenSize = kTokenSize;
            for ( uint8& byte : credentials._secret._arrByte )
            {
                byte = kSecretByte;
            }
            optional<NetSessionParams> params = NetSessionParams::tryMakeTicketClient( NetAddress::makeLoopback( _session.getListenPort() ), credentials, _session.getConnectSecurity() );
            if ( params.has_value() )
                params->_hostSettings._wireVersion = wireVersion;
            return params;
        }

        uint32 computeWireVersion() const { return NetSessionSubsystemTestAccess::combineWireContent( 0, _content ); }

        /** @brief @p bot 이 붙거나 실패할 때까지 양쪽을 돌립니다. */
        AsyncLoadState runUntilResolved( LoadBotGameSession& bot )
        {
            (void)test::TestRunner::waitUntil( [this, &bot]()
            {
                _session.update();
                bot.update( MonotonicClock::now() );
                return bot.getState() != AsyncLoadState::Pending;
            } ); // 시한이 지나면 `Pending` 그대로라 부르는 쪽의 단언이 진다
            return bot.getState();
        }

    private:
        NetSessionSubsystem   _session;
        OneTokenAuthenticator _authenticator;
        NetSessionWireContent _content;
        uint8                 _bRegistered;
    };
} // namespace

/** @brief [LoadBotGameSessionTest] 결함: 봇이 기본 와이어 버전 · 평문으로만 붙어 전용 서버의 게임 포트가 늘 거절했다. 서버가 알린 버전과 접속 티켓이면 붙는다 */
SW_TEST_CASE( LoadBotGameSessionTest, TicketAndServerWireVersionConnect, ._timeout = Duration::fromSeconds( 60 ) )
{
    TicketServer server;
    SW_REQUIRE_TRUE( server.open() );
    const optional<NetSessionParams> params = server.makeBotParams( kKnownToken, server.computeWireVersion() );
    SW_REQUIRE_TRUE( params.has_value() );
    LoadBotGameSession bot;
    SW_REQUIRE_TRUE( bot.start( *params ) );
    SW_EXPECT_TRUE( server.runUntilResolved( bot ) == AsyncLoadState::Ready );
}

/** @brief [LoadBotGameSessionTest] 콘텐츠를 섞지 않은 기본 와이어 버전은 티켓이 맞아도 버전 불일치로 거절된다 */
SW_TEST_CASE( LoadBotGameSessionTest, DefaultWireVersionIsRefused, ._timeout = Duration::fromSeconds( 60 ) )
{
    SW_EXPECT_LOG( "Net.ConnectionRefused" ); // 서버가 거절하며 남긴다
    SW_EXPECT_LOG( "Net.ServerRefused" );     // 봇이 그 거절을 받으며 남긴다
    TicketServer server;
    SW_REQUIRE_TRUE( server.open() );
    const optional<NetSessionParams> params = server.makeBotParams( kKnownToken, 0 );
    SW_REQUIRE_TRUE( params.has_value() );
    LoadBotGameSession bot;
    SW_REQUIRE_TRUE( bot.start( *params ) );
    SW_EXPECT_TRUE( server.runUntilResolved( bot ) == AsyncLoadState::Failed );
    SW_EXPECT_TRUE( bot.getFailReason() == NetDisconnectReason::VersionMismatch );
}

/** @brief [LoadBotGameSessionTest] 서버가 모르는 티켓은 와이어 버전이 맞아도 인증 실패다 */
SW_TEST_CASE( LoadBotGameSessionTest, UnknownTicketIsRefused, ._timeout = Duration::fromSeconds( 60 ) )
{
    SW_EXPECT_LOG( "Net.ServerRefused" ); // 봇이 거절을 받으며 남긴다(서버는 세기만 한다)
    TicketServer server;
    SW_REQUIRE_TRUE( server.open() );
    const optional<NetSessionParams> params = server.makeBotParams( uint8{ 0x01 }, server.computeWireVersion() );
    SW_REQUIRE_TRUE( params.has_value() );
    LoadBotGameSession bot;
    SW_REQUIRE_TRUE( bot.start( *params ) );
    SW_EXPECT_TRUE( server.runUntilResolved( bot ) == AsyncLoadState::Failed );
    SW_EXPECT_TRUE( bot.getFailReason() == NetDisconnectReason::AuthenticationFailed );
}

SW_TEST_FILE_END()

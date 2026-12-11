/**
 * @file AccountTicketSubsystemDevCommands.cpp
 * @brief `AccountTicketSubsystem` 의 개발 명령입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"
#include "Engine/Network/GameNetSessionSubsystem.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountTicketSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Foundation/Network/Connection/NetSecurityDesc.h"
#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"

namespace sw
{
    namespace
    {
        struct AccountTicketSubsystemCommandDevInternal
        {
            static constexpr Duration kTimeout = Duration::fromSeconds( 10 );

            static DevCommandResult run( const vector<string>& listArgument )
            {
                string replyText;
                if ( listArgument.size() < 5 || listArgument.size() > 7 )
                    return DevCommandFailure::invalidArguments();
                GameNetSessionSubsystem* pSession = game::findSubsystem<GameNetSessionSubsystem>();
                if ( pSession == nullptr )
                    return DevCommandFailure::make( "ticketconnect: no game net session service" );
                if ( pSession->isActive() )
                    return DevCommandReply::ok( "ticketconnect: the net session is already open - start without -gv_netConnectAddress / -gv_netListenPort" );
                NetAddress gameAddress;
                // 이름도 받는다(개발 명령이라 막는 해석이어도 된다) — 웹의 wss 는 이름으로 인증서를 확인한다.
                if ( PlatformSocketUtil::resolveAddress( listArgument[4], 0, gameAddress ) == false || gameAddress.isValid() == false )
                    return DevCommandReply::ok( "ticketconnect: the game address needs host:port" );
                AccountTicketRequest request;
                request._loginAddress = listArgument[0];
                request._loginName    = listArgument[1];
                request._password     = listArgument[2];
                request._serverID     = listArgument[3];
                request._gameBuild    = listArgument.size() >= 6 ? listArgument[5] : "1.0.0";
                request._tlsTrustFile = listArgument.size() == 7 ? listArgument[6] : "";
#if defined( SW_PLATFORM_WINDOWS )
                request._platform = "windows";
#elif defined( SW_PLATFORM_LINUX )
                request._platform = "linux";
#elif defined( SW_PLATFORM_ANDROID )
                request._platform = "android";
#elif defined( SW_PLATFORM_WEB )
                request._platform = "web";
#else
    #error "Unsupported platform"
#endif
                request._timeout = kTimeout;
                NetConnectCredentials credentials;
                // 티켓이 계정 세션에 묶여 있어 로그인 연결을 쥔 도우미는 키트의 모듈 서브시스템이다(엔진 범위 — 명령은 한 번에 하나만 성공한다).
                AccountTicketSubsystem& connector = game::getSubsystem<AccountTicketSubsystem>();
                const expected<void>    acquired  = connector.acquire( std::move( request ), credentials );
                if ( acquired.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> reply;
                    reply.appendFormat( "ticketconnect: %# (%#)", acquired.error().message(), acquired.error().detail() );
                    return DevCommandReply::ok( string( reply.view() ) );
                }
                GameNetSessionParams params;
                if ( pSession->makeTicketClientParams( gameAddress, credentials, params ) == false || pSession->initialize( params ) == false )
                {
                    replyText = "ticketconnect: the ticket client session did not open (reason in the log)";
                    connector.shutdown();
                    return DevCommandReply::ok( replyText );
                }
                // 기동 때 연 세션처럼(`GameInstance::initialize`) 씬 매니저에 넷 링크를 건다 — 걸지 않으면 씬의 네트워크 컴포넌트가 늦게 연 세션을 찾지 못한다.
                SceneSubsystem* pSceneManager = game::findSubsystem<SceneSubsystem>();
                if ( pSceneManager != nullptr )
                    pSceneManager->setNetLink( pSession->makeNetLink() );
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "ticketconnect: connecting to %# with the account ticket", listArgument[4] );
                return DevCommandReply::ok( string( reply.view() ) );
            }
        };
    } // namespace

    SW_DEV_SECRET_COMMAND( NetTicketConnect, "net.ticketconnect", "net.ticketconnect <loginHost:port> <account> <password> <serverID> <gameHost:port> [build [trustFile]]",
                           "Log in to the login service, get a game connect ticket and open the encrypted client session with it", &AccountTicketSubsystemCommandDevInternal::run,
                           1u << 3 ); // 셋째 인자 <password>

} // namespace sw

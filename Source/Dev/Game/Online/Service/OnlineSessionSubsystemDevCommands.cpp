/**
 * @file OnlineSessionSubsystemDevCommands.cpp
 * @brief 온라인 세션의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/WallClock.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"
#include "Game/Framework/Runtime/Online/Service/IOnlineLocalServer.h"
#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"
#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct OnlineSessionSubsystemDevCommandsInternal
        {
            // 개발 명령 - 게임 코드 없이 세션을 시나리오와 스크립트가 움직인다.
            static DevCommandResult runConnect( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return DevCommandFailure::make( "online: no game instance" );
                const expected<void> connected = pSession->connect();
                if ( connected.has_value() )
                    return DevCommandReply::ok( "online: connecting" );
                StringBuilder<constant::buffer::kMax512> reply;
                reply.appendFormat( "online: %# (%#)", connected.error().message(), connected.error().detail() );
                return DevCommandFailure::make( reply.view() );
            }

            static DevCommandResult runDisconnect( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession != nullptr )
                    pSession->disconnect();
                return DevCommandReply::ok( "online: disconnected" );
            }

            static DevCommandResult runStatus( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return DevCommandFailure::make( "online: no game instance" );
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "online: %#, %# kit clients, local server %#", getEnumName( pSession->getState() ), pSession->getClientCount(), pSession->hasLocalServer() ? "on" : "off" );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            static DevCommandResult runLocalStart( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return DevCommandFailure::make( "online: no game instance" );
                const expected<void> started = pSession->startLocalServer( listArgument[0] );
                if ( started.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "OnlineSessionSubsystem.LocalServerFailed", "The local online server did not start: %# (%#)", started.error().message(), started.error().detail() );
                    StringBuilder<constant::buffer::kMax512> reply;
                    reply.appendFormat( "online: %# (%#)", started.error().message(), started.error().detail() );
                    return DevCommandFailure::make( reply.view() );
                }
                return DevCommandReply::ok( "online: local server up" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( OnlineConnect, "online.connect", "online.connect", "Connect the online session to the server in gamesettings", &OnlineSessionSubsystemDevCommandsInternal::runConnect );
    SW_DEV_COMMAND( OnlineDisconnect, "online.disconnect", "online.disconnect", "Close the online session and stop its in-process server", &OnlineSessionSubsystemDevCommandsInternal::runDisconnect );
    SW_DEV_COMMAND( OnlineStatus, "online.status", "online.status", "Show the online session state, its kit client count and whether an in-process server runs", &OnlineSessionSubsystemDevCommandsInternal::runStatus );
    SW_DEV_COMMAND( OnlineLocalStart, "online.local.start", "online.local.start <server config path>", "Start an in-process online server from that server config and connect the session to it (development only)", &OnlineSessionSubsystemDevCommandsInternal::runLocalStart );
} // namespace sw

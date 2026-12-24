/**
 * @file OnlineChannelDevCommands.cpp
 * @brief 허브 게임 채널의 개발 명령과 감시 값입니다. 판정은 서버 디렉터리 키트가 하고 여기는 요청을 보냅니다. 시나리오는 `net_pair/channels`(`online-service-session channels`).
 */
#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"
#include "Game/Samples/Hub/Online/Dev/HubOnlineDevParts.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct OnlineChannelDevInternal
        {
            static constexpr int32 kMaxChannelNumber = 100000;

            static DevCommandResult runChannel( const vector<string>& listArgument )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevParts::tryFindParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevParts::kNoGameReply );
                ServerDirectoryClient& client = pSession->get<ServerDirectoryClient>();
                const string&          verb   = listArgument[0];
                if ( verb == "list" && listArgument.size() == 1 )
                {
                    (void)client.call<ServerDirectoryMethod::ListChannels>( OnlineReplyDelegate<ServerDirectoryMethod::ListChannels>{} );
                }
                else if ( verb == "leave" && listArgument.size() == 1 )
                {
                    (void)client.call<ServerDirectoryMethod::LeaveChannel>( OnlineReplyDelegate<ServerDirectoryMethod::LeaveChannel>{} );
                }
                else if ( verb == "enter" && listArgument.size() == 2 )
                {
                    int32 number = 0;
                    if ( DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, kMaxChannelNumber, number ) == false )
                        return DevCommandFailure::invalidArguments();
                    ChannelRequest request;
                    request._number = static_cast<uint32>( number );
                    (void)client.call<ServerDirectoryMethod::EnterChannel>( request, OnlineReplyDelegate<ServerDirectoryMethod::EnterChannel>{} );
                }
                else
                {
                    return DevCommandFailure::invalidArguments();
                }
                return DevCommandReply::ok( "hub.online.channel: sent" );
            }

            [[nodiscard]] static bool tryGetChannel( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( pSession->get<ServerDirectoryClient>().getChannelNumber() );
                return true;
            }

            [[nodiscard]] static bool tryGetChannelCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( pSession->get<ServerDirectoryClient>().getChannelList()._listChannel.size() );
                return true;
            }

            [[nodiscard]] static bool tryGetChannelResult( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue.setEnum( pSession->get<ServerDirectoryClient>().getChannelResult() );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( HubOnlineChannel, "hub.online.channel", "hub.online.channel list | enter <number> | leave", "List the game channels, move to one, or leave",
                    &OnlineChannelDevInternal::runChannel );

    SW_AUTOMATION_WATCH( hubChannel, "Hub.Channel", "Game channel this player is in (0 when in none)", &OnlineChannelDevInternal::tryGetChannel, Simulation );
    SW_AUTOMATION_WATCH( hubChannelCount, "Hub.ChannelCount", "Channels in the last channel list", &OnlineChannelDevInternal::tryGetChannelCount, Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubChannelResult, "Hub.ChannelResult", "Result of the last channel move: a ChannelResult name", &OnlineChannelDevInternal::tryGetChannelResult, false, false,
                               Simulation );
} // namespace sw

/**
 * @file OnlineChannelDevCommands.cpp
 * @brief 허브 게임 채널의 개발 명령과 감시 값입니다. 판정은 서버 디렉터리 키트가 하고 여기는 요청을 보냅니다. 시나리오는 `net_pair/channels`(`online-service-session channels`).
 */
#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"
#include "Game/Samples/Hub/Online/Dev/HubOnlineDevContext.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct OnlineChannelDevCommandsInternal
        {
            static constexpr int32 kMaxChannelNumber = 100000;
            static constexpr int32 kMaxMuteSeconds   = 86400;

            static bool isModerationVerb( const vector<string>& arguments )
            {
                const bool bKick = arguments[0] == "kick" && arguments.size() == 2;
                const bool bMute = arguments[0] == "mute" && arguments.size() == 3;
                return bKick || bMute;
            }

            static DevCommandResult runChannel( const vector<string>& arguments )
            {
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( HubOnlineDevContext::tryGetContext( pSession, pFlow ) == false )
                    return DevCommandFailure::make( HubOnlineDevContext::kNoGameReply );
                ServerDirectoryClient& client = pSession->get<ServerDirectoryClient>();
                const string&          verb   = arguments[0];
                if ( verb == "list" && arguments.size() == 1 )
                {
                    (void)client.call<ServerDirectoryMethod::ListChannels>( OnlineReplyDelegate<ServerDirectoryMethod::ListChannels>{} );
                }
                else if ( verb == "leave" && arguments.size() == 1 )
                {
                    (void)client.call<ServerDirectoryMethod::LeaveChannel>( OnlineReplyDelegate<ServerDirectoryMethod::LeaveChannel>{} );
                }
                else if ( verb == "enter" && arguments.size() == 2 )
                {
                    int32 number = 0;
                    if ( DevCommandRegistrySubsystem::readIntArgument( arguments[1], 1, kMaxChannelNumber, number ) == false )
                        return DevCommandFailure::invalidArguments();
                    ChannelRequest request;
                    request._number = static_cast<uint32>( number );
                    (void)client.call<ServerDirectoryMethod::EnterChannel>( request, OnlineReplyDelegate<ServerDirectoryMethod::EnterChannel>{} );
                }
                else if ( isModerationVerb( arguments ) )
                {
                    ChannelModerateRequest request;
                    request._number = client.getChannelNumber();
                    request._action = verb == "kick" ? ChannelModerateAction::Kick : ChannelModerateAction::Mute;
                    request._memo   = "dev";
                    if ( ServiceKeyUtil::parseHex64( arguments[1], request._targetID ) == false )
                        return DevCommandFailure::invalidArguments();
                    if ( request._action == ChannelModerateAction::Mute &&
                         DevCommandRegistrySubsystem::readIntArgument( arguments[2], 1, kMaxMuteSeconds, request._lengthSeconds ) == false )
                        return DevCommandFailure::invalidArguments();
                    (void)client.call<ServerDirectoryMethod::ModerateChannel>( request, OnlineReplyDelegate<ServerDirectoryMethod::ModerateChannel>{} );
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

            [[nodiscard]] static bool tryGetQueuedChannel( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( pSession->get<ServerDirectoryClient>().getQueuedChannelNumber() );
                return true;
            }

            [[nodiscard]] static bool tryGetChannelCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( pSession->get<ServerDirectoryClient>().getChannelList()._channels.size() );
                return true;
            }

            /** @brief 마지막으로 받은 서비스 상태의 목록 @p List 의 항목 수입니다. */
            template <auto List>
            [[nodiscard]] static bool tryGetStatusCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( ( pSession->get<ServerDirectoryClient>().getStatus().*List ).size() );
                return true;
            }

            /** @brief 지금 채널 줄의 @p pField 를 담습니다(목록에 없으면 0). 온라인 세션이 없으면 false 입니다. */
            template <typename Field>
            [[nodiscard]] static bool tryGetCurrentChannelField( Field ChannelEntry::* pField, float64& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                const ServerDirectoryClient& client = pSession->get<ServerDirectoryClient>();
                outValue                            = 0.0;
                for ( const ChannelEntry& entry : client.getChannelList()._channels )
                {
                    if ( entry._number == client.getChannelNumber() )
                        outValue = static_cast<float64>( entry.*pField );
                }
                return true;
            }

            [[nodiscard]] static bool tryGetChannelPlayerKill( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetCurrentChannelField( &ChannelEntry::_bPlayerKill, outValue );
            }

            [[nodiscard]] static bool tryGetChannelExperience( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                return tryGetCurrentChannelField( &ChannelEntry::_experiencePercent, outValue );
            }

            [[nodiscard]] static bool tryGetChannelResult( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue.setEnum( pSession->get<ServerDirectoryClient>().getChannelResult() );
                return true;
            }

            [[nodiscard]] static bool tryGetModerationResult( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue.setEnum( pSession->get<ServerDirectoryClient>().getModerationResult() );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( HubOnlineChannel, "hub.online.channel", "hub.online.channel list | enter <number> | leave | kick <account id hex> | mute <account id hex> <seconds>",
                    "List the game channels, move to one, leave, or kick or mute as its operator",
                    &OnlineChannelDevCommandsInternal::runChannel );

    SW_AUTOMATION_WATCH( hubChannel, "Hub.Channel", "Game channel this player is in (0 when in none)", &OnlineChannelDevCommandsInternal::tryGetChannel, Simulation );
    SW_AUTOMATION_WATCH( hubQueuedChannel, "Hub.QueuedChannel", "Game channel this player waits for (0 when not waiting)", &OnlineChannelDevCommandsInternal::tryGetQueuedChannel, Simulation );
    SW_AUTOMATION_WATCH( hubAnnouncementCount, "Hub.AnnouncementCount", "Announcements in the last service status (asked or pushed)",
                         &OnlineChannelDevCommandsInternal::tryGetStatusCount<&ServerDirectoryStatus::_announcements>, Simulation );
    SW_AUTOMATION_WATCH( hubMaintenanceCount, "Hub.MaintenanceCount", "Maintenance windows in the last service status (asked or pushed)",
                         &OnlineChannelDevCommandsInternal::tryGetStatusCount<&ServerDirectoryStatus::_maintenances>, Simulation );
    SW_AUTOMATION_WATCH( hubChannelCount, "Hub.ChannelCount", "Channels in the last channel list", &OnlineChannelDevCommandsInternal::tryGetChannelCount, Simulation );
    SW_AUTOMATION_WATCH( hubChannelPlayerKill, "Hub.ChannelPlayerKill", "1 when the channel this player is in allows player kill (from the last channel list)",
                         &OnlineChannelDevCommandsInternal::tryGetChannelPlayerKill, Simulation );
    SW_AUTOMATION_WATCH( hubChannelExperience, "Hub.ChannelExperience", "Experience percent of this player's channel in the last channel list", &OnlineChannelDevCommandsInternal::tryGetChannelExperience,
                         Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubChannelResult, "Hub.ChannelResult", "Result of the last channel move: a ChannelResult name", &OnlineChannelDevCommandsInternal::tryGetChannelResult, false, false,
                               Simulation );
    SW_AUTOMATION_QUERY_WATCH( hubChannelModerationResult, "Hub.ChannelModerationResult", "Result of the last channel kick or mute: a ChannelResult name",
                               &OnlineChannelDevCommandsInternal::tryGetModerationResult, false, false, Simulation );
} // namespace sw

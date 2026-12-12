/**
 * @file HubOnlineDevCommands.cpp
 * @brief 온라인 흐름(`HubOnlineFlow`)의 개발 명령(`hub.online.*`)과 감시 값(`Hub.Online*`)입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

#include "Foundation/Network/NetAddress.h"

namespace sw
{
    namespace
    {
        /** @brief 개발 명령과 감시 값입니다. 세션과 흐름은 게임 범위에서 찾습니다. */
        struct HubOnlineDevCommandsInternal
        {
            /** @brief 개발 계정을 시드하는 온라인 설정입니다. 이름 · 비밀번호는 이 파일의 계정 키트 `_listSeedTestAccount` 가 정본이다(코드에 사본을 두지 않는다). */
            static constexpr const utf8* kSeedConfigPath = "Config/Server/Online/Hub.online.json";

            /** @brief 시드 계정 @p number(1 부터)의 이름 · 비밀번호를 설정 파일에서 읽습니다. 파일 · 키트 · 계정이 없으면 오류입니다(다른 계정으로 대신하지 않는다). */
            [[nodiscard]] static expected<void> readSeedAccount( int32 number, string& outLoginName, string& outPassword )
            {
                JSONDocument document;
                if ( document.loadFromFile( ConfigSubsystem::resolveConfigPath( kSeedConfigPath ) ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "cannot read the seed account config", document.getLastError() } );
                const JSONValue account    = document.getRoot().get( "_mapKit" ).get( "account" ).get( "_listSeedTestAccount" ).at( static_cast<size_t>( number - 1 ) );
                const bool      bLoginRead = account.isObject() && account.readMember( "_loginName", Requirement::Required, outLoginName );
                if ( bLoginRead == false || account.readMember( "_password", Requirement::Required, outPassword ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "the config has no such seed account (_mapKit.account._listSeedTestAccount)", kSeedConfigPath } );
                return {};
            }

            /** @brief 세션 · 흐름이 없을 때의 명령 답입니다. */
            static constexpr const utf8* kNoGameReply = "hub.online: no Hub game instance";

            /** @brief 게임 범위의 세션과 흐름입니다. 하나라도 없으면 false 이고 부르는 쪽이 `kNoGameReply` 로 답한다. */
            [[nodiscard]] static bool findParts( OnlineSessionSubsystem*& outSession, HubOnlineFlow*& outFlow )
            {
                outSession = game::findSubsystem<OnlineSessionSubsystem>();
                outFlow    = game::findSubsystem<HubOnlineFlow>();
                return outSession != nullptr && outFlow != nullptr;
            }

            static DevCommandResult runLogin( const vector<string>& listArgument )
            {
                int32      number     = 1;
                const bool bBadNumber = listArgument.size() == 1 && DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 1, 2, number ) == false;
                if ( listArgument.size() > 1 || bBadNumber )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( kNoGameReply );
                string               loginName;
                string               password;
                const expected<void> read = readSeedAccount( number, loginName, password );
                if ( read.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax512> reply;
                    reply.appendFormat( "hub.online: %# (%#)", read.error().message(), read.error().detail() );
                    return DevCommandFailure::make( reply.view() );
                }
                pFlow->requestLogin( *pSession, loginName, password );
                return DevCommandReply::ok( "hub.online: login sent" );
            }

            static DevCommandResult runListMail( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( kNoGameReply );
                pFlow->requestMailList( *pSession );
                return DevCommandReply::ok( "hub.online: mail list sent" );
            }

            static DevCommandResult runClaimAll( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( kNoGameReply );
                pFlow->requestClaimAll( *pSession );
                return DevCommandReply::ok( "hub.online: claim sent" );
            }

            static DevCommandResult runSubmitKills( const vector<string>& listArgument )
            {
                int32 kills = 0;
                if ( listArgument.size() != 1 || DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 0, MathUtil::kMaxInt32, kills ) == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( kNoGameReply );
                pFlow->requestSubmitKills( *pSession, kills );
                return DevCommandReply::ok( "hub.online: score sent" );
            }

            static DevCommandResult runJoinHub( const vector<string>& listArgument )
            {
                NetAddress address;
                if ( listArgument.size() != 1 || NetAddress::parse( listArgument[0], 0, address ) == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( kNoGameReply );
                if ( ( pFlow->requestJoinHub( *pSession, address ) ) == false )
                    return DevCommandFailure::make( "hub.online: joining the hub is refused" );
                return DevCommandReply::ok( "hub.online: hub ticket sent" );
            }

            static DevCommandResult runTopKills( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( kNoGameReply );
                pFlow->requestTopKills( *pSession );
                return DevCommandReply::ok( "hub.online: top scores sent" );
            }

            static DevCommandResult runLiveEvents( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( kNoGameReply );
                HubOnlineFlow::requestLiveEvents( *pSession );
                return DevCommandReply::ok( "hub.online: live events sent" );
            }

            static DevCommandResult runServiceStatus( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                OnlineSessionSubsystem* pSession = nullptr;
                HubOnlineFlow*          pFlow    = nullptr;
                if ( findParts( pSession, pFlow ) == false )
                    return DevCommandFailure::make( kNoGameReply );
                HubOnlineFlow::requestServiceStatus( *pSession );
                return DevCommandReply::ok( "hub.online: service status sent" );
            }

            [[nodiscard]] static bool readMatchFound( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                outValue = pFlow->getMatchID() != 0 ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readTopKillsScore( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr || pFlow->getTopKills().empty() )
                    return false;
                outValue = static_cast<float64>( pFlow->getTopKills().front()._score );
                return true;
            }

            [[nodiscard]] static bool readSubmittedCount( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                outValue = static_cast<float64>( pFlow->getSubmittedScoreCount() );
                return true;
            }

            [[nodiscard]] static bool readTopKillsCount( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                outValue = static_cast<float64>( pFlow->getTopKills().size() );
                return true;
            }

            [[nodiscard]] static bool readMatchState( const GameObjectManager* pManager, AutomationWatchValue& outValue )
            {
                (void)pManager;
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                outValue.setEnum( pFlow->getMatchState() );
                return true;
            }

            [[nodiscard]] static bool readLoggedIn( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue = pSession->get<AccountClient>().isLoggedIn() ? 1.0 : 0.0;
                return true;
            }

            [[nodiscard]] static bool readMailCount( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( pSession->get<MailboxClient>().getMails().size() );
                return true;
            }

            [[nodiscard]] static bool readGold( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( pSession->get<EconomyClient>().getBalance( pSession->getGameSettings()._onlineSoftCurrency ) );
                return true;
            }

            [[nodiscard]] static bool readGem( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( pSession->get<EconomyClient>().getBalance( pSession->getGameSettings()._onlineHardCurrency ) );
                return true;
            }

            [[nodiscard]] static bool readSelfMailSent( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                outValue = static_cast<float64>( pFlow->getSelfMailSentCount() );
                return true;
            }

            [[nodiscard]] static bool readRefusedCount( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const HubOnlineFlow* const pFlow = game::findSubsystem<HubOnlineFlow>();
                if ( pFlow == nullptr )
                    return false;
                outValue = static_cast<float64>( pFlow->getRefusedScoreCount() );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( HubOnlineLogin, "hub.online.login", "hub.online.login [1|2]", "Log the online session in with a development account (first by default) of Config/Server/Online/Hub.online.json", &HubOnlineDevCommandsInternal::runLogin );
    SW_DEV_COMMAND( HubOnlineListMail, "hub.online.listmail", "hub.online.listmail", "Ask the mailbox kit for the first mail page", &HubOnlineDevCommandsInternal::runListMail );
    SW_DEV_COMMAND( HubOnlineClaimAll, "hub.online.claimall", "hub.online.claimall", "Claim all mail and hand the balances to the economy client", &HubOnlineDevCommandsInternal::runClaimAll );
    SW_DEV_COMMAND( HubOnlineSubmitKills, "hub.online.submitkills", "hub.online.submitkills <kills>", "Submit kills to the arena_kills leaderboard as a client (the board refuses it - the match server submits)", &HubOnlineDevCommandsInternal::runSubmitKills );
    SW_DEV_COMMAND( HubOnlineJoinHub, "hub.online.joinhub", "hub.online.joinhub <hubHost:port>", "Ask for the hub server ticket (GameSettings onlineHubServerID) and join the hub with it", &HubOnlineDevCommandsInternal::runJoinHub );
    SW_DEV_COMMAND( HubOnlineTopKills, "hub.online.topkills", "hub.online.topkills", "Ask the arena_kills leaderboard for its top entries", &HubOnlineDevCommandsInternal::runTopKills );

    SW_DEV_COMMAND( HubOnlineLiveEvents, "hub.online.liveevents", "hub.online.liveevents", "Ask the live-ops kit for the open events of this account", &HubOnlineDevCommandsInternal::runLiveEvents );
    SW_DEV_COMMAND( HubOnlineServiceStatus, "hub.online.servicestatus", "hub.online.servicestatus", "Ask the server directory kit for announcements and maintenance windows", &HubOnlineDevCommandsInternal::runServiceStatus );

    SW_AUTOMATION_WATCH( hubOnlineLoggedIn, "Hub.OnlineLoggedIn", "1 while the account kit client is logged in", &HubOnlineDevCommandsInternal::readLoggedIn, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineMailCount, "Hub.OnlineMailCount", "Mails in the mailbox kit client's first page cache", &HubOnlineDevCommandsInternal::readMailCount, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGold, "Hub.OnlineGold", "Gold balance in the economy kit client's cache", &HubOnlineDevCommandsInternal::readGold, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineGem, "Hub.OnlineGem", "Gem balance in the economy kit client's cache", &HubOnlineDevCommandsInternal::readGem, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineMatchFound, "Hub.OnlineMatchFound", "1 once the matchmaking kit assigned this player a match", &HubOnlineDevCommandsInternal::readMatchFound, Simulation );
    SW_AUTOMATION_WATCH( hubMatchState, "Hub.MatchState", "HubMatchState name of the match session step", &HubOnlineDevCommandsInternal::readMatchState, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineTopKillsScore, "Hub.OnlineTopKillsScore", "Best score in the last arena_kills top list", &HubOnlineDevCommandsInternal::readTopKillsScore, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineSubmittedScoreCount, "Hub.OnlineSubmittedScoreCount", "Leaderboard score submits the server has applied", &HubOnlineDevCommandsInternal::readSubmittedCount, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineRefusedScoreCount, "Hub.OnlineRefusedScoreCount", "Client score submits the board refused (server submits only)", &HubOnlineDevCommandsInternal::readRefusedCount, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineTopKillsCount, "Hub.OnlineTopKillsCount", "Entries in the last arena_kills top list", &HubOnlineDevCommandsInternal::readTopKillsCount, Simulation );
    SW_AUTOMATION_WATCH( hubOnlineSelfMailSent, "Hub.OnlineSelfMailSent", "Development mails the in-process server's store has written", &HubOnlineDevCommandsInternal::readSelfMailSent, Simulation );
} // namespace sw

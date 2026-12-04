#include "pch.h"

#include "Game/Samples/Playground/Online/PlaygroundOnlineFlow.h"

#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"

#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Base/DeterministicRunSubsystem.h"
#include "Engine/Network/GameNetSessionSubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyShopPurchaseProvider.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardClient.h"
#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingClient.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryClient.h"
#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialClient.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Foundation/Flow/GameInstance.h"
#include "Game/Framework/Runtime/Foundation/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Foundation/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Foundation/Network/Connection/NetSecurityDesc.h"
#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 개발 명령이 아닌 요청의 답을 로그로 남깁니다(개발 명령 · 감시 값은 `Dev/PlaygroundOnlineDevCommands.cpp`). */
        struct PlaygroundOnlineFlowInternal
        {
            static void onLiveEvents( const OnlineResult<LiveOpsStateReply>& result )
            {
                if ( result.isOk() )
                    SW_LOG_INFO_ID( "Playground.OnlineLiveEvents", "[Playground] online live events: %# events", static_cast<uint32>( result._reply._listEvent.size() ) );
                else
                    SW_LOG_WARNING_ID( "Playground.OnlineLiveEventsFailed", "[Playground] online live events failed (error %#)", result._errorCode );
            }

            static void onServiceStatus( const OnlineResult<ServerDirectoryStatus>& result )
            {
                if ( result.isOk() )
                {
                    SW_LOG_INFO_ID( "Playground.OnlineServiceStatus", "[Playground] online service status: %# announcements, %# maintenance windows", static_cast<uint32>( result._reply._listAnnouncement.size() ),
                                    static_cast<uint32>( result._reply._listMaintenance.size() ) );
                }
                else
                {
                    SW_LOG_WARNING_ID( "Playground.OnlineServiceStatusFailed", "[Playground] online service status failed (error %#)", result._errorCode );
                }
            }

            static void onMailList( const OnlineResult<MailboxListReply>& result )
            {
                if ( result.isOk() )
                    SW_LOG_INFO_ID( "Playground.OnlineMailList", "[Playground] online mail list: %# mails", result._reply._listMail.size() );
                else
                    SW_LOG_WARNING_ID( "Playground.OnlineMailListFailed", "[Playground] online mail list failed (error %#)", result._errorCode );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    PlaygroundOnlineFlow::PlaygroundOnlineFlow()
        : _listReplyScratch{}
        , _listAssignmentScratch{}
        , _listTopKills{}
        , _offers{}
        , _shopProvider{}
        , _friends{}
        , _listTradeReplyScratch{}
        , _listTradeUpdateScratch{}
        , _matchLease{}
        , _assignment{}
        , _pendingTicket{}
        , _matchMinigame{}
        , _hubAddress{}
        , _reconnectDeadline{}
        , _shownFriendRevision{ 0 }
        , _submittedScoreCount{ 0 }
        , _refusedScoreCount{ 0 }
        , _peopleRefusedCount{ 0 }
        , _tradeSettledCount{ 0 }
        , _selfMailSentCount{ 0 }
        , _matchState{ PlaygroundMatchState::None }
        , _lastTradeRefusal{ TradeResult::Ok }
        , _bHubTicket{ SW_FALSE }
        , _bReconnectHub{ SW_FALSE }
        , _bFriendsBound{ SW_FALSE }
    {
    }

    PlaygroundOnlineFlow::~PlaygroundOnlineFlow() = default;

    bool PlaygroundOnlineFlow::isLocalPlayer( const GameObject& activator ) const
    {
        const PawnComponent* const     pPawn    = activator.getComponent<PawnComponent>();
        const GameObjectManager* const pManager = activator.getManager();
        return pPawn != nullptr && pManager != nullptr && ControlSystem::isLocallyControlled( *pManager, *pPawn );
    }

    bool PlaygroundOnlineFlow::requestMatch( const MinigameDefinition& definition )
    {
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        const AccountClient* const    pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
        if ( pAccount == nullptr || pAccount->isLoggedIn() == false )
        {
            SW_LOG_WARNING_ID( "Playground.MatchNeedsLogin", "[Playground] match '%#' needs an online login - the player stays in the hub", definition._name.c_str() );
            return false;
        }
        if ( _matchState != PlaygroundMatchState::None )
        {
            SW_LOG_WARNING_ID( "Playground.MatchBusy", "[Playground] match '%#' is refused - another match is queued or running (step %#)", definition._name.c_str(), static_cast<int32>( _matchState ) );
            return false;
        }
        const GameNetSessionSubsystem& netSession = game::getSubsystem<GameNetSessionSubsystem>();
        if ( netSession.getRole() == GameNetRole::Server )
        {
            SW_LOG_WARNING_ID( "Playground.MatchHostCannotLeave", "[Playground] match '%#' is refused - this process hosts the session its players are in", definition._name.c_str() );
            return false;
        }
        const bool bTicketHub = netSession.getRole() == GameNetRole::Client && netSession.isTicketBound();
        if ( bTicketHub && pSession->getHubServerID().empty() )
        {
            // 돌아올 길 없이 허브를 떠나지 않는다 — 티켓은 되쓰지 않으므로 허브 서버 이름이 있어야 새 티켓을 청한다.
            SW_LOG_ERROR_ID( "Playground.MatchNoHubServerID", "[Playground] match '%#' is refused - GameSettings onlineHubServerID is empty, the client could not return to the hub server", definition._name.c_str() );
            return false;
        }
        const string& region = pSession->getGameSettings()._onlineRegion;
        if ( requireSetting( region, "onlineRegion" ) == false )
            return false;
        MatchmakingModeRequest request;
        request._modeID = definition._matchMode;
        request._region = region;
        _matchMinigame  = definition._name;
        _matchState     = PlaygroundMatchState::Queued;
        (void)pSession->get<MatchmakingClient>().call<MatchmakingMethod::QueueJoin>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingMethod::QueueJoin>, &PlaygroundOnlineFlow::onQueueJoined, this ) );
        return true;
    }

    void PlaygroundOnlineFlow::onQueueJoined( const OnlineResult<MatchmakingTicketReply>& result )
    {
        if ( result.isOk() )
        {
            SW_LOG_INFO_ID( "Playground.OnlineQueued", "[Playground] online queue joined (ticket %#)", result._reply._ticketID );
            return;
        }
        SW_LOG_WARNING_ID( "Playground.OnlineQueueFailed", "[Playground] online queue join failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
        if ( _matchState == PlaygroundMatchState::Queued )
            clearMatch();
    }

    bool PlaygroundOnlineFlow::requireSetting( string_view value, const utf8* pField )
    {
        if ( value.empty() == false )
            return true;
        SW_LOG_ERROR_ID( "Playground.OnlineSettingMissing", "[Playground] GameSettings %# is empty - the request is not sent", pField );
        return false;
    }

    EconomyShopPurchaseProvider* PlaygroundOnlineFlow::findShopProvider( OnlineSessionSubsystem& session )
    {
        if ( _shopProvider != nullptr )
            return _shopProvider.get();
        const DataPath& offerCatalog = session.getGameSettings()._onlineOfferCatalog;
        if ( requireSetting( offerCatalog.isSet() ? string_view( offerCatalog.get() ) : string_view{}, "onlineOfferCatalog" ) == false )
            return nullptr;
        _offers = SharedAssetCache<OfferCatalog>::acquire( offerCatalog.get() ).snapshot();
        if ( _offers == nullptr )
        {
            SW_LOG_ERROR_ID( "Playground.OnlineShopNoOffers", "[Playground] the shop offer catalog '%#' could not be read", offerCatalog.c_str() );
            return nullptr;
        }
        _shopProvider = make_unique<EconomyShopPurchaseProvider>( session.get<EconomyClient>(), *_offers );
        return _shopProvider.get();
    }

    void PlaygroundOnlineFlow::update( GameInstance& instance )
    {
        OnlineSessionSubsystem& session  = instance.getSubsystem<OnlineSessionSubsystem>();
        AccountClient* const    pAccount = session.find<AccountClient>();
        updateHubLoss( session, instance ); // 계정 없이 붙은 허브(실행 인자 · 개발 명령)도 잃는다
        if ( pAccount == nullptr )
            return;
        openTicketSession( session ); // 앞 프레임에 받은 티켓
        updatePeople( session );
        _listReplyScratch.clear();
        (void)pAccount->pollReplies( _listReplyScratch );
        for ( const AccountClientReply& reply : _listReplyScratch )
        {
            if ( reply._errorCode != OnlineError::kOk || reply._result != LoginResult::Ok )
            {
                SW_LOG_WARNING_ID( "Playground.OnlineAccountFailed", "[Playground] online account call failed (error %#, result %#)", reply._errorCode, static_cast<int32>( reply._result._result ) );
                if ( reply._operation == AccountMethodName::IssueGameTicket )
                    onGameTicketRefused();
            }
            else if ( reply._operation == AccountMethodName::Login )
            {
                SW_LOG_INFO_ID( "Playground.OnlineLoggedIn", "[Playground] online login done" );
            }
            else if ( reply._operation == AccountMethodName::IssueGameTicket )
            {
                onGameTicket( session, reply._ticket );
            }
        }
        pollMatches( session );
        updateMatchConnect( session );
        updateMatchExit( session );
    }

    void PlaygroundOnlineFlow::pollMatches( OnlineSessionSubsystem& session )
    {
        MatchmakingClient* const pMatchmaking = session.find<MatchmakingClient>();
        if ( pMatchmaking == nullptr || pMatchmaking->claimNotifications( _matchLease ) == false )
            return;
        _listAssignmentScratch.clear();
        pMatchmaking->pollMatchResults( _matchLease, _listAssignmentScratch );
        for ( const MatchAssignment& assignment : _listAssignmentScratch )
        {
            if ( assignment._result != MatchQueueResult::Found )
            {
                SW_LOG_WARNING_ID( "Playground.OnlineMatchNotFound", "[Playground] online match not found (result %#)", static_cast<int32>( assignment._result ) );
                if ( _matchState == PlaygroundMatchState::Queued )
                    clearMatch();
                continue;
            }
            SW_LOG_INFO_ID( "Playground.OnlineMatchFound", "[Playground] online match found (match %#, mode %#, server %#:%#)", assignment._matchID, assignment._modeID.c_str(),
                            assignment._address.c_str(), assignment._port );
            if ( _matchState != PlaygroundMatchState::Queued )
                continue; // 이 흐름이 서지 않은 줄(다시 연결 뒤 늦게 온 배정)이다 — 옮기지 않는다
            _assignment = assignment;
            startMatch( session );
        }
    }

    void PlaygroundOnlineFlow::startMatch( OnlineSessionSubsystem& session )
    {
        const GameNetSessionSubsystem& netSession = game::getSubsystem<GameNetSessionSubsystem>();
        const bool                     bInHub     = netSession.getRole() == GameNetRole::Client;
        _hubAddress                               = bInHub ? netSession.getServerAddress() : NetAddress{}; // 혼자 하는 허브면 돌아갈 세션이 없다
        _bHubTicket                               = bInHub && netSession.isTicketBound() ? SW_TRUE : SW_FALSE;
        _matchState                               = PlaygroundMatchState::MatchTicket;
        (void)session.get<AccountClient>().issueGameTicket( ServiceKeyUtil::makeHex64( _assignment._serverID ) ); // 답은 `update` 가 받는다
    }

    bool PlaygroundOnlineFlow::requestJoinHub( OnlineSessionSubsystem& session, const NetAddress& address )
    {
        if ( session.getHubServerID().empty() || _matchState != PlaygroundMatchState::None || address.isValid() == false )
        {
            SW_LOG_WARNING_ID( "Playground.HubJoinRefused", "[Playground] joining the hub %# is refused - it needs GameSettings onlineHubServerID, a valid address and no running match", address.toString() );
            return false;
        }
        _hubAddress = address;
        _bHubTicket = SW_TRUE;
        _matchState = PlaygroundMatchState::HubTicket;
        (void)session.get<AccountClient>().issueGameTicket( session.getHubServerID() );
        return true;
    }

    void PlaygroundOnlineFlow::onGameTicket( OnlineSessionSubsystem& session, const NetGameTicket& ticket )
    {
        const bool bMatch = _matchState == PlaygroundMatchState::MatchTicket;
        if ( bMatch == false && _matchState != PlaygroundMatchState::HubTicket )
            return; // 매치와 상관없는 티켓(개발 명령)이다
        // 세션을 여는 것은 앞 세션(허브)을 닫는 일이다 — 링크를 먼저 떼고 한 프레임을 돌려, 씬의 컴포넌트가 앞 세션의 처리기를 내린 뒤에 연다(`update`).
        game::getSubsystem<SceneSubsystem>().setNetLink( NetLinkValue{} );
        _pendingTicket = ticket;
        (void)session;
    }

    void PlaygroundOnlineFlow::openTicketSession( OnlineSessionSubsystem& session )
    {
        if ( _pendingTicket.has_value() == false )
            return;
        const NetGameTicket ticket = std::move( *_pendingTicket );
        _pendingTicket             = nullopt;
        const bool bMatch          = _matchState == PlaygroundMatchState::MatchTicket;
        NetAddress address         = _hubAddress;
        if ( bMatch && NetAddress::parse( _assignment._address, _assignment._port, address ) == false )
        {
            SW_LOG_ERROR_ID( "Playground.MatchAddressInvalid", "[Playground] match %# names the server '%#:%#', which is not an address - returning to the hub", _assignment._matchID,
                             _assignment._address.c_str(), _assignment._port );
            reconnectHub( session );
            return;
        }
        GameNetSessionSubsystem& netSession   = game::getSubsystem<GameNetSessionSubsystem>();
        SceneSubsystem&          sceneManager = game::getSubsystem<SceneSubsystem>();
        NetConnectCredentials    credentials;
        GameNetSessionParams     params;
        AccountClient::makeConnectCredentials( ticket, credentials );
        const bool bOpened = netSession.makeTicketClientParams( address, credentials, params ) && netSession.initialize( params );
        if ( bOpened == false )
            SW_LOG_ERROR_ID( "Playground.SessionNotOpened", "[Playground] the session with %# could not be opened (see the messages above)", address.toString() );
        if ( bMatch )
        {
            // 매치 서버에 붙은 뒤에 허브 씬을 떠난다 — 링크는 그때 다음 씬에만 건다(허브 씬의 컴포넌트가 매치 세션에 붙지 않는다).
            if ( bOpened )
                _matchState = PlaygroundMatchState::MatchConnect;
            else
                reconnectHub( session );
            return;
        }
        if ( bOpened == false )
        {
            leaveHub();
            return;
        }
        sceneManager.setNetLink( netSession.makeNetLink() );
        clearMatch(); // 허브로 돌아왔다
    }

    void PlaygroundOnlineFlow::onGameTicketRefused()
    {
        if ( _matchState == PlaygroundMatchState::MatchTicket )
        {
            clearMatch(); // 아직 허브를 떠나지 않았다
        }
        else if ( _matchState == PlaygroundMatchState::HubTicket )
        {
            SW_LOG_ERROR_ID( "Playground.HubTicketRefused", "[Playground] the hub server ticket was refused - the player leaves the server's hub" );
            leaveHub();
        }
    }

    void PlaygroundOnlineFlow::updateMatchConnect( OnlineSessionSubsystem& session )
    {
        if ( _matchState != PlaygroundMatchState::MatchConnect )
            return;
        GameNetSessionSubsystem& netSession = game::getSubsystem<GameNetSessionSubsystem>();
        if ( netSession.getConnectedCount() == 0 )
        {
            if ( netSession.hasConnectFailed() == false )
                return; // 붙는 중이다
            SW_LOG_WARNING_ID( "Playground.MatchNotConnected", "[Playground] the server of match %# could not be reached - returning to the hub", _assignment._matchID );
            reconnectHub( session );
            return;
        }
        game::getSubsystem<SceneSubsystem>().setNextSceneNetLink( netSession.makeNetLink() ); // 매치 씬이 받는다
        _matchState = PlaygroundMatchState::Playing;
        if ( game::getSubsystem<MinigameSubsystem>().enterMatch( _matchMinigame.view(), _assignment._matchID ) )
            return;
        SW_LOG_ERROR_ID( "Playground.MatchNotEntered", "[Playground] match %# could not be entered (see the messages above) - returning to the hub session", _assignment._matchID );
        reconnectHub( session );
    }

    void PlaygroundOnlineFlow::updateMatchExit( OnlineSessionSubsystem& session )
    {
        MinigameSubsystem& minigames = game::getSubsystem<MinigameSubsystem>();
        const bool         bPlaying  = _matchState == PlaygroundMatchState::Playing;
        // 판 도중 서버를 잃었다(서버가 내려감 · 시간 초과) — 남은 화면에 세워 두지 않고 나온다. 들어가는 · 나오는 중이면 끝난 뒤에 본다.
        const bool bLost = bPlaying && minigames.getStack().findMatchID() != 0 && minigames.isEntering() == false && minigames.isLeaving() == false &&
                           game::getSubsystem<GameNetSessionSubsystem>().getConnectedCount() == 0;
        if ( bLost )
            (void)minigames.leave( hashed_string( kResultDisconnected ) ); // 실패는 leave 가 알렸다
        if ( bPlaying && minigames.getStack().findMatchID() == 0 )
        {
            // 나갔다(판 끝 · 나가기 · 장치 밖 씬 이동). 곧 서는 허브 씬이 매치 세션에 붙지 않게 링크를 먼저 뗀다 — 세션은 매치 씬이 내려간 뒤에 닫는다.
            game::getSubsystem<SceneSubsystem>().setNetLink( NetLinkValue{} );
            _matchState = PlaygroundMatchState::Leaving;
        }
        if ( _matchState == PlaygroundMatchState::Leaving && minigames.isLeaving() == false )
            reconnectHub( session );
    }

    bool PlaygroundOnlineFlow::shouldReconnectHub( NetDisconnectReason reason, const optional<GameShutdownNotice>& notification )
    {
        if ( notification.has_value() )
            return notification->_reason == GameShutdownReason::ServerRestart;
        return reason == NetDisconnectReason::Timeout || reason == NetDisconnectReason::ReceiveOverflow || reason == NetDisconnectReason::ReliableOverflow;
    }

    bool PlaygroundOnlineFlow::canReturnToHub( OnlineSessionSubsystem& session ) const
    {
        const AccountClient* const pAccount = session.find<AccountClient>();
        return session.getHubReconnectTimeout() > Duration::zero() &&
               ( _bHubTicket == SW_FALSE || ( pAccount != nullptr && pAccount->isLoggedIn() && session.getHubServerID().empty() == false ) );
    }

    void PlaygroundOnlineFlow::leaveHub()
    {
        game::getSubsystem<SceneSubsystem>().setNetLink( NetLinkValue{} );
        _bReconnectHub     = SW_FALSE;
        _reconnectDeadline = MonotonicNanoseconds{};
        _matchState        = PlaygroundMatchState::HubLost;
    }

    void PlaygroundOnlineFlow::updateHubLoss( OnlineSessionSubsystem& session, GameInstance& instance )
    {
        GameNetSessionSubsystem& netSession = game::getSubsystem<GameNetSessionSubsystem>();
        if ( _matchState == PlaygroundMatchState::HubLost )
        {
            if ( _bReconnectHub == SW_TRUE )
            {
                reconnectHub( session );
                return;
            }
            netSession.shutdown();
            clearMatch();
            instance.leaveServerWorld(); // 서버의 사본에 남지 않는다 — 혼자 하던 자리(없으면 입구)로
            return;
        }
        // 미니게임 안이면 허브 씬으로 돌아온 뒤에 본다 — 다시 건 링크가 혼자 하는 미니게임 씬에 닿지 않게.
        const MinigameSubsystem& minigames = game::getSubsystem<MinigameSubsystem>();
        const bool               bInHub    = _matchState == PlaygroundMatchState::None && minigames.getStack().isEmpty() && minigames.isEntering() == false && minigames.isLeaving() == false;
        if ( netSession.getConnectedCount() > 0 || ( netSession.getRole() == GameNetRole::None && _matchState == PlaygroundMatchState::None ) )
            _reconnectDeadline = MonotonicNanoseconds{}; // 다시 붙었거나 세션을 떠났다
        if ( bInHub == false || netSession.getRole() != GameNetRole::Client )
            return;
        // 시간 초과는 세션이 되풀이해 시도한다 — 다시 붙는 길에는 한도가 있다(서버의 사본에 끝없이 세워 두지 않는다).
        const bool bReconnectExpired = _reconnectDeadline != MonotonicNanoseconds{} && game::getSubsystem<DeterministicRunSubsystem>().getClock().now() >= _reconnectDeadline;
        if ( netSession.getLostReason().has_value() == false && bReconnectExpired == false )
            return;
        const NetDisconnectReason    reason = netSession.getLostReason().value_or( NetDisconnectReason::Timeout );
        GameShutdownNotice           received;
        optional<GameShutdownNotice> notification;
        if ( netSession.tryGetShutdownNotice( received ) )
            notification = received;
        _hubAddress    = netSession.getServerAddress();
        _bHubTicket    = netSession.isTicketBound() ? SW_TRUE : SW_FALSE;
        _bReconnectHub = bReconnectExpired == false && shouldReconnectHub( reason, notification ) && canReturnToHub( session ) ? SW_TRUE : SW_FALSE;
        SW_LOG_WARNING_ID( "Playground.HubLost", "[Playground] lost the hub server (%#) - %#", getEnumName( reason ),
                           _bReconnectHub == SW_TRUE ? "joining it again" : "the player leaves the server's hub" );
        if ( _bReconnectHub == SW_FALSE )
        {
            leaveHub();
            return;
        }
        _matchState = PlaygroundMatchState::HubLost;
        game::getSubsystem<SceneSubsystem>().setNetLink( NetLinkValue{} ); // 씬의 처리기가 내려간 뒤(다음 프레임)에 세션을 닫는다
    }

    void PlaygroundOnlineFlow::reconnectHub( OnlineSessionSubsystem& session )
    {
        GameNetSessionSubsystem& netSession = game::getSubsystem<GameNetSessionSubsystem>();
        game::getSubsystem<SceneSubsystem>().setNetLink( NetLinkValue{} );
        netSession.shutdown();
        if ( _hubAddress.isValid() == false )
        {
            clearMatch(); // 혼자 하는 허브다
            return;
        }
        if ( canReturnToHub( session ) == false )
        {
            SW_LOG_WARNING_ID( "Playground.HubNoAccount", "[Playground] the hub server is not joined again (no login for its ticket, or GameSettings onlineHubServerID / onlineHubReconnectSeconds is not set) - the player leaves the server's hub" );
            leaveHub();
            return;
        }
        if ( _reconnectDeadline == MonotonicNanoseconds{} )
            _reconnectDeadline = game::getSubsystem<DeterministicRunSubsystem>().getClock().now() + session.getHubReconnectTimeout();
        if ( _bHubTicket == SW_TRUE )
        {
            _matchState = PlaygroundMatchState::HubTicket;
            (void)session.get<AccountClient>().issueGameTicket( session.getHubServerID() );
            return;
        }
        GameNetSessionParams params;
        params._role          = GameNetRole::Client;
        params._serverAddress = _hubAddress;
        if ( netSession.initialize( params ) == false )
        {
            SW_LOG_ERROR_ID( "Playground.SessionNotOpened", "[Playground] the session with %# could not be opened (see the messages above)", _hubAddress.toString() );
            leaveHub();
            return;
        }
        game::getSubsystem<SceneSubsystem>().setNetLink( netSession.makeNetLink() );
        clearMatch();
    }

    void PlaygroundOnlineFlow::clearMatch()
    {
        _matchState    = PlaygroundMatchState::None;
        _pendingTicket = nullopt;
        _matchMinigame = hashed_string{};
        _hubAddress    = NetAddress{};
        _bHubTicket    = SW_FALSE;
        _bReconnectHub = SW_FALSE;
    }

    void PlaygroundOnlineFlow::requestSubmitKills( OnlineSessionSubsystem& session, int64 kills )
    {
        const string& board = session.getGameSettings()._onlineLeaderboard;
        if ( requireSetting( board, "onlineLeaderboard" ) == false )
            return;
        LeaderboardSubmitRequest request;
        request._boardID = board;
        request._score   = kills;
        (void)session.get<LeaderboardClient>().call<LeaderboardMethod::SubmitScore>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<LeaderboardMethod::SubmitScore>, &PlaygroundOnlineFlow::onScoreSubmitted, this ) );
    }

    void PlaygroundOnlineFlow::onScoreSubmitted( const OnlineResult<LeaderboardSubmitReply>& result )
    {
        if ( result._errorCode == OnlineError::kOk && result._reply._result == LeaderboardResult::NotAllowed )
        {
            ++_refusedScoreCount;
            SW_LOG_INFO_ID( "Playground.OnlineScoreRefused", "[Playground] online score refused - the board takes scores from the game server only" );
            return;
        }
        if ( result.isOk() == false )
        {
            SW_LOG_WARNING_ID( "Playground.OnlineScoreFailed", "[Playground] online score submit failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
            return;
        }
        ++_submittedScoreCount;
        SW_LOG_INFO_ID( "Playground.OnlineScoreSubmitted", "[Playground] online score submitted - best %#", result._reply._score );
    }

    void PlaygroundOnlineFlow::requestTopKills( OnlineSessionSubsystem& session )
    {
        const GameSettings& settings = session.getGameSettings();
        if ( requireSetting( settings._onlineLeaderboard, "onlineLeaderboard" ) == false )
            return;
        if ( settings._onlineLeaderboardTopCount <= 0 )
        {
            SW_LOG_ERROR_ID( "Playground.OnlineSettingMissing", "[Playground] GameSettings onlineLeaderboardTopCount is %# - the request is not sent", settings._onlineLeaderboardTopCount );
            return;
        }
        LeaderboardTopRequest request;
        request._boardID = settings._onlineLeaderboard;
        request._offset  = 0;
        request._count   = settings._onlineLeaderboardTopCount;
        (void)session.get<LeaderboardClient>().call<LeaderboardMethod::GetTop>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<LeaderboardMethod::GetTop>, &PlaygroundOnlineFlow::onTopKills, this ) );
    }

    void PlaygroundOnlineFlow::onTopKills( const OnlineResult<LeaderboardEntriesReply>& result )
    {
        if ( result.isOk() == false )
        {
            SW_LOG_WARNING_ID( "Playground.OnlineTopFailed", "[Playground] online top scores failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
            return;
        }
        _listTopKills = result._reply._listEntry;
        SW_LOG_INFO_ID( "Playground.OnlineTopScores", "[Playground] online top scores: %# entries", static_cast<uint32>( _listTopKills.size() ) );
    }

    void PlaygroundOnlineFlow::requestLiveEvents( OnlineSessionSubsystem& session )
    {
        const string& region = session.getGameSettings()._onlineRegion;
        if ( requireSetting( region, "onlineRegion" ) == false )
            return;
        (void)session.get<LiveOpsClient>().requestLiveState( region, 0, SW_DELEGATE_FUNCTION( OnlineReplyDelegate<LiveOpsMethod::GetLiveState>, &PlaygroundOnlineFlowInternal::onLiveEvents ) );
    }

    void PlaygroundOnlineFlow::requestServiceStatus( OnlineSessionSubsystem& session )
    {
        (void)session.get<ServerDirectoryClient>().call<ServerDirectoryMethod::GetStatus>( SW_DELEGATE_FUNCTION( OnlineReplyDelegate<ServerDirectoryMethod::GetStatus>, &PlaygroundOnlineFlowInternal::onServiceStatus ) );
    }

    void PlaygroundOnlineFlow::requestFriend( OnlineSessionSubsystem& session, string_view displayName )
    {
        SocialTextRequest request;
        request._text = string( displayName );
        (void)session.get<SocialClient>().call<SocialMethod::RequestFriendByName>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialMethod::RequestFriendByName>, &PlaygroundOnlineFlow::onFriendRequested, this ),
                                                                                   NetIdempotencyKey::create() );
    }

    void PlaygroundOnlineFlow::requestAcceptFriends( OnlineSessionSubsystem& session )
    {
        (void)session.get<SocialClient>().call<SocialMethod::ListLinks>( SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialMethod::ListLinks>, &PlaygroundOnlineFlow::onLinksToAccept, this ) );
    }

    void PlaygroundOnlineFlow::onFriendRequested( const OnlineResult<SocialLinkReply>& result )
    {
        if ( result.isOk() )
        {
            SW_LOG_INFO_ID( "Playground.FriendRequested", "[Playground] friend request sent" );
            return;
        }
        ++_peopleRefusedCount;
        SW_LOG_INFO_ID( "Playground.FriendRefused", "[Playground] friend request refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void PlaygroundOnlineFlow::onLinksToAccept( const OnlineResult<SocialLinksReply>& result )
    {
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        if ( result.isOk() == false || pSession == nullptr )
            return;
        for ( const SocialLink& link : result._reply._listLink )
        {
            if ( link._state != SocialLinkState::Incoming )
                continue;
            SocialRespondRequest request;
            request._otherID = link._otherID;
            request._bAccept = SW_TRUE;
            (void)pSession->get<SocialClient>().call<SocialMethod::RespondFriend>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<SocialMethod::RespondFriend>, &PlaygroundOnlineFlow::onFriendAnswered, this ),
                                                                                   NetIdempotencyKey::create() );
        }
    }

    void PlaygroundOnlineFlow::onFriendAnswered( const OnlineResult<SocialLinkReply>& result )
    {
        if ( result.isOk() )
            SW_LOG_INFO_ID( "Playground.FriendAccepted", "[Playground] friend request accepted" );
        else
            SW_LOG_WARNING_ID( "Playground.FriendAcceptFailed", "[Playground] accepting a friend failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void PlaygroundOnlineFlow::updatePeople( OnlineSessionSubsystem& session )
    {
        SocialClient* const pSocial = session.find<SocialClient>();
        if ( pSocial == nullptr )
            return;
        if ( _bFriendsBound == SW_FALSE )
            _bFriendsBound = _friends.initialize( pSocial ) ? SW_TRUE : SW_FALSE;
        if ( _bFriendsBound == SW_TRUE )
            _friends.update();
        if ( _friends.getState() == AsyncLoadState::Ready && _friends.getRevision() != _shownFriendRevision )
        {
            _shownFriendRevision = _friends.getRevision();
            SW_LOG_INFO_ID( "Playground.FriendList", "[Playground] friend list: %# friends, %# pending requests", static_cast<uint32>( _friends.getEntries().size() ), _friends.getPendingRequestCount() );
        }
        TradeClient* const pTrade = session.find<TradeClient>();
        if ( pTrade == nullptr )
            return;
        pTrade->setAccountID( session.get<AccountClient>().getIdentity()._accountID );
        _listTradeReplyScratch.clear();
        _listTradeUpdateScratch.clear();
        (void)pTrade->pollReplies( _listTradeReplyScratch );
        (void)pTrade->pollUpdates( _listTradeUpdateScratch );
        for ( const TradeClientReply& reply : _listTradeReplyScratch )
        {
            if ( reply._errorCode == OnlineError::kOk && reply._result == TradeResult::Ok )
                continue;
            ++_peopleRefusedCount;
            _lastTradeRefusal = reply._errorCode != OnlineError::kOk ? TradeServiceResult::fail( reply._errorCode ) : TradeServiceResult{ reply._result };
            SW_LOG_INFO_ID( "Playground.TradeRefused", "[Playground] trade call refused (error %#, result %#)", reply._errorCode, static_cast<int32>( reply._result ) );
        }
        for ( const TradeClientUpdate& update : _listTradeUpdateScratch )
        {
            SW_LOG_INFO_ID( "Playground.TradeChanged", "[Playground] trade %# is %#", update._snapshot._tradeID, getEnumName( update._snapshot._state ) );
            if ( update._snapshot._state == TradeState::Settled )
                ++_tradeSettledCount;
        }
    }

    void PlaygroundOnlineFlow::requestLogin( OnlineSessionSubsystem& session, string_view loginName, string_view password )
    {
        (void)session.get<AccountClient>().login( loginName, password );
    }

    void PlaygroundOnlineFlow::requestMailList( OnlineSessionSubsystem& session )
    {
        (void)session.get<MailboxClient>().call<MailboxMethod::List>( MailboxListRequest{}, SW_DELEGATE_FUNCTION( OnlineReplyDelegate<MailboxMethod::List>, &PlaygroundOnlineFlowInternal::onMailList ) );
    }

    void PlaygroundOnlineFlow::requestClaimAll( OnlineSessionSubsystem& session )
    {
        (void)session.get<MailboxClient>().call<MailboxMethod::ClaimAll>( SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxMethod::ClaimAll>, &PlaygroundOnlineFlow::onClaimAll, this ) );
    }

    void PlaygroundOnlineFlow::onClaimAll( const OnlineResult<MailboxClaimReply>& result )
    {
        if ( result.isOk() == false )
        {
            SW_LOG_WARNING_ID( "Playground.OnlineClaimFailed", "[Playground] online mail claim failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
            return;
        }
    }
} // namespace sw

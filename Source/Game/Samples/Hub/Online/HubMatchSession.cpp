#include "pch.h"

#include "Game/Samples/Hub/Online/HubMatchSession.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/JoinedLobby.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingClient.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Flow/GameSceneSubsystem.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Instance/GameInstance.h"
#include "Game/Framework/Runtime/Online/Moderation/SessionKickServer.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"
#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct HubMatchSessionInternal
        {
            /** @brief 씬의 넷 링크를 뗍니다. 씬의 처리기는 다음 프레임에 내려가므로 세션은 그 뒤에 닫거나 연다. */
            static void detachSceneNetLink() { GameInstanceSubsystem::getSubsystem<SceneSubsystem>().setNetContext( SceneNetContext{} ); }

            /** @brief 활성 씬의 방 설정 초안(`ContentRulesComponent::isRoomDraft`)에서 선언 기본값과 다르게 고른 값을 로비 설정으로 옮깁니다. 범위 검사는 매치 서버가 다시 한다. */
            static vector<LobbySetting> readRoomSettings()
            {
                vector<LobbySetting>           listSetting;
                const GameObjectManager* const pManager = Scene::findObjectManager( GameInstanceSubsystem::getSubsystem<SceneSubsystem>().getActiveScene() );
                if ( pManager == nullptr )
                    return listSetting;
                for ( const ContentRulesComponent* const pRules : pManager->getComponentRegistry().getAll<ContentRulesComponent>() )
                {
                    if ( pRules->isRoomDraft() == false )
                        continue;
                    for ( const ContentRuleDef& rule : pRules->getRules() )
                    {
                        const int32 value = pRules->getChosenValue( rule );
                        if ( value == rule._defaultValue )
                            continue;
                        StringBuilder<constant::buffer::kMax64> builder;
                        builder.appendFormat( "%#", value );
                        listSetting.push_back( LobbySetting{ string( rule._id.view() ), builder.toString() } );
                    }
                }
                return listSetting;
            }
        };
    } // namespace

    HubMatchSession::HubMatchSession( JoinedLobby& lobby, SessionKickClient& sessionKick )
        : _lobby{ lobby }
        , _sessionKick{ sessionKick }
        , _listAssignmentScratch{}
        , _matchToken{}
        , _assignment{}
        , _pendingTicket{}
        , _matchMinigame{}
        , _hubAddress{}
        , _lastQueueResult{ MatchmakingResult::Ok }
        , _reconnectDeadline{}
        , _queueTicketID{ 0 }
        , _matchState{ HubMatchState::None }
        , _bHubTicket{ SW_FALSE }
        , _bReconnectHub{ SW_FALSE }
    {
    }

    bool HubMatchSession::isLocalPlayer( const GameObject& activator ) const
    {
        const PawnComponent* const     pPawn    = activator.getComponent<PawnComponent>();
        const GameObjectManager* const pManager = activator.getManager();
        return pPawn != nullptr && pManager != nullptr && ControlSystem::isLocallyControlled( *pManager, *pPawn );
    }

    bool HubMatchSession::shouldReconnectHub( NetDisconnectReason reason, optional<NetShutdownReason> shutdownReason )
    {
        if ( shutdownReason.has_value() )
            return *shutdownReason == NetShutdownReason::ServerRestart;
        return reason == NetDisconnectReason::Timeout || reason == NetDisconnectReason::ReceiveOverflow || reason == NetDisconnectReason::ReliableOverflow ||
               reason == NetDisconnectReason::ReliableTimeout;
    }

    bool HubMatchSession::requestMatch( const MinigameDef& definition )
    {
        OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        const AccountClient* const    pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
        if ( pAccount == nullptr || pAccount->isLoggedIn() == false )
        {
            SW_LOG_WARNING_ID( "Hub.MatchNeedsLogin", "[Hub] match '%#' needs an online login - the player stays in the hub", definition._name.c_str() );
            return false;
        }
        if ( canLeaveForMatch( *pSession, definition._name.c_str() ) == false )
            return false;
        const string& region = pSession->getGameSettings()._onlineRegion;
        if ( HubOnlineFlow::validateSetting( region, "onlineRegion" ) == false )
            return false;
        _matchMinigame = definition._name;
        // 방 설정을 바꿨으면 대기열 대신 방(로비)을 만든다 — 설정 없는 판은 남과 섞는 대기열 그대로다.
        const vector<LobbySetting> listSetting = definition._roomMode.empty() ? vector<LobbySetting>{} : HubMatchSessionInternal::readRoomSettings();
        if ( listSetting.empty() == false )
        {
            _matchState = HubMatchState::RoomQueued;
            _lobby.clearMinigame(); // 새 방이 앞서 든 로비를 대신한다
            LobbySnapshot lobby;
            lobby._name           = string( definition._name.view() );
            lobby._modeID         = definition._roomMode;
            lobby._maxMemberCount = PartyLobbyLimit::kMinLobbySize;
            lobby._listSetting    = listSetting;
            (void)pSession->get<MatchmakingClient>().call<MatchmakingLobbyCreateMethod>( lobby, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &HubMatchSession::onRoomLobbyCreated, this ) );
            return true;
        }
        _matchState = HubMatchState::Queued;
        MatchmakingModeRequest request;
        request._modeID = definition._matchMode;
        request._region = region;
        (void)pSession->get<MatchmakingClient>().call<MatchmakingQueueJoinMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingTicketReply>, &HubMatchSession::onQueueJoined, this ) );
        return true;
    }

    bool HubMatchSession::canLeaveForMatch( OnlineSessionSubsystem& session, string_view minigame ) const
    {
        const string minigameName{ minigame };
        if ( _matchState != HubMatchState::None )
        {
            SW_LOG_WARNING_ID( "Hub.MatchBusy", "[Hub] match '%#' is refused - another match is queued or running (step %#)", minigameName.c_str(), static_cast<int32>( _matchState ) );
            return false;
        }
        const NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        if ( netSession.getRole() == NetSessionRole::Server )
        {
            SW_LOG_WARNING_ID( "Hub.MatchHostCannotLeave", "[Hub] match '%#' is refused - this process hosts the session its players are in", minigameName.c_str() );
            return false;
        }
        const bool bTicketHub = netSession.getRole() == NetSessionRole::Client && netSession.isTicketBound();
        if ( bTicketHub && session.getGameSettings()._onlineHubServerID.empty() )
        {
            // 돌아올 길 없이 허브를 떠나지 않는다 — 티켓은 되쓰지 않으므로 허브 서버 이름이 있어야 새 티켓을 청한다.
            SW_LOG_ERROR_ID( "Hub.MatchNoHubServerID", "[Hub] match '%#' is refused - GameSettings onlineHubServerID is empty, the client could not return to the hub server", minigameName.c_str() );
            return false;
        }
        return true;
    }

    void HubMatchSession::onRoomLobbyCreated( const OnlineResult<MatchmakingLobbyReply>& result )
    {
        _lobby.onLobbyReply( result ); // 든 로비가 만든 방이 된다
        OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        if ( result.isOk() == false || pSession == nullptr )
        {
            failRoomMatch( result );
            return;
        }
        MatchmakingIDRequest request;
        request._id = result._reply._lobby._lobbyID;
        (void)pSession->get<MatchmakingClient>().call<MatchmakingLobbyStartMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &HubMatchSession::onRoomLobbyStarted, this ) );
    }

    void HubMatchSession::onRoomLobbyStarted( const OnlineResult<MatchmakingLobbyReply>& result )
    {
        _lobby.onLobbyReply( result );
        if ( result.isOk() )
        {
            SW_LOG_INFO_ID( "Hub.OnlineRoomStarted", "[Hub] online room started (lobby %#)", result._reply._lobby._lobbyID );
            return;
        }
        if ( OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>() )
            _lobby.requestLeave( *pSession ); // 시작하지 못한 방을 남기지 않는다
        failRoomMatch( result );
    }

    void HubMatchSession::failRoomMatch( const OnlineResult<MatchmakingLobbyReply>& result )
    {
        SW_LOG_WARNING_ID( "Hub.OnlineRoomFailed", "[Hub] online room failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
        if ( _matchState == HubMatchState::RoomQueued )
            clearMatch();
    }

    void HubMatchSession::onQueueJoined( const OnlineResult<MatchmakingTicketReply>& result )
    {
        _lastQueueResult = MatchmakingServiceResult::fromReply( result._errorCode, result._reply._result );
        if ( result._errorCode == OnlineError::kOk && result._reply._result == MatchmakingResult::ModeClosed )
        {
            SW_LOG_INFO_ID( "Hub.OnlineQueueClosed", "[Hub] 일정 이벤트가 열려 있지 않아 이 매칭 모드는 줄을 받지 않는다" );
            if ( _matchState == HubMatchState::Queued )
                clearMatch();
            return;
        }
        if ( result.isOk() )
        {
            SW_LOG_INFO_ID( "Hub.OnlineQueued", "[Hub] online queue joined (ticket %#)", result._reply._ticketID );
            if ( _matchState == HubMatchState::Queued )
                _queueTicketID = result._reply._ticketID;
            return;
        }
        SW_LOG_WARNING_ID( "Hub.OnlineQueueFailed", "[Hub] online queue join failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
        if ( _matchState == HubMatchState::Queued )
            clearMatch();
    }

    void HubMatchSession::update( OnlineSessionSubsystem& session )
    {
        pollMatches( session );
        updateMatchConnect( session );
        updateMatchExit( session );
    }

    void HubMatchSession::pollMatches( OnlineSessionSubsystem& session )
    {
        MatchmakingClient* const pMatchmaking = session.find<MatchmakingClient>();
        if ( pMatchmaking == nullptr || pMatchmaking->makeMatchPoller().claim( _matchToken ) == false )
            return;
        _listAssignmentScratch.clear();
        pMatchmaking->makeMatchPoller().takeAll( _matchToken, _listAssignmentScratch );
        for ( const MatchAssignment& assignment : _listAssignmentScratch )
        {
            // 로비 경기의 배정은 티켓이 없다. 기다리는 배정은 줄 서기면 지금 줄의 티켓이고 방 설정 판이면 로비 경기다 — 서로의 것이나 지난 줄의 늦은 결과로 읽지 않는다
            const bool bLobbyMatch = assignment._ticketID == 0;
            const bool bAwaited    = bLobbyMatch ? _matchState == HubMatchState::RoomQueued : _matchState == HubMatchState::Queued && assignment.isForTicket( _queueTicketID );
            if ( bAwaited && bLobbyMatch )
                _lobby.requestLeave( session ); // 방 설정 판의 방은 배정 결과가 오면 일이 끝난다
            if ( assignment._result == MatchQueueResult::Cancelled )
            {
                // 본인이 줄에서 빠졌거나 파티가 바뀌었다 — 매칭 실패가 아니다
                SW_LOG_INFO_ID( "Hub.OnlineQueueLeft", "[Hub] 매칭 대기열에서 빠졌다(티켓 %#)", assignment._ticketID );
                if ( bAwaited )
                    clearMatch();
                continue;
            }
            if ( assignment._result != MatchQueueResult::Found )
            {
                SW_LOG_WARNING_ID( "Hub.OnlineMatchNotFound", "[Hub] online match not found (result %#)", static_cast<int32>( assignment._result ) );
                if ( bAwaited )
                    clearMatch();
                continue;
            }
            SW_LOG_INFO_ID( "Hub.OnlineMatchFound", "[Hub] online match found (match %#, mode %#, server %#:%#)", assignment._matchID, assignment._modeID.c_str(),
                            assignment._address.c_str(), assignment._port );
            if ( bAwaited == false )
            {
                // 기다리지 않은 배정은 손으로 만들거나 들어간 로비의 경기만 그 로비의 미니게임으로 옮긴다. 줄 배정(다시 연결 뒤 늦게 온 것)은 옮기지 않는다
                const bool bFromMyLobby = bLobbyMatch && _lobby.getMinigame().empty() == false;
                if ( bFromMyLobby == false || canLeaveForMatch( session, _lobby.getMinigame().c_str() ) == false )
                    continue;
                _matchMinigame = _lobby.getMinigame();
                _lobby.clearMinigame();
            }
            _assignment = assignment;
            startMatch( session );
        }
    }

    void HubMatchSession::startMatch( OnlineSessionSubsystem& session )
    {
        const NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        const bool                 bInHub     = netSession.getRole() == NetSessionRole::Client;
        _hubAddress                           = bInHub ? netSession.getServerAddress() : NetAddress{}; // 혼자 하는 허브면 돌아갈 세션이 없다
        _bHubTicket                           = bInHub && netSession.isTicketBound() ? SW_TRUE : SW_FALSE;
        _matchState                           = HubMatchState::MatchTicket;
        (void)session.get<AccountClient>().issueGameTicket( ServiceKeyUtil::makeHex64( _assignment._serverID ) ); // 답은 `HubOnlineFlow::update` 가 받는다
    }

    bool HubMatchSession::requestJoinHub( OnlineSessionSubsystem& session, const NetAddress& address )
    {
        const bool bCanJoin = session.getGameSettings()._onlineHubServerID.empty() == false && _matchState == HubMatchState::None;
        if ( bCanJoin == false || address.isValid() == false )
        {
            SW_LOG_WARNING_ID( "Hub.JoinRefused", "[Hub] joining the hub %# is refused - it needs GameSettings onlineHubServerID, a valid address and no running match", address.toString() );
            return false;
        }
        _hubAddress = address;
        _bHubTicket = SW_TRUE;
        _matchState = HubMatchState::HubTicket;
        (void)session.get<AccountClient>().issueGameTicket( session.getGameSettings()._onlineHubServerID );
        return true;
    }

    void HubMatchSession::onGameTicket( const NetGameTicket& ticket )
    {
        const bool bMatch = _matchState == HubMatchState::MatchTicket;
        if ( bMatch == false && _matchState != HubMatchState::HubTicket )
            return; // 매치와 상관없는 티켓(개발 명령)이다
        // 세션을 여는 것은 앞 세션(허브)을 닫는 일이다 — 링크를 먼저 떼고 한 프레임을 돌려, 씬의 컴포넌트가 앞 세션의 처리기를 내린 뒤에 연다(`openTicketSession`).
        HubMatchSessionInternal::detachSceneNetLink();
        _pendingTicket = ticket;
    }

    void HubMatchSession::openTicketSession( OnlineSessionSubsystem& session )
    {
        if ( _pendingTicket.has_value() == false )
            return;
        const bool bMatch = _matchState == HubMatchState::MatchTicket;
        // 허브 세션은 지금 씬에 걸린다. 씬을 옮기는 중(잃은 서버의 월드에서 세션 전 자리로 돌아가는 길)이면 그 씬이 선 뒤에 연다 —
        // 먼저 열면 돌아갈 자리의 복원이 열린 세션 때문에 거절돼 혼자 하던 진행을 잃는다(`SaveGameSubsystem.LoadInNetSession`).
        if ( bMatch == false && GameInstanceSubsystem::getSubsystem<GameSceneSubsystem>().isTraveling() )
            return;
        const NetGameTicket ticket = std::move( *_pendingTicket );
        _pendingTicket             = nullopt;
        NetAddress address         = _hubAddress;
        if ( bMatch && NetAddress::parse( _assignment._address, _assignment._port, address ) == false )
        {
            SW_LOG_ERROR_ID( "Hub.MatchAddressInvalid", "[Hub] match %# names the server '%#:%#', which is not an address - returning to the hub", _assignment._matchID,
                             _assignment._address.c_str(), _assignment._port );
            reconnectHub( session );
            return;
        }
        NetSessionSubsystem&  netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        NetConnectCredentials credentials;
        AccountClient::makeConnectCredentials( ticket, credentials );
        const optional<NetSessionParams> params  = NetSessionParams::tryMakeTicketClient( address, credentials, netSession.getConnectSecurity() );
        const bool                       bOpened = params.has_value() && netSession.initialize( *params );
        if ( bOpened == false )
            SW_LOG_ERROR_ID( "Hub.SessionNotOpened", "[Hub] the session with %# could not be opened (see the messages above)", address.toString() );
        if ( bMatch )
        {
            // 매치 서버에 붙은 뒤에 허브 씬을 떠난다 — 링크는 그때 다음 씬에만 건다(허브 씬의 컴포넌트가 매치 세션에 붙지 않는다).
            if ( bOpened )
                _matchState = HubMatchState::MatchConnect;
            else
                reconnectHub( session );
            return;
        }
        if ( bOpened == false )
        {
            leaveHub();
            return;
        }
        GameInstanceSubsystem::getSubsystem<SceneSubsystem>().setNetContext( netSession.makeNetLink() );
        clearMatch(); // 허브로 돌아왔다
    }

    void HubMatchSession::onGameTicketRefused()
    {
        if ( _matchState == HubMatchState::MatchTicket )
        {
            clearMatch(); // 아직 허브를 떠나지 않았다
        }
        else if ( _matchState == HubMatchState::HubTicket )
        {
            SW_LOG_ERROR_ID( "Hub.TicketRefused", "[Hub] the hub server ticket was refused - the player leaves the server's hub" );
            leaveHub();
        }
    }

    void HubMatchSession::updateMatchConnect( OnlineSessionSubsystem& session )
    {
        if ( _matchState != HubMatchState::MatchConnect )
            return;
        NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        MinigameSubsystem&   minigames  = GameInstanceSubsystem::getSubsystem<MinigameSubsystem>();
        const bool           bPrepared  = minigames.prepareMatch( _matchMinigame.view() ); // 붙는 동안 카탈로그를 읽는다 — 들어가는 프레임에 게임 스레드가 읽지 않게
        if ( netSession.getConnectedCount() == 0 )
        {
            const bool bConnecting = netSession.hasConnectFailed() == false && netSession.getLostReason().has_value() == false; // 붙은 뒤 카탈로그를 기다리다 서버를 잃었을 수 있다
            if ( bConnecting )
                return;
            SW_LOG_WARNING_ID( "Hub.MatchNotConnected", "[Hub] the server of match %# could not be reached - returning to the hub", _assignment._matchID );
            reconnectHub( session );
            return;
        }
        if ( bPrepared == false )
            return;                                                                                            // 붙었고 카탈로그를 읽는 중이다
        GameInstanceSubsystem::getSubsystem<SceneSubsystem>().setNextSceneNetLink( netSession.makeNetLink() ); // 매치 씬이 받는다
        _matchState = HubMatchState::Playing;
        if ( minigames.enterMatch( _matchMinigame.view(), _assignment._matchID ) )
            return;
        SW_LOG_ERROR_ID( "Hub.MatchNotEntered", "[Hub] match %# could not be entered (see the messages above) - returning to the hub session", _assignment._matchID );
        reconnectHub( session );
    }

    void HubMatchSession::updateMatchExit( OnlineSessionSubsystem& session )
    {
        MinigameSubsystem& minigames = GameInstanceSubsystem::getSubsystem<MinigameSubsystem>();
        const bool         bPlaying  = _matchState == HubMatchState::Playing;
        // 판 도중 서버를 잃었다(서버가 내려감 · 시간 초과) — 남은 화면에 세워 두지 않고 나온다. 들어가는 · 나오는 중이면 끝난 뒤에 본다.
        const bool bLost = bPlaying && minigames.getStack().findMatchID() != 0 && minigames.isEntering() == false && minigames.isLeaving() == false &&
                           GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>().getConnectedCount() == 0;
        if ( bLost )
            (void)minigames.leave( hashed_string( kResultDisconnected ) ); // 실패는 leave 가 알렸다
        if ( bPlaying && minigames.getStack().findMatchID() == 0 )
        {
            // 나갔다(판 끝 · 나가기 · 장치 밖 씬 이동). 곧 서는 허브 씬이 매치 세션에 붙지 않게 링크를 먼저 뗀다 — 세션은 매치 씬이 내려간 뒤에 닫는다.
            HubMatchSessionInternal::detachSceneNetLink();
            _matchState = HubMatchState::Leaving;
        }
        if ( _matchState == HubMatchState::Leaving && minigames.isLeaving() == false )
        {
            if ( _sessionKick.consumeRemoval() ) // 매치에서 내보내진 것은 허브 접속을 막지 않는다
                HubOnlineFlow::showRemovalNotification( _sessionKick.getRemovedReason() );
            reconnectHub( session );
        }
    }

    bool HubMatchSession::canReturnToHub( OnlineSessionSubsystem& session ) const
    {
        const AccountClient* const pAccount = session.find<AccountClient>();
        const GameSettings&        settings = session.getGameSettings();
        return settings._onlineHubReconnect > Duration::zero() &&
               ( _bHubTicket == SW_FALSE || ( pAccount != nullptr && pAccount->isLoggedIn() && settings._onlineHubServerID.empty() == false ) );
    }

    void HubMatchSession::leaveHub()
    {
        HubMatchSessionInternal::detachSceneNetLink();
        _bReconnectHub     = SW_FALSE;
        _reconnectDeadline = MonotonicNanoseconds{};
        _matchState        = HubMatchState::HubLost;
    }

    void HubMatchSession::updateHubLoss( OnlineSessionSubsystem& session, GameInstance& instance )
    {
        NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        if ( _matchState == HubMatchState::HubLost )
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
        const MinigameSubsystem& minigames    = GameInstanceSubsystem::getSubsystem<MinigameSubsystem>();
        const bool               bInHub       = _matchState == HubMatchState::None && minigames.getStack().isEmpty() && minigames.isEntering() == false && minigames.isLeaving() == false;
        const bool               bSessionLeft = netSession.getRole() == NetSessionRole::None && _matchState == HubMatchState::None;
        if ( netSession.getConnectedCount() > 0 || bSessionLeft )
            _reconnectDeadline = MonotonicNanoseconds{}; // 다시 붙었거나 세션을 떠났다
        if ( bInHub == false || netSession.getRole() != NetSessionRole::Client )
            return;
        // 시간 초과는 세션이 되풀이해 시도한다 — 다시 붙는 길에는 한도가 있다(서버의 사본에 끝없이 세워 두지 않는다).
        const bool bReconnectExpired = _reconnectDeadline != MonotonicNanoseconds{} && GameInstanceSubsystem::getSubsystem<DeterministicRunSubsystem>().getClock().now() >= _reconnectDeadline;
        if ( netSession.getLostReason().has_value() == false && bReconnectExpired == false )
            return;
        if ( _sessionKick.consumeRemoval() )
        {
            SW_LOG_INFO_ID( "Hub.RemovedFromServer", "[Hub] removed from the hub server session - it is not joined again and the player leaves the server's hub" );
            HubOnlineFlow::showRemovalNotification( _sessionKick.getRemovedReason() );
            leaveHub();
            return;
        }
        const NetDisconnectReason   reason = netSession.getLostReason().value_or( NetDisconnectReason::Timeout );
        NetShutdownNotification     received;
        optional<NetShutdownReason> shutdownReason;
        if ( netSession.tryGetShutdownNotification( received ) )
            shutdownReason = received._reason;
        _hubAddress    = netSession.getServerAddress();
        _bHubTicket    = netSession.isTicketBound() ? SW_TRUE : SW_FALSE;
        _bReconnectHub = bReconnectExpired == false && shouldReconnectHub( reason, shutdownReason ) && canReturnToHub( session ) ? SW_TRUE : SW_FALSE;
        SW_LOG_WARNING_ID( "Hub.ServerLost", "[Hub] lost the hub server (%#) - %#", EnumNameCache::getEnumName( reason ),
                           _bReconnectHub == SW_TRUE ? "joining it again" : "the player leaves the server's hub" );
        if ( _bReconnectHub == SW_FALSE )
        {
            leaveHub();
            return;
        }
        _matchState = HubMatchState::HubLost;
        HubMatchSessionInternal::detachSceneNetLink(); // 씬의 처리기가 내려간 뒤(다음 프레임)에 세션을 닫는다
    }

    void HubMatchSession::reconnectHub( OnlineSessionSubsystem& session )
    {
        NetSessionSubsystem& netSession = GameInstanceSubsystem::getSubsystem<NetSessionSubsystem>();
        HubMatchSessionInternal::detachSceneNetLink();
        netSession.shutdown();
        if ( _hubAddress.isValid() == false )
        {
            clearMatch(); // 혼자 하는 허브다
            return;
        }
        if ( canReturnToHub( session ) == false )
        {
            SW_LOG_WARNING_ID( "Hub.RejoinNoAccount", "[Hub] the hub server is not joined again (no login for its ticket, or GameSettings onlineHubServerID / onlineHubReconnect is not set) - the player leaves the server's hub" );
            leaveHub();
            return;
        }
        if ( _reconnectDeadline == MonotonicNanoseconds{} )
            _reconnectDeadline = GameInstanceSubsystem::getSubsystem<DeterministicRunSubsystem>().getClock().now() + session.getGameSettings()._onlineHubReconnect;
        if ( _bHubTicket == SW_TRUE )
        {
            _matchState = HubMatchState::HubTicket;
            (void)session.get<AccountClient>().issueGameTicket( session.getGameSettings()._onlineHubServerID );
            return;
        }
        NetSessionParams params;
        params._role          = NetSessionRole::Client;
        params._serverAddress = _hubAddress;
        if ( netSession.initialize( params ) == false )
        {
            SW_LOG_ERROR_ID( "Hub.SessionNotOpened", "[Hub] the session with %# could not be opened (see the messages above)", _hubAddress.toString() );
            leaveHub();
            return;
        }
        GameInstanceSubsystem::getSubsystem<SceneSubsystem>().setNetContext( netSession.makeNetLink() );
        clearMatch();
    }

    void HubMatchSession::clearWaiting()
    {
        const bool bWaiting = _matchState == HubMatchState::Queued || _matchState == HubMatchState::RoomQueued;
        if ( bWaiting )
            clearMatch(); // 앞 계정의 줄 · 방의 배정은 오지 않는다
    }

    void HubMatchSession::clearMatch()
    {
        _matchState    = HubMatchState::None;
        _pendingTicket = nullopt;
        _queueTicketID = 0;
        _matchMinigame = hashed_string{};
        _hubAddress    = NetAddress{};
        _bHubTicket    = SW_FALSE;
        _bReconnectHub = SW_FALSE;
    }
} // namespace sw

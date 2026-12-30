#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/JoinedLobby.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingClient.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    JoinedLobby::JoinedLobby()
        : _lobby{}
        , _listOpenLobby{}
        , _listPolled{}
        , _consumerToken{}
        , _minigame{}
        , _accountID{ kInvalidAccountID }
        , _revision{ 0 }
        , _lastResult{ MatchmakingResult::Ok }
        , _removedReason{ KickReason::None }
        , _bRemovalPending{ SW_FALSE }
    {
    }

    void JoinedLobby::setAccountID( AccountID accountID )
    {
        if ( _accountID == accountID )
            return;
        _accountID       = accountID;
        _lobby           = LobbySnapshot{};
        _removedReason   = KickReason::None;
        _bRemovalPending = SW_FALSE;
        _lastResult      = MatchmakingServiceResult{ MatchmakingResult::Ok };
        _listOpenLobby.clear();
        clearMinigame();
        ++_revision;
    }

    void JoinedLobby::update( OnlineSessionSubsystem& session )
    {
        MatchmakingClient* const pMatchmaking = session.find<MatchmakingClient>();
        if ( pMatchmaking == nullptr || pMatchmaking->makeLobbyPoller().claim( _consumerToken ) == false )
            return;
        _listPolled.clear();
        pMatchmaking->makeLobbyPoller().takeAll( _consumerToken, _listPolled );
        for ( const LobbySnapshot& lobby : _listPolled )
        {
            applyLobby( lobby );
        }
    }

    void JoinedLobby::requestCreate( OnlineSessionSubsystem& session, string_view name, string_view modeID, int32 maxMemberCount, string_view minigame )
    {
        _minigame = hashed_string( minigame );
        LobbySnapshot request;
        request._name           = string( name );
        request._modeID         = string( modeID );
        request._maxMemberCount = maxMemberCount;
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyCreateMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &JoinedLobby::onLobbyReply, this ),
                                                                                   NetIdempotencyKey::create() );
    }

    void JoinedLobby::requestJoinFirst( OnlineSessionSubsystem& session, string_view modeID, string_view minigame )
    {
        _minigame = hashed_string( minigame );
        MatchmakingModeRequest request;
        request._modeID = string( modeID );
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyListMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyListReply>, &JoinedLobby::onLobbiesToJoin, this ) );
    }

    void JoinedLobby::onLobbiesToJoin( const OnlineResult<MatchmakingLobbyListReply>& result )
    {
        OnlineSessionSubsystem* const pSession  = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
        const bool                    bHasLobby = result.isOk() && result._reply._listLobby.empty() == false;
        if ( bHasLobby == false || pSession == nullptr )
        {
            _lastResult = MatchmakingServiceResult::fromReply( result._errorCode, MatchmakingResult::NotInLobby );
            SW_LOG_WARNING_ID( "JoinedLobby.NotFound", "no lobby to join (error %#)", result._errorCode );
            return;
        }
        requestJoin( *pSession, result._reply._listLobby.front()._lobbyID, _minigame.view() );
    }

    void JoinedLobby::requestJoin( OnlineSessionSubsystem& session, uint64 lobbyID, string_view minigame )
    {
        _minigame = hashed_string( minigame );
        MatchmakingIDRequest request;
        request._id = lobbyID;
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyJoinMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &JoinedLobby::onLobbyReply, this ),
                                                                                 NetIdempotencyKey::create() );
    }

    void JoinedLobby::requestOpenLobbies( OnlineSessionSubsystem& session, string_view modeID )
    {
        MatchmakingModeRequest request;
        request._modeID = string( modeID );
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyListMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyListReply>, &JoinedLobby::onOpenLobbies, this ) );
    }

    void JoinedLobby::onOpenLobbies( const OnlineResult<MatchmakingLobbyListReply>& result )
    {
        // 받지 못하면 낡은 목록을 새것처럼 보이지 않게 비운다
        _listOpenLobby = result.isOk() ? result._reply._listLobby : vector<LobbySnapshot>{};
        ++_revision;
    }

    void JoinedLobby::requestReady( OnlineSessionSubsystem& session )
    {
        MatchmakingReadyRequest request;
        request._lobbyID = _lobby._lobbyID;
        request._bReady  = SW_TRUE;
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyReadyMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &JoinedLobby::onLobbyReply, this ),
                                                                                  NetIdempotencyKey::create() );
    }

    void JoinedLobby::requestStart( OnlineSessionSubsystem& session )
    {
        MatchmakingIDRequest request;
        request._id = _lobby._lobbyID;
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyStartMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &JoinedLobby::onLobbyReply, this ),
                                                                                  NetIdempotencyKey::create() );
    }

    bool JoinedLobby::requestKickMember( OnlineSessionSubsystem& session, int32 memberIndex, KickReason reason, bool bVote )
    {
        if ( VectorUtil::isValidIndex( _lobby._listMember, memberIndex ) == false )
            return false;
        MatchmakingKickRequest request;
        request._lobbyID          = _lobby._lobbyID;
        request._targetID         = _lobby._listMember[static_cast<size_t>( memberIndex )]._accountID;
        request._reason           = reason;
        MatchmakingClient& client = session.get<MatchmakingClient>();
        if ( bVote )
            (void)client.call<MatchmakingLobbyVoteKickMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &JoinedLobby::onLobbyReply, this ), NetIdempotencyKey::create() );
        else
            (void)client.call<MatchmakingLobbyKickMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &JoinedLobby::onLobbyReply, this ), NetIdempotencyKey::create() );
        return true;
    }

    void JoinedLobby::requestLeave( OnlineSessionSubsystem& session )
    {
        clearMinigame();
        MatchmakingIDRequest request;
        request._id = _lobby._lobbyID;
        (void)session.get<MatchmakingClient>().call<MatchmakingLobbyLeaveMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MatchmakingLobbyReply>, &JoinedLobby::onLobbyReply, this ),
                                                                                  NetIdempotencyKey::create() );
    }

    void JoinedLobby::onLobbyReply( const OnlineResult<MatchmakingLobbyReply>& result )
    {
        _lastResult = MatchmakingServiceResult::fromReply( result._errorCode, result._reply._result );
        ++_revision; // 거절도 화면이 다시 그린다
        if ( result.isOk() == false )
        {
            SW_LOG_INFO_ID( "JoinedLobby.Refused", "lobby call refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
            return;
        }
        applyLobby( result._reply._lobby );
    }

    void JoinedLobby::applyLobby( const LobbySnapshot& lobby )
    {
        if ( _accountID == kInvalidAccountID )
            return; // 로그인 전이다
        ++_revision;
        if ( lobby.hasMember( _accountID ) )
        {
            const bool bEntered = _lobby._lobbyID != lobby._lobbyID;
            _lobby              = lobby;
            if ( bEntered )
            {
                _removedReason = KickReason::None;
                SW_LOG_INFO_ID( "JoinedLobby.Entered", "entered lobby %#", lobby._lobbyID );
            }
            return;
        }
        if ( _lobby._lobbyID != lobby._lobbyID )
            return; // 앞서 떠난 로비의 늦은 알림
        _lobby         = LobbySnapshot{};
        _removedReason = lobby._removedReason;
        if ( lobby._removedReason != KickReason::None )
        {
            clearMinigame(); // 내보내진 로비의 경기로 옮기지 않는다
            _bRemovalPending = SW_TRUE;
        }
        SW_LOG_INFO_ID( "JoinedLobby.Removed", "removed from lobby %# (reason %#)", lobby._lobbyID, EnumNameCache::getEnumName( lobby._removedReason ) );
    }

    bool JoinedLobby::consumeRemoval()
    {
        const bool bPending = _bRemovalPending == SW_TRUE;
        _bRemovalPending    = SW_FALSE;
        return bPending;
    }
} // namespace sw

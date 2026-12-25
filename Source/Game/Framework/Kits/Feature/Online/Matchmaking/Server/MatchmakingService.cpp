#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchmakingService.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchSanctionSource.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchServerRoster.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IGroupChannelMembership.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlinePushRelay.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBus.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct MatchmakingServiceInternal
        {
            static constexpr Duration kDefaultReconnectGrace = Duration::fromSeconds( 60 ); ///< 모바일 앱 전환과 짧은 끊김을 넘길 만큼이다
        };
    } // namespace

    MatchmakingService::MatchmakingService()
        : _listPartyCompletionScratch{}
        , _listPartyNotificationScratch{}
        , _listLobbyStartScratch{}
        , _listBrokenTicketScratch{}
        , _listQueueCompletionScratch{}
        , _listQueueNotificationScratch{}
        , _listTopicChangeScratch{}
        , _mapTopicSubscription{}
        , _pPartyLobby{ nullptr }
        , _pQueue{ nullptr }
        , _pAgent{ nullptr }
        , _mapCallToLobbyEntry{}
        , _mapAccountToGraceEnd{}
        , _nextGraceEnd{ UnixMilliseconds::max() }
        , _presenceFinds{}
        , _pGroupChannels{ nullptr }
        , _now{ 0 }
        , _reconnectGrace{ MatchmakingServiceInternal::kDefaultReconnectGrace }
    {
    }

    void MatchmakingService::initialize( PartyLobbyLogic* pPartyLobby, MatchQueueLogic* pQueue, MatchServerRoster* pAgent, AccountPresence* pPresence, MetricRegistry& metricRegistry )
    {
        _pPartyLobby = pPartyLobby;
        _pQueue      = pQueue;
        _pAgent      = pAgent;
        _presenceFinds.link( pPresence );
        initializeCalls( metricRegistry, OnlineServerKitName::kMatchmaking, pPartyLobby != nullptr && pQueue != nullptr );
    }

    void MatchmakingService::shutdown()
    {
        _presenceFinds.unlink(); // 기다리던 찾기가 이 객체를 부르지 않게 한다. 답을 못 받은 계정은 취소 완료가 유예를 지금 끝낸다(`handleGracePresenceResult`)
        if ( _pPartyLobby != nullptr )
        {
            for ( [[maybe_unused]] const auto& [accountID, graceEnd] : _mapAccountToGraceEnd )
            {
                _pPartyLobby->removeAccount( accountID ); // 종료하는 서버는 유예를 지킬 수 없다. 남기면 파티 기록의 시한(30분)까지 빈 슬롯이 된다
            }
        }
        _mapAccountToGraceEnd.clear();
        _nextGraceEnd = UnixMilliseconds::max();
        _mapCallToLobbyEntry.clear();  // 늦게 온 확인 답은 태그를 찾지 못한다
        _mapTopicSubscription.clear(); // 구독이 사라지며 버스 구독을 끊는다
        _calls.clear();
        setReady( false );
        detachHost();
        _pPartyLobby    = nullptr;
        _pQueue         = nullptr;
        _pAgent         = nullptr;
        _pGroupChannels = nullptr;
    }

    void MatchmakingService::onHostShutdown( OnlineServiceHost& /*host*/ )
    {
        _mapTopicSubscription.clear();
        detachHost();
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::PartyCreate> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        _pPartyLobby->createParty( context._accountID, call._callID );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::PartyInvite> call, const OnlineCallContext& context, const MatchmakingIDRequest& request )
    {
        // 받는 계정이 어디에도 접속해 있지 않으면(없는 계정 포함) 초대 키 · 알림을 만들지 않는다. EOS 로비 초대처럼 받을 수 있는 상대에게만 보낸다
        const AccountID                leaderID = context._accountID;
        const AccountID                targetID = request._id;
        StreamConnectionHandle         localConnection;
        const OnlineServiceHost* const pHost        = getAttachedHost();
        const bool                     bLocalTarget = pHost != nullptr && pHost->tryGetConnection( targetID, localConnection );
        const bool                     bEmptyOrSelf = targetID == kInvalidAccountID || targetID == leaderID;
        if ( bLocalTarget || bEmptyOrSelf )
        {
            _pPartyLobby->inviteToParty( leaderID, targetID, context._now, call._callID ); // 빈 · 자기 대상은 로직이 거절한다
            return;
        }
        const UnixMilliseconds now      = context._now;
        const uint64           callID   = call._callID;
        const bool             bFinding = _presenceFinds.findByAccount( targetID, leaderID, [this, leaderID, targetID, now, callID]( const AccountPresenceResult& result, PendingRequestEndReason end )
        {
            const bool bLobbyGone = end == PendingRequestEndReason::Cancelled || _pPartyLobby == nullptr;
            if ( bLobbyGone || result.isLookupFailed() )
            {
                (void)failCall( callID, OnlineError::kUnavailable );
                return;
            }
            if ( result.isOnline() == false )
            {
                (void)failCall( callID, OnlineError::kNotFound );
                return;
            }
            _pPartyLobby->inviteToParty( leaderID, targetID, now, callID );
        } );
        if ( bFinding == false )
            (void)failCall( callID, _presenceFinds.hasPresence() ? OnlineError::kUnavailable : OnlineError::kNotFound ); // 서버가 한 대면 이 서버에 없는 계정은 접속해 있지 않다
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::PartyAccept> call, const OnlineCallContext& context, const MatchmakingIDRequest& request )
    {
        _pPartyLobby->acceptPartyInvite( context._accountID, request._id, call._callID );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::PartyLeave> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        _pPartyLobby->leaveParty( context._accountID, call._callID );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::PartyKick> call, const OnlineCallContext& context, const MatchmakingIDRequest& request )
    {
        _pPartyLobby->kickFromParty( context._accountID, request._id, call._callID );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::LobbyCreate> call, const OnlineCallContext& context, const LobbySnapshot& request )
    {
        const MatchmakingServiceResult valid = _pQueue->validateLobby( request ); // 모드 표는 대기열이 쥔다
        if ( valid != MatchmakingResult::Ok )
        {
            PartyLobbyCompletion refused;
            refused._operation = PartyLobbyOperation::LobbyCreate;
            refused._result    = valid;
            (void)completeByMethod( call._callID, refused );
            return;
        }
        LobbySnapshot lobby = request;
        _pQueue->applyModeRules( lobby );
        requestLobbyEntry( call._callID, LobbyEntry{ std::move( lobby ), 0, context._accountID, context._now } );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::LobbyList> call, const OnlineCallContext& /*context*/, const MatchmakingModeRequest& request )
    {
        // 목록은 누가 묻든 같다
        _pPartyLobby->listLobbies( request._modeID, call._callID );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::LobbyJoin> call, const OnlineCallContext& context, const MatchmakingIDRequest& request )
    {
        if ( request._id == 0 )
        {
            (void)failCall( call._callID, OnlineError::kInvalidRequest ); // 0 은 `LobbyEntry` 에서 만들기를 뜻한다
            return;
        }
        requestLobbyEntry( call._callID, LobbyEntry{ LobbySnapshot{}, request._id, context._accountID, context._now } );
    }

    void MatchmakingService::requestLobbyEntry( uint64 callID, LobbyEntry entry )
    {
        const vector<AccountID> listAccount{ entry._accountID };
        const UnixMilliseconds  now  = entry._now;
        _mapCallToLobbyEntry[callID] = std::move( entry ); // 답이 부른 자리에서 올 수 있어 먼저 넣는다
        _pQueue->getSanctionSource().requestMatchBan( callID, listAccount, now,
                                                      SW_DELEGATE_METHOD( IMatchSanctionSource::ReadDelegate, &MatchmakingService::onLobbyEntryBanRead, this ) );
    }

    void MatchmakingService::onLobbyEntryBanRead( uint64 callID, MatchmakingServiceResult result )
    {
        const auto entryIt = _mapCallToLobbyEntry.find( callID );
        if ( entryIt == _mapCallToLobbyEntry.end() )
            return; // 서비스가 내려갔다
        const LobbyEntry entry = std::move( entryIt->second );
        _mapCallToLobbyEntry.erase( entryIt );
        StreamConnectionHandle         connection;
        const OnlineServiceHost* const pHost = getAttachedHost();
        if ( pHost != nullptr && pHost->tryGetConnection( entry._accountID, connection ) == false )
        {
            (void)failCall( callID, OnlineError::kUnavailable ); // 확인을 기다리는 동안 떠난 계정을 로비에 넣지 않는다
            return;
        }
        if ( result != MatchmakingResult::Ok )
        {
            PartyLobbyCompletion refused;
            refused._operation = entry._lobbyID == 0 ? PartyLobbyOperation::LobbyCreate : PartyLobbyOperation::LobbyJoin;
            refused._result    = result;
            (void)completeByMethod( callID, refused );
        }
        else if ( entry._lobbyID == 0 )
        {
            _pPartyLobby->createLobby( entry._accountID, entry._lobby, entry._now, callID );
        }
        else
        {
            _pPartyLobby->joinLobby( entry._accountID, entry._lobbyID, callID );
        }
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::LobbyLeave> call, const OnlineCallContext& context, const MatchmakingIDRequest& request )
    {
        _pPartyLobby->leaveLobby( context._accountID, request._id, call._callID );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::LobbyReady> call, const OnlineCallContext& context, const MatchmakingReadyRequest& request )
    {
        _pPartyLobby->setLobbyReady( context._accountID, request._lobbyID, request._bReady == SW_TRUE, call._callID );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::LobbyStart> call, const OnlineCallContext& context, const MatchmakingIDRequest& request )
    {
        _pPartyLobby->startLobby( context._accountID, request._id, call._callID );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::LobbyKick> call, const OnlineCallContext& context, const MatchmakingKickRequest& request )
    {
        _pPartyLobby->kickFromLobby( context._accountID, request._lobbyID, request._targetID, request._reason, call._callID );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::LobbyVoteKick> call, const OnlineCallContext& context, const MatchmakingKickRequest& request )
    {
        _pPartyLobby->voteKickFromLobby( context._accountID, request._lobbyID, request._targetID, request._reason, call._callID );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::QueueJoin> call, const OnlineCallContext& context, const MatchmakingModeRequest& request )
    {
        _pQueue->joinQueue( context._accountID, request._modeID, request._region, context._now, call._callID );
    }

    void MatchmakingService::handleCall( OnlineServerCall<MatchmakingMethod::QueueLeave> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        _pQueue->leaveQueue( context._accountID, call._callID );
    }

    void MatchmakingService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        _now = now;
        if ( getAttachedHost() == nullptr )
            attachHost( host );
        if ( _pPartyLobby == nullptr || _pQueue == nullptr )
            return;
        _pQueue->update( now );
        _calls.publishPendingCount();
        if ( _pAgent != nullptr )
            _pAgent->update( now );
        expireGrace( now );

        _listLobbyStartScratch.clear();
        _pPartyLobby->pollLobbyStarts( _listLobbyStartScratch );
        for ( const LobbySnapshot& lobby : _listLobbyStartScratch )
        {
            _pQueue->placeLobby( lobby, now );
        }
        _listBrokenTicketScratch.clear();
        _pPartyLobby->pollBrokenTickets( _listBrokenTicketScratch );
        for ( const uint64 ticketID : _listBrokenTicketScratch )
        {
            _pQueue->cancelTicket( ticketID );
        }

        completeAllByMethod( *_pPartyLobby, _listPartyCompletionScratch ); // 요청 태그가 0이면 서버가 낸 요청이다
        completeAllByMethod( *_pQueue, _listQueueCompletionScratch );

        _listPartyNotificationScratch.clear();
        _pPartyLobby->pollNotifications( _listPartyNotificationScratch );
        for ( const PartyLobbyNotification& notification : _listPartyNotificationScratch )
        {
            if ( notification._pushName == MatchmakingPushID::PartyInvite )
            {
                // 초대한 사람을 막은 계정에게는 가지 않는다. 초대한 쪽은 그대로 Ok 를 받아 막음을 알지 못한다(길드 초대와 같은 규칙)
                push( host, notification._invite._inviterID, notification._listRecipientID, notification._pushName, notification._invite );
            }
            else if ( notification._pushName == MatchmakingPushID::Lobby )
            {
                push( host, kInvalidAccountID, notification._listRecipientID, notification._pushName, notification._lobby );
            }
            else
            {
                push( host, kInvalidAccountID, notification._listRecipientID, notification._pushName, notification._party );
                for ( const AccountID recipientID : notification._listRecipientID )
                {
                    syncPartyChannel( recipientID, notification._party );
                }
            }
        }
        _listQueueNotificationScratch.clear();
        _pQueue->pollNotifications( _listQueueNotificationScratch );
        for ( const MatchQueueNotification& notification : _listQueueNotificationScratch )
        {
            push( host, kInvalidAccountID, span<const AccountID>( &notification._recipientID, 1 ), MatchmakingPushID::Match, notification._assignment );
        }

        _listTopicChangeScratch.clear();
        _pQueue->pollTopicChanges( _listTopicChangeScratch );
        host.applyServerBusTopicChanges( _listTopicChangeScratch, this, _mapTopicSubscription );
    }

    void MatchmakingService::onAccountJoined( OnlineServiceHost& /*host*/, AccountID accountID )
    {
        _mapAccountToGraceEnd.erase( accountID ); // 유예 안에 이 서버로 돌아왔다
        if ( _pPartyLobby != nullptr && _pGroupChannels != nullptr )
            _pPartyLobby->findPartyOfAccount( accountID, accountID, SW_DELEGATE_METHOD( PartyLobbyLogic::PartyFoundDelegate, &MatchmakingService::onPartyFound, this ) );
    }

    void MatchmakingService::onAccountLeft( OnlineServiceHost& /*host*/, AccountID accountID )
    {
        if ( _pQueue != nullptr )
            _pQueue->removeAccount( accountID ); // 떠난 사람과 경기를 만들 수 없으므로 대기열에서는 바로 뺀다
        if ( _pPartyLobby == nullptr )
            return;
        if ( _reconnectGrace <= Duration::zero() )
        {
            _pPartyLobby->removeAccount( accountID );
            return;
        }
        setGraceEnd( accountID, _now + _reconnectGrace );
    }

    void MatchmakingService::setGraceEnd( AccountID accountID, UnixMilliseconds graceEnd )
    {
        _mapAccountToGraceEnd[accountID] = graceEnd;
        _nextGraceEnd                    = MathUtil::min( _nextGraceEnd, graceEnd );
    }

    void MatchmakingService::expireGrace( UnixMilliseconds now )
    {
        if ( now < _nextGraceEnd )
            return;
        _nextGraceEnd = UnixMilliseconds::max(); // 훑으며 남은 것 가운데 가장 이른 것으로 다시 정한다
        vector<AccountID> listExpired;           // 찾기의 답이 유예를 다시 적을 수 있어(`handleGracePresenceResult`) 훑기를 끝낸 뒤에 묻는다
        for ( auto graceIt = _mapAccountToGraceEnd.begin(); graceIt != _mapAccountToGraceEnd.end(); )
        {
            if ( now < graceIt->second )
            {
                _nextGraceEnd = MathUtil::min( _nextGraceEnd, graceIt->second );
                ++graceIt;
                continue;
            }
            listExpired.push_back( graceIt->first );
            graceIt = _mapAccountToGraceEnd.erase( graceIt );
        }
        for ( const AccountID accountID : listExpired )
        {
            const bool bFinding = _presenceFinds.findByAccount( accountID, accountID, [this, accountID]( const AccountPresenceResult& result, PendingRequestEndReason end )
            { handleGracePresenceResult( accountID, result, end ); } );
            if ( bFinding == false )
                _pPartyLobby->removeAccount( accountID ); // 서버가 한 대이고 돌아오지 않았다
        }
    }

    void MatchmakingService::handleGracePresenceResult( AccountID accountID, const AccountPresenceResult& result, PendingRequestEndReason end )
    {
        if ( end == PendingRequestEndReason::Cancelled )
        {
            setGraceEnd( accountID, _now ); // 내려가는 서버는 유예를 지킬 수 없다 — 아래 정리가 뺀다
            return;
        }
        if ( result.isLookupFailed() )
        {
            setGraceEnd( accountID, _now + _reconnectGrace ); // 돌아왔는지 모른다 — 빼지 않고 유예를 한 번 더 둔 뒤 다시 찾는다
            return;
        }
        if ( result.isOnline() || _pPartyLobby == nullptr )
            return; // 다른 서버(또는 이 서버)로 돌아왔다. 파티와 로비에 그대로 둔다
        _pPartyLobby->removeAccount( accountID );
    }

    void MatchmakingService::fillReply( MatchmakingPartyReply& reply, PartyLobbyCompletion& completion )
    {
        reply._party  = std::move( completion._party );
        reply._result = completion._result._result;
    }

    void MatchmakingService::fillReply( MatchmakingLobbyReply& reply, PartyLobbyCompletion& completion )
    {
        reply._lobby  = std::move( completion._lobby );
        reply._result = completion._result._result;
    }

    void MatchmakingService::fillReply( MatchmakingLobbyListReply& reply, PartyLobbyCompletion& completion )
    {
        reply._listLobby = std::move( completion._listLobby );
        reply._result    = completion._result._result;
    }

    void MatchmakingService::fillReply( MatchmakingTicketReply& reply, MatchQueueCompletion& completion )
    {
        reply._ticketID = completion._ticketID;
        reply._result   = completion._result._result;
    }

    void MatchmakingService::onPartyFound( uint64 lookupTag, MatchmakingServiceResult result, const PartySnapshot& party )
    {
        if ( result != MatchmakingResult::Ok || _pGroupChannels == nullptr )
            return; // 파티가 없다
        syncPartyChannel( static_cast<AccountID>( lookupTag ), party );
    }

    void MatchmakingService::syncPartyChannel( AccountID recipientID, const PartySnapshot& party )
    {
        StreamConnectionHandle         connection;
        const OnlineServiceHost* const pHost     = getAttachedHost();
        const bool                     bLocal    = pHost != nullptr && pHost->tryGetConnection( recipientID, connection );
        const bool                     bSyncHere = _pGroupChannels != nullptr && bLocal && party._partyID != 0;
        if ( bSyncHere == false )
            return; // 다른 서버의 멤버는 그 서버가 맞춘다
        const bool bMember = VectorUtil::contains( party._listMemberID, recipientID );
        if ( bMember )
            _pGroupChannels->addGroupMember( GroupChannelKind::Party, party._partyID, recipientID, _now );
        else
            _pGroupChannels->removeGroupMember( GroupChannelKind::Party, party._partyID, recipientID );
    }

    void MatchmakingService::onServerBusMessage( OnlineServiceHost& /*host*/, const ServerBus& bus, const ServerBusMessage& message )
    {
        if ( _pAgent != nullptr && message.getTopic() == _pAgent->getAssignTopic() )
        {
            (void)_pAgent->handleAssign( bus, message, _now ); // 읽지 못한 배정은 읽기가 로그와 카운터를 남겼다
            return;
        }
        if ( _pQueue != nullptr )
            _pQueue->handleBusMessage( bus, message, _now );
    }

    void MatchmakingService::attachHost( OnlineServiceHost& host )
    {
        (void)attachHostOnce( host ); // 배정 주제는 큐 주제와 같은 맵에 둔다(`applyServerBusTopicChanges` 가 주제 → 구독 맵을 고친다)
        if ( _pAgent == nullptr || host.getServerBus() == nullptr )
            return; // 배정 받을 서버가 아니거나 서버가 한 대이다
        const string topic = _pAgent->getAssignTopic();
        _mapTopicSubscription.emplace( topic, host.subscribeServerBus( topic, this ) );
    }

    template <typename TBody>
    void MatchmakingService::push( OnlineServiceHost& host, AccountID senderID, span<const AccountID> listRecipientID, MatchmakingPushID pushName, const TBody& message )
    {
        BitWriter body;
        if ( MatchmakingProtocol::MessageTypes::write( body, message ) == false )
            return; // write 가 범위 밖 값을 로그에 남겼다
        const uint16 kind = MatchmakingMethod::toPush( pushName );
        for ( const AccountID accountID : listRecipientID )
        {
            if ( host.sendPushFrom( senderID, accountID, kind, body ) )
                continue;
            if ( _presenceFinds.hasPresence() ) // 다른 서버에 접속한 멤버이다. 받는 서버가 자기 빌드의 번호와 B 로 다시 쓰고 차단을 거른다
                (void)_presenceFinds.getPresence()->sendRemotePushFrom( senderID, accountID, pushName, message );
        }
    }

    // 다른 서버에 접속한 계정에게 가는 알림이다. 받는 서버가 이 항목으로 자기 빌드의 번호와 B 를 만든다(OnlinePushRelay.h).
    const OnlinePushRelayEntry kMatchmakingPartyRelay{ "Matchmaking.Party", MatchmakingMethod::Party{}, MatchmakingProtocol::MessageTypes{} };
    const OnlinePushRelayEntry kMatchmakingPartyInviteRelay{ "Matchmaking.PartyInvite", MatchmakingMethod::PartyInvited{}, MatchmakingProtocol::MessageTypes{} };
    const OnlinePushRelayEntry kMatchmakingLobbyRelay{ "Matchmaking.Lobby", MatchmakingMethod::Lobby{}, MatchmakingProtocol::MessageTypes{} };
    const OnlinePushRelayEntry kMatchmakingMatchRelay{ "Matchmaking.Match", MatchmakingMethod::Match{}, MatchmakingProtocol::MessageTypes{} };
} // namespace sw

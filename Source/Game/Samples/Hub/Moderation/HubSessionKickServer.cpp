#include "pch.h"

#include "Game/Samples/Hub/Moderation/HubSessionKickServer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Time/Duration.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"

namespace sw
{
    namespace
    {
        struct HubSessionKickServerInternal
        {
            static constexpr Duration kKickFlush = Duration::fromSeconds( 2 ); ///< 사유가 닿기를 기다리는 시간
        };
    } // namespace

    HubSessionKickServer::HubSessionKickServer()
        : _ballot{}
        , _listMember{}
        , _mapBannedToReason{}
        , _writer{}
        , _handlerSubscription{}
        , _ownerCheck{}
        , _pPeers{ nullptr }
        , _minVoteCount{ 0 }
        , _maxBanCount{ 0 }
    {
    }

    bool HubSessionKickServer::open( INetPeers& peers, NetMessageRouter& router, int32 minVoteCount, int32 maxBanCount )
    {
        close();
        if ( minVoteCount <= 0 )
            return true;
        _handlerSubscription = router.registerHandler( this );
        if ( _handlerSubscription.isActive() == false )
        {
            SW_LOG_ERROR_ID( "HubKick.HandlerTaken", "[HubKick] the session kick message range is taken by another handler - players cannot be removed from this session" );
            return false;
        }
        _pPeers       = &peers;
        _minVoteCount = minVoteCount;
        _maxBanCount  = maxBanCount;
        return true;
    }

    void HubSessionKickServer::close()
    {
        _handlerSubscription.reset();
        _listMember.clear();
        _mapBannedToReason.clear();
        _ballot = VoteKickState{};
        _pPeers = nullptr;
    }

    bool HubSessionKickServer::accept( int32 connectionID, AccountID accountID )
    {
        if ( _pPeers == nullptr || accountID == kInvalidAccountID )
            return true;
        const auto bannedIt = _mapBannedToReason.find( accountID );
        if ( bannedIt != _mapBannedToReason.end() && _ballot.isBanned( accountID ) )
        {
            SW_LOG_INFO_ID( "HubKick.RejoinRefused", "[HubKick] account %# was removed from this session - connection %# is refused", accountID, connectionID );
            sendKicked( connectionID, bannedIt->second );
            _pPeers->disconnect( connectionID, NetLinger::waitUpTo( HubSessionKickServerInternal::kKickFlush ) );
            return false;
        }
        leave( connectionID ); // 같은 연결을 두 번 들이지 않는다
        _listMember.push_back( Member{ accountID, connectionID } );
        sendRoster();
        return true;
    }

    const HubSessionKickServer::Member* HubSessionKickServer::findMember( int32 connectionID ) const
    {
        return VectorUtil::findBy<&Member::_connectionID>( _listMember, connectionID );
    }

    void HubSessionKickServer::leave( int32 connectionID )
    {
        const Member* const pMember = findMember( connectionID );
        if ( pMember == nullptr )
            return;
        const AccountID accountID = pMember->_accountID;
        (void)VectorUtil::removeSingleBy<&Member::_connectionID>( _listMember, connectionID );
        _ballot.removeVote( accountID );
        if ( _listMember.empty() )
        {
            _ballot = VoteKickState{};
            _mapBannedToReason.clear();
            return;
        }
        sendRoster();
    }

    NetHandleResult HubSessionKickServer::receive( NetMessageKey<HubKickRequestMessage>, const NetMessageContext& context, const HubKickRequestBody& body )
    {
        const Member* const pVoter       = findMember( context._connectionID );
        const bool          bKnownReason = body._reason != KickReason::None && body._reason < KickReason::Count;
        if ( pVoter == nullptr || bKnownReason == false )
            return NetHandleResult::Handled; // 멤버가 아니거나 사유가 없다
        const AccountID     voterID = pVoter->_accountID;
        const Member* const pTarget = VectorUtil::findBy<&Member::_accountID>( _listMember, body._targetID );
        if ( pTarget == nullptr || body._targetID == voterID )
            return NetHandleResult::Handled;
        const bool bOwner = _ownerCheck.isBound() && _ownerCheck( voterID, body._targetID );
        if ( bOwner || _ballot.cast( voterID, body._targetID, getMemberCount() - 1, _minVoteCount ) )
            kick( pTarget->_connectionID, body._targetID, body._reason );
        return NetHandleResult::Handled;
    }

    void HubSessionKickServer::kick( int32 connectionID, AccountID accountID, KickReason reason )
    {
        _ballot.ban( accountID, _maxBanCount );
        _mapBannedToReason[accountID] = reason;
        // 상한에 밀려난 차단의 사유는 같이 버린다 — 비지 않는 방에서 표가 끝없이 늘지 않게.
        for ( auto reasonIt = _mapBannedToReason.begin(); reasonIt != _mapBannedToReason.end(); )
        {
            if ( _ballot.isBanned( reasonIt->first ) )
                ++reasonIt;
            else
                reasonIt = _mapBannedToReason.erase( reasonIt );
        }
        SW_LOG_INFO_ID( "HubKick.Removed", "[HubKick] account %# is removed from the session (reason %#)", accountID, static_cast<int32>( reason ) );
        sendKicked( connectionID, reason );
        _pPeers->disconnect( connectionID, NetLinger::waitUpTo( HubSessionKickServerInternal::kKickFlush ) );
        leave( connectionID ); // 사유를 비우는 동안 투표 · 명단에 남지 않는다. 뒤의 끊김 사건은 아무것도 하지 않는다
    }

    void HubSessionKickServer::sendKicked( int32 connectionID, KickReason reason )
    {
        if ( _writer.writeMessage<HubKickMessage::Table, HubKickKickedMessage>( HubKickedBody{ reason } ) )
            (void)_writer.send( *_pPeers, NetSendTarget::connection( connectionID ) );
    }

    void HubSessionKickServer::sendRoster()
    {
        for ( const Member& receiver : _listMember )
        {
            HubSessionRosterBody body;
            for ( const Member& member : _listMember )
            {
                const bool bListed = member._accountID != receiver._accountID && static_cast<int32>( body._listAccountID.size() ) < VoteKickState::kMaxVoteCount;
                if ( bListed )
                    body._listAccountID.push_back( member._accountID );
            }
            if ( _writer.writeMessage<HubKickMessage::Table, HubKickRosterMessage>( body ) )
                (void)_writer.send( *_pPeers, NetSendTarget::connection( receiver._connectionID ) );
        }
    }

    HubSessionKickClient::HubSessionKickClient()
        : _listMemberID{}
        , _writer{}
        , _handlerSubscription{}
        , _removedCount{ 0 }
        , _removedReason{ KickReason::None }
        , _bRemovalPending{ SW_FALSE }
    {
    }

    bool HubSessionKickClient::consumeRemoval()
    {
        const bool bPending = _bRemovalPending == SW_TRUE;
        _bRemovalPending    = SW_FALSE;
        return bPending;
    }

    void HubSessionKickClient::open( NetMessageRouter& router )
    {
        if ( _handlerSubscription.isActive() == false )
            _handlerSubscription = router.registerHandler( this );
    }

    bool HubSessionKickClient::request( INetPeers& peers, int32 memberIndex, KickReason reason )
    {
        if ( memberIndex < 0 || memberIndex >= getMemberCount() )
            return false;
        const HubKickRequestBody body{ _listMemberID[static_cast<size_t>( memberIndex )], reason };
        return _writer.writeMessage<HubKickMessage::Table, HubKickRequestMessage>( body ) && _writer.send( peers, NetSendTarget::connection( 0 ) ) > 0;
    }

    NetHandleResult HubSessionKickClient::receive( NetMessageKey<HubKickKickedMessage>, const NetMessageContext& /*context*/, const HubKickedBody& body )
    {
        _removedReason = body._reason;
        ++_removedCount;
        _bRemovalPending = SW_TRUE;
        _listMemberID.clear();
        SW_LOG_INFO_ID( "HubKick.RemovedByServer", "[HubKick] the server removed this player from the session (reason %#)", static_cast<int32>( body._reason ) );
        return NetHandleResult::Handled;
    }

    NetHandleResult HubSessionKickClient::receive( NetMessageKey<HubKickRosterMessage>, const NetMessageContext& /*context*/, const HubSessionRosterBody& body )
    {
        _listMemberID    = body._listAccountID;
        _bRemovalPending = SW_FALSE; // 명단을 받았다 = 세션에 들어 있다. 앞 내보내기가 다음 끊김에 남지 않는다
        return NetHandleResult::Handled;
    }
} // namespace sw

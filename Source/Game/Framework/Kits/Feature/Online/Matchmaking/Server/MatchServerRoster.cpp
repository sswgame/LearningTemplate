#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchServerRoster.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchQueueLogic.h"
#include "Game/Framework/Runtime/Online/Bus/MixedBuildCodec.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheRecordTable.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    MatchServerRoster::MatchServerRoster()
        : _mutex{}
        , _mapAccountToExpires{}
        , _bReadRequested{ SW_FALSE }
        , _mapRecordToExpires{}
        , _mapAccountToSeat{}
        , _pRouter{ nullptr }
        , _replyOwner{}
        , _serverID{ 0 }
        , _bListPending{ SW_FALSE }
        , _nextListRead{}
        , _now{}
        , _seatCapacity{ 0 }
    {
    }

    MatchServerRoster::~MatchServerRoster()
    {
        shutdown();
    }

    void MatchServerRoster::initialize( uint64 serverID, int32 seatCapacity, const MatchServerRosterSettings& policy )
    {
        _serverID     = serverID;
        _policy       = policy;
        _seatCapacity = seatCapacity;
    }

    void MatchServerRoster::setPlayerCapacity( int32 seatCapacity )
    {
        _seatCapacity = seatCapacity;
        trimToCapacity();
    }

    void MatchServerRoster::startReading( CacheStoreRouter* pRouter )
    {
        SW_ASSERT( pRouter != nullptr );
        _pRouter    = pRouter;
        _replyOwner = pRouter->createReplySubscription();
    }

    void MatchServerRoster::shutdown()
    {
        _replyOwner.reset(); // 기다리던 답이 이 객체를 부르지 않게 지운다
        _mapRecordToExpires.clear();
        _mapAccountToSeat.clear();
        _bListPending = SW_FALSE;
        _pRouter      = nullptr;
    }

    string MatchServerRoster::getAssignTopic() const
    {
        return MatchQueueLogic::makeAssignTopic( _serverID );
    }

    bool MatchServerRoster::handleAssign( const ServerBus& bus, const ServerBusMessage& message, UnixMilliseconds now )
    {
        MatchFormed match;
        if ( MatchQueueBus::kAssignTopic.read( bus, message, match ) != ServerBusReadResult::Read )
            return false; // 읽기가 (타입, 결과, 버전)마다 한 번 오류 로그와 카운터를 남겼다
        acceptMatch( match, now + _policy._expectTTL );
        return true;
    }

    void MatchServerRoster::acceptMatch( const MatchFormed& match, UnixMilliseconds expires )
    {
        vector<AccountID> listAccepted;
        for ( size_t team = 0; team < match._listTeam.size(); ++team )
        {
            for ( const MatchMember& member : match._listTeam[team]._listMember )
            {
                uint64 ticketID = 0;
                for ( const MatchTicket& ticket : match._listTicket )
                {
                    if ( VectorUtil::containsBy<&MatchMember::_accountID>( ticket._listMember, member._accountID ) )
                        ticketID = ticket._ticketID;
                }
                MatchPlayerSlot& seat = _mapAccountToSeat[member._accountID]; // 백필 기록도 같은 경기 id · 팀 수를 싣는다
                if ( match._placed < seat._placed )
                    continue; // 늦게 읽은 옛 명단이다(목록은 새 기록부터 나온다) — 받는지는 새 자리가 정했다
                if ( seat._matchID != match._matchID || seat._ticketID != ticketID )
                    seat._bTaken = SW_FALSE; // 새 자리다
                if ( match._listSetting.empty() == false || seat._matchID != match._matchID )
                    seat._listSetting = match._listSetting; // 백필 명단은 방 설정을 싣지 않는다
                seat._modeID        = match._modeID;
                seat._matchID       = match._matchID;
                seat._ticketID      = ticketID;
                seat._ownerID       = match._ownerID;
                seat._expires       = seat._expires > expires ? seat._expires : expires;
                seat._placed        = match._placed;
                seat._team          = static_cast<int32>( team );
                seat._teamCount     = static_cast<int32>( match._listTeam.size() );
                seat._averageRating = match._averageRating;
                if ( seat._bTaken == SW_FALSE )
                    listAccepted.push_back( member._accountID ); // 꺼낸 자리의 명단이 다시 와도(버스 · 기록) 나간 사람을 되살리지 않는다
            }
        }
        {
            ScopedLock<mutex> lock{ _mutex };
            for ( const AccountID accountID : listAccepted )
            {
                UnixMilliseconds& acceptedUntil = _mapAccountToExpires[accountID];
                acceptedUntil                   = acceptedUntil > expires ? acceptedUntil : expires;
            }
        }
        trimToCapacity();
    }

    void MatchServerRoster::trimToCapacity()
    {
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _mutex };
        while ( static_cast<int32>( _mapAccountToExpires.size() ) > _seatCapacity )
        {
            const MatchPlayerSlot* pOldest      = nullptr;
            bool                   bSingleMatch = true;
            for ( const auto& seatEntry : _mapAccountToSeat )
            {
                if ( _mapAccountToExpires.count( seatEntry.first ) == 0 )
                    continue;
                const MatchPlayerSlot& seat   = seatEntry.second;
                const bool             bOlder = pOldest == nullptr || seat._placed < pOldest->_placed || ( seat._placed == pOldest->_placed && seat._matchID < pOldest->_matchID );
                if ( pOldest != nullptr && pOldest->_matchID != seat._matchID )
                    bSingleMatch = false;
                if ( bOlder )
                    pOldest = &seat;
            }
            if ( bSingleMatch )
            {
                SW_LOG_WARNING_ID( "MatchServerRoster.MatchOverCapacity", "MatchServerRoster: a match has %# players but this server takes %# - the mode does not fit the map",
                                   static_cast<uint32>( _mapAccountToExpires.size() ), _seatCapacity );
                return;
            }
            const uint64 droppedMatchID = pOldest->_matchID;
            for ( const auto& seatEntry : _mapAccountToSeat )
            {
                if ( seatEntry.second._matchID == droppedMatchID )
                    _mapAccountToExpires.erase( seatEntry.first );
            }
            SW_LOG_INFO_ID( "MatchServerRoster.OlderMatchDropped", "MatchServerRoster: match %# gave its seats to a newer match - its players are no longer accepted", droppedMatchID );
        }
    }

    int32 MatchServerRoster::getSeatCount( uint64 matchID ) const
    {
        return ContainerUtil::countIf( _mapAccountToSeat, [this, matchID]( const auto& seatEntry )
        {
            const MatchPlayerSlot& seat = seatEntry.second;
            return seat._matchID == matchID && seat._bTaken == SW_FALSE && seat._expires > _now;
        } );
    }

    const MatchPlayerSlot* MatchServerRoster::findSeat( AccountID accountID ) const
    {
        const auto seatIt = _mapAccountToSeat.find( accountID );
        return seatIt == _mapAccountToSeat.end() ? nullptr : &seatIt->second;
    }

    bool MatchServerRoster::isMatchOwner( AccountID callerID, AccountID targetID ) const
    {
        const MatchPlayerSlot* const pCaller = findSeat( callerID );
        const MatchPlayerSlot* const pTarget = findSeat( targetID );
        const bool                   bNoSeat = pCaller == nullptr || pTarget == nullptr || pCaller->_bTaken != SW_FALSE;
        if ( bNoSeat )
            return false;
        // 방장은 요청자의 자리에서 읽는다 — 백필로 채운 사람의 자리는 방장을 싣지 않는다
        return pCaller->_ownerID == callerID && pCaller->_matchID == pTarget->_matchID;
    }

    bool MatchServerRoster::takeSeat( AccountID accountID, MatchPlayerSlot& outSeat )
    {
        const auto seatIt  = _mapAccountToSeat.find( accountID );
        const bool bNoSeat = seatIt == _mapAccountToSeat.end() || seatIt->second._expires <= _now || seatIt->second._bTaken != SW_FALSE;
        if ( bNoSeat )
            return false;
        seatIt->second._bTaken = SW_TRUE; // 지우지 않고 표시한다 — 지우면 뒤에 온 같은 명단이 자리를 되살린다
        outSeat                = seatIt->second;
        ScopedLock<mutex> lock{ _mutex };
        _mapAccountToExpires.erase( accountID ); // 자리의 주인은 이제 채우는 사람이다 — 나간 사람이 되돌아와 자리 없는 접속이 되지 않게 한다
        return true;
    }

    void MatchServerRoster::update( UnixMilliseconds now )
    {
        _now                      = now;
        bool       bReadRequested = false;
        const auto isExpired      = [now]( const auto& entry )
        { return now >= entry.second; };
        {
            ScopedLock<mutex> lock{ _mutex };
            bReadRequested = _bReadRequested != SW_FALSE;
            ContainerUtil::removeIf( _mapAccountToExpires, isExpired );
        }
        ContainerUtil::removeIf( _mapAccountToSeat, [now]( const auto& entry )
        { return now >= entry.second._expires; } );
        ContainerUtil::removeIf( _mapRecordToExpires, isExpired );
        const bool bCannotRead = _pRouter == nullptr || _bListPending != SW_FALSE;
        const bool bReadDue    = ServicePeriodicJob::isPeriodDue( _now, _nextListRead, _policy._recordRefresh ) || bReadRequested;
        if ( bCannotRead || bReadDue == false )
            return;
        {
            ScopedLock<mutex> lock{ _mutex };
            _bReadRequested = SW_FALSE; // 이 읽기가 지금까지의 요청을 덮는다
        }
        _nextListRead = _now + _policy._recordRefresh;
        _bListPending = SW_TRUE;
        _pRouter->submit( CacheRequest::makeScoreRange( MatchQueueLogic::MatchListKey{ _serverID }.view(), 0, _policy._maxRecordCount ), _replyOwner, [this]( const CacheReply& reply )
        { onListReply( reply ); } );
    }

    void MatchServerRoster::onListReply( const CacheReply& reply )
    {
        _bListPending = SW_FALSE;
        if ( reply._result != ServiceStoreResult::Ok )
            return; // 목록이 없거나(배정이 없다) 캐시에 닿지 못했다. 다음 주기에 다시 읽는다
        const MatchQueueLogic::MatchListKey listKey{ _serverID };
        for ( const CacheScoredMember& member : reply._listMember )
        {
            if ( member._score <= _now.count() )
            {
                _pRouter->submit( CacheRequest::makeScoreRemove( listKey.view(), member._member ) ); // 끝난 경기이다. 기록은 수명으로 이미 사라졌다
                continue;
            }
            if ( _mapRecordToExpires.try_emplace( member._member, UnixMilliseconds{ member._score } ).second == false )
                continue;
            _pRouter->submit( CacheRequest::makeGet( MatchQueueLogic::MatchRecordKey{ _serverID, member._member }.view() ), _replyOwner, [this, recordName = member._member]( const CacheReply& recordReply )
            { onRecordReply( recordName, recordReply ); } );
        }
    }

    void MatchServerRoster::onRecordReply( const string& recordName, const CacheReply& reply )
    {
        const auto recordIt = _mapRecordToExpires.find( recordName );
        if ( recordIt == _mapRecordToExpires.end() )
            return; // 읽는 사이에 시한이 지났다
        if ( reply._result == ServiceStoreResult::Unavailable )
        {
            _mapRecordToExpires.erase( recordIt ); // 다음 주기에 다시 읽는다
            return;
        }
        if ( reply._result != ServiceStoreResult::Ok )
            return; // 수명이 다한 기록이다. 끝나는 시각까지 다시 읽지 않는다
        MatchFormed match;
        if ( CacheRecordTable<MatchFormed>{}.decode( reply, match ) == false )
        {
            SW_LOG_WARNING_ID( "MatchServerRoster.MatchRecordUnreadable", "MatchServerRoster: match record '%#' could not be read (other build or corrupt) - its players are refused", recordName );
            return;
        }
        acceptMatch( match, recordIt->second );
    }

    bool MatchServerRoster::isAccepted( AccountID accountID ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        const bool        bAccepted = _mapAccountToExpires.find( accountID ) != _mapAccountToExpires.end();
        if ( bAccepted == false )
            _bReadRequested = SW_TRUE; // 한 틱에 목록 읽기 하나뿐이다(기다리는 읽기가 있으면 더 내지 않는다)
        return bAccepted;
    }

    int32 MatchServerRoster::getExpectedCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return static_cast<int32>( _mapAccountToExpires.size() );
    }
} // namespace sw

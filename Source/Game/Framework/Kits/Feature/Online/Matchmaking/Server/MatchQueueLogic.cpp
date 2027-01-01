#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchQueueLogic.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/SecureRandom.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchSanctionSource.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/PartyLobbyLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/IAccountStatSource.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ILiveEventQuery.h"
#include "Game/Framework/Runtime/Online/Bus/MixedBuildCodec.h"
#include "Game/Framework/Runtime/Online/Bus/ServerBusTopic.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheRecordTable.h"
#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Directory/ServerRecord.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServicePeriodicJob.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    /** @brief 파티 찾기를 기다리는 빠지기입니다. 이 서버에 티켓이 없는 계정의 파티 기록 티켓을 풀려고 읽습니다. */
    struct MatchQueueLogic::LeaveRequest
    {
        AccountID _accountID{ kInvalidAccountID };
        uint64    _requestTag{ 0 };
    };

    /** @brief 명단 기록 쓰기를 기다리는 배정입니다. */
    struct MatchQueueLogic::PendingPlacement
    {
        MatchFormed             _match{};
        vector<PendingDelivery> _listDelivery{};
        string                  _recordName{};  ///< 경기 id 16진이다. 백필은 뒤에 `.<티켓 id 16진>` 이 붙는다
        uint64                  _serverID{ 0 }; ///< 배정한 게임 서버이다
        uint64                  _lobbyID{ 0 };  ///< 로비 경기이면 쓰기가 질 때 로비를 다시 연다. 0 이면 로비가 아니다
        UnixMilliseconds        _expires{};
    };

    namespace
    {
        constexpr int32 kMatchQueueIDShift = 32; ///< 티켓 · 경기 id 의 위 32 비트가 낸 서버 id 이다

        /** @struct MatchQueueLogicInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct MatchQueueLogicInternal
        {
            static string makeResultTopic( uint64 serverID )
            {
                return MatchQueueLogic::kResultTopic.makeTopic( ServiceKeyUtil::makeHex64( serverID ) );
            }

            static string makeOriginCancelTopic( uint64 serverID )
            {
                return MatchQueueLogic::kOriginCancelTopic.makeTopic( ServiceKeyUtil::makeHex64( serverID ) );
            }
        };
    } // namespace

    MatchQueueLogic::MatchQueueLogic()
        : _listModeID{}
        , _mapModeState{}
        , _mapLocalTicket{}
        , _ticketTimeoutQueue{}
        , _cancelWaitQueue{}
        , _mapAccountToTicket{}
        , _leaveLookupTable{}
        , _joinLookupTable{}
        , _banCheckTable{}
        , _ratingWaitTable{}
        , _reservationTable{}
        , _mapDroppedTicketToParty{}
        , _completionBuffer{}
        , _notificationBuffer{}
        , _topicBuffer{}
        , _dependencies{}
        , _lookupTagAllocator{}
        , _now{}
        , _sequence{ 0 }
    {
    }

    MatchQueueLogic::~MatchQueueLogic()
    {
        shutdown();
    }

    string MatchQueueLogic::makeAssignTopic( uint64 serverID )
    {
        return MatchQueueLogic::kAssignTopic.makeTopic( ServiceKeyUtil::makeHex64( serverID ) );
    }

    void MatchQueueLogic::storeMatchRecord( PendingPlacement placement, MatchFormed match, string recordName, uint64 serverID, UnixMilliseconds now )
    {
        placement._match          = std::move( match );
        placement._match._placed  = now;
        placement._recordName     = std::move( recordName );
        placement._serverID       = serverID;
        const MatchModeDef* pMode = findMode( placement._match._modeID );
        SW_ASSERT( pMode != nullptr ); // 배정은 등록한 모드만 한다(로비 · 백필도 모드 상태를 찾은 뒤에 온다)
        CacheValue value;
        if ( pMode == nullptr || CacheRecordTable<MatchFormed>{}.tryMakeValue( placement._match, value ) == false )
        {
            failPlacement( placement ); // encode 가 오류 로그를 남겼다
            return;
        }
        const Duration ttl       = pMode->_matchTimeLimit;
        placement._expires       = placement._match._placed + ttl;
        const CacheRequest write = CacheRequest::makeSet( MatchRecordKey{ placement._serverID, placement._recordName }.view(), std::move( value ), ttl );
        _dependencies._pRouter->submit( write, _replyOwner, [this, placement = std::move( placement )]( const CacheReply& reply ) mutable
        {
            if ( reply._result == ServiceStoreResult::Ok )
                listMatchRecord( std::move( placement ) );
            else
                failPlacement( placement );
        } );
    }

    void MatchQueueLogic::listMatchRecord( PendingPlacement placement )
    {
        // 목록에 올라야 게임 서버가 기록을 찾는다. 목록 쓰기의 답까지 본 뒤에 Found 를 낸다
        const CacheRequest write = CacheRequest::makeScoreSet( MatchListKey{ placement._serverID }.view(), placement._recordName, placement._expires.count() );
        _dependencies._pRouter->submit( write, _replyOwner, [this, placement = std::move( placement )]( const CacheReply& reply )
        {
            if ( reply._result == ServiceStoreResult::Ok )
                completePlacement( placement );
            else
                failPlacement( placement ); // 남은 기록은 게임 서버가 찾지 못한 채 수명으로 사라진다
        } );
    }

    void MatchQueueLogic::completePlacement( const PendingPlacement& placement )
    {
        const MatchModeDef* pMode = findMode( placement._match._modeID );
        if ( pMode != nullptr )
            _dependencies._pRouter->submit( CacheRequest::makeExpire( MatchListKey{ placement._serverID }.view(), pMode->_matchTimeLimit ) );        // 목록은 마지막 기록과 함께 사라진다. 지난 멤버는 게임 서버가 지운다
        if ( _dependencies._pBus != nullptr )                                                                                                        // 빠른 길이다. 잃어도 게임 서버가 기록을 읽는다
            (void)MatchQueueLogic::kAssignTopic.publish( *_dependencies._pBus, ServiceKeyUtil::makeHex64( placement._serverID ), placement._match ); // 실패는 발행이 로그에 남겼다
        for ( const PendingDelivery& delivery : placement._listDelivery )
        {
            deliverPending( delivery );
        }
    }

    void MatchQueueLogic::failPlacement( const PendingPlacement& placement )
    {
        SW_LOG_WARNING_ID( "MatchQueueLogic.MatchRecordWriteFailed", "MatchQueue: match record '%#' for server %# could not be written - %# result(s) end as NoServer", placement._recordName,
                           placement._serverID, placement._listDelivery.size() );
        for ( const PendingDelivery& delivery : placement._listDelivery )
        {
            PendingDelivery failed       = delivery;
            failed._assignment._result   = MatchQueueResult::NoServer;
            failed._assignment._serverID = 0;
            failed._assignment._port     = 0;
            failed._assignment._address.clear();
            deliverPending( failed );
        }
        if ( placement._lobbyID != 0 && _dependencies._pPartyLobby != nullptr )
            _dependencies._pPartyLobby->reopenLobby( placement._lobbyID ); // 다시 시작할 수 있게 한다
    }

    void MatchQueueLogic::deliverPending( const PendingDelivery& delivery )
    {
        if ( delivery._recipientID != kInvalidAccountID )
        {
            _notificationBuffer.push( MatchQueueNotification{ delivery._assignment, delivery._recipientID } );
            return;
        }
        deliverToTicket( delivery._originServerID, delivery._assignment );
    }

    bool MatchQueueLogic::initialize( const Dependencies& dependencies, const vector<MatchModeDef>& listMode )
    {
        SW_ASSERT( dependencies._pRouter != nullptr );
        if ( dependencies._cancelConfirmWait <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "MatchQueueLogic.MatchQueueNoCancelWait", "MatchQueue: the cancel confirmation wait is missing (_cancelConfirmWait in the matchmaking settings)" );
            return false;
        }
        // 연장 주기가 임대 수명 이상이면 권한 서버가 살아 있어도 임대가 끊겨 권한이 서버 사이를 오간다.
        if ( dependencies._policy._leaseRenew <= Duration::zero() || dependencies._policy._leaseRenew >= dependencies._policy._leaseTTL )
        {
            SW_LOG_ERROR_ID( "MatchQueueLogic.MatchQueueLeaseTimes", "MatchQueue: the lease renew period %# ms must be positive and shorter than the lease lifetime %# ms (_queue in the matchmaking settings)",
                             dependencies._policy._leaseRenew.toMilliseconds(), dependencies._policy._leaseTTL.toMilliseconds() );
            return false;
        }
        if ( dependencies._seatReservationTTL <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "MatchQueueLogic.MatchQueueNoSeatReservation", "MatchQueue: the seat reservation window is missing (_seatReservation in the online config)" );
            return false;
        }
        if ( dependencies._pMatchSanction == nullptr )
        {
            SW_LOG_ERROR_ID( "MatchQueueLogic.MatchQueueNoSanctionSource", "MatchQueue: the match sanction source is missing (sanctioned accounts would queue)" );
            return false;
        }
        for ( const MatchModeDef& mode : listMode )
        {
            if ( mode._ratingStat.empty() == false && dependencies._pStatSource == nullptr )
            {
                SW_LOG_ERROR_ID( "MatchQueueLogic.MatchQueueModeRatedStat", "MatchQueue: mode '%#' is rated by stat '%#' but no stat source is assembled (the leaderboard kit provides it)", mode._modeID,
                                 mode._ratingStat );
                return false;
            }
        }
        _dependencies = dependencies;
        _replyOwner   = dependencies._pRouter != nullptr ? dependencies._pRouter->createReplySubscription() : Subscription{};
        _sequence     = static_cast<uint32>( SecureRandom::nextUint64() ); // 순번은 난수에서 시작한다 — 0 에서 시작하면 재시작 뒤 캐시에 살아 있는 옛 기록(파티 30 분 · 로비 2 시간 · 티켓)과 id 가 겹친다(감사 O-7). 32 비트 순번이 한 바퀴 돌 때까지 겹치지 않는다
        _listModeID.clear();
        for ( const MatchModeDef& mode : listMode )
        {
            Matchmaker maker;
            if ( maker.initialize( mode ) == false )
                continue; // 어긴 규칙(id · 범위 · 시작 인원)은 `Matchmaker` 가 오류를 남겼다. 맞춰 돌리지 않고 이 모드를 등록하지 않는다
            if ( findModeState( mode._modeID ) != nullptr )
            {
                SW_LOG_ERROR_ID( "MatchQueueLogic.MatchQueueModeIdTwice", "MatchQueue: mode id '%#' is defined twice - the later one is skipped", mode._modeID );
                continue;
            }
            _listModeID.push_back( mode._modeID );
            ModeState& state = _mapModeState[mode._modeID]; // 모드 정의의 정본은 매처가 든 것 하나다(`findMode`)
            state._maker     = std::move( maker );
            state._reader    = make_unique<ServerDirectoryReader>();
            state._reader->initialize( dependencies._pRouter, mode._serverType, dependencies._policy._registryRefreshPeriod, dependencies._seatReservationTTL );
            if ( dependencies._pBus == nullptr )
                state._bAuthority = SW_TRUE; // 서버가 한 대이므로 항상 권한을 가진다
        }
        if ( dependencies._pBus != nullptr )
        {
            _topicBuffer.push( ServerBusTopicChange{ MatchQueueLogicInternal::makeResultTopic( dependencies._serverID ), SW_TRUE } );
            _topicBuffer.push( ServerBusTopicChange{ MatchQueueLogicInternal::makeOriginCancelTopic( dependencies._serverID ), SW_TRUE } );
        }
        return true;
    }

    void MatchQueueLogic::shutdown()
    {
        _replyOwner.reset(); // 기다리던 임대 · 기록 쓰기의 답을 버린다. 기다리던 배정은 결과 없이 끝나고 티켓을 낸 서버의 시한이 Timeout 을 알린다
        for ( auto& [modeID, state] : _mapModeState )
        {
            if ( state._reader != nullptr )
                state._reader->shutdown();
        }
        _mapModeState.clear();
        _leaveLookupTable.discardAll();
        _joinLookupTable.clear();
        _banCheckTable.clear();    // 늦게 온 확인 답은 태그를 찾지 못하고 버려진다
        _ratingWaitTable.clear();  // 통계 창은 내리지 않는다 — 먼저 내려갔을 수 있고, 내려갈 때 메모리를 비운다
        _reservationTable.clear(); // 늦게 온 잡기 답은 찾지 못하고 버려진다. 기록의 티켓은 멤버가 빠지기로 푼다(`applyLeaveParty`)
        _mapDroppedTicketToParty.clear();
        _dependencies._pRouter = nullptr;
        _dependencies._pBus    = nullptr;
    }

    uint64 MatchQueueLogic::allocateID()
    {
        return ( _dependencies._serverID << kMatchQueueIDShift ) | ++_sequence;
    }

    bool MatchQueueLogic::hasMode( string_view modeID ) const
    {
        return findMode( modeID ) != nullptr;
    }

    MatchmakingServiceResult MatchQueueLogic::validateLobby( const LobbySnapshot& lobby ) const
    {
        const MatchModeDef* pMode = findMode( lobby._modeID );
        if ( pMode == nullptr )
            return MatchmakingResult::UnknownMode;
        if ( lobby._maxMemberCount > pMode->computeMatchCapacity() )
            return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest );
        // 방 설정은 클라이언트가 보낸 값이다 — 모드가 선언한 규칙의 범위 안 정수만 받고 모르는 키 · 겹친 키는 거절한다.
        if ( lobby._listSetting.size() > pMode->_listRoomRuleDef.size() )
            return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest ); // 선언한 규칙보다 많으면 모르는 키나 겹친 키가 있다
        for ( size_t index = 0; index < lobby._listSetting.size(); ++index )
        {
            const LobbySetting& setting = lobby._listSetting[index];
            bool                bAccepted{ false };
            for ( const ContentRuleDef& rule : pMode->_listRoomRuleDef )
            {
                if ( rule._id.view() != setting._key )
                    continue; // 받은 글은 이름 표(hashed_string)에 넣지 않고 견준다
                int32 value = 0;
                bAccepted   = StringUtil::parseInt( setting._value, value ) && rule._minValue <= value && value <= rule._maxValue;
                break;
            }
            for ( size_t other = 0; other < index; ++other )
            {
                bAccepted = bAccepted && lobby._listSetting[other]._key != setting._key;
            }
            if ( bAccepted == false )
                return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest );
        }
        return MatchmakingResult::Ok;
    }

    void MatchQueueLogic::applyModeRules( LobbySnapshot& inoutLobby ) const
    {
        const MatchModeDef* pMode       = findMode( inoutLobby._modeID );
        inoutLobby._minStartMemberCount = pMode != nullptr ? pMode->_minStartMemberCount : PartyLobbyLimit::kMinLobbySize; // 모르는 모드는 `validateLobby` 가 거절했다
    }

    MatchQueueLogic::ModeState* MatchQueueLogic::editModeState( string_view modeID )
    {
        const auto stateIt = ContainerUtil::find( _mapModeState, modeID );
        return stateIt == _mapModeState.end() ? nullptr : &stateIt->second;
    }

    const MatchQueueLogic::ModeState* MatchQueueLogic::findModeState( string_view modeID ) const
    {
        const auto stateIt = ContainerUtil::find( _mapModeState, modeID );
        return stateIt == _mapModeState.end() ? nullptr : &stateIt->second;
    }

    const MatchModeDef* MatchQueueLogic::findMode( string_view modeID ) const
    {
        const ModeState* const pState = findModeState( modeID );
        return pState != nullptr ? &pState->_maker.getDefinition() : nullptr;
    }

    bool MatchQueueLogic::isAuthority( string_view modeID ) const
    {
        const ModeState* const pState = findModeState( modeID );
        return pState != nullptr && pState->_bAuthority != SW_FALSE;
    }

    bool MatchQueueLogic::tryGetRating( AccountID accountID, const MatchModeDef& mode, int32& outRating ) const
    {
        outRating = mode._initialRating;
        if ( mode._ratingStat.empty() )
            return true; // 실력을 보지 않는 모드이다
        int64                         value  = 0;
        const AccountStatLookupResult lookup = _dependencies._pStatSource->findStat( accountID, mode._ratingStat, value );
        if ( lookup == AccountStatLookupResult::NotLoaded )
            return false;
        if ( lookup == AccountStatLookupResult::Found )
            outRating = static_cast<int32>( MathUtil::clamp<int64>( value, INT32_MIN, INT32_MAX ) );
        return true;
    }

    void MatchQueueLogic::update( UnixMilliseconds now )
    {
        if ( _dependencies._pRouter == nullptr )
            return;
        for ( auto& [modeID, state] : _mapModeState )
        {
            if ( _dependencies._pBus != nullptr )
                updateLease( modeID, state, now );
            placeUnplacedLobbies( state, now ); // 로비 배정은 권한이 없어도 서버를 고른다. 여기서 청한 다시 읽기는 아래 `update` 가 이 틱에 시작한다
            state._reader->update( now );
            if ( state._bAuthority != SW_FALSE )
                placeMatches( state, now );
        }
        updateRatingWaits( now );
        _now = now;
        expireLocalTickets( now );
    }

    void MatchQueueLogic::expireLocalTickets( UnixMilliseconds now )
    {
        // 권한이 넘어가서 티켓을 잃었으면 결과가 오지 않는다. 두 시한이 함께 됐으면 Timeout 이 먼저다(끝난 티켓은 빠지기 큐에서도 빠진다)
        vector<uint64> listTimedOut;
        _ticketTimeoutQueue.takeDue( now, listTimedOut );
        for ( const uint64 ticketID : listTimedOut )
        {
            expireLocalTicket( ticketID, MatchQueueResult::Timeout );
        }
        // 빠지기의 확인 답이 시한 안에 오지 않으면(권한 서버가 없다) 빠진 것으로 끝낸다
        vector<uint64> listCancelled;
        _cancelWaitQueue.takeDue( now, listCancelled );
        for ( const uint64 ticketID : listCancelled )
        {
            expireLocalTicket( ticketID, MatchQueueResult::Cancelled );
        }
    }

    void MatchQueueLogic::expireLocalTicket( uint64 ticketID, MatchQueueResult result )
    {
        const auto ticketIt = _mapLocalTicket.find( ticketID );
        if ( ticketIt == _mapLocalTicket.end() )
            return;
        MatchAssignment assignment;
        assignment._ticketID = ticketID;
        assignment._modeID   = ticketIt->second._modeID;
        assignment._result   = result;
        notifyLocalTicket( ticketID, assignment );
    }

    void MatchQueueLogic::updateLease( const string& modeID, ModeState& state, UnixMilliseconds now )
    {
        if ( state._bLeasePending != SW_FALSE )
            return; // 응답을 기다린다
        const Duration leaseRenew = _dependencies._policy._leaseRenew;
        if ( state._bLeaseAttempted != SW_FALSE && ServicePeriodicJob::isPeriodDue( now, state._leaseAttempt + leaseRenew, leaseRenew ) == false )
            return;
        const Duration     leaseTTL  = _dependencies._policy._leaseTTL;
        const CacheValue   selfValue = CacheValue::makeID( _dependencies._serverID );
        const CacheRequest request   = state._bAuthority != SW_FALSE
                                         ? CacheRequest::makeCompareAndSet( LeaseKey{ modeID }.view(), selfValue, selfValue, leaseTTL )
                                         : CacheRequest::makeSet( LeaseKey{ modeID }.view(), selfValue, leaseTTL, CacheCondition::IfAbsent );
        state._leaseAttempt          = now;
        state._bLeaseAttempted       = SW_TRUE;
        state._bLeasePending         = SW_TRUE;
        _dependencies._pRouter->submit( request, _replyOwner, [this, modeID]( const CacheReply& reply )
        { onLeaseReply( modeID, reply ); } );
    }

    void MatchQueueLogic::onLeaseReply( const string& modeID, const CacheReply& reply )
    {
        ModeState* pState = editModeState( modeID );
        if ( pState == nullptr )
            return;
        pState->_bLeasePending = SW_FALSE;
        if ( reply._result == ServiceStoreResult::Unavailable || reply._result == ServiceStoreResult::Invalid )
            return; // 캐시에 문제가 있으므로 지금 상태로 두고 다음 주기에 다시 시도한다
        const bool bHold = reply._result == ServiceStoreResult::Ok;
        if ( bHold == ( pState->_bAuthority != SW_FALSE ) )
            return;
        pState->_bAuthority = bHold ? SW_TRUE : SW_FALSE;
        _topicBuffer.push( ServerBusTopicChange{ MatchQueueLogic::kQueueTopic.makeTopic( modeID ), static_cast<uint8>( bHold ? SW_TRUE : SW_FALSE ) } );
        _topicBuffer.push( ServerBusTopicChange{ MatchQueueLogic::kCancelTopic.makeTopic( modeID ), static_cast<uint8>( bHold ? SW_TRUE : SW_FALSE ) } );
        _topicBuffer.push( ServerBusTopicChange{ MatchQueueLogic::kBackfillTopic.makeTopic( modeID ), static_cast<uint8>( bHold ? SW_TRUE : SW_FALSE ) } );
        if ( bHold == false )
        {
            // 권한을 잃었으므로 매처를 비운다. 티켓은 새 권한 서버가 모르는 채 사라지며, 티켓을 낸 서버의 시한이 이를 알린다.
            pState->_maker.clearTickets();
            pState->_listUnplaced.clear();
        }
        SW_LOG_INFO_ID( "MatchQueueLogic.MatchQueueServerAuthorityMode", "MatchQueue: server %# %# authority for mode '%#'", _dependencies._serverID, bHold ? "took" : "lost", modeID );
    }

    void MatchQueueLogic::joinQueue( AccountID accountID, string_view modeID, string_view region, UnixMilliseconds now, uint64 requestTag )
    {
        if ( hasMode( modeID ) == false )
        {
            _completionBuffer.push( MatchQueueCompletion{ requestTag, 0, MatchmakingResult::UnknownMode } );
            return;
        }
        if ( ServerRecord::isValidName( region ) == false ) // 와이어에서 온 값이다. 서버 지역 이름이 될 수 없는 값은 어떤 서버에도 배정되지 않아 시한까지 기다리기만 한다
        {
            _completionBuffer.push( MatchQueueCompletion{ requestTag, 0, MatchmakingServiceResult::fail( OnlineError::kInvalidRequest ) } );
            return;
        }
        const MatchModeDef* const pMode      = findMode( modeID );
        const ILiveEventQuery*    pEvents    = _dependencies._pLiveEvents;
        const bool                bScheduled = pMode->_liveEvent.empty() == false;
        const bool                bHasSource = pEvents != nullptr;
        const bool                bEventOpen = bHasSource && pEvents->isLiveEventOpen( pMode->_liveEvent, accountID, now );
        if ( bScheduled && bEventOpen == false )
        {
            _completionBuffer.push( MatchQueueCompletion{ requestTag, 0, MatchmakingResult::ModeClosed } );
            return;
        }
        if ( _mapAccountToTicket.count( accountID ) != 0 || isJoinPending( accountID ) )
        {
            _completionBuffer.push( MatchQueueCompletion{ requestTag, 0, MatchmakingResult::AlreadyQueued } );
            return;
        }
        PendingJoin join;
        join._accountID  = accountID;
        join._modeID     = string( modeID );
        join._region     = string( region );
        join._requestTag = requestTag;
        join._now        = now;
        if ( _dependencies._pPartyLobby == nullptr )
        {
            requestMatchBan( join, vector<AccountID>{ accountID }, 0 );
            return;
        }
        // 파티장이면 파티 전체를 넣는다. 파티 기록을 읽은 뒤(onPartyFound)에 처리한다
        const uint64 lookupTag = _lookupTagAllocator.allocate();
        (void)_joinLookupTable.add( lookupTag, JoinWait{ std::move( join ), vector<AccountID>{ accountID }, 0 } ); // 태그는 방금 낸 번호다
        _dependencies._pPartyLobby->submitFindPartyOfAccount( accountID, lookupTag, SW_DELEGATE_METHOD( PartyLobbyLogic::PartyFoundDelegate, &MatchQueueLogic::onPartyFound, this ) );
    }

    void MatchQueueLogic::onPartyFound( uint64 lookupTag, MatchmakingServiceResult result, const PartySnapshot& party )
    {
        if ( const optional<JoinWait> wait = _joinLookupTable.take( lookupTag ) )
            applyJoinParty( wait->_join, result, party );
        else
            (void)_leaveLookupTable.answer( lookupTag, PartyLookup{ result, party } ); // 모르는 태그는 빠진 줄 서기의 늦은 답이다
    }

    void MatchQueueLogic::applyJoinParty( const PendingJoin& join, MatchmakingServiceResult result, const PartySnapshot& party )
    {
        if ( result == MatchmakingResult::NotInParty )
        {
            requestMatchBan( join, vector<AccountID>{ join._accountID }, 0 );
            return;
        }
        if ( result != MatchmakingResult::Ok )
        {
            _completionBuffer.push( MatchQueueCompletion{ join._requestTag, 0, result } );
            return;
        }
        if ( party.getLeaderID() != join._accountID )
        {
            _completionBuffer.push( MatchQueueCompletion{ join._requestTag, 0, MatchmakingResult::NotPartyLeader } );
            return;
        }
        bool bMemberQueued = party._queuedTicketID != 0;
        for ( const AccountID memberID : party._listMemberID )
        {
            bMemberQueued = bMemberQueued || _mapAccountToTicket.count( memberID ) != 0 || isJoinPending( memberID );
        }
        if ( bMemberQueued )
        {
            _completionBuffer.push( MatchQueueCompletion{ join._requestTag, 0, MatchmakingResult::AlreadyQueued } );
            return;
        }
        requestMatchBan( join, party._listMemberID, party._partyID );
    }

    void MatchQueueLogic::requestMatchBan( const PendingJoin& join, const vector<AccountID>& listAccount, uint64 partyID )
    {
        const uint64 checkTag = _lookupTagAllocator.allocate();
        (void)_banCheckTable.add( checkTag, JoinWait{ join, listAccount, partyID } ); // 답이 부른 자리에서 올 수 있어 먼저 넣는다. 태그는 방금 낸 번호다
        _dependencies._pMatchSanction->requestMatchBan( checkTag, listAccount, join._now,
                                                        SW_DELEGATE_METHOD( IMatchSanctionSource::ReadDelegate, &MatchQueueLogic::onMatchBanRead, this ) );
    }

    void MatchQueueLogic::onMatchBanRead( uint64 checkTag, MatchmakingServiceResult result )
    {
        const optional<JoinWait> wait = _banCheckTable.take( checkTag );
        if ( wait.has_value() == false )
            return; // 기다리는 동안 빠졌다
        if ( result == MatchmakingResult::Ok )
            prepareTicket( wait->_join, wait->_listAccount, wait->_partyID );
        else
            _completionBuffer.push( MatchQueueCompletion{ wait->_join._requestTag, 0, result } );
    }

    bool MatchQueueLogic::isJoinPending( AccountID accountID ) const
    {
        const bool bReading = _joinLookupTable.contains( accountID ) || _banCheckTable.contains( accountID );
        return bReading || _ratingWaitTable.contains( accountID ) || _reservationTable.contains( accountID );
    }

    bool MatchQueueLogic::isRatingLoaded( const MatchModeDef& mode, AccountID accountID ) const
    {
        int32 rating = 0;
        return tryGetRating( accountID, mode, rating );
    }

    void MatchQueueLogic::prepareTicket( const PendingJoin& join, const vector<AccountID>& listAccount, uint64 partyID )
    {
        const MatchModeDef* pMode = findMode( join._modeID );
        if ( pMode == nullptr )
        {
            _completionBuffer.push( MatchQueueCompletion{ join._requestTag, 0, MatchmakingResult::UnknownMode } );
            return;
        }
        const MatchModeDef& mode = *pMode;
        RatingWait          wait;
        for ( const AccountID accountID : listAccount )
        {
            if ( isRatingLoaded( mode, accountID ) == false )
                wait._listRetained.push_back( accountID );
        }
        if ( wait._listRetained.empty() || static_cast<int32>( listAccount.size() ) > mode._teamSize ) // 인원이 넘치면 기다릴 것 없이 `submitTicket` 이 거절한다
        {
            submitTicket( join, listAccount, partyID );
            return;
        }
        for ( const AccountID accountID : wait._listRetained )
        {
            _dependencies._pStatSource->retainStats( accountID );
        }
        wait._join        = join;
        wait._listAccount = listAccount;
        wait._partyID     = partyID;
        (void)_ratingWaitTable.add( _lookupTagAllocator.allocate(), std::move( wait ) ); // 열쇠는 방금 낸 번호다
    }

    void MatchQueueLogic::releaseRetained( const RatingWait& wait ) const
    {
        for ( const AccountID accountID : wait._listRetained )
        {
            _dependencies._pStatSource->releaseStats( accountID );
        }
    }

    void MatchQueueLogic::updateRatingWaits( UnixMilliseconds now )
    {
        const vector<RatingWait> listFinished = _ratingWaitTable.takeIf( [this, now]( const RatingWait& wait )
        {
            const MatchModeDef* pMode   = findMode( wait._join._modeID );
            bool                bLoaded = true;
            for ( const AccountID accountID : wait._listAccount )
            {
                bLoaded = bLoaded && ( pMode == nullptr || isRatingLoaded( *pMode, accountID ) ); // 모르는 모드는 기다리지 않고 `submitTicket` 이 거절한다
            }
            return bLoaded || now - wait._join._now >= _dependencies._policy._ratingWait;
        } );
        for ( const RatingWait& finished : listFinished )
        {
            submitTicket( finished._join, finished._listAccount, finished._partyID );
            releaseRetained( finished );
        }
    }

    void MatchQueueLogic::submitTicket( const PendingJoin& join, const vector<AccountID>& listAccount, uint64 partyID )
    {
        const MatchModeDef* pMode = findMode( join._modeID );
        if ( pMode == nullptr )
        {
            _completionBuffer.push( MatchQueueCompletion{ join._requestTag, 0, MatchmakingResult::UnknownMode } );
            return;
        }
        const MatchModeDef& mode = *pMode;
        MatchTicket         ticket;
        ticket._ticketID       = allocateID();
        ticket._region         = join._region;
        ticket._partyID        = partyID;
        ticket._originServerID = _dependencies._serverID;
        ticket._enqueued       = join._now;
        for ( const AccountID accountID : listAccount )
        {
            int32 rating = 0;
            if ( tryGetRating( accountID, mode, rating ) == false )
            {
                _completionBuffer.push( MatchQueueCompletion{ join._requestTag, 0, MatchmakingResult::RatingUnavailable } );
                return;
            }
            ticket._listMember.push_back( MatchMember{ accountID, rating } );
        }
        if ( static_cast<int32>( ticket._listMember.size() ) > mode._teamSize )
        {
            _completionBuffer.push( MatchQueueCompletion{ join._requestTag, 0, MatchmakingResult::PartyTooLarge } );
            return;
        }

        if ( partyID == 0 || _dependencies._pPartyLobby == nullptr )
        {
            enqueueTicket( mode, join, ticket );
            return;
        }
        (void)_reservationTable.add( ticket._ticketID, PartyReservation{ join, listAccount, ticket } ); // 티켓 id 는 방금 낸 번호다
        _dependencies._pPartyLobby->reservePartyTicket( partyID, ticket._ticketID, listAccount, SW_DELEGATE_METHOD( PartyLobbyLogic::PartyFoundDelegate, &MatchQueueLogic::onPartyTicketReserved, this ) );
    }

    void MatchQueueLogic::onPartyTicketReserved( uint64 ticketID, MatchmakingServiceResult result, const PartySnapshot& /*party*/ )
    {
        // 멤버는 기록이 견주었다
        const auto droppedIt = _mapDroppedTicketToParty.find( ticketID );
        if ( droppedIt != _mapDroppedTicketToParty.end() )
        {
            const uint64 partyID = droppedIt->second;
            _mapDroppedTicketToParty.erase( droppedIt );
            _dependencies._pPartyLobby->clearPartyTicket( partyID, ticketID ); // 요청의 완료는 빠질 때 갔다
            return;
        }
        const optional<PartyReservation> reservation = _reservationTable.take( ticketID );
        if ( reservation.has_value() == false )
            return;
        const MatchModeDef* pMode = findMode( reservation->_join._modeID );
        if ( result == MatchmakingResult::Ok && pMode == nullptr )
            result = MatchmakingResult::UnknownMode; // 잡은 파티 기록은 아래에서 푼다
        if ( result == MatchmakingResult::Ok )
        {
            enqueueTicket( *pMode, reservation->_join, reservation->_ticket );
            return;
        }
        // 쓰기의 답만 잃었을 수 있으므로(kUnavailable) 잡지 못했어도 푼다 — 비교 후 지우기라 남의 티켓은 남는다.
        _dependencies._pPartyLobby->clearPartyTicket( reservation->_ticket._partyID, ticketID );
        _completionBuffer.push( MatchQueueCompletion{ reservation->_join._requestTag, 0, result } );
    }

    void MatchQueueLogic::enqueueTicket( const MatchModeDef& mode, const PendingJoin& join, const MatchTicket& ticket )
    {
        LocalTicket& local = _mapLocalTicket[ticket._ticketID];
        local._modeID      = join._modeID;
        local._ticketID    = ticket._ticketID;
        local._partyID     = ticket._partyID;
        // 권한 서버가 모드 시한에 Timeout 을 내고, 만든 경기는 배정 포기까지 쥔다. 그 결과가 올 여유를 더한 뒤에도 없으면 권한이 넘어가 잃은 티켓이다
        const Duration ticketWait = mode._maxWait + _dependencies._policy._noServerGiveUp + _dependencies._policy._resultGrace;
        _ticketTimeoutQueue.set( ticket._ticketID, join._now, ticketWait );
        for ( const MatchMember& member : ticket._listMember )
        {
            local._listAccount.push_back( member._accountID );
            _mapAccountToTicket[member._accountID] = ticket._ticketID;
        }
        _completionBuffer.push( MatchQueueCompletion{ join._requestTag, ticket._ticketID, MatchmakingResult::Ok } );

        ModeState* pState = editModeState( join._modeID );
        if ( pState->_bAuthority != SW_FALSE )
        {
            (void)pState->_maker.addTicket( ticket );
            return;
        }
        if ( _dependencies._pBus == nullptr )
            return;
        (void)MatchQueueLogic::kQueueTopic.publish( *_dependencies._pBus, join._modeID, ticket ); // 쓰지 못했으면 발행이 로그에 남겼고, 티켓은 시한으로 끝난다
    }

    void MatchQueueLogic::placeMatches( ModeState& state, UnixMilliseconds now )
    {
        vector<MatchBackfilled> listBackfilled;
        state._maker.processBackfills( now, listBackfilled ); // 경기 중 빈 슬롯을 새 경기보다 먼저 채운다
        for ( const MatchBackfilled& backfilled : listBackfilled )
        {
            deliverBackfill( backfilled, now );
        }
        vector<MatchFormed> listFormed;
        vector<MatchTicket> listTimedOut;
        state._maker.process( now, listFormed, listTimedOut );
        for ( const MatchTicket& ticket : listTimedOut )
        {
            MatchAssignment assignment;
            assignment._ticketID = ticket._ticketID;
            assignment._modeID   = state._maker.getDefinition()._modeID;
            assignment._result   = MatchQueueResult::Timeout;
            deliverToTicket( ticket._originServerID, assignment );
        }
        const size_t waitingCount = state._listUnplaced.size();
        for ( MatchFormed& match : listFormed )
        {
            match._matchID = allocateID();
            state._listUnplaced.push_back( UnplacedMatch{ std::move( match ), now } );
        }
        // 기다리던 경기는 서버 목록을 새로 읽었을 때만 다시 고른다. 그 사이에는 부하가 늘기만 해 고르지 못한 경기는 여전히 고르지 못한다(`getSnapshotRevision`).
        const uint32 snapshotRevision = state._reader->getSnapshotRevision();
        const bool   bNewSnapshot     = snapshotRevision != state._placedRevision;
        state._placedRevision         = snapshotRevision;
        // 남는 경기를 앞으로 당겨 한 번에 줄인다. 자리마다 지우면 서버가 없는 동안 쌓인 경기 N 개에 O(N²) 이다. 먼저 만든 경기가 앞에 남는다.
        size_t keptCount = 0;
        for ( size_t index = 0; index < state._listUnplaced.size(); ++index )
        {
            UnplacedMatch& unplaced = state._listUnplaced[index];
            const bool     bGiveUp  = now - unplaced._formed >= _dependencies._policy._noServerGiveUp;
            const bool     bTry     = bGiveUp || bNewSnapshot || index >= waitingCount;
            // 배정할 서버가 없으면 서버 목록이 바뀌기를 기다린다. 오래 기다렸으면 NoServer 로 끝낸다
            const bool bPlaced = bTry && placeMatch( state, unplaced._match, bGiveUp ? MatchQueueResult::NoServer : MatchQueueResult::Count, now );
            const bool bDone   = bPlaced || bGiveUp;
            if ( bDone )
                continue;
            if ( keptCount != index )
                state._listUnplaced[keptCount] = std::move( unplaced );
            ++keptCount;
        }
        state._listUnplaced.erase( state._listUnplaced.begin() + static_cast<ptrdiff_t>( keptCount ), state._listUnplaced.end() );
    }

    void MatchQueueLogic::deliverBackfill( const MatchBackfilled& backfilled, UnixMilliseconds now )
    {
        const MatchBackfillRequest& request = backfilled._request;
        MatchFormed                 joined;
        joined._matchID       = request._matchID;
        joined._modeID        = request._modeID;
        joined._region        = request._region;
        joined._averageRating = request._averageRating;
        joined._listTeam.resize( request._listOpenSlot.size() );
        joined._listTeam[static_cast<size_t>( backfilled._team )]._listMember = backfilled._ticket._listMember;
        joined._listTicket.push_back( backfilled._ticket );
        MatchAssignment assignment;
        assignment._ticketID = backfilled._ticket._ticketID;
        assignment._matchID  = request._matchID;
        assignment._modeID   = request._modeID;
        assignment._result   = MatchQueueResult::Found;
        assignment._serverID = request._serverID;
        assignment._address  = request._address;
        // 포트 샤딩 — 티켓(파티)은 한 샤드에 함께 간다. 대표 계정이 샤드를 정한다(새 경기 배정과 같은 규칙).
        assignment._port = ServerDescriptor::pickShardPort( request._port, request._portCount, backfilled._ticket.getLeaderID() );
        assignment._team = backfilled._team;
        for ( const MatchMember& member : backfilled._ticket._listMember )
        {
            assignment._listTeammate.push_back( member._accountID ); // 경기 중인 팀원은 게임 서버가 알려 준다
        }
        PendingPlacement placement;
        placement._listDelivery.push_back( PendingDelivery{ std::move( assignment ), backfilled._ticket._originServerID, kInvalidAccountID } );
        StringBuilder<constant::buffer::kMax128> recordName; // 경기의 첫 명단 기록은 그대로 두고 더한 사람만 따로 남긴다
        recordName.appendFormat( "%#.%#", ServiceKeyUtil::makeHex64( request._matchID ), ServiceKeyUtil::makeHex64( backfilled._ticket._ticketID ) );
        storeMatchRecord( std::move( placement ), std::move( joined ), recordName.toString(), request._serverID, now ); // 게임 서버의 배정 주제로 가면 같은 경기 id 에 더해진다
    }

    void MatchQueueLogic::assignServer( const ServerDescriptor& server, AccountID shardAccountID, MatchAssignment& inoutAssignment )
    {
        inoutAssignment._serverID = server._serverID;
        inoutAssignment._address  = server._address;
        inoutAssignment._port     = server.pickPort( shardAccountID );
    }

    MatchmakingServiceResult MatchQueueLogic::submitBackfill( const MatchBackfillRequest& request )
    {
        ModeState* pState = editModeState( request._modeID );
        if ( pState == nullptr )
        {
            SW_LOG_WARNING_ID( "MatchQueueLogic.MatchQueueBackfillUnknownMode", "MatchQueue: backfill for unknown mode '%#' (match %#) refused", request._modeID, request._matchID );
            return MatchmakingResult::UnknownMode;
        }
        if ( Matchmaker::isBackfillShapeValid( pState->_maker.getDefinition(), request ) == false )
        {
            SW_LOG_WARNING_ID( "MatchQueueLogic.MatchQueueBackfillMatchDoes", "MatchQueue: backfill for match %# does not fit mode '%#' - refused", request._matchID, request._modeID );
            return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest );
        }
        if ( pState->_bAuthority != SW_FALSE )
            return pState->_maker.addBackfill( request );
        if ( _dependencies._pBus != nullptr )
            (void)MatchQueueLogic::kBackfillTopic.publish( *_dependencies._pBus, request._modeID, request ); // 실패는 발행이 로그에 남겼다. 게임 서버가 다시 보낸다
        return MatchmakingResult::Ok;
    }

    void MatchQueueLogic::fillTeam( const MatchFormed& match, AccountID accountID, MatchAssignment& inoutAssignment )
    {
        for ( size_t team = 0; team < match._listTeam.size(); ++team )
        {
            for ( const MatchMember& member : match._listTeam[team]._listMember )
            {
                if ( member._accountID != accountID )
                    continue;
                inoutAssignment._team = static_cast<int32>( team );
                inoutAssignment._listTeammate.clear();
                for ( const MatchMember& mate : match._listTeam[team]._listMember )
                {
                    inoutAssignment._listTeammate.push_back( mate._accountID );
                }
                return;
            }
        }
    }

    bool MatchQueueLogic::placeMatch( ModeState& state, const MatchFormed& match, MatchQueueResult failResult, UnixMilliseconds now )
    {
        const MatchModeDef&                   mode = state._maker.getDefinition(); // 경기는 이 모드의 매처가 만들었다
        ServerDirectoryReader::SelectionQuery query;
        query._type         = mode._serverType;
        query._region       = match._region;
        query._buildVersion = mode._buildVersion;
        query._seatCount    = 0;
        for ( const MatchFormedTeam& team : match._listTeam )
        {
            query._seatCount += static_cast<int32>( team._listMember.size() );
        }
        ServerStatus picked;
        const bool   bPlaced = state._reader->pickServer( query, now, picked );
        if ( bPlaced == false && failResult == MatchQueueResult::Count )
            return false;

        PendingPlacement placement;
        for ( const MatchTicket& ticket : match._listTicket )
        {
            MatchAssignment assignment;
            assignment._ticketID     = ticket._ticketID;
            assignment._matchID      = match._matchID;
            assignment._modeID       = match._modeID;
            assignment._result       = bPlaced ? MatchQueueResult::Found : failResult;
            const AccountID leaderID = ticket.getLeaderID();
            if ( bPlaced )
                assignServer( picked._descriptor, leaderID, assignment );
            if ( ticket._listMember.empty() == false )
                fillTeam( match, leaderID, assignment ); // 티켓 하나는 한 팀에 들어간다
            if ( bPlaced )
                placement._listDelivery.push_back( PendingDelivery{ std::move( assignment ), ticket._originServerID, kInvalidAccountID } );
            else
                deliverToTicket( ticket._originServerID, assignment );
        }
        if ( bPlaced == false )
        {
            SW_LOG_WARNING_ID( "MatchQueueLogic.MatchQueueNoServerMatch", "MatchQueue: no '%#' server for match %# in region '%#' — gave up", mode._serverType, match._matchID, match._region );
            return false;
        }
        storeMatchRecord( std::move( placement ), match, ServiceKeyUtil::makeHex64( match._matchID ), picked._descriptor._serverID, now ); // 게임 서버가 수락을 판정하는 원본이다. Found 는 기록이 남은 뒤에 간다
        return true;
    }

    MatchFormed MatchQueueLogic::UnplacedLobby::makeMatch( int32 rating ) const
    {
        MatchFormed match;
        match._modeID      = _lobby._modeID;
        match._matchID     = _matchID;
        match._ownerID     = _lobby.getOwnerID();
        match._listSetting = _lobby._listSetting;
        match._listTeam.resize( static_cast<size_t>( PartyLobbyLimit::kLobbyTeamCount ) );
        for ( const LobbyMember& member : _lobby._listMember )
        {
            const size_t team = static_cast<size_t>( MathUtil::clamp( member._team, 0, PartyLobbyLimit::kLobbyTeamCount - 1 ) );
            match._listTeam[team]._listMember.push_back( MatchMember{ member._accountID, rating } );
        }
        return match;
    }

    void MatchQueueLogic::placeLobby( const LobbySnapshot& lobby, UnixMilliseconds now )
    {
        ModeState*    pState = editModeState( lobby._modeID );
        UnplacedLobby unplaced;
        unplaced._lobby        = lobby;
        unplaced._matchID      = allocateID();
        unplaced._started      = now;
        const bool bAlwaysOpen = pState != nullptr && pState->_maker.getDefinition()._liveEvent.empty();
        if ( bAlwaysOpen == false ) // 모르는 모드이거나 일정 모드다. 일정 모드는 줄로만 연다 — 로비 경기로 일정을 지나지 못한다
        {
            failLobby( unplaced );
            return;
        }
        if ( tryPlaceLobby( *pState, unplaced, now ) )
            return;
        // 스냅숏은 주기로 읽은 것이라 그 뒤에 등록한 서버가 없다. 이 요청 뒤에 시작한 읽기의 목록에서도 고르지 못할 때만 NoServer 다(`placeUnplacedLobbies`)
        unplaced._triedRevision = pState->_reader->getSnapshotRevision();
        unplaced._awaitedRead   = pState->_reader->requestRefresh();
        pState->_listUnplacedLobby.push_back( std::move( unplaced ) );
    }

    void MatchQueueLogic::placeUnplacedLobbies( ModeState& state, UnixMilliseconds now )
    {
        if ( state._listUnplacedLobby.empty() )
            return;
        const uint32          revision = state._reader->getSnapshotRevision();
        vector<UnplacedLobby> listUnplaced;
        listUnplaced.swap( state._listUnplacedLobby ); // 남는 것만 도로 넣는다
        for ( UnplacedLobby& unplaced : listUnplaced )
        {
            const bool bGiveUp      = now - unplaced._started >= _dependencies._policy._noServerGiveUp; // 목록 읽기가 지면(캐시 장애) 기다리는 읽기의 판이 오지 않는다
            const bool bNewSnapshot = revision != unplaced._triedRevision;
            if ( bGiveUp == false && bNewSnapshot == false )
            {
                state._listUnplacedLobby.push_back( std::move( unplaced ) );
                continue;
            }
            if ( tryPlaceLobby( state, unplaced, now ) )
                continue;
            if ( bGiveUp || state._reader->hasSnapshotOfRead( unplaced._awaitedRead ) )
            {
                failLobby( unplaced );
                continue;
            }
            // 이 판은 시작 요청보다 먼저 시작한 읽기의 것이다. 요청 뒤에 시작한 읽기(이미 청해 두었다)의 판까지 보고 끝낸다
            unplaced._triedRevision = revision;
            state._listUnplacedLobby.push_back( std::move( unplaced ) );
        }
    }

    bool MatchQueueLogic::tryPlaceLobby( ModeState& state, const UnplacedLobby& unplaced, UnixMilliseconds now )
    {
        const LobbySnapshot&                  lobby = unplaced._lobby;
        const MatchModeDef&                   mode  = state._maker.getDefinition();
        ServerDirectoryReader::SelectionQuery query;
        query._type              = mode._serverType;
        query._buildVersion      = mode._buildVersion;
        query._seatCount         = MathUtil::max( static_cast<int32>( lobby._listMember.size() ), mode.computeMatchCapacity() ); // 덜 찬 로비도 경기 하나 몫을 통째로 잡는다 — 남은 자리에 다른 경기가 들어오지 않는다
        query._bAllowOtherRegion = SW_TRUE;                                                                                      // 로비는 지역을 고르지 않았으므로 다른 지역도 허용한다
        ServerStatus picked;
        if ( state._reader->pickServer( query, now, picked ) == false )
            return false;
        MatchFormed      match = unplaced.makeMatch( mode._initialRating );
        PendingPlacement placement;
        for ( const LobbyMember& member : lobby._listMember )
        {
            MatchAssignment assignment;
            assignment._matchID = match._matchID;
            assignment._modeID  = lobby._modeID;
            assignment._result  = MatchQueueResult::Found;
            assignServer( picked._descriptor, member._accountID, assignment ); // 로비 멤버는 계정마다 샤드를 정한다
            fillTeam( match, member._accountID, assignment );
            placement._listDelivery.push_back( PendingDelivery{ std::move( assignment ), 0, member._accountID } );
        }
        placement._lobbyID      = lobby._lobbyID;
        const string recordName = ServiceKeyUtil::makeHex64( match._matchID );
        storeMatchRecord( std::move( placement ), std::move( match ), recordName, picked._descriptor._serverID, now ); // 게임 서버가 수락을 판정하는 원본이다. Found 는 기록이 남은 뒤에 간다
        return true;
    }

    void MatchQueueLogic::failLobby( const UnplacedLobby& unplaced )
    {
        const LobbySnapshot& lobby = unplaced._lobby;
        const MatchFormed    match = unplaced.makeMatch( 0 ); // 팀을 알리는 데만 쓴다
        for ( const LobbyMember& member : lobby._listMember )
        {
            MatchAssignment assignment;
            assignment._matchID = match._matchID;
            assignment._modeID  = lobby._modeID;
            assignment._result  = MatchQueueResult::NoServer;
            fillTeam( match, member._accountID, assignment );
            _notificationBuffer.push( MatchQueueNotification{ assignment, member._accountID } );
        }
        SW_LOG_WARNING_ID( "MatchQueueLogic.MatchQueueNoServerLobby", "MatchQueue: no server for lobby match %# of mode '%#' - lobby reopened", match._matchID, lobby._modeID );
        if ( _dependencies._pPartyLobby != nullptr )
            _dependencies._pPartyLobby->reopenLobby( lobby._lobbyID ); // 다시 시작할 수 있게 한다
    }

    void MatchQueueLogic::deliverToTicket( uint64 originServerID, const MatchAssignment& assignment )
    {
        if ( originServerID == _dependencies._serverID || _dependencies._pBus == nullptr )
        {
            notifyLocalTicket( assignment._ticketID, assignment );
            return;
        }
        (void)MatchQueueLogic::kResultTopic.publish( *_dependencies._pBus, ServiceKeyUtil::makeHex64( originServerID ), assignment ); // 실패는 발행이 로그에 남겼고, 티켓은 시한으로 끝난다
    }

    void MatchQueueLogic::notifyLocalTicket( uint64 ticketID, const MatchAssignment& assignment )
    {
        const auto ticketIt = _mapLocalTicket.find( ticketID );
        if ( ticketIt == _mapLocalTicket.end() )
            return; // 이미 끝났다. 시한 뒤에 온 늦은 결과이거나 이미 빠진 티켓이다
        // 빠지기의 답이다 — 경기가 먼저 났으면(Found) 빠지지 못했다
        const MatchmakingResult leaveResult = assignment._result == MatchQueueResult::Cancelled ? MatchmakingResult::Ok : MatchmakingResult::NotQueued;
        for ( const uint64 leaveRequestTag : ticketIt->second._listLeaveRequestTag )
        {
            _completionBuffer.push( MatchQueueCompletion{ leaveRequestTag, ticketID, leaveResult } );
        }
        for ( const AccountID accountID : ticketIt->second._listAccount )
        {
            _notificationBuffer.push( MatchQueueNotification{ assignment, accountID } );
            const auto accountIt = _mapAccountToTicket.find( accountID );
            if ( accountIt != _mapAccountToTicket.end() && accountIt->second == ticketID )
                _mapAccountToTicket.erase( accountIt );
        }
        if ( ticketIt->second._partyID != 0 && _dependencies._pPartyLobby != nullptr )
            _dependencies._pPartyLobby->clearPartyTicket( ticketIt->second._partyID, ticketID );
        _mapLocalTicket.erase( ticketIt );
        _ticketTimeoutQueue.remove( ticketID );
        _cancelWaitQueue.remove( ticketID );
    }

    void MatchQueueLogic::confirmCancel( ModeState& state, uint64 ticketID )
    {
        if ( state._maker.removeTicket( ticketID ) == false )
            return;                // 이미 짝지어졌다 — 낸 서버는 Found 를 받는다(빠지기보다 경기가 먼저다). 없는 표도 같다
        MatchAssignment cancelled; // 권한 서버가 실제로 뺀 뒤에만 Cancelled 를 낸 서버에 알린다
        cancelled._ticketID = ticketID;
        cancelled._modeID   = state._maker.getDefinition()._modeID;
        cancelled._result   = MatchQueueResult::Cancelled;
        deliverToTicket( ticketID >> kMatchQueueIDShift, cancelled );
    }

    void MatchQueueLogic::requestCancel( uint64 ticketID, uint64 leaveRequestTag )
    {
        LocalTicket& ticket = _mapLocalTicket[ticketID];
        if ( leaveRequestTag != 0 )
            ticket._listLeaveRequestTag.push_back( leaveRequestTag );
        if ( _cancelWaitQueue.contains( ticketID ) )
            return; // 이미 빼는 중이다 — 같은 답을 기다린다
        _cancelWaitQueue.set( ticketID, _now, _dependencies._cancelConfirmWait );
        const string modeID = ticket._modeID;
        removeFromQueue( modeID, ticketID ); // 권한이 이 서버면 여기서 바로 답이 온다(notifyLocalTicket)
    }

    void MatchQueueLogic::removeFromQueue( const string& modeID, uint64 ticketID )
    {
        ModeState* pState = editModeState( modeID );
        if ( pState != nullptr && pState->_bAuthority != SW_FALSE )
        {
            confirmCancel( *pState, ticketID );
            return;
        }
        if ( _dependencies._pBus == nullptr )
            return;
        (void)MatchQueueLogic::kCancelTopic.publish( *_dependencies._pBus, modeID, MatchTicketCancel{ ticketID } ); // 실패는 발행이 로그에 남겼다 — 낸 서버의 확인 시한이 끝낸다
    }

    void MatchQueueLogic::handleBusMessage( const ServerBus& bus, const ServerBusMessage& message, UnixMilliseconds /*now*/ )
    {
        if ( MatchQueueLogic::kQueueTopic.matches( message ) )
        {
            MatchTicket ticket;
            ModeState*  pState        = editModeState( MatchQueueLogic::kQueueTopic.findSuffix( message ) );
            const bool  bAcceptTicket = pState != nullptr && pState->_bAuthority != SW_FALSE && MatchQueueLogic::kQueueTopic.read( bus, message, ticket ) == ServerBusReadResult::Read;
            if ( bAcceptTicket )
                (void)pState->_maker.addTicket( ticket );
            return;
        }
        if ( MatchQueueLogic::kCancelTopic.matches( message ) )
        {
            MatchTicketCancel cancel;
            ModeState*        pState        = editModeState( MatchQueueLogic::kCancelTopic.findSuffix( message ) );
            const bool        bAcceptCancel = pState != nullptr && pState->_bAuthority != SW_FALSE && MatchQueueLogic::kCancelTopic.read( bus, message, cancel ) == ServerBusReadResult::Read;
            if ( bAcceptCancel )
                confirmCancel( *pState, cancel._ticketID );
            return;
        }
        if ( MatchQueueLogic::kBackfillTopic.matches( message ) )
        {
            MatchBackfillRequest request;
            const bool           bAccept = MatchQueueLogic::kBackfillTopic.read( bus, message, request ) == ServerBusReadResult::Read && isAuthority( request._modeID );
            if ( bAccept )
                (void)submitBackfill( request ); // 거절은 로그에 남겼다. 권한을 잃은 사이에 왔으면 다시 보내지 않고 게임 서버의 재요청을 기다린다
            return;
        }
        if ( message.getTopic() == MatchQueueLogicInternal::makeOriginCancelTopic( _dependencies._serverID ) )
        {
            MatchTicketCancel cancel;
            if ( MatchQueueLogic::kOriginCancelTopic.read( bus, message, cancel ) == ServerBusReadResult::Read )
                (void)cancelOwnTicket( cancel._ticketID ); // 이미 끝난 티켓이면 할 일이 없다
            return;
        }
        if ( message.getTopic() == MatchQueueLogicInternal::makeResultTopic( _dependencies._serverID ) )
        {
            MatchAssignment assignment;
            if ( MatchQueueLogic::kResultTopic.read( bus, message, assignment ) == ServerBusReadResult::Read )
                notifyLocalTicket( assignment._ticketID, assignment );
        }
    }

    bool MatchQueueLogic::dropPendingJoin( AccountID accountID )
    {
        optional<JoinWait> reading = _joinLookupTable.takeByAccount( accountID );
        if ( reading.has_value() == false )
            reading = _banCheckTable.takeByAccount( accountID );
        if ( reading.has_value() )
        {
            _completionBuffer.push( MatchQueueCompletion{ reading->_join._requestTag, 0, MatchmakingResult::NotQueued } );
            return true;
        }
        if ( const optional<RatingWait> rating = _ratingWaitTable.takeByAccount( accountID ) )
        {
            _completionBuffer.push( MatchQueueCompletion{ rating->_join._requestTag, 0, MatchmakingResult::NotQueued } );
            releaseRetained( *rating );
            return true;
        }
        if ( const optional<PartyReservation> reservation = _reservationTable.takeByAccount( accountID ) )
        {
            dropReservation( *reservation );
            return true;
        }
        return false;
    }

    void MatchQueueLogic::leaveQueue( AccountID accountID, uint64 requestTag )
    {
        if ( dropPendingJoin( accountID ) ) // 파티를 찾는 동안 빠졌다. 티켓은 아직 없다
        {
            _completionBuffer.push( MatchQueueCompletion{ requestTag, 0, MatchmakingResult::Ok } );
            return;
        }
        const auto accountIt = _mapAccountToTicket.find( accountID );
        if ( accountIt != _mapAccountToTicket.end() )
        {
            requestCancel( accountIt->second, requestTag ); // 답은 권한 서버의 확인(Cancelled) 또는 먼저 난 경기(Found)에서 간다
            return;
        }
        if ( _dependencies._pPartyLobby == nullptr )
        {
            _completionBuffer.push( MatchQueueCompletion{ requestTag, 0, MatchmakingResult::NotQueued } );
            return;
        }
        // 이 서버의 티켓이 없다. 다른 서버(죽었을 수 있다)가 낸 파티 티켓이 파티 기록에 남아 있으면 그것을 푼다
        const uint64 lookupTag = _lookupTagAllocator.allocate();
        (void)_leaveLookupTable.track( lookupTag, 0, [this, leave = LeaveRequest{ accountID, requestTag }]( const PartyLookup& lookup )
        { applyLeaveParty( leave, lookup._result, lookup._party ); } ); // 표는 방금 낸 번호다
        _dependencies._pPartyLobby->submitFindPartyOfAccount( accountID, lookupTag, SW_DELEGATE_METHOD( PartyLobbyLogic::PartyFoundDelegate, &MatchQueueLogic::onPartyFound, this ) );
    }

    void MatchQueueLogic::applyLeaveParty( const LeaveRequest& leave, MatchmakingServiceResult result, const PartySnapshot& party )
    {
        if ( result != MatchmakingResult::Ok && result != MatchmakingResult::NotInParty )
        {
            _completionBuffer.push( MatchQueueCompletion{ leave._requestTag, 0, result } );
            return;
        }
        const uint64 ticketID  = party._queuedTicketID;
        const bool   bNoTicket = result == MatchmakingResult::NotInParty || ticketID == 0;
        if ( bNoTicket || party.hasMember( leave._accountID ) == false )
        {
            _completionBuffer.push( MatchQueueCompletion{ leave._requestTag, 0, MatchmakingResult::NotQueued } );
            return;
        }
        // 낸 서버가 살아 있으면 그 서버가 Cancelled 를 받아 멤버에게 알리고, 죽었으면 아무도 받지 않는다. 어느 쪽이든 기록은 여기서 지운다(비교 후 지우기라 새 티켓은 남는다)
        cancelTicket( ticketID );
        _dependencies._pPartyLobby->clearPartyTicket( party._partyID, ticketID );
        _completionBuffer.push( MatchQueueCompletion{ leave._requestTag, ticketID, MatchmakingResult::Ok } );
    }

    bool MatchQueueLogic::cancelOwnTicket( uint64 ticketID )
    {
        if ( ContainerUtil::contains( _mapLocalTicket, ticketID ) )
        {
            requestCancel( ticketID, 0 ); // 권한 서버가 뺀 뒤에 멤버에게 Cancelled 가 간다
            return true;
        }
        if ( const optional<PartyReservation> reservation = _reservationTable.take( ticketID ) )
        {
            dropReservation( *reservation );
            return true;
        }
        return _mapDroppedTicketToParty.count( ticketID ) != 0; // 이미 버렸고 잡기의 답을 기다린다
    }

    void MatchQueueLogic::dropReservation( const PartyReservation& reservation )
    {
        _mapDroppedTicketToParty[reservation._ticket._ticketID] = reservation._ticket._partyID; // 잡기는 이미 나갔다. 답이 오면 푼다(`onPartyTicketReserved`)
        _completionBuffer.push( MatchQueueCompletion{ reservation._join._requestTag, 0, MatchmakingResult::NotQueued } );
    }

    void MatchQueueLogic::cancelTicket( uint64 ticketID )
    {
        if ( cancelOwnTicket( ticketID ) )
            return;
        // 다른 서버가 낸 파티 티켓이다. 파티 기록에 잡힌 뒤 대기열에 넣기 전이면 권한 서버는 그 티켓을 모르므로, 낸 서버(티켓 id 의 위쪽 32비트)가 제 순서대로 빼게 한다
        const uint64 originServerID = ticketID >> kMatchQueueIDShift;
        if ( _dependencies._pBus != nullptr && originServerID != _dependencies._serverID )
            (void)MatchQueueLogic::kOriginCancelTopic.publish( *_dependencies._pBus, ServiceKeyUtil::makeHex64( originServerID ), MatchTicketCancel{ ticketID } ); // 실패는 발행이 로그에 남겼다 — 아래 권한 서버의 취소와 티켓의 시한이 남는다
        // 낸 서버가 죽었을 수 있으므로 권한에서도 뺀다. 모드를 모르므로 모든 모드의 권한에서 뺀다 — 실제로 뺀 권한 서버가 낸 서버에 Cancelled 를 알린다
        for ( const string& modeID : _listModeID )
        {
            removeFromQueue( modeID, ticketID );
        }
    }

    void MatchQueueLogic::removeAccount( AccountID accountID )
    {
        (void)dropPendingJoin( accountID ); // 떠난 계정의 티켓이 파티 답 뒤에 생기면 없는 사람이 경기에 묶인다
        const auto accountIt = _mapAccountToTicket.find( accountID );
        if ( accountIt != _mapAccountToTicket.end() )
            cancelTicket( accountIt->second );
    }

    void MatchQueueLogic::removeSoloTicket( AccountID accountID )
    {
        const JoinWait* const   pBanWait    = _banCheckTable.find( accountID );
        const RatingWait* const pRatingWait = _ratingWaitTable.find( accountID );
        const bool              bPartyBan   = pBanWait != nullptr && pBanWait->_partyID != 0;
        const bool              bPartyRated = pRatingWait != nullptr && pRatingWait->_partyID != 0;
        const bool              bPartyJoin  = bPartyBan || bPartyRated;
        if ( bPartyJoin == false && _reservationTable.contains( accountID ) == false ) // 기록 잡기를 기다리는 것은 파티 티켓뿐이다
            (void)dropPendingJoin( accountID );
        const auto accountIt = _mapAccountToTicket.find( accountID );
        if ( accountIt == _mapAccountToTicket.end() )
            return;
        const auto ticketIt = _mapLocalTicket.find( accountIt->second );
        if ( ticketIt != _mapLocalTicket.end() && ticketIt->second._partyID == 0 )
            cancelTicket( accountIt->second );
    }
} // namespace sw

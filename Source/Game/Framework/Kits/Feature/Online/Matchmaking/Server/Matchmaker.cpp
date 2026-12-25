#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/Matchmaker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include <algorithm>
#include <cstdlib>

namespace sw
{
    namespace
    {
        struct MatchmakerInternal
        {
            /** @brief 두 실력의 거리입니다. 실력은 통계를 int32 전 범위로 자른 값이라(`MatchQueueLogic::tryGetRating`) int32 로 빼면 넘친다. */
            static int64 computeRatingDistance( int32 left, int32 right ) { return MathUtil::abs( static_cast<int64>( left ) - static_cast<int64>( right ) ); }

            /** @brief 실력 색인의 순서입니다. 실력이 같으면 티켓 번호(곧 오래 기다린 순) 순이다. */
            struct RatingOrder
            {
                const vector<MatchQueuedTicket>* _pListTicket{ nullptr };

                bool operator()( int32 left, int32 right ) const
                {
                    const int32 leftRating  = ( *_pListTicket )[static_cast<size_t>( left )]._averageRating;
                    const int32 rightRating = ( *_pListTicket )[static_cast<size_t>( right )]._averageRating;
                    return leftRating != rightRating ? leftRating < rightRating : left < right;
                }
            };

            /**
             * @brief 실력 색인을 앵커에서 바깥으로 걸으며 티켓 번호를 (실력 거리, 티켓 번호) 순으로 냅니다.
             * @details 앵커마다 후보를 모두 모아 정렬하면 처리 한 번이 O(T² log T) 다. 이 순서는 예전 후보 순서(거리, 기다린 순, id)와 같아 같은 경기를 만들고,
             *          부르는 쪽은 슬롯이 차거나 거리가 창 상한을 넘으면 멈춘다. 오른쪽(실력 ≥ 앵커)은 색인 순서가 곧 거리 순이고, 왼쪽은 실력이 같은 묶음을
             *          거꾸로 짚되 묶음 안은 번호 순으로 낸다.
             */
            class RatingWalk
            {
            public:
                RatingWalk( const vector<MatchQueuedTicket>& listTicket, const vector<int32>& listByRating, int32 anchorRating )
                    : _pListTicket{ &listTicket }
                    , _pListByRating{ &listByRating }
                    , _anchorRating{ anchorRating }
                    , _right{ findFirstAtOrAbove( listTicket, listByRating, anchorRating ) }
                    , _leftGroupBegin{ _right }
                    , _leftGroupEnd{ _right }
                    , _left{ _right }
                {
                }

                /** @brief 다음 티켓 번호와 앵커까지의 거리를 적습니다. 다 걸었으면 false 입니다. */
                bool next( int32& outTicketIndex, int64& outDistance )
                {
                    if ( _left == _leftGroupEnd && _leftGroupBegin > 0 )
                    {
                        _leftGroupEnd           = _leftGroupBegin;
                        _leftGroupBegin         = _leftGroupEnd - 1;
                        const int32 groupRating = ratingAt( _leftGroupBegin );
                        while ( _leftGroupBegin > 0 && ratingAt( _leftGroupBegin - 1 ) == groupRating )
                        {
                            --_leftGroupBegin;
                        }
                        _left = _leftGroupBegin;
                    }
                    const bool bHasLeft  = _left < _leftGroupEnd;
                    const bool bHasRight = _right < _pListByRating->size();
                    if ( bHasLeft == false && bHasRight == false )
                        return false;
                    bool bTakeLeft = bHasLeft;
                    if ( bHasLeft && bHasRight )
                    {
                        const int64 leftDistance  = computeRatingDistance( ratingAt( _left ), _anchorRating );
                        const int64 rightDistance = computeRatingDistance( ratingAt( _right ), _anchorRating );
                        const bool  bLeftOlder    = ( *_pListByRating )[_left] < ( *_pListByRating )[_right];
                        bTakeLeft                 = leftDistance < rightDistance || ( leftDistance == rightDistance && bLeftOlder );
                    }
                    const size_t position = bTakeLeft ? _left++ : _right++;
                    outTicketIndex        = ( *_pListByRating )[position];
                    outDistance           = computeRatingDistance( ratingAt( position ), _anchorRating );
                    return true;
                }

            private:
                int32 ratingAt( size_t position ) const { return ( *_pListTicket )[static_cast<size_t>( ( *_pListByRating )[position] )]._averageRating; }

                static size_t findFirstAtOrAbove( const vector<MatchQueuedTicket>& listTicket, const vector<int32>& listByRating, int32 rating )
                {
                    const auto foundIt = std::partition_point( listByRating.begin(), listByRating.end(), [&listTicket, rating]( int32 ticketIndex )
                    { return listTicket[static_cast<size_t>( ticketIndex )]._averageRating < rating; } );
                    return static_cast<size_t>( foundIt - listByRating.begin() );
                }

            private:
                const vector<MatchQueuedTicket>* _pListTicket;
                const vector<int32>*             _pListByRating; ///< (실력, 티켓 번호) 오름차순의 티켓 번호
                int32                            _anchorRating;
                size_t                           _right;          ///< 오른쪽에서 다음에 낼 자리
                size_t                           _leftGroupBegin; ///< 왼쪽에서 지금 내는 같은 실력 묶음 [begin, end)
                size_t                           _leftGroupEnd;
                size_t                           _left; ///< 그 묶음에서 다음에 낼 자리
            };

            /** @brief 오래 기다린 순, 같으면 티켓 id 순으로 정렬합니다. */
            struct AgeOrder
            {
                bool operator()( const MatchQueuedTicket& left, const MatchQueuedTicket& right ) const
                {
                    if ( left._ticket._enqueued != right._ticket._enqueued )
                        return left._ticket._enqueued < right._ticket._enqueued;
                    return left._ticket._ticketID < right._ticket._ticketID;
                }
            };

            /** @brief 인원이 많은 티켓부터 정렬합니다. stable_sort 와 함께 쓰므로 같은 인원은 후보 순서를 그대로 유지합니다. */
            struct TicketSizeOrder
            {
                const vector<MatchQueuedTicket>* _pListTicket{ nullptr };

                bool operator()( int32 left, int32 right ) const
                {
                    return ( *_pListTicket )[static_cast<size_t>( left )]._ticket._listMember.size() > ( *_pListTicket )[static_cast<size_t>( right )]._ticket._listMember.size();
                }
            };
        };
    } // namespace

    Matchmaker::Matchmaker()
        : _listTicket{}
        , _listRatingOrder{}
        , _listUsed{}
        , _uniqueTicketID{}
        , _listBackfill{}
        , _anchorAttemptCount{}
        , _definition{}
        , _nextAttempt{ UnixMilliseconds::min() }
        , _bRatingOrderDirty{ SW_FALSE }
    {
    }

    bool Matchmaker::initialize( const MatchModeDef& definition )
    {
        // 값을 범위 안으로 맞춰 돌지 않는다. 팀 수 20 을 준 모드가 16 으로 돌면 아무도 모른다.
        StringBuilder<constant::buffer::kMax256> owner;
        owner.appendFormat( "Matchmaker mode '%#'", definition._modeID );
        if ( ConfigRangeUtil::validateRanges( definition, owner.c_str() ) == false )
            return false;
        // 정원보다 큰 시작 인원의 방은 영영 시작하지 못한다. 정원이 로비 하한보다 작은 혼자 모드는 로비가 없어 기본값을 둔다
        const int32 capacity = MathUtil::max( definition._teamCount * definition._teamSize, PartyLobbyLimit::kMinLobbySize );
        if ( definition._minStartMemberCount > capacity )
        {
            SW_LOG_ERROR_ID( "Matchmaker.StartMinimumExceedsCapacity", "%#: 시작 인원(minStartMemberCount) %# 이 정원 %# 보다 큽니다", owner.c_str(), definition._minStartMemberCount, capacity );
            return false;
        }
        _definition = definition;
        clearTickets();
        return true;
    }

    void Matchmaker::clearTickets()
    {
        _listTicket.clear();
        _listRatingOrder.clear();
        _uniqueTicketID.clear();
        _listBackfill.clear();
        _nextAttempt       = UnixMilliseconds::min();
        _bRatingOrderDirty = SW_FALSE;
    }

    int32 Matchmaker::computeRatingWindow( const MatchTicket& ticket, UnixMilliseconds now ) const
    {
        const Duration waited       = now - ticket._enqueued;
        const int64    wholeSeconds = waited > Duration::zero() ? static_cast<int64>( waited.toSeconds() ) : 0; // 창은 지난 온전한 초마다 넓힌다
        const int64    window       = static_cast<int64>( _definition._baseRatingWindow ) + wholeSeconds * _definition._ratingWindowPerSecond;
        return static_cast<int32>( MathUtil::min<int64>( window, _definition._maxRatingWindow ) );
    }

    UnixMilliseconds Matchmaker::computeWindowTime( const MatchTicket& ticket, int64 distance ) const
    {
        if ( distance > _definition._maxRatingWindow )
            return UnixMilliseconds::max();
        const int64 shortage = distance - _definition._baseRatingWindow;
        if ( shortage <= 0 )
            return UnixMilliseconds::min();
        const int64 perSecond = _definition._ratingWindowPerSecond;
        if ( perSecond <= 0 )
            return UnixMilliseconds::max();
        return ticket._enqueued + Duration::fromSeconds( ( shortage + perSecond - 1 ) / perSecond ); // 창은 온전한 초마다 넓어진다(`computeRatingWindow`)
    }

    UnixMilliseconds Matchmaker::computePairTime( const MatchTicket& left, const MatchTicket& right, int64 distance ) const
    {
        const UnixMilliseconds ratingTime = MathUtil::min( computeWindowTime( left, distance ), computeWindowTime( right, distance ) ); // 두 창 가운데 넓은 쪽으로 본다
        if ( left._region == right._region )
            return ratingTime;
        return MathUtil::max( ratingTime, MathUtil::min( left._enqueued, right._enqueued ) + _definition._regionRelax ); // 둘 중 하나만 기다렸어도 지역을 따지지 않는다
    }

    bool Matchmaker::isBackfillShapeValid( const MatchModeDef& mode, const MatchBackfillRequest& request )
    {
        const bool bShapeOk = request._modeID == mode._modeID && static_cast<int32>( request._listOpenSlot.size() ) == mode._teamCount && request._matchID != 0 &&
                              ServerDescriptor::isValidPortRange( request._port, request._portCount ); // 채운 사람의 포트를 `pickShardPort` 가 고른다
        if ( bShapeOk == false )
            return false;
        for ( const int32 openSlot : request._listOpenSlot )
        {
            if ( openSlot < 0 || openSlot > mode._teamSize )
                return false;
        }
        return true;
    }

    MatchmakingServiceResult Matchmaker::addBackfill( const MatchBackfillRequest& request )
    {
        if ( isBackfillShapeValid( _definition, request ) == false )
            return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest );
        MatchBackfillRequest* pExisting = VectorUtil::findBy<&MatchBackfillRequest::_matchID>( _listBackfill, request._matchID );
        if ( pExisting != nullptr )
            *pExisting = request;
        else
            _listBackfill.push_back( request );
        return MatchmakingResult::Ok;
    }

    void Matchmaker::processBackfills( UnixMilliseconds now, vector<MatchBackfilled>& outListBackfilled )
    {
        if ( _listBackfill.empty() )
            return;
        // 티켓은 늘 오래 기다린 순이다(`addTicket`). 채운 티켓과 끝난 요청은 표시만 하고 끝에 한 번에 뺀다.
        vector<uint8> listTaken( _listTicket.size(), 0 );
        vector<uint8> listDone( _listBackfill.size(), 0 );
        for ( size_t backfillIndex = 0; backfillIndex < _listBackfill.size(); ++backfillIndex )
        {
            MatchBackfillRequest& request       = _listBackfill[backfillIndex];
            int32                 openSlotCount = 0;
            for ( const int32 openSlot : request._listOpenSlot )
            {
                openSlotCount += openSlot; // 팀마다 0 ~ 팀 인원이다(`isBackfillShapeValid`)
            }
            for ( size_t ticketIndex = 0; ticketIndex < _listTicket.size() && openSlotCount > 0; ++ticketIndex )
            {
                if ( listTaken[ticketIndex] != 0 )
                    continue;
                const MatchTicket& ticket       = _listTicket[ticketIndex]._ticket;
                const int32        memberCount  = static_cast<int32>( ticket._listMember.size() );
                const int64        ratingGap    = MatchmakerInternal::computeRatingDistance( _listTicket[ticketIndex]._averageRating, request._averageRating );
                const bool         bRegionRelax = now - ticket._enqueued >= _definition._regionRelax;
                const bool         bRegionOk    = bRegionRelax || ticket._region == request._region;
                int32              team         = constant::invalid_index::kInt32;
                for ( size_t teamIndex = 0; teamIndex < request._listOpenSlot.size() && team < 0; ++teamIndex )
                {
                    if ( request._listOpenSlot[teamIndex] >= memberCount )
                        team = static_cast<int32>( teamIndex );
                }
                const bool bFits = team >= 0 && bRegionOk && ratingGap <= computeRatingWindow( ticket, now );
                if ( bFits == false )
                    continue;
                request._listOpenSlot[static_cast<size_t>( team )] -= memberCount;
                openSlotCount -= memberCount;
                listTaken[ticketIndex] = 1;
                outListBackfilled.push_back( MatchBackfilled{ request, ticket, team } );
            }
            const bool bExpired = now - request._requested >= _definition._maxWait;
            if ( openSlotCount == 0 || bExpired )
                listDone[backfillIndex] = 1;
        }
        removeMarkedTickets( listTaken );
        VectorUtil::removeMarked( _listBackfill, listDone );
    }

    MatchmakingServiceResult Matchmaker::addTicket( const MatchTicket& ticket )
    {
        if ( ticket._listMember.empty() || static_cast<int32>( ticket._listMember.size() ) > _definition._teamSize )
            return MatchmakingResult::PartyTooLarge;
        if ( hasTicket( ticket._ticketID ) )
            return MatchmakingResult::AlreadyQueued;
        // 오래 기다린 순을 넣을 때 지킨다 — 버스 티켓은 순서가 섞여 오고, 처리마다 다시 정렬하지 않는다. 보통은 끝에 붙는다.
        MatchQueuedTicket queued;
        queued._ticket        = ticket;
        queued._averageRating = ticket.computeAverageRating();
        const auto insertIt   = std::upper_bound( _listTicket.begin(), _listTicket.end(), queued, MatchmakerInternal::AgeOrder{} );
        _listTicket.insert( insertIt, std::move( queued ) );
        _uniqueTicketID.insert( ticket._ticketID );
        _nextAttempt       = UnixMilliseconds::min();
        _bRatingOrderDirty = SW_TRUE;
        return MatchmakingResult::Ok;
    }

    bool Matchmaker::removeTicket( uint64 ticketID )
    {
        if ( _uniqueTicketID.erase( ticketID ) == 0 )
            return false; // 다른 모드 · 다른 서버의 티켓도 묻는다(`MatchQueueLogic::cancelTicket`). 없는 티켓은 목록을 훑지 않는다
        VectorUtil::removeIf( _listTicket, [ticketID]( const MatchQueuedTicket& queued )
        { return queued._ticket._ticketID == ticketID; } ); // 오래 기다린 순을 지킨다
        onTicketsRemoved();
        return true;
    }

    bool Matchmaker::hasTicket( uint64 ticketID ) const
    {
        return _uniqueTicketID.count( ticketID ) != 0;
    }

    void Matchmaker::onTicketsRemoved()
    {
        _bRatingOrderDirty = SW_TRUE;
        for ( MatchQueuedTicket& queued : _listTicket )
        {
            if ( queued._bRetryOnRemoval == SW_FALSE )
                continue;
            queued._nextAttempt = UnixMilliseconds::min();
            _nextAttempt        = UnixMilliseconds::min();
        }
    }

    void Matchmaker::removeMarkedTickets( const vector<uint8>& listMarked )
    {
        bool bAnyRemoved = false;
        for ( size_t index = 0; index < listMarked.size(); ++index )
        {
            if ( listMarked[index] == 0 )
                continue;
            _uniqueTicketID.erase( _listTicket[index]._ticket._ticketID );
            bAnyRemoved = true;
        }
        if ( bAnyRemoved == false )
            return;
        VectorUtil::removeMarked( _listTicket, listMarked );
        onTicketsRemoved();
    }

    void Matchmaker::refreshRatingOrder()
    {
        if ( _bRatingOrderDirty == SW_FALSE )
            return;
        _bRatingOrderDirty = SW_FALSE;
        _listRatingOrder.resize( _listTicket.size() );
        for ( size_t index = 0; index < _listRatingOrder.size(); ++index )
        {
            _listRatingOrder[index] = static_cast<int32>( index );
        }
        VectorUtil::sort( _listRatingOrder, MatchmakerInternal::RatingOrder{ &_listTicket } );
    }

    void Matchmaker::applyNewTickets()
    {
        for ( MatchQueuedTicket& added : _listTicket )
        {
            if ( added._bNew == SW_FALSE )
                continue;
            added._bNew = SW_FALSE;
            MatchmakerInternal::RatingWalk walk{ _listTicket, _listRatingOrder, added._averageRating };
            int32                          index    = 0;
            int64                          distance = 0;
            while ( walk.next( index, distance ) && distance <= _definition._maxRatingWindow )
            {
                MatchQueuedTicket& other = _listTicket[static_cast<size_t>( index )];
                other._nextAttempt       = MathUtil::min( other._nextAttempt, computePairTime( added._ticket, other._ticket, distance ) ); // 자기 자신은 아직 `min` 이라 그대로다
            }
        }
    }

    void Matchmaker::process( UnixMilliseconds now, vector<MatchFormed>& outListMatch, vector<MatchTicket>& outListTimedOut )
    {
        if ( _listTicket.empty() )
            return; // 틱마다 모드마다 불린다
        // 1) 시한을 넘긴 티켓을 넣은 순서대로 돌려준다. 오래 기다린 순이라 가장 앞이 먼저 넘긴다.
        if ( now - _listTicket.front()._ticket._enqueued > _definition._maxWait )
        {
            vector<MatchQueuedTicket> listTimedOut = VectorUtil::extractIf( _listTicket, [this, now]( const MatchQueuedTicket& queued )
            { return now - queued._ticket._enqueued > _definition._maxWait; } );
            for ( MatchQueuedTicket& queued : listTimedOut )
            {
                _uniqueTicketID.erase( queued._ticket._ticketID );
                outListTimedOut.push_back( std::move( queued._ticket ) );
            }
            onTicketsRemoved();
        }
        if ( now < _nextAttempt )
            return; // 티켓이 바뀌지 않았고 아직 어느 앵커의 후보도 늘지 않았다

        // 2) 오래 기다린 순(티켓 목록 순서, `addTicket`)으로 다시 볼 때가 된 앵커만 본다
        refreshRatingOrder();
        applyNewTickets();
        const int32 ticketCount = static_cast<int32>( _listTicket.size() );
        _listUsed.assign( _listTicket.size(), 0 );
        for ( int32 anchorIndex = 0; anchorIndex < ticketCount; ++anchorIndex )
        {
            const size_t anchorSlot = static_cast<size_t>( anchorIndex );
            if ( _listUsed[anchorSlot] != 0 || now < _listTicket[anchorSlot]._nextAttempt )
                continue;
            MatchFormed match;
            if ( tryFormMatch( anchorIndex, now, match ) )
                outListMatch.push_back( std::move( match ) );
        }

        // 3) 경기에 쓴 티켓을 빼고 다음에 볼 시각을 잡는다
        removeMarkedTickets( _listUsed );
        _nextAttempt = UnixMilliseconds::max();
        for ( const MatchQueuedTicket& queued : _listTicket )
        {
            _nextAttempt = MathUtil::min( _nextAttempt, queued._nextAttempt );
        }
    }

    bool Matchmaker::tryFormMatch( int32 anchorIndex, UnixMilliseconds now, MatchFormed& outMatch )
    {
        _anchorAttemptCount.add();
        MatchQueuedTicket& queuedAnchor = _listTicket[static_cast<size_t>( anchorIndex )];
        const MatchTicket& anchor       = queuedAnchor._ticket;
        const int32        totalSlots   = _definition._teamCount * _definition._teamSize;
        const int64        maxWindow    = _definition._maxRatingWindow; // 어느 티켓의 창도 상한을 넘지 않는다 — 이보다 먼 티켓은 후보가 될 수 없다

        // 후보를 앵커에 가까운 실력 순, 같으면 오래 기다린 순으로 보며 슬롯을 채운다(`RatingWalk`).
        vector<int32>                  listChosen{ anchorIndex };
        int32                          filledSlots = static_cast<int32>( anchor._listMember.size() );
        MatchmakerInternal::RatingWalk walk{ _listTicket, _listRatingOrder, queuedAnchor._averageRating };
        UnixMilliseconds               nextAttempt = UnixMilliseconds::max();
        bool                           bOversized  = false; // 인원이 넘쳐 건너뛴 후보가 있다
        int32                          index       = 0;
        int64                          distance    = 0;
        while ( filledSlots < totalSlots && walk.next( index, distance ) )
        {
            if ( distance > maxWindow )
                break;
            if ( index == anchorIndex || _listUsed[static_cast<size_t>( index )] != 0 )
                continue;
            const MatchTicket&     ticket   = _listTicket[static_cast<size_t>( index )]._ticket;
            const UnixMilliseconds pairTime = computePairTime( anchor, ticket, distance );
            if ( now < pairTime )
            {
                nextAttempt = MathUtil::min( nextAttempt, pairTime );
                continue;
            }
            const int32 size = static_cast<int32>( ticket._listMember.size() );
            if ( filledSlots + size > totalSlots )
            {
                bOversized = true;
                continue;
            }
            listChosen.push_back( index );
            filledSlots += size;
        }
        if ( filledSlots != totalSlots || partitionIntoTeams( listChosen, outMatch ) == false )
        {
            queuedAnchor._nextAttempt     = nextAttempt;
            queuedAnchor._bRetryOnRemoval = bOversized || filledSlots == totalSlots ? SW_TRUE : SW_FALSE; // 후보를 모두 넣고도 모자란 앵커는 티켓이 빠져도 여전히 모자란다
            return false;
        }

        for ( const int32 chosenIndex : listChosen )
        {
            _listUsed[static_cast<size_t>( chosenIndex )] = 1;
            outMatch._listTicket.push_back( _listTicket[static_cast<size_t>( chosenIndex )]._ticket );
        }
        outMatch._modeID = _definition._modeID;
        outMatch._region = anchor._region;
        int64 ratingSum  = 0;
        for ( const MatchFormedTeam& team : outMatch._listTeam )
        {
            for ( const MatchMember& member : team._listMember )
            {
                ratingSum += member._rating;
            }
        }
        outMatch._averageRating = static_cast<int32>( ratingSum / totalSlots );
        return true;
    }

    bool Matchmaker::partitionIntoTeams( const vector<int32>& listTicketIndex, MatchFormed& outMatch ) const
    {
        // 큰 티켓부터 넣는다. 작은 티켓이 먼저 슬롯을 나눠 가지면 파티가 들어갈 팀이 남지 않기 때문이다.
        vector<int32> listOrder = listTicketIndex;
        VectorUtil::sort<SortStability::Stable>( listOrder, MatchmakerInternal::TicketSizeOrder{ &_listTicket } );
        outMatch._listTeam.assign( static_cast<size_t>( _definition._teamCount ), MatchFormedTeam{} );
        vector<int64> listTeamRating( static_cast<size_t>( _definition._teamCount ), 0 );
        for ( const int32 ticketIndex : listOrder )
        {
            const MatchTicket& ticket   = _listTicket[static_cast<size_t>( ticketIndex )]._ticket;
            const int32        size     = static_cast<int32>( ticket._listMember.size() );
            int32              bestTeam = constant::invalid_index::kInt32;
            for ( int32 team = 0; team < _definition._teamCount; ++team )
            {
                const bool bRoom  = static_cast<int32>( outMatch._listTeam[static_cast<size_t>( team )]._listMember.size() ) + size <= _definition._teamSize;
                const bool bLower = bestTeam < 0 || listTeamRating[static_cast<size_t>( team )] < listTeamRating[static_cast<size_t>( bestTeam )];
                if ( bRoom && bLower )
                    bestTeam = team;
            }
            if ( bestTeam < 0 )
                return false; // 파티를 쪼개지 않고는 나눌 수 없다
            for ( const MatchMember& member : ticket._listMember )
            {
                outMatch._listTeam[static_cast<size_t>( bestTeam )]._listMember.push_back( member );
                listTeamRating[static_cast<size_t>( bestTeam )] += member._rating;
            }
        }
        return true;
    }
} // namespace sw

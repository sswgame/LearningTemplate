#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Server/MatchMaker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include <algorithm>
#include <cstdlib>

namespace sw
{
    namespace
    {
        struct MatchMakerInternal
        {
            /** @brief 두 실력의 거리입니다. 실력은 통계를 int32 전 범위로 자른 값이라(`MatchQueueLogic::findRating`) int32 로 빼면 넘친다. */
            static int64 computeRatingDistance( int32 left, int32 right ) { return std::abs( static_cast<int64>( left ) - static_cast<int64>( right ) ); }

            /** @brief @p listMarked 가 0 이 아닌 칸을 지웁니다. 남는 순서는 그대로다(돌면서 지우지 않고 표시한 뒤 한 번에 지운다). */
            template <typename T>
            static void removeMarked( vector<T>& inoutList, const vector<uint8>& listMarked )
            {
                size_t keptCount = 0;
                for ( size_t index = 0; index < inoutList.size(); ++index )
                {
                    if ( listMarked[index] != 0 )
                        continue;
                    if ( keptCount != index )
                        inoutList[keptCount] = std::move( inoutList[index] );
                    ++keptCount;
                }
                inoutList.erase( inoutList.begin() + static_cast<ptrdiff_t>( keptCount ), inoutList.end() );
            }

            /** @brief 실력 색인의 순서입니다. 실력이 같으면 티켓 번호(곧 오래 기다린 순) 순이다. */
            struct RatingOrder
            {
                const vector<int32>* _pListRating{ nullptr };

                bool operator()( int32 left, int32 right ) const
                {
                    const int32 leftRating  = ( *_pListRating )[static_cast<size_t>( left )];
                    const int32 rightRating = ( *_pListRating )[static_cast<size_t>( right )];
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
                RatingWalk( const vector<int32>& listRating, const vector<int32>& listByRating, int32 anchorRating )
                    : _pListRating{ &listRating }
                    , _pListByRating{ &listByRating }
                    , _anchorRating{ anchorRating }
                    , _right{ findFirstAtOrAbove( listRating, listByRating, anchorRating ) }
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
                int32 ratingAt( size_t position ) const { return ( *_pListRating )[static_cast<size_t>( ( *_pListByRating )[position] )]; }

                static size_t findFirstAtOrAbove( const vector<int32>& listRating, const vector<int32>& listByRating, int32 rating )
                {
                    const auto foundIt = std::partition_point( listByRating.begin(), listByRating.end(), [&listRating, rating]( int32 ticketIndex )
                    { return listRating[static_cast<size_t>( ticketIndex )] < rating; } );
                    return static_cast<size_t>( foundIt - listByRating.begin() );
                }

            private:
                const vector<int32>* _pListRating;   ///< 티켓 번호 → 평균 실력
                const vector<int32>* _pListByRating; ///< (실력, 티켓 번호) 오름차순의 티켓 번호
                int32                _anchorRating;
                size_t               _right;          ///< 오른쪽에서 다음에 낼 자리
                size_t               _leftGroupBegin; ///< 왼쪽에서 지금 내는 같은 실력 묶음 [begin, end)
                size_t               _leftGroupEnd;
                size_t               _left; ///< 그 묶음에서 다음에 낼 자리
            };

            /** @brief 오래 기다린 순, 같으면 티켓 id 순으로 정렬합니다. */
            struct AgeOrder
            {
                bool operator()( const MatchTicket& left, const MatchTicket& right ) const
                {
                    if ( left._enqueued != right._enqueued )
                        return left._enqueued < right._enqueued;
                    return left._ticketID < right._ticketID;
                }
            };

            /** @brief 인원이 많은 티켓부터 정렬합니다. stable_sort 와 함께 쓰므로 같은 인원은 후보 순서를 그대로 유지합니다. */
            struct TicketSizeOrder
            {
                const vector<MatchTicket>* _pListTicket{ nullptr };

                bool operator()( int32 left, int32 right ) const
                {
                    return ( *_pListTicket )[static_cast<size_t>( left )]._listMember.size() > ( *_pListTicket )[static_cast<size_t>( right )]._listMember.size();
                }
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    MatchMaker::MatchMaker()
        : _listTicket{}
        , _listBackfill{}
        , _definition{}
    {
    }

    bool MatchMaker::initialize( const MatchModeDef& definition )
    {
        // 값을 범위 안으로 맞춰 돌지 않는다. 팀 수 20 을 준 모드가 16 으로 돌면 아무도 모른다.
        StringBuilder<constant::buffer::kMax256> owner;
        owner.appendFormat( "MatchMaker mode '%#'", definition._modeID );
        if ( ConfigRangeUtil::acceptRanges( definition, owner.c_str() ) == false )
            return false;
        _definition = definition;
        _listTicket.clear();
        _listBackfill.clear();
        return true;
    }

    int32 MatchMaker::computeRatingWindow( const MatchTicket& ticket, UnixMilliseconds now ) const
    {
        const Duration waited       = now - ticket._enqueued;
        const int64    wholeSeconds = waited > Duration::zero() ? static_cast<int64>( waited.toSeconds() ) : 0; // 창은 지난 온전한 초마다 넓힌다
        const int64    window       = static_cast<int64>( _definition._baseRatingWindow ) + wholeSeconds * _definition._ratingWindowPerSecond;
        return static_cast<int32>( MathUtil::min<int64>( window, _definition._maxRatingWindow ) );
    }

    bool MatchMaker::isBackfillShapeValid( const MatchModeDef& mode, const MatchBackfillRequest& request )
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

    MatchmakingServiceResult MatchMaker::addBackfill( const MatchBackfillRequest& request )
    {
        if ( isBackfillShapeValid( _definition, request ) == false )
            return MatchmakingServiceResult::fail( OnlineError::kInvalidRequest );
        for ( MatchBackfillRequest& existing : _listBackfill )
        {
            if ( existing._matchID == request._matchID )
            {
                existing = request;
                return MatchmakingResult::Ok;
            }
        }
        _listBackfill.push_back( request );
        return MatchmakingResult::Ok;
    }

    void MatchMaker::processBackfills( UnixMilliseconds now, vector<MatchBackfilled>& outListBackfilled )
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
                const MatchTicket& ticket       = _listTicket[ticketIndex];
                const int32        memberCount  = static_cast<int32>( ticket._listMember.size() );
                const int64        ratingGap    = MatchMakerInternal::computeRatingDistance( ticket.computeAverageRating(), request._averageRating );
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
        MatchMakerInternal::removeMarked( _listTicket, listTaken );
        MatchMakerInternal::removeMarked( _listBackfill, listDone );
    }

    MatchmakingServiceResult MatchMaker::addTicket( const MatchTicket& ticket )
    {
        if ( ticket._listMember.empty() || static_cast<int32>( ticket._listMember.size() ) > _definition._teamSize )
            return MatchmakingResult::PartyTooLarge;
        if ( hasTicket( ticket._ticketID ) )
            return MatchmakingResult::AlreadyQueued;
        // 오래 기다린 순을 넣을 때 지킨다 — 버스 티켓은 순서가 섞여 오고, 처리마다 다시 정렬하지 않는다. 보통은 끝에 붙는다.
        const auto insertIt = std::upper_bound( _listTicket.begin(), _listTicket.end(), ticket, MatchMakerInternal::AgeOrder{} );
        _listTicket.insert( insertIt, ticket );
        return MatchmakingResult::Ok;
    }

    bool MatchMaker::removeTicket( uint64 ticketID )
    {
        for ( size_t index = 0; index < _listTicket.size(); ++index )
        {
            if ( _listTicket[index]._ticketID == ticketID )
            {
                _listTicket.erase( _listTicket.begin() + static_cast<ptrdiff_t>( index ) );
                return true;
            }
        }
        return false;
    }

    bool MatchMaker::hasTicket( uint64 ticketID ) const
    {
        return VectorUtil::containsBy<&MatchTicket::_ticketID>( _listTicket, ticketID );
    }

    void MatchMaker::process( UnixMilliseconds now, vector<MatchFormed>& outListMatch, vector<MatchTicket>& outListTimedOut )
    {
        // 1) 시한을 넘긴 티켓을 넣은 순서대로 돌려준다.
        vector<MatchTicket> listWaiting;
        listWaiting.reserve( _listTicket.size() );
        for ( MatchTicket& ticket : _listTicket )
        {
            if ( now - ticket._enqueued > _definition._maxWait )
                outListTimedOut.push_back( std::move( ticket ) );
            else
                listWaiting.push_back( std::move( ticket ) );
        }
        _listTicket.swap( listWaiting );

        // 2) 오래 기다린 순(티켓 목록 순서, `addTicket`)으로 앵커를 잡는다. 실력은 티켓마다 한 번 재고 실력 색인을 한 번 만든다
        const size_t  ticketCount = _listTicket.size();
        vector<int32> listRating( ticketCount, 0 );
        vector<int32> listByRating( ticketCount, 0 );
        for ( size_t index = 0; index < ticketCount; ++index )
        {
            listRating[index]   = _listTicket[index].computeAverageRating();
            listByRating[index] = static_cast<int32>( index );
        }
        VectorUtil::sort( listByRating, MatchMakerInternal::RatingOrder{ &listRating } );
        vector<uint8> listUsed( ticketCount, 0 );
        for ( int32 anchorIndex = 0; anchorIndex < static_cast<int32>( ticketCount ); ++anchorIndex )
        {
            if ( listUsed[static_cast<size_t>( anchorIndex )] != 0 )
                continue;
            MatchFormed match;
            if ( tryFormMatch( anchorIndex, now, listRating, listByRating, listUsed, match ) == false )
                continue;
            outListMatch.push_back( std::move( match ) );
        }

        // 3) 경기에 쓴 티켓을 뺀다
        MatchMakerInternal::removeMarked( _listTicket, listUsed );
    }

    bool MatchMaker::tryFormMatch( int32 anchorIndex, UnixMilliseconds now, const vector<int32>& listRating, const vector<int32>& listByRating, vector<uint8>& inoutListUsed,
                                   MatchFormed& outMatch ) const
    {
        const MatchTicket& anchor       = _listTicket[static_cast<size_t>( anchorIndex )];
        const int32        anchorRating = listRating[static_cast<size_t>( anchorIndex )];
        const int32        anchorWindow = computeRatingWindow( anchor, now );
        const bool         bAnchorRelax = now - anchor._enqueued >= _definition._regionRelax;
        const int32        totalSlots   = _definition._teamCount * _definition._teamSize;
        const int64        maxWindow    = _definition._maxRatingWindow; // 어느 티켓의 창도 상한을 넘지 않는다 — 이보다 먼 티켓은 후보가 될 수 없다

        // 후보를 앵커에 가까운 실력 순, 같으면 오래 기다린 순으로 보며 슬롯을 채운다(`RatingWalk`).
        vector<int32>                  listChosen{ anchorIndex };
        int32                          filledSlots = static_cast<int32>( anchor._listMember.size() );
        MatchMakerInternal::RatingWalk walk{ listRating, listByRating, anchorRating };
        int32                          index    = 0;
        int64                          distance = 0;
        while ( filledSlots < totalSlots && walk.next( index, distance ) )
        {
            if ( distance > maxWindow )
                break;
            if ( index == anchorIndex || inoutListUsed[static_cast<size_t>( index )] != 0 )
                continue;
            const MatchTicket& ticket = _listTicket[static_cast<size_t>( index )];
            if ( distance > MathUtil::max<int64>( anchorWindow, computeRatingWindow( ticket, now ) ) )
                continue;
            const bool bRelax = bAnchorRelax || now - ticket._enqueued >= _definition._regionRelax;
            if ( bRelax == false && ticket._region != anchor._region )
                continue;
            const int32 size = static_cast<int32>( ticket._listMember.size() );
            if ( filledSlots + size > totalSlots )
                continue;
            listChosen.push_back( index );
            filledSlots += size;
        }
        if ( filledSlots != totalSlots || partitionIntoTeams( listChosen, outMatch ) == false )
            return false;

        for ( const int32 index : listChosen )
        {
            inoutListUsed[static_cast<size_t>( index )] = 1;
            outMatch._listTicket.push_back( _listTicket[static_cast<size_t>( index )] );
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

    bool MatchMaker::partitionIntoTeams( const vector<int32>& listTicketIndex, MatchFormed& outMatch ) const
    {
        // 큰 티켓부터 넣는다. 작은 티켓이 먼저 슬롯을 나눠 가지면 파티가 들어갈 팀이 남지 않기 때문이다.
        vector<int32> listOrder = listTicketIndex;
        VectorUtil::sort<SortStability::Stable>( listOrder, MatchMakerInternal::TicketSizeOrder{ &_listTicket } );
        outMatch._listTeam.assign( static_cast<size_t>( _definition._teamCount ), MatchFormedTeam{} );
        vector<int64> listTeamRating( static_cast<size_t>( _definition._teamCount ), 0 );
        for ( const int32 ticketIndex : listOrder )
        {
            const MatchTicket& ticket   = _listTicket[static_cast<size_t>( ticketIndex )];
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

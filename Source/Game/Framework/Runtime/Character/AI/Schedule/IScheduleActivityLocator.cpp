#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/IScheduleActivityLocator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ISchedulePathing.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSaveState.h"

#include <limits>

namespace sw
{
    ScheduleSpotLocator::ScheduleSpotLocator()
        : _pCatalog{ nullptr }
        , _listReservation{}
        , _reservationIDAllocator{}
    {
    }

    void ScheduleSpotLocator::initialize( const ScheduleCatalog& catalog )
    {
        _pCatalog = &catalog;
        clear();
    }

    void ScheduleSpotLocator::clear()
    {
        _listReservation.clear();
        _reservationIDAllocator.restore( 1 );
    }

    bool ScheduleSpotLocator::reserve( const ScheduleReserveRequest& request, ScheduleLocation& outLocation, uint32& outReservationID )
    {
        if ( _pCatalog == nullptr )
            return false;
        const vector<ScheduleSpotDef>& listSpot = _pCatalog->getSpots();
        // 멱등 — 같은 NPC · 종류 · 날의 겹치는 창이면 이미 가진 예약이다. 창은 요청까지 넓힌다(옛 창만 들면 나머지 시간을 남이 겹쳐 잡는다).
        for ( Reservation& reservation : _listReservation )
        {
            const bool bSameOwner = reservation._npc == request._npc && reservation._kind == request._objectKind && reservation._day == request._day;
            const bool bOverlaps  = reservation._startMinute < request._endMinute && request._startMinute < reservation._endMinute;
            if ( bSameOwner == false || bOverlaps == false )
                continue;
            const ScheduleSpotDef& spot        = listSpot[static_cast<size_t>( reservation._spotIndex )];
            const int32            startMinute = MathUtil::min( reservation._startMinute, request._startMinute );
            const int32            endMinute   = MathUtil::max( reservation._endMinute, request._endMinute );
            const bool             bWidens     = startMinute != reservation._startMinute || endMinute != reservation._endMinute;
            if ( bWidens && countOthersOverlapping( request._npc, reservation._spotIndex, request._day, startMinute, endMinute ) >= spot._capacity )
                continue; // 나머지 시간은 남의 것이다 — 새로 고른다
            reservation._startMinute = startMinute;
            reservation._endMinute   = endMinute;
            outLocation              = ScheduleLocation{ spot._position, spot._area };
            outReservationID         = reservation._id;
            return true;
        }

        int32   bestIndex    = constant::invalid_index::kInt32;
        bool    bBestInArea  = false;
        float32 bestDistance = 0.0f;
        for ( int32 spotIndex = 0; spotIndex < static_cast<int32>( listSpot.size() ); ++spotIndex )
        {
            const ScheduleSpotDef& spot = listSpot[static_cast<size_t>( spotIndex )];
            if ( spot._kind != request._objectKind || countOthersOverlapping( request._npc, spotIndex, request._day, request._startMinute, request._endMinute ) >= spot._capacity )
                continue;
            const bool    bInArea  = request._area.empty() == false && spot._area == request._area;
            const float32 distance = float3::getDistance( spot._position, request._near );
            const bool    bBetter  = bestIndex < 0 || ( bInArea && bBestInArea == false ) || ( bInArea == bBestInArea && distance < bestDistance );
            if ( bBetter )
            {
                bestIndex    = spotIndex;
                bBestInArea  = bInArea;
                bestDistance = distance;
            }
        }
        if ( bestIndex < 0 )
            return false;

        Reservation reservation;
        reservation._npc         = request._npc;
        reservation._kind        = request._objectKind;
        reservation._id          = _reservationIDAllocator.allocate();
        reservation._spotIndex   = bestIndex;
        reservation._day         = request._day;
        reservation._startMinute = request._startMinute;
        reservation._endMinute   = request._endMinute;
        _listReservation.push_back( reservation );
        const ScheduleSpotDef& spot = listSpot[static_cast<size_t>( bestIndex )];
        outLocation                 = ScheduleLocation{ spot._position, spot._area };
        outReservationID            = reservation._id;
        return true;
    }

    void ScheduleSpotLocator::release( uint32 reservationID )
    {
        for ( size_t reservationIndex = 0; reservationIndex < _listReservation.size(); ++reservationIndex )
        {
            if ( _listReservation[reservationIndex]._id == reservationID )
            {
                _listReservation.erase( _listReservation.begin() + static_cast<ptrdiff_t>( reservationIndex ) );
                return;
            }
        }
    }

    void ScheduleSpotLocator::fillState( vector<ScheduleReservationSaveState>& outListReservation ) const
    {
        outListReservation.clear();
        if ( _pCatalog == nullptr )
            return;
        for ( const Reservation& reservation : _listReservation )
        {
            ScheduleReservationSaveState state;
            state._spot        = _pCatalog->getSpots()[static_cast<size_t>( reservation._spotIndex )]._id;
            state._npc         = reservation._npc;
            state._kind        = reservation._kind;
            state._id          = reservation._id;
            state._day         = reservation._day;
            state._startMinute = reservation._startMinute;
            state._endMinute   = reservation._endMinute;
            outListReservation.push_back( state );
        }
    }

    void ScheduleSpotLocator::restoreState( const vector<ScheduleReservationSaveState>& listReservation )
    {
        clear();
        if ( _pCatalog == nullptr )
            return;
        const vector<ScheduleSpotDef>& listSpot = _pCatalog->getSpots();
        for ( const ScheduleReservationSaveState& state : listReservation )
        {
            // 0 은 "예약 없음" 이고 겹친 id 는 `release` 가 하나만 지워, 남은 쪽이 그날 자리를 끝까지 쥔다. 깨진 저장의 그 줄만 버린다(최댓값은 다음 id 가 0 으로 돈다).
            const bool bBadID = state._id == 0 || state._id == std::numeric_limits<uint32>::max() ||
                                VectorUtil::containsIf( _listReservation, [&state]( const Reservation& reservation )
            { return reservation._id == state._id; } );
            if ( bBadID )
                continue;
            int32 spotIndex = constant::invalid_index::kInt32;
            for ( int32 candidateIndex = 0; candidateIndex < static_cast<int32>( listSpot.size() ) && spotIndex < 0; ++candidateIndex )
            {
                if ( listSpot[static_cast<size_t>( candidateIndex )]._id == state._spot )
                    spotIndex = candidateIndex;
            }
            if ( spotIndex < 0 )
                continue; // 데이터에서 지운 자리 — 다시 세운 계획이 새 자리를 고른다
            Reservation reservation;
            reservation._npc         = state._npc;
            reservation._kind        = state._kind;
            reservation._id          = state._id;
            reservation._spotIndex   = spotIndex;
            reservation._day         = state._day;
            reservation._startMinute = state._startMinute;
            reservation._endMinute   = state._endMinute;
            _listReservation.push_back( reservation );
            _reservationIDAllocator.restore( MathUtil::max( _reservationIDAllocator.getNextValue(), state._id + 1 ) );
        }
    }

    int32 ScheduleSpotLocator::countOthersOverlapping( const hashed_string& npc, int32 spotIndex, int32 day, int32 startMinute, int32 endMinute ) const
    {
        int32 count = 0;
        for ( const Reservation& reservation : _listReservation )
        {
            const bool bOverlaps        = reservation._startMinute < endMinute && startMinute < reservation._endMinute;
            const bool bSameSpotOverlap = reservation._npc != npc && reservation._spotIndex == spotIndex && reservation._day == day && bOverlaps;
            if ( bSameSpotOverlap )
                ++count;
        }
        return count;
    }
} // namespace sw

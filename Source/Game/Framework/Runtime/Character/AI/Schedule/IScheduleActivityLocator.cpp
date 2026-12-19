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
    ScheduleReservationList::ScheduleReservationList()
        : _listReservation{}
        , _reservationIDAllocator{}
    {
        clear();
    }

    void ScheduleReservationList::clear()
    {
        _listReservation.clear();
        _reservationIDAllocator.restore( 1 );
    }

    const ScheduleReservation* ScheduleReservationList::findByID( uint32 reservationID ) const
    {
        return VectorUtil::findBy<&ScheduleReservation::_id>( _listReservation, reservationID );
    }

    int32 ScheduleReservationList::countOthersOverlapping( const hashed_string& npc, const ScheduleSlotKey& slot, int32 day, int32 startMinute, int32 endMinute ) const
    {
        return VectorUtil::countIf( _listReservation, [&]( const ScheduleReservation& reservation )
        {
            return reservation._npc != npc && reservation._slot == slot && reservation._day == day && reservation.overlaps( startMinute, endMinute );
        } );
    }

    bool ScheduleReservationList::tryExtend( size_t index, const ScheduleReserveRequest& request, int32 capacity )
    {
        ScheduleReservation& reservation = _listReservation[index];
        const int32          startMinute = MathUtil::min( reservation._startMinute, request._startMinute );
        const int32          endMinute   = MathUtil::max( reservation._endMinute, request._endMinute );
        if ( countOthersOverlapping( request._npc, reservation._slot, request._day, startMinute, endMinute ) >= capacity )
            return false;
        reservation._startMinute = startMinute;
        reservation._endMinute   = endMinute;
        return true;
    }

    uint32 ScheduleReservationList::add( const ScheduleReserveRequest& request, const ScheduleSlotKey& slot )
    {
        ScheduleReservation reservation;
        reservation._npc         = request._npc;
        reservation._kind        = request._objectKind;
        reservation._id          = _reservationIDAllocator.allocate();
        reservation._slot        = slot;
        reservation._day         = request._day;
        reservation._startMinute = request._startMinute;
        reservation._endMinute   = request._endMinute;
        _listReservation.push_back( reservation );
        return reservation._id;
    }

    void ScheduleReservationList::removeAt( size_t index )
    {
        _listReservation.erase( _listReservation.begin() + static_cast<ptrdiff_t>( index ) );
    }

    void ScheduleReservationList::release( uint32 reservationID )
    {
        VectorUtil::removeSingleBy<&ScheduleReservation::_id>( _listReservation, reservationID );
    }

    bool ScheduleReservationList::restore( const ScheduleReservationSaveState& state, const ScheduleSlotKey& slot )
    {
        const bool bBadID = state._id == 0 || state._id == std::numeric_limits<uint32>::max() || VectorUtil::containsBy<&ScheduleReservation::_id>( _listReservation, state._id );
        if ( bBadID )
            return false;
        ScheduleReservation reservation;
        reservation._npc         = state._npc;
        reservation._kind        = state._kind;
        reservation._id          = state._id;
        reservation._slot        = slot;
        reservation._day         = state._day;
        reservation._startMinute = state._startMinute;
        reservation._endMinute   = state._endMinute;
        _listReservation.push_back( reservation );
        _reservationIDAllocator.restore( MathUtil::max( _reservationIDAllocator.getNextValue(), state._id + 1 ) );
        return true;
    }
} // namespace sw

namespace sw
{
    ScheduleSpotLocator::ScheduleSpotLocator()
        : _pCatalog{ nullptr }
        , _reservationList{}
    {
    }

    void ScheduleSpotLocator::initialize( const ScheduleCatalog& catalog )
    {
        _pCatalog = &catalog;
        clear();
    }

    void ScheduleSpotLocator::clear()
    {
        _reservationList.clear();
    }

    bool ScheduleSpotLocator::reserve( const ScheduleReserveRequest& request, ScheduleLocation& outLocation, uint32& outReservationID )
    {
        if ( _pCatalog == nullptr )
            return false;
        const vector<ScheduleSpotDef>& listSpot = _pCatalog->getSpots();
        // 멱등 — 같은 NPC · 종류 · 날의 겹치는 창이면 이미 가진 예약이다.
        for ( size_t reservationIndex = 0; reservationIndex < _reservationList.getCount(); ++reservationIndex )
        {
            const ScheduleReservation& reservation = _reservationList.getAll()[reservationIndex];
            if ( reservation.isHeldFor( request ) == false )
                continue;
            const ScheduleSpotDef& spot = listSpot[static_cast<size_t>( reservation._slot._index )];
            if ( _reservationList.tryExtend( reservationIndex, request, spot._capacity ) == false )
                continue; // 나머지 시간은 남의 것이다 — 새로 고른다
            outLocation      = spot.getLocation();
            outReservationID = reservation._id;
            return true;
        }

        int32   bestIndex    = constant::invalid_index::kInt32;
        bool    bBestInArea  = false;
        float32 bestDistance = 0.0f;
        for ( int32 spotIndex = 0; spotIndex < static_cast<int32>( listSpot.size() ); ++spotIndex )
        {
            const ScheduleSpotDef& spot = listSpot[static_cast<size_t>( spotIndex )];
            if ( spot._kind != request._objectKind )
                continue;
            if ( _reservationList.countOthersOverlapping( request._npc, ScheduleSlotKey{ 0, spotIndex }, request._day, request._startMinute, request._endMinute ) >= spot._capacity )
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

        outReservationID = _reservationList.add( request, ScheduleSlotKey{ 0, bestIndex } );
        outLocation      = listSpot[static_cast<size_t>( bestIndex )].getLocation();
        return true;
    }

    void ScheduleSpotLocator::release( uint32 reservationID )
    {
        _reservationList.release( reservationID );
    }

    void ScheduleSpotLocator::fillState( vector<ScheduleReservationSaveState>& outListReservation ) const
    {
        outListReservation.clear();
        if ( _pCatalog == nullptr )
            return;
        for ( const ScheduleReservation& reservation : _reservationList.getAll() )
        {
            ScheduleReservationSaveState state;
            state._spot        = _pCatalog->getSpots()[static_cast<size_t>( reservation._slot._index )]._id;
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
            const optional<int32> spotIndex = VectorUtil::findIndexBy<&ScheduleSpotDef::_id, int32>( listSpot, state._spot );
            if ( spotIndex.has_value() == false )
                continue; // 데이터에서 지운 자리 — 다시 세운 계획이 새 자리를 고른다
            _reservationList.restore( state, ScheduleSlotKey{ 0, *spotIndex } );
        }
    }
} // namespace sw

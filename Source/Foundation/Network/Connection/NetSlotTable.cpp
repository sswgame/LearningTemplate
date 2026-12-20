#include "pch.h"

#include "Foundation/Network/Connection/NetSlotTable.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

#include <algorithm>

namespace sw
{
    NetSlotTable::NetSlotTable()
        : _listSlot{}
        , _listLiveSlot{}
        , _listFreeSlot{}
        , _mapSlotByToken{}
        , _mapSlotByAddress{}
    {
    }

    NetSlotTable::~NetSlotTable() = default;

    void NetSlotTable::reset( int32 slotCount )
    {
        _listSlot.clear();
        _listSlot.resize( static_cast<size_t>( MathUtil::max( slotCount, 0 ) ) );
        _mapSlotByToken.clear();
        _mapSlotByAddress.clear();
        _mapSlotByAddress.reserve( _listSlot.size() * 2 );
        _listLiveSlot.clear();
        _listLiveSlot.reserve( _listSlot.size() );
        _listFreeSlot.clear();
        _listFreeSlot.reserve( _listSlot.size() );
        for ( int32 index = getCount() - 1; index >= 0; --index )
        {
            _listFreeSlot.push_back( index );
        }
    }

    void NetSlotTable::open( int32 slotIndex, NetConnectionState state )
    {
        SW_ASSERT( ( state == NetConnectionState::Connecting || state == NetConnectionState::Connected ) && "NetSlotTable::open takes a live state" );
        const size_t removedFreeCount = VectorUtil::removeSingle( _listFreeSlot, slotIndex );
        SW_ASSERT( removedFreeCount == 1 && "NetSlotTable::open needs a free slot" );
        _listSlot[static_cast<size_t>( slotIndex )]._state      = state;
        _listSlot[static_cast<size_t>( slotIndex )]._connection = make_unique<NetConnection>();
        const auto liveIter                                     = std::lower_bound( _listLiveSlot.begin(), _listLiveSlot.end(), slotIndex, []( const NetLiveSlot& live, int32 index )
                                            { return live._slotIndex < index; } );
        _listLiveSlot.insert( liveIter, NetLiveSlot{ MonotonicNanoseconds::min(), slotIndex } );
    }

    void NetSlotTable::close( int32 slotIndex, bool bHoldUntilReleased )
    {
        const optional<size_t> livePosition = findLive( slotIndex );
        SW_ASSERT( livePosition.has_value() && "NetSlotTable::close takes a live slot" );
        VectorUtil::removeAt( _listLiveSlot, *livePosition );
        NetEndpointSlot& slot      = _listSlot[static_cast<size_t>( slotIndex )];
        const auto       tokenIter = _mapSlotByToken.find( static_cast<uint32>( slot.getConnectionToken() ) );
        if ( tokenIter != _mapSlotByToken.end() && tokenIter->second == slotIndex )
            _mapSlotByToken.erase( tokenIter );
        slot._state           = NetConnectionState::Disconnected;
        slot._bReleasePending = bHoldUntilReleased ? SW_TRUE : SW_FALSE;
        slot._connection.reset();
        slot._linger         = Duration::zero();
        slot._lingerDeadline = MonotonicNanoseconds::min();
        if ( bHoldUntilReleased == false )
            insertFreeSlot( slotIndex );
    }

    void NetSlotTable::insertFreeSlot( int32 slotIndex )
    {
        const auto freeIter = std::lower_bound( _listFreeSlot.begin(), _listFreeSlot.end(), slotIndex, []( int32 free, int32 index )
        { return free > index; } );
        _listFreeSlot.insert( freeIter, slotIndex );
    }

    void NetSlotTable::release( int32 slotIndex )
    {
        NetEndpointSlot& slot = _listSlot[static_cast<size_t>( slotIndex )];
        if ( slot._bReleasePending == SW_FALSE || slot._state != NetConnectionState::Disconnected )
            return;
        slot._bReleasePending = SW_FALSE;
        insertFreeSlot( slotIndex );
    }

    void NetSlotTable::markDue( int32 slotIndex )
    {
        const optional<size_t> livePosition = findLive( slotIndex );
        if ( livePosition.has_value() )
            _listLiveSlot[*livePosition]._dueTime = MonotonicNanoseconds::min();
    }

    void NetSlotTable::markAllDue()
    {
        for ( NetLiveSlot& live : _listLiveSlot )
        {
            live._dueTime = MonotonicNanoseconds::min();
        }
    }

    void NetSlotTable::setDueTime( int32 slotIndex, MonotonicNanoseconds dueTime )
    {
        const optional<size_t> livePosition = findLive( slotIndex );
        SW_ASSERT( livePosition.has_value() && "NetSlotTable::setDueTime takes a live slot" );
        _listLiveSlot[*livePosition]._dueTime = dueTime;
    }

    MonotonicNanoseconds NetSlotTable::getNextDueTime() const
    {
        MonotonicNanoseconds nextDueTime = MonotonicNanoseconds::max();
        for ( const NetLiveSlot& live : _listLiveSlot )
        {
            nextDueTime = MathUtil::min( live._dueTime, nextDueTime );
        }
        return nextDueTime;
    }

    void NetSlotTable::collectDueSlots( MonotonicNanoseconds now, vector<int32>& outListSlot ) const
    {
        outListSlot.clear();
        for ( const NetLiveSlot& live : _listLiveSlot )
        {
            if ( live._dueTime <= now )
                outListSlot.push_back( live._slotIndex );
        }
    }

    optional<size_t> NetSlotTable::findLive( int32 slotIndex ) const
    {
        const auto iter = std::lower_bound( _listLiveSlot.begin(), _listLiveSlot.end(), slotIndex, []( const NetLiveSlot& live, int32 index )
        { return live._slotIndex < index; } );
        if ( iter == _listLiveSlot.end() || iter->_slotIndex != slotIndex )
            return nullopt;
        return static_cast<size_t>( iter - _listLiveSlot.begin() );
    }

    bool NetSlotTable::isValid( int32 slotIndex ) const
    {
        return VectorUtil::isValidIndex( _listSlot, slotIndex );
    }

    NetEndpointSlot* NetSlotTable::findConnected( int32 slotIndex )
    {
        NetEndpointSlot* const pSlot = VectorUtil::findAt( _listSlot, slotIndex );
        return pSlot != nullptr && pSlot->_state == NetConnectionState::Connected ? pSlot : nullptr;
    }

    const NetEndpointSlot* NetSlotTable::findConnected( int32 slotIndex ) const
    {
        const NetEndpointSlot* const pSlot = VectorUtil::findAt( _listSlot, slotIndex );
        return pSlot != nullptr && pSlot->_state == NetConnectionState::Connected ? pSlot : nullptr;
    }

    optional<int32> NetSlotTable::findByAddress( const NetAddress& address ) const
    {
        const auto iter = _mapSlotByAddress.find( address );
        if ( iter == _mapSlotByAddress.end() )
            return nullopt;
        return iter->second;
    }

    optional<int32> NetSlotTable::findByToken( uint32 connectionToken ) const
    {
        const auto iter = _mapSlotByToken.find( connectionToken );
        if ( iter == _mapSlotByToken.end() )
            return nullopt;
        return iter->second;
    }

    bool NetSlotTable::bindToken( int32 slotIndex )
    {
        const auto [iter, bInserted] = _mapSlotByToken.emplace( static_cast<uint32>( _listSlot[static_cast<size_t>( slotIndex )].getConnectionToken() ), slotIndex );
        return bInserted || iter->second == slotIndex;
    }

    void NetSlotTable::bindAddress( int32 slotIndex, const NetAddress& address )
    {
        _listSlot[static_cast<size_t>( slotIndex )]._address = address;
        _mapSlotByAddress[address]                           = slotIndex;
    }

    void NetSlotTable::unbindAddress( int32 slotIndex )
    {
        const auto iter = _mapSlotByAddress.find( _listSlot[static_cast<size_t>( slotIndex )]._address );
        if ( iter != _mapSlotByAddress.end() && iter->second == slotIndex )
            _mapSlotByAddress.erase( iter );
    }

    optional<int32> NetSlotTable::findFreeSlot() const
    {
        if ( _listFreeSlot.empty() )
            return nullopt;
        return _listFreeSlot.back();
    }

    int32 NetSlotTable::countConnected() const
    {
        int32 count = 0;
        for ( const NetLiveSlot& live : _listLiveSlot )
        {
            count += _listSlot[static_cast<size_t>( live._slotIndex )]._state == NetConnectionState::Connected ? 1 : 0;
        }
        return count;
    }

    int32 NetSlotTable::countLiveFromRemote( const NetAddress& remote ) const
    {
        const uint64 limitKey = remote.makeLimitKey();
        int32        count    = 0;
        for ( const NetLiveSlot& live : _listLiveSlot )
        {
            count += _listSlot[static_cast<size_t>( live._slotIndex )]._address.makeLimitKey() == limitKey ? 1 : 0;
        }
        return count;
    }

    void NetSlotTable::collectConnected( vector<int32>& outListConnection ) const
    {
        outListConnection.clear();
        for ( const NetLiveSlot& live : _listLiveSlot )
        {
            if ( _listSlot[static_cast<size_t>( live._slotIndex )]._state == NetConnectionState::Connected )
                outListConnection.push_back( live._slotIndex );
        }
    }
} // namespace sw

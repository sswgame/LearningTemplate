#include "pch.h"

#include "Foundation/Network/Connection/NetSlotTable.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    NetSlotTable::NetSlotTable()
        : _slots{}
        , _liveSlots{}
        , _freeSlotSet{}
        , _slotByToken{}
        , _slotByAddress{}
        , _liveCountByRemote{}
    {
    }

    NetSlotTable::~NetSlotTable() = default;

    void NetSlotTable::reset( int32 slotCount )
    {
        _slots.clear();
        _slots.resize( static_cast<size_t>( MathUtil::max( slotCount, 0 ) ) );
        _slotByToken.clear();
        _slotByAddress.clear();
        _slotByAddress.reserve( _slots.size() * 2 );
        _liveCountByRemote.clear();
        _liveSlots.clear();
        _liveSlots.reserve( _slots.size() );
        _freeSlotSet.clear();
        for ( int32 index = 0; index < getCount(); ++index )
        {
            _freeSlotSet.insert( index );
        }
    }

    void NetSlotTable::open( int32 slotIndex, NetConnectionState state )
    {
        SW_ASSERT( ( state == NetConnectionState::Connecting || state == NetConnectionState::Connected ) && "NetSlotTable::open takes a live state" );
        const size_t removedFreeCount = _freeSlotSet.erase( slotIndex );
        SW_ASSERT( removedFreeCount == 1 && "NetSlotTable::open needs a free slot" );
        _slots[static_cast<size_t>( slotIndex )]._state      = state;
        _slots[static_cast<size_t>( slotIndex )]._connection = make_unique<NetConnection>();
        const auto liveIter                                  = VectorUtil::lowerBoundBy<&NetLiveSlot::_slotIndex>( _liveSlots, slotIndex );
        _liveSlots.insert( liveIter, NetLiveSlot{ MonotonicNanoseconds::min(), slotIndex } );
        ++_liveCountByRemote[_slots[static_cast<size_t>( slotIndex )]._address.makeLimitKey()];
    }

    void NetSlotTable::close( int32 slotIndex, bool bHoldUntilReleased )
    {
        closeLive( slotIndex, bHoldUntilReleased, false );
    }

    void NetSlotTable::closeKeepingReceived( int32 slotIndex )
    {
        closeLive( slotIndex, true, true );
    }

    void NetSlotTable::closeLive( int32 slotIndex, bool bHoldUntilReleased, bool bKeepConnection )
    {
        const optional<size_t> livePosition = findLive( slotIndex );
        SW_ASSERT( livePosition.has_value() && "NetSlotTable::close takes a live slot" );
        VectorUtil::removeAt( _liveSlots, *livePosition );
        NetEndpointSlot& slot = _slots[static_cast<size_t>( slotIndex )];
        removeLiveRemoteCount( slot._address );
        const auto tokenIter = _slotByToken.find( static_cast<uint32>( slot.getConnectionToken() ) );
        if ( tokenIter != _slotByToken.end() && tokenIter->second == slotIndex )
            _slotByToken.erase( tokenIter );
        slot._state           = NetConnectionState::Disconnected;
        slot._bReleasePending = bHoldUntilReleased ? SW_TRUE : SW_FALSE;
        if ( bKeepConnection == false )
            slot._connection.reset();
        slot._linger         = Duration::zero();
        slot._lingerDeadline = MonotonicNanoseconds::min();
        if ( bHoldUntilReleased == false )
            addFreeSlot( slotIndex );
    }

    void NetSlotTable::release( int32 slotIndex )
    {
        NetEndpointSlot& slot = _slots[static_cast<size_t>( slotIndex )];
        if ( slot._bReleasePending == SW_FALSE || slot._state != NetConnectionState::Disconnected )
            return;
        slot._bReleasePending = SW_FALSE;
        addFreeSlot( slotIndex ); // 끊김 사건을 꺼냈다 — 남겨 둔 받은 메시지도 여기서 끝난다(`closeKeepingReceived`)
    }

    void NetSlotTable::addFreeSlot( int32 slotIndex )
    {
        NetEndpointSlot& slot = _slots[static_cast<size_t>( slotIndex )];
        slot._connection.reset();
        slot._principalID = 0;
        _freeSlotSet.insert( slotIndex );
    }

    void NetSlotTable::markDue( int32 slotIndex )
    {
        const optional<size_t> livePosition = findLive( slotIndex );
        if ( livePosition.has_value() )
            _liveSlots[*livePosition]._dueTime = MonotonicNanoseconds::min();
    }

    void NetSlotTable::markAllDue()
    {
        for ( NetLiveSlot& live : _liveSlots )
        {
            live._dueTime = MonotonicNanoseconds::min();
        }
    }

    void NetSlotTable::setDueTime( int32 slotIndex, MonotonicNanoseconds dueTime )
    {
        const optional<size_t> livePosition = findLive( slotIndex );
        SW_ASSERT( livePosition.has_value() && "NetSlotTable::setDueTime takes a live slot" );
        _liveSlots[*livePosition]._dueTime = dueTime;
    }

    MonotonicNanoseconds NetSlotTable::getNextDueTime() const
    {
        MonotonicNanoseconds nextDueTime = MonotonicNanoseconds::max();
        for ( const NetLiveSlot& live : _liveSlots )
        {
            nextDueTime = MathUtil::min( live._dueTime, nextDueTime );
        }
        return nextDueTime;
    }

    void NetSlotTable::collectDueSlots( MonotonicNanoseconds now, vector<int32>& outSlots ) const
    {
        outSlots.clear();
        for ( const NetLiveSlot& live : _liveSlots )
        {
            if ( live._dueTime <= now )
                outSlots.push_back( live._slotIndex );
        }
    }

    optional<size_t> NetSlotTable::findLive( int32 slotIndex ) const
    {
        const NetLiveSlot* const pLive = VectorUtil::findSortedBy<&NetLiveSlot::_slotIndex>( _liveSlots, slotIndex );
        if ( pLive == nullptr )
            return nullopt;
        return static_cast<size_t>( pLive - _liveSlots.data() );
    }

    bool NetSlotTable::isValid( int32 slotIndex ) const
    {
        return VectorUtil::isValidIndex( _slots, slotIndex );
    }

    NetEndpointSlot* NetSlotTable::findConnected( int32 slotIndex )
    {
        NetEndpointSlot* const pSlot = VectorUtil::findAt( _slots, slotIndex );
        return pSlot != nullptr && pSlot->_state == NetConnectionState::Connected ? pSlot : nullptr;
    }

    const NetEndpointSlot* NetSlotTable::findConnected( int32 slotIndex ) const
    {
        const NetEndpointSlot* const pSlot = VectorUtil::findAt( _slots, slotIndex );
        return pSlot != nullptr && pSlot->_state == NetConnectionState::Connected ? pSlot : nullptr;
    }

    optional<int32> NetSlotTable::findByAddress( const NetAddress& address ) const
    {
        const auto iter = _slotByAddress.find( address );
        if ( iter == _slotByAddress.end() )
            return nullopt;
        return iter->second;
    }

    optional<int32> NetSlotTable::findByToken( uint32 connectionToken ) const
    {
        const auto iter = _slotByToken.find( connectionToken );
        if ( iter == _slotByToken.end() )
            return nullopt;
        return iter->second;
    }

    bool NetSlotTable::bindToken( int32 slotIndex )
    {
        const auto [iter, bInserted] = _slotByToken.emplace( static_cast<uint32>( _slots[static_cast<size_t>( slotIndex )].getConnectionToken() ), slotIndex );
        return bInserted || iter->second == slotIndex;
    }

    void NetSlotTable::bindAddress( int32 slotIndex, const NetAddress& address )
    {
        NetEndpointSlot& slot = _slots[static_cast<size_t>( slotIndex )];
        // 살아 있는 슬롯의 주소가 바뀌면(경로 이전) 주소별 수도 새 주소로 옮긴다. 아직 열지 않은 슬롯은 `open` 이 센다.
        if ( findLive( slotIndex ).has_value() )
        {
            removeLiveRemoteCount( slot._address );
            ++_liveCountByRemote[address.makeLimitKey()];
        }
        slot._address           = address;
        _slotByAddress[address] = slotIndex;
    }

    void NetSlotTable::removeLiveRemoteCount( const NetAddress& address )
    {
        const auto iter = _liveCountByRemote.find( address.makeLimitKey() );
        SW_ASSERT( iter != _liveCountByRemote.end() && "NetSlotTable: 살아 있는 슬롯의 주소가 주소별 수에 없다" );
        if ( iter == _liveCountByRemote.end() )
            return;
        --iter->second;
        if ( iter->second == 0 )
            _liveCountByRemote.erase( iter ); // 지나간 주소의 0 칸이 쌓이지 않게 한다
    }

    void NetSlotTable::unbindAddress( int32 slotIndex )
    {
        const auto iter = _slotByAddress.find( _slots[static_cast<size_t>( slotIndex )]._address );
        if ( iter != _slotByAddress.end() && iter->second == slotIndex )
            _slotByAddress.erase( iter );
    }

    optional<int32> NetSlotTable::findFreeSlot() const
    {
        if ( _freeSlotSet.empty() )
            return nullopt;
        return *_freeSlotSet.begin();
    }

    int32 NetSlotTable::countConnected() const
    {
        return ContainerUtil::countIf( _liveSlots, [this]( const NetLiveSlot& live )
        { return _slots[static_cast<size_t>( live._slotIndex )]._state == NetConnectionState::Connected; } );
    }

    int32 NetSlotTable::countLiveFromRemote( const NetAddress& remote ) const
    {
        const auto iter = _liveCountByRemote.find( remote.makeLimitKey() );
        return iter != _liveCountByRemote.end() ? iter->second : 0;
    }

    void NetSlotTable::collectConnected( vector<int32>& outConnections ) const
    {
        outConnections.clear();
        for ( const NetLiveSlot& live : _liveSlots )
        {
            if ( _slots[static_cast<size_t>( live._slotIndex )]._state == NetConnectionState::Connected )
                outConnections.push_back( live._slotIndex );
        }
    }
} // namespace sw

#include "pch.h"

#include "Foundation/Network/Connection/NetSlotTable.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    NetSlotTable::NetSlotTable()
        : _listSlot{}
        , _listLiveSlot{}
        , _uniqueFreeSlot{}
        , _mapSlotByToken{}
        , _mapSlotByAddress{}
        , _mapLiveCountByRemote{}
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
        _mapLiveCountByRemote.clear();
        _listLiveSlot.clear();
        _listLiveSlot.reserve( _listSlot.size() );
        _uniqueFreeSlot.clear();
        for ( int32 index = 0; index < getCount(); ++index )
        {
            _uniqueFreeSlot.insert( index );
        }
    }

    void NetSlotTable::open( int32 slotIndex, NetConnectionState state )
    {
        SW_ASSERT( ( state == NetConnectionState::Connecting || state == NetConnectionState::Connected ) && "NetSlotTable::open takes a live state" );
        const size_t removedFreeCount = _uniqueFreeSlot.erase( slotIndex );
        SW_ASSERT( removedFreeCount == 1 && "NetSlotTable::open needs a free slot" );
        _listSlot[static_cast<size_t>( slotIndex )]._state      = state;
        _listSlot[static_cast<size_t>( slotIndex )]._connection = make_unique<NetConnection>();
        const auto liveIter                                     = VectorUtil::lowerBoundBy<&NetLiveSlot::_slotIndex>( _listLiveSlot, slotIndex );
        _listLiveSlot.insert( liveIter, NetLiveSlot{ MonotonicNanoseconds::min(), slotIndex } );
        ++_mapLiveCountByRemote[_listSlot[static_cast<size_t>( slotIndex )]._address.makeLimitKey()];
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
        VectorUtil::removeAt( _listLiveSlot, *livePosition );
        NetEndpointSlot& slot = _listSlot[static_cast<size_t>( slotIndex )];
        removeLiveRemoteCount( slot._address );
        const auto tokenIter = _mapSlotByToken.find( static_cast<uint32>( slot.getConnectionToken() ) );
        if ( tokenIter != _mapSlotByToken.end() && tokenIter->second == slotIndex )
            _mapSlotByToken.erase( tokenIter );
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
        NetEndpointSlot& slot = _listSlot[static_cast<size_t>( slotIndex )];
        if ( slot._bReleasePending == SW_FALSE || slot._state != NetConnectionState::Disconnected )
            return;
        slot._bReleasePending = SW_FALSE;
        addFreeSlot( slotIndex ); // 끊김 사건을 꺼냈다 — 남겨 둔 받은 메시지도 여기서 끝난다(`closeKeepingReceived`)
    }

    void NetSlotTable::addFreeSlot( int32 slotIndex )
    {
        NetEndpointSlot& slot = _listSlot[static_cast<size_t>( slotIndex )];
        slot._connection.reset();
        slot._principalID = 0;
        _uniqueFreeSlot.insert( slotIndex );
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
        const NetLiveSlot* const pLive = VectorUtil::findSortedBy<&NetLiveSlot::_slotIndex>( _listLiveSlot, slotIndex );
        if ( pLive == nullptr )
            return nullopt;
        return static_cast<size_t>( pLive - _listLiveSlot.data() );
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
        NetEndpointSlot& slot = _listSlot[static_cast<size_t>( slotIndex )];
        // 살아 있는 슬롯의 주소가 바뀌면(경로 이전) 주소별 수도 새 주소로 옮긴다. 아직 열지 않은 슬롯은 `open` 이 센다.
        if ( findLive( slotIndex ).has_value() )
        {
            removeLiveRemoteCount( slot._address );
            ++_mapLiveCountByRemote[address.makeLimitKey()];
        }
        slot._address              = address;
        _mapSlotByAddress[address] = slotIndex;
    }

    void NetSlotTable::removeLiveRemoteCount( const NetAddress& address )
    {
        const auto iter = _mapLiveCountByRemote.find( address.makeLimitKey() );
        SW_ASSERT( iter != _mapLiveCountByRemote.end() && "NetSlotTable: 살아 있는 슬롯의 주소가 주소별 수에 없다" );
        if ( iter == _mapLiveCountByRemote.end() )
            return;
        --iter->second;
        if ( iter->second == 0 )
            _mapLiveCountByRemote.erase( iter ); // 지나간 주소의 0 칸이 쌓이지 않게 한다
    }

    void NetSlotTable::unbindAddress( int32 slotIndex )
    {
        const auto iter = _mapSlotByAddress.find( _listSlot[static_cast<size_t>( slotIndex )]._address );
        if ( iter != _mapSlotByAddress.end() && iter->second == slotIndex )
            _mapSlotByAddress.erase( iter );
    }

    optional<int32> NetSlotTable::findFreeSlot() const
    {
        if ( _uniqueFreeSlot.empty() )
            return nullopt;
        return *_uniqueFreeSlot.begin();
    }

    int32 NetSlotTable::countConnected() const
    {
        return ContainerUtil::countIf( _listLiveSlot, [this]( const NetLiveSlot& live )
        { return _listSlot[static_cast<size_t>( live._slotIndex )]._state == NetConnectionState::Connected; } );
    }

    int32 NetSlotTable::countLiveFromRemote( const NetAddress& remote ) const
    {
        const auto iter = _mapLiveCountByRemote.find( remote.makeLimitKey() );
        return iter != _mapLiveCountByRemote.end() ? iter->second : 0;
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

#include "pch.h"

#include "Engine/World/Physics/Scene/DebrisBudget.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    size_t DebrisBudget::lowerBound( uint64 key ) const
    {
        return static_cast<size_t>( VectorUtil::lowerBoundBy<&Record::getKey>( _records, key ) - _records.begin() );
    }

    pair<size_t, size_t> DebrisBudget::findOwnerRange( DebrisOwnerID owner ) const
    {
        const uint64 firstKey = Record::makeKey( owner, 0 );
        return make_pair( lowerBound( firstKey ), lowerBound( firstKey + ( uint64{ 1 } << 32 ) ) );
    }

    DebrisOwnerID DebrisBudget::addOwner()
    {
        return _ownerIDs.allocate();
    }

    void DebrisBudget::removeOwner( DebrisOwnerID owner )
    {
        const pair<size_t, size_t> range = findOwnerRange( owner );
        for ( size_t index = range.first; index < range.second; ++index )
        {
            _pendingRemovalCount -= _records[index]._bRemovalPending ? 1u : 0u;
        }
        _records.erase( _records.begin() + static_cast<ptrdiff_t>( range.first ), _records.begin() + static_cast<ptrdiff_t>( range.second ) );
    }

    void DebrisBudget::addBody( DebrisOwnerID owner, uint32 groupID, bool bLarge )
    {
        SW_ASSERT( owner != DebrisOwnerID::None );
        Record record;
        record._owner   = owner;
        record._groupID = groupID;
        record._age     = _nextAge++;
        record._bLarge  = bLarge;
        // 같은 키가 이미 있어도(같은 그룹을 내리지 않고 다시 올림) 그 뒤에 넣어 `removeBody` 가 오래된 기록부터 뺀다.
        _records.insert( _records.begin() + static_cast<ptrdiff_t>( lowerBound( record.getKey() + 1 ) ), record );
    }

    void DebrisBudget::removeBody( DebrisOwnerID owner, uint32 groupID )
    {
        const uint64 key   = Record::makeKey( owner, groupID );
        const size_t index = lowerBound( key );
        if ( index == _records.size() || _records[index].getKey() != key )
            return;
        _pendingRemovalCount -= _records[index]._bRemovalPending ? 1u : 0u;
        VectorUtil::removeAt( _records, index );
    }

    void DebrisBudget::planRemovals( uint32 maxBodyCount )
    {
        const uint32 keptCount = getBodyCount() - _pendingRemovalCount;
        if ( keptCount <= maxBodyCount )
            return;
        uint32 overCount = keptCount - maxBodyCount;
        _orders.clear();
        for ( uint32 index = 0; index < static_cast<uint32>( _records.size() ); ++index )
        {
            if ( _records[index]._bRemovalPending == false )
                _orders.push_back( index );
        }
        // 작은 것 먼저, 그다음 오래된 것 먼저 — 차례는 씬 전체의 나이라 어느 오브젝트가 먼저 틱했는지와 상관없다.
        VectorUtil::sort( _orders, [this]( uint32 lhs, uint32 rhs )
        {
            const Record& left  = _records[lhs];
            const Record& right = _records[rhs];
            if ( left._bLarge != right._bLarge )
                return left._bLarge == false;
            return left._age < right._age;
        } );
        for ( size_t orderIndex = 0; orderIndex < _orders.size() && overCount > 0; ++orderIndex, --overCount )
        {
            _records[_orders[orderIndex]]._bRemovalPending = true;
            ++_pendingRemovalCount;
        }
    }

    void DebrisBudget::takeRemovals( DebrisOwnerID owner, vector<uint32>& outGroupIDs )
    {
        if ( _pendingRemovalCount == 0 )
            return;
        const pair<size_t, size_t> range = findOwnerRange( owner );
        for ( size_t index = range.first; index < range.second; ++index )
        {
            if ( _records[index]._bRemovalPending )
                outGroupIDs.push_back( _records[index]._groupID );
        }
    }
} // namespace sw

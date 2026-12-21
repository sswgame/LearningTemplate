#include "pch.h"

#include "Engine/Physics/Scene/DebrisBudget.h"

#include "Core/Algorithm/VectorUtil.h"

namespace sw
{
    size_t DebrisBudget::lowerBound( uint64 key ) const
    {
        const auto it = std::lower_bound( _listRecord.begin(), _listRecord.end(), key, []( const Record& record, uint64 value )
        { return record.getKey() < value; } );
        return static_cast<size_t>( it - _listRecord.begin() );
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
            _pendingRemovalCount -= _listRecord[index]._bRemovalPending ? 1u : 0u;
        }
        _listRecord.erase( _listRecord.begin() + static_cast<ptrdiff_t>( range.first ), _listRecord.begin() + static_cast<ptrdiff_t>( range.second ) );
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
        _listRecord.insert( _listRecord.begin() + static_cast<ptrdiff_t>( lowerBound( record.getKey() + 1 ) ), record );
    }

    void DebrisBudget::removeBody( DebrisOwnerID owner, uint32 groupID )
    {
        const uint64 key   = Record::makeKey( owner, groupID );
        const size_t index = lowerBound( key );
        if ( index == _listRecord.size() || _listRecord[index].getKey() != key )
            return;
        _pendingRemovalCount -= _listRecord[index]._bRemovalPending ? 1u : 0u;
        VectorUtil::removeAt( _listRecord, index );
    }

    void DebrisBudget::planRemovals( uint32 maxBodyCount )
    {
        const uint32 keptCount = getBodyCount() - _pendingRemovalCount;
        if ( keptCount <= maxBodyCount )
            return;
        uint32 overCount = keptCount - maxBodyCount;
        _listOrder.clear();
        for ( uint32 index = 0; index < static_cast<uint32>( _listRecord.size() ); ++index )
        {
            if ( _listRecord[index]._bRemovalPending == false )
                _listOrder.push_back( index );
        }
        // 작은 것 먼저, 그다음 오래된 것 먼저 — 차례는 씬 전체의 나이라 어느 오브젝트가 먼저 틱했는지와 상관없다.
        VectorUtil::sort( _listOrder, [this]( uint32 lhs, uint32 rhs )
        {
            const Record& left  = _listRecord[lhs];
            const Record& right = _listRecord[rhs];
            if ( left._bLarge != right._bLarge )
                return left._bLarge == false;
            return left._age < right._age;
        } );
        for ( size_t orderIndex = 0; orderIndex < _listOrder.size() && overCount > 0; ++orderIndex, --overCount )
        {
            _listRecord[_listOrder[orderIndex]]._bRemovalPending = true;
            ++_pendingRemovalCount;
        }
    }

    void DebrisBudget::takeRemovals( DebrisOwnerID owner, vector<uint32>& outListGroupID )
    {
        if ( _pendingRemovalCount == 0 )
            return;
        const pair<size_t, size_t> range = findOwnerRange( owner );
        for ( size_t index = range.first; index < range.second; ++index )
        {
            if ( _listRecord[index]._bRemovalPending )
                outListGroupID.push_back( _listRecord[index]._groupID );
        }
    }
} // namespace sw

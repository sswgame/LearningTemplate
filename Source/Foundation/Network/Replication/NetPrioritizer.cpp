#include "pch.h"

#include "Foundation/Network/Replication/NetPrioritizer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    NetPrioritizer::NetPrioritizer()
        : _entries{}
        , _rankScratchList{}
    {
    }

    size_t NetPrioritizer::findLowerIndex( uint32 netObjectID ) const
    {
        return static_cast<size_t>( VectorUtil::lowerBoundBy<&Entry::_netObjectID>( _entries, netObjectID ) - _entries.begin() );
    }

    NetPrioritizer::Entry* NetPrioritizer::findEntry( uint32 netObjectID )
    {
        return VectorUtil::findSortedBy<&Entry::_netObjectID>( _entries, netObjectID );
    }

    const NetPrioritizer::Entry* NetPrioritizer::findEntry( uint32 netObjectID ) const
    {
        return VectorUtil::findSortedBy<&Entry::_netObjectID>( _entries, netObjectID );
    }

    void NetPrioritizer::beginAccumulate()
    {
        for ( Entry& entry : _entries )
        {
            entry._bTouched = SW_FALSE;
        }
    }

    void NetPrioritizer::accumulate( uint32 netObjectID, float32 priority, float32 deltaTime )
    {
        const size_t index = findLowerIndex( netObjectID );
        if ( index == _entries.size() || _entries[index]._netObjectID != netObjectID )
        {
            Entry newEntry;
            newEntry._netObjectID = netObjectID;
            _entries.insert( _entries.begin() + static_cast<ptrdiff_t>( index ), newEntry );
        }
        Entry&        entry = _entries[index];
        const float32 added = priority * deltaTime;
        // NaN · 무한은 더하지 않는다 — 누적 값이 NaN 이면 `collectOrder` 의 비교가 엄격 약순서를 깨 정렬이 정의되지 않은 동작이 되고, 그 오브젝트는 다시 0 으로 돌아오지 않는다
        if ( MathUtil::isFinite( added ) )
            entry._accumulated += added;
        entry._bTouched = SW_TRUE;
    }

    void NetPrioritizer::removeUntouched()
    {
        VectorUtil::removeIf( _entries, []( const Entry& entry )
        { return entry._bTouched == SW_FALSE; } );
    }

    void NetPrioritizer::collectOrder( vector<uint32>& outNetObjects )
    {
        _rankScratchList.assign( _entries.begin(), _entries.end() );
        VectorUtil::sort( _rankScratchList, []( const Entry& lhs, const Entry& rhs )
        { return lhs._accumulated != rhs._accumulated ? lhs._accumulated > rhs._accumulated : lhs._netObjectID < rhs._netObjectID; } );
        outNetObjects.resize( _rankScratchList.size() );
        for ( size_t index = 0; index < _rankScratchList.size(); ++index )
        {
            outNetObjects[index] = _rankScratchList[index]._netObjectID;
        }
    }

    void NetPrioritizer::markSent( uint32 netObjectID )
    {
        Entry* pEntry = findEntry( netObjectID );
        if ( pEntry == nullptr )
            return;
        pEntry->_accumulated            = 0.0f;
        pEntry->_unconfirmedAccumulated = 0.0f;
        pEntry->_bUnconfirmed           = SW_FALSE;
    }

    void NetPrioritizer::markSentUnconfirmed( uint32 netObjectID, uint32 sentTick )
    {
        Entry* pEntry = findEntry( netObjectID );
        if ( pEntry == nullptr )
            return;
        pEntry->_unconfirmedAccumulated += pEntry->_accumulated;
        pEntry->_accumulated     = 0.0f;
        pEntry->_unconfirmedTick = sentTick;
        pEntry->_bUnconfirmed    = SW_TRUE;
    }

    bool NetPrioritizer::tryGetUnconfirmedSendTick( uint32 netObjectID, uint32& outSentTick ) const
    {
        const Entry* pEntry = findEntry( netObjectID );
        if ( pEntry == nullptr || pEntry->_bUnconfirmed == SW_FALSE )
            return false;
        outSentTick = pEntry->_unconfirmedTick;
        return true;
    }

    void NetPrioritizer::resolveSend( uint32 netObjectID, bool bDelivered )
    {
        Entry* pEntry = findEntry( netObjectID );
        if ( pEntry == nullptr || pEntry->_bUnconfirmed == SW_FALSE )
            return;
        if ( bDelivered == false )
            pEntry->_accumulated += pEntry->_unconfirmedAccumulated;
        pEntry->_unconfirmedAccumulated = 0.0f;
        pEntry->_bUnconfirmed           = SW_FALSE;
    }

    void NetPrioritizer::remove( uint32 netObjectID )
    {
        Entry* pEntry = findEntry( netObjectID );
        if ( pEntry != nullptr )
            VectorUtil::removeAt( _entries, static_cast<size_t>( pEntry - _entries.data() ) );
    }

    void NetPrioritizer::clear()
    {
        _entries.clear();
        _rankScratchList.clear();
    }

    float32 NetPrioritizer::getAccumulated( uint32 netObjectID ) const
    {
        const Entry* pEntry = findEntry( netObjectID );
        return pEntry != nullptr ? pEntry->_accumulated : 0.0f;
    }
} // namespace sw

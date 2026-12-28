#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/InterestReplicationPolicy.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"

#include <algorithm>

namespace sw
{
    InterestReplicationPolicy::InterestReplicationPolicy()
        : _interest{}
        , _positionMap{}
        , _observerTable{}
        , _keyScratchList{}
        , _enterScratchList{}
        , _mergeScratchList{}
        , _unpositionedIndices{}
        , _relevancyChangedList{}
        , _relevancyCountAfterCompact{ 0 }
    {
    }

    bool InterestReplicationPolicy::initialize( float32 cellSize, float32 enterRadius, float32 leaveRadius )
    {
        const expected<void> result = _interest.initialize( cellSize, enterRadius, leaveRadius );
        if ( result.has_value() == false )
        {
            SW_LOG_ERROR_ID( "InterestReplicationPolicy.InterestReplicationPolicyRefusedCellEnter", "InterestReplicationPolicy: refused - %# (cell %#, enter %#, leave %#)", result.error(), cellSize, enterRadius, leaveRadius );
            return false;
        }
        _positionMap.clear();
        _observerTable.clear();
        _relevancyChangedList.clear();
        _relevancyCountAfterCompact = 0;
        return true;
    }

    void InterestReplicationPolicy::compactRelevancyChanged()
    {
        constexpr size_t kMinCompactSize = 256; // 작은 목록은 겹쳐도 거둘 때 한 번에 지나간다
        // 지난번 줄인 크기의 두 배를 넘을 때만 줄인다 — 서로 다른 id 가 많아도 정렬이 더하기마다 돌지 않는다(분할 상환).
        if ( _relevancyChangedList.size() <= MathUtil::max( kMinCompactSize, _relevancyCountAfterCompact * 2 ) )
            return;
        VectorUtil::sortUnique( _relevancyChangedList ); // 깨울 id 의 차례는 뜻이 없다(받는 쪽이 id 로 찾는다)
        _relevancyCountAfterCompact = _relevancyChangedList.size();
    }

    void InterestReplicationPolicy::setNetObjectPosition( uint32 netObjectID, const AbsolutePosition& position )
    {
        if ( _positionMap.insert_or_assign( netObjectID, position._value ).second )
        {
            _relevancyChangedList.push_back( netObjectID ); // 모두에게 가던 자리 없는 복제 객체가 공간 판단을 받기 시작한다
            compactRelevancyChanged();
        }
        _interest.setPoint( netObjectID, position._value );
    }

    void InterestReplicationPolicy::removeNetObject( uint32 netObjectID )
    {
        if ( _positionMap.erase( netObjectID ) > 0 )
        {
            _relevancyChangedList.push_back( netObjectID ); // 자리 없는 복제 객체가 되어 모두에게 간다
            compactRelevancyChanged();
        }
        _interest.removePoint( netObjectID );
    }

    void InterestReplicationPolicy::setObserver( int32 connectionID, const AbsolutePosition& center )
    {
        Observer* const pObserver = _observerTable.getOrCreate( connectionID, []( Observer& ) {} );
        if ( pObserver != nullptr )
            pObserver->_center = center._value;
    }

    void InterestReplicationPolicy::removeObserver( int32 connectionID )
    {
        if ( const Observer* const pObserver = _observerTable.find( connectionID ) )
            _relevancyChangedList.insert( _relevancyChangedList.end(), pObserver->_visibleList.begin(), pObserver->_visibleList.end() ); // 이 연결에 보이던 것이 빠진다
        _observerTable.reset( connectionID );
        compactRelevancyChanged();
    }

    void InterestReplicationPolicy::updateRelevancy()
    {
        for ( Observer& observer : _observerTable.getSlots() )
        {
            if ( observer._bActive == SW_FALSE )
                continue;
            // 1) 사라졌거나 나가는 반경 밖으로 간 복제 객체를 뺀다(차례는 그대로).
            (void)VectorUtil::removeIf( observer._visibleList, [this, &observer]( uint32 netObjectID )
            {
                const auto positionIt = _positionMap.find( netObjectID );
                const bool bLeaving   = positionIt == _positionMap.end() || _interest.isOutsideLeaveRadius( observer._center, positionIt->second );
                if ( bLeaving )
                    _relevancyChangedList.push_back( netObjectID ); // 휴면이어도 깨어나 받는 쪽에서 지워진다
                return bLeaving;
            } );
            // 2) 들어오는 반경 안의 복제 객체를 더한다(이미 보이면 그대로) — 정렬해 합쳐 id 오름차순 · 겹침 없음을 지킨다.
            _interest.queryEntering( observer._center, _keyScratchList );
            _enterScratchList.clear();
            for ( const SlotHandle key : _keyScratchList )
            {
                _enterScratchList.push_back( NetInterestGrid::getNetObjectID( key ) );
            }
            VectorUtil::sort( _enterScratchList );
            const auto enterEnd = std::unique( _enterScratchList.begin(), _enterScratchList.end() );
            // 새로 보이는 복제 객체는 깨운다 — 휴면 가구에 다가가면 보여야 한다.
            std::set_difference( _enterScratchList.begin(), enterEnd, observer._visibleList.begin(), observer._visibleList.end(), std::back_inserter( _relevancyChangedList ) );
            _mergeScratchList.clear();
            std::set_union( observer._visibleList.begin(), observer._visibleList.end(), _enterScratchList.begin(), enterEnd, std::back_inserter( _mergeScratchList ) );
            observer._visibleList.swap( _mergeScratchList );
        }
        compactRelevancyChanged();
    }

    bool InterestReplicationPolicy::evaluateNetObject( int32 connectionID, const NetObjectState& netObject, float32& outPriority ) const
    {
        // 자리를 알리지 않은 복제 객체는 공간 정책이 판단할 대상이 아니다 — 모두에게 보낸다(머리말).
        const auto positionIt = _positionMap.find( netObject._netObjectID );
        if ( positionIt == _positionMap.end() )
        {
            outPriority = 1.0f;
            return true;
        }
        const Observer* pObserver = _observerTable.find( connectionID );
        if ( pObserver == nullptr || std::binary_search( pObserver->_visibleList.begin(), pObserver->_visibleList.end(), netObject._netObjectID ) == false )
            return false;
        outPriority = NetInterestGrid::computeDistancePriority( 1.0f, float3::getHorizontalDistance( pObserver->_center, positionIt->second ) );
        return true;
    }

    int32 InterestReplicationPolicy::getVisibleCount( int32 connectionID ) const
    {
        const Observer* pObserver = _observerTable.find( connectionID );
        return pObserver != nullptr ? static_cast<int32>( pObserver->_visibleList.size() ) : 0;
    }

    void InterestReplicationPolicy::prepareSnapshots( const vector<NetObjectState>& worldNetObjects )
    {
        _unpositionedIndices.clear();
        for ( size_t worldIndex = 0; worldIndex < worldNetObjects.size(); ++worldIndex )
        {
            SW_ASSERT( worldIndex == 0 || worldNetObjects[worldIndex - 1]._netObjectID < worldNetObjects[worldIndex]._netObjectID ); // 합치기가 기대는 차례(endTick 이 정렬한다)
            if ( ContainerUtil::contains( _positionMap, worldNetObjects[worldIndex]._netObjectID ) == false )
                _unpositionedIndices.push_back( static_cast<uint32>( worldIndex ) );
        }
    }

    void InterestReplicationPolicy::collectWokenNetObjects( vector<uint32>& outNetObjectIDs )
    {
        outNetObjectIDs.insert( outNetObjectIDs.end(), _relevancyChangedList.begin(), _relevancyChangedList.end() );
        _relevancyChangedList.clear();
        _relevancyCountAfterCompact = 0;
    }

    void InterestReplicationPolicy::collectRelevantNetObjects( int32 connectionID, const vector<NetObjectState>& worldNetObjects, const vector<uint32>& candidates,
                                                               vector<NetRelevantObject>& outList ) const
    {
        outList.clear();
        const Observer* pObserver          = _observerTable.find( connectionID );
        size_t          unpositionedCursor = 0;
        size_t          candidateCursor    = 0;
        // 넣는 번호는 오름차순이므로 후보 목록 쪽 자리도 앞으로만 간다.
        auto isCandidate = [&candidates, &candidateCursor]( uint32 worldIndex )
        {
            while ( candidateCursor < candidates.size() && candidates[candidateCursor] < worldIndex )
            {
                ++candidateCursor;
            }
            return candidateCursor < candidates.size() && candidates[candidateCursor] == worldIndex;
        };
        // 자리 없는 복제 객체를 @p worldIndex 앞까지 차례로 넣는다(우선도 1 — `evaluateNetObject` 와 같다).
        auto flushUnpositionedBefore = [&]( uint32 worldIndex )
        {
            while ( unpositionedCursor < _unpositionedIndices.size() && _unpositionedIndices[unpositionedCursor] < worldIndex )
            {
                if ( isCandidate( _unpositionedIndices[unpositionedCursor] ) )
                    outList.push_back( NetRelevantObject{ _unpositionedIndices[unpositionedCursor], 1.0f } );
                ++unpositionedCursor;
            }
        };
        if ( pObserver != nullptr )
        {
            // 보이는 id 와 월드 목록이 둘 다 id 오름차순이다 — 월드 쪽 자리는 앞으로만 간다.
            auto worldIt = worldNetObjects.begin();
            for ( const uint32 netObjectID : pObserver->_visibleList )
            {
                worldIt = std::lower_bound( worldIt, worldNetObjects.end(), netObjectID, Ascending<&NetObjectState::_netObjectID>{} );
                if ( worldIt == worldNetObjects.end() )
                    break;
                if ( worldIt->_netObjectID != netObjectID )
                    continue; // 이번 틱 월드에 없는 복제 객체
                const auto positionIt = _positionMap.find( netObjectID );
                if ( positionIt == _positionMap.end() )
                    continue; // 자리를 지운 복제 객체는 자리 없는 복제 객체로 든다(`prepareSnapshots`)
                const uint32 worldIndex = static_cast<uint32>( worldIt - worldNetObjects.begin() );
                flushUnpositionedBefore( worldIndex );
                if ( isCandidate( worldIndex ) )
                    outList.push_back( NetRelevantObject{ worldIndex, NetInterestGrid::computeDistancePriority( 1.0f, float3::getHorizontalDistance( pObserver->_center, positionIt->second ) ) } );
            }
        }
        flushUnpositionedBefore( static_cast<uint32>( worldNetObjects.size() ) );
    }
} // namespace sw

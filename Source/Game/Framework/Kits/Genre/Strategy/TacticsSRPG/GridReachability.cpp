#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/GridReachability.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    bool GridReachability::isReachable( const int2& cell ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        return cellIndex.has_value() && _costs[*cellIndex] != kUnreached && _stoppableList[*cellIndex] != SW_FALSE;
    }

    int32 GridReachability::getCost( const int2& cell ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        return cellIndex.has_value() ? _costs[*cellIndex] : kUnreached;
    }

    void GridReachability::collectReachable( vector<int2>& outCells ) const
    {
        outCells.clear();
        for ( int32 index = 0; index < _topology.getCellCount(); ++index )
        {
            if ( _costs[static_cast<size_t>( index )] != kUnreached && _stoppableList[static_cast<size_t>( index )] != SW_FALSE )
                outCells.push_back( _topology.toCell( index ) );
        }
    }

    bool GridReachability::tryMakePath( const int2& cell, vector<int2>& outCells ) const
    {
        outCells.clear();
        const optional<int32> cellIndex = _topology.findIndex( cell );
        if ( cellIndex.has_value() == false || _costs[static_cast<size_t>( *cellIndex )] == kUnreached )
            return false;
        for ( int32 index = *cellIndex; index >= 0; index = _parents[static_cast<size_t>( index )] )
        {
            outCells.push_back( _topology.toCell( index ) );
        }
        VectorUtil::reverse( outCells );
        return true;
    }

    void GridReachability::collectRangeCells( const int2& center, int32 minRange, int32 maxRange, const GridTopology& topology, vector<int2>& outCells )
    {
        outCells.clear();
        // 격자 안으로 자른 사각형만 돈다 — 사거리가 격자보다 크면(전장 끝까지 닿는 포) 격자 밖 칸을 사거리² 번 돌았고, `-maxRange` · `center + offset` 이 int32 를 넘었다.
        // 경계와 거리는 int64 로 센다. 차례(y 오름 → x 오름)는 예전과 같다.
        if ( maxRange < 0 )
            return;
        const int64 range  = maxRange;
        const int32 firstY = static_cast<int32>( MathUtil::max<int64>( int64{ center._y } - range, 0 ) );
        const int32 lastY  = static_cast<int32>( MathUtil::min<int64>( int64{ center._y } + range, int64{ topology._height } - 1 ) );
        const int32 firstX = static_cast<int32>( MathUtil::max<int64>( int64{ center._x } - range, 0 ) );
        const int32 lastX  = static_cast<int32>( MathUtil::min<int64>( int64{ center._x } + range, int64{ topology._width } - 1 ) );
        for ( int32 y = firstY; y <= lastY; ++y )
        {
            for ( int32 x = firstX; x <= lastX; ++x )
            {
                const int64 distance = MathUtil::abs( int64{ x } - center._x ) + MathUtil::abs( int64{ y } - center._y );
                if ( distance < minRange || distance > range )
                    continue;
                outCells.push_back( int2{ x, y } );
            }
        }
    }

    void GridReachability::collectAttackCells( int32 minRange, int32 maxRange, vector<int2>& outCells ) const
    {
        outCells.clear();
        // 한 칸을 한 번만 — 표시는 재사용 스크래치에(호출마다 W × H 를 잡지 않는다).
        _cellMarks.begin( _topology.getCellCount() );
        vector<int2> stands;
        vector<int2> ranges;
        collectReachable( stands );
        for ( const int2& stand : stands )
        {
            collectRangeCells( stand, minRange, maxRange, _topology, ranges );
            for ( const int2& cell : ranges )
            {
                if ( _cellMarks.visit( _topology.toIndex( cell ), constant::invalid_index::kInt32 ) )
                    outCells.push_back( cell );
            }
        }
    }
} // namespace sw

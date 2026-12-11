#include "pch.h"

#include "Game/Framework/Runtime/Character/Navigation/GridReachability.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    bool GridReachability::isReachable( const int2& cell ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        return cellIndex.has_value() && _listCost[*cellIndex] != kUnreached && _listStoppable[*cellIndex] != SW_FALSE;
    }

    int32 GridReachability::getCost( const int2& cell ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        return cellIndex.has_value() ? _listCost[*cellIndex] : kUnreached;
    }

    void GridReachability::collectReachable( vector<int2>& outListCell ) const
    {
        outListCell.clear();
        for ( int32 index = 0; index < _topology.getCellCount(); ++index )
        {
            if ( _listCost[static_cast<size_t>( index )] != kUnreached && _listStoppable[static_cast<size_t>( index )] != SW_FALSE )
                outListCell.push_back( _topology.toCell( index ) );
        }
    }

    bool GridReachability::makePath( const int2& cell, vector<int2>& outListCell ) const
    {
        outListCell.clear();
        const optional<int32> cellIndex = _topology.findIndex( cell );
        if ( cellIndex.has_value() == false || _listCost[static_cast<size_t>( *cellIndex )] == kUnreached )
            return false;
        for ( int32 index = *cellIndex; index >= 0; index = _listParent[static_cast<size_t>( index )] )
        {
            outListCell.push_back( _topology.toCell( index ) );
        }
        VectorUtil::reverse( outListCell );
        return true;
    }

    void GridReachability::collectRangeCells( const int2& center, int32 minRange, int32 maxRange, int32 width, int32 height, vector<int2>& outListCell )
    {
        outListCell.clear();
        for ( int32 offsetY = -maxRange; offsetY <= maxRange; ++offsetY )
        {
            for ( int32 offsetX = -maxRange; offsetX <= maxRange; ++offsetX )
            {
                const int32 distance = MathUtil::abs( offsetX ) + MathUtil::abs( offsetY );
                const int2  cell{ center._x + offsetX, center._y + offsetY };
                const bool  bOutsideRange = distance < minRange || distance > maxRange || cell._x < 0 || cell._y < 0 || cell._x >= width || cell._y >= height;
                if ( bOutsideRange )
                    continue;
                outListCell.push_back( cell );
            }
        }
    }

    void GridReachability::collectAttackCells( int32 minRange, int32 maxRange, vector<int2>& outListCell ) const
    {
        outListCell.clear();
        // 한 칸을 한 번만 — 표시는 재사용 스크래치에(호출마다 W × H 를 잡지 않는다).
        _cellMarks.begin( _topology.getCellCount() );
        vector<int2> listStand;
        vector<int2> listRange;
        collectReachable( listStand );
        for ( const int2& stand : listStand )
        {
            collectRangeCells( stand, minRange, maxRange, _topology._width, _topology._height, listRange );
            for ( const int2& cell : listRange )
            {
                if ( _cellMarks.visit( computeIndex( cell ), constant::invalid_index::kInt32 ) )
                    outListCell.push_back( cell );
            }
        }
    }
} // namespace sw

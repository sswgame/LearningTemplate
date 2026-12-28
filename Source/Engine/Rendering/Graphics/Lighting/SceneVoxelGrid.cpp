#include "pch.h"

#include "Engine/Rendering/Graphics/Lighting/SceneVoxelGrid.h"

namespace sw
{
    SceneVoxelGrid SceneVoxelGrid::make( const AABB& bounds, float32 targetCellSize )
    {
        SceneVoxelGrid grid;
        if ( bounds.isValid() == false || targetCellSize <= 0.0f )
            return grid;
        const float3  size         = bounds._max - bounds._min;
        const float32 longest      = MathUtil::max( size._x, MathUtil::max( size._y, size._z ) );
        float32       cellSize     = targetCellSize;
        const float32 maxCellCount = static_cast<float32>( kMaxCellsPerAxis );
        if ( longest / cellSize > maxCellCount )
            cellSize = longest / maxCellCount;
        grid._origin   = bounds._min;
        grid._cellSize = cellSize;
        grid._dimX     = MathUtil::max( MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( size._x / cellSize ) ), 1u );
        grid._dimY     = MathUtil::max( MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( size._y / cellSize ) ), 1u );
        grid._dimZ     = MathUtil::max( MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( size._z / cellSize ) ), 1u );
        return grid;
    }

    AABB SceneVoxelGrid::getBounds() const
    {
        const float3 size{ static_cast<float32>( _dimX ) * _cellSize, static_cast<float32>( _dimY ) * _cellSize, static_cast<float32>( _dimZ ) * _cellSize };
        return AABB{ _origin, _origin + size };
    }

    SceneVoxelGrid::CellRange SceneVoxelGrid::getFullRange() const
    {
        CellRange range{};
        range._lastArray[0] = _dimX - 1u;
        range._lastArray[1] = _dimY - 1u;
        range._lastArray[2] = _dimZ - 1u;
        return range;
    }

    bool SceneVoxelGrid::tryGetCellRange( const AABB& box, CellRange& outRange ) const
    {
        if ( isEmpty() || box.isValid() == false )
            return false;
        const float3  low  = box._min - _origin;
        const float3  high = box._max - _origin;
        const float32 lowArray[3]{ low._x, low._y, low._z };
        const float32 highArray[3]{ high._x, high._y, high._z };
        const uint32  dims[3]{ _dimX, _dimY, _dimZ };
        for ( uint32 axis = 0; axis < 3; ++axis )
        {
            // 상자가 격자 밖이면 덮는 칸이 없다.
            const float32 gridExtent = static_cast<float32>( dims[axis] ) * _cellSize;
            if ( highArray[axis] < 0.0f || lowArray[axis] > gridExtent )
                return false;
            outRange._firstArray[axis] = MathUtil::min( static_cast<uint32>( MathUtil::max( MathUtil::floor( lowArray[axis] / _cellSize ), 0.0f ) ), dims[axis] - 1u );
            outRange._lastArray[axis]  = MathUtil::min( static_cast<uint32>( MathUtil::max( MathUtil::floor( highArray[axis] / _cellSize ), 0.0f ) ), dims[axis] - 1u );
        }
        return true;
    }

    AABB SceneVoxelGrid::computeRangeBounds( const CellRange& range ) const
    {
        const float3 first{ static_cast<float32>( range._firstArray[0] ), static_cast<float32>( range._firstArray[1] ), static_cast<float32>( range._firstArray[2] ) };
        const float3 end{ static_cast<float32>( range._lastArray[0] + 1u ), static_cast<float32>( range._lastArray[1] + 1u ), static_cast<float32>( range._lastArray[2] + 1u ) };
        return AABB{ _origin + first * _cellSize, _origin + end * _cellSize };
    }
} // namespace sw

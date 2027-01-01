#include "pch.h"

#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 걸음 규칙 하나입니다(`NavGrid::canStep` · `NavGrid::buildStepMask`). @p isWalkable( x, y ) 는 격자 밖에서 거짓이어야 합니다. */
        template <typename TIsWalkable>
        bool isStepOpen( const int2& from, int32 direction, TIsWalkable&& isWalkable )
        {
            const int2 next = GridTopology::getNeighbor( from, direction );
            if ( isWalkable( next._x, next._y ) == false )
                return false;
            return direction < GridTopology::kOrthogonalCount || ( isWalkable( next._x, from._y ) && isWalkable( from._x, next._y ) );
        }
    } // namespace

    NavGrid::NavGrid()
        : _listCost{}
        , _origin{ 0.0f, 0.0f, 0.0f }
        , _cellSize{ 1.0f }
        , _topology{}
        , _revision{ 0 }
    {
    }

    bool NavGrid::initialize( int32 width, int32 height, float32 cellSize, const float3& origin )
    {
        // 칸 수가 1 미만이거나 칸 크기가 0 이하이면 맞추지 않고 거절한다(예전에는 `max( 1, … )` · 크기 1.0 으로 조용히 바꿨다).
        // NaN 크기는 `<= 0` 을 지나고, 셀 수가 int32 를 넘으면 `getCellCount` 가 음수라 배열 크기가 터지므로 함께 거절한다.
        const bool bInvalid = width < 1 || height < 1 || GridTopology::isValidSize( width, height ) == false || MathUtil::isFinite( cellSize ) == false || cellSize <= 0.0f || origin.isFinite() == false;
        if ( bInvalid )
        {
            SW_LOG_ERROR_ID( "NavGrid.NavGridRefusedXCells", "NavGrid: refused %# x %# cells of size %# - both counts must be at least 1 and the size must be positive", width, height, cellSize );
            return false;
        }
        _topology = GridTopology( width, height );
        _cellSize = cellSize;
        _origin   = origin;
        _listCost.assign( static_cast<size_t>( _topology.getCellCount() ), kNavDefaultCost );
        ++_revision;
        return true;
    }

    void NavGrid::setCost( int32 x, int32 y, uint8 cost )
    {
        const optional<size_t> cellIndex = _topology.findOffset( x, y );
        if ( cellIndex.has_value() == false )
            return;
        // 0 은 휴리스틱을 깨뜨린다(공짜 칸). 바꾼 값으로 견줘야 같은 0 을 다시 넣을 때 리비전이 오르지 않는다(흐름장 · 경로 캐시를 버리지 않는다).
        const uint8 safeCost = cost == 0 ? 1 : cost;
        uint8&      slot     = _listCost[*cellIndex];
        if ( slot == safeCost )
            return;
        slot = safeCost;
        ++_revision;
    }

    void NavGrid::setAreaCost( int32 minX, int32 minY, int32 maxX, int32 maxY, uint8 cost )
    {
        const uint8 safeCost = cost == 0 ? 1 : cost;
        bool        bChanged = false;
        for ( int32 y = MathUtil::max( 0, minY ); y <= MathUtil::min( _topology._height - 1, maxY ); ++y )
        {
            for ( int32 x = MathUtil::max( 0, minX ); x <= MathUtil::min( _topology._width - 1, maxX ); ++x )
            {
                uint8& slot = _listCost[static_cast<size_t>( _topology.toIndex( x, y ) )];
                bChanged    = bChanged || slot != safeCost;
                slot        = safeCost;
            }
        }
        if ( bChanged )
            ++_revision;
    }

    int2 NavGrid::computeCell( const float3& worldPosition ) const
    {
        return int2{ GridTopology::floorToCoordinate( ( worldPosition._x - _origin._x ) / _cellSize ), GridTopology::floorToCoordinate( ( worldPosition._z - _origin._z ) / _cellSize ) };
    }

    float3 NavGrid::computeCellCenter( const int2& cell ) const
    {
        return float3{ _origin._x + ( static_cast<float32>( cell._x ) + 0.5f ) * _cellSize, _origin._y, _origin._z + ( static_cast<float32>( cell._y ) + 0.5f ) * _cellSize };
    }

    bool NavGrid::canStep( const int2& from, int32 direction ) const
    {
        return isStepOpen( from, direction, [this]( int32 x, int32 y )
        { return isWalkable( x, y ); } );
    }

    void NavGrid::buildStepMask( vector<uint8>& outListStepMask ) const
    {
        outListStepMask.assign( _listCost.size(), uint8{ 0 } );
        // 셀 × 방향만큼 돌아, 검사 구성에서 비싼 벡터 읽기는 포인터를 받을 때 한 번만 한다
        const uint8* const pCost     = _listCost.data();
        uint8*             pStepMask = outListStepMask.data();
        const auto         isOpen    = [this, pCost]( int32 x, int32 y )
        { return _topology.isInside( x, y ) && pCost[_topology.toOffset( x, y )] != kNavBlockedCost; };
        for ( int32 y = 0; y < _topology._height; ++y )
        {
            for ( int32 x = 0; x < _topology._width; ++x, ++pStepMask )
            {
                for ( int32 direction = 0; direction < GridTopology::kNeighborCount; ++direction )
                {
                    if ( isStepOpen( int2{ x, y }, direction, isOpen ) )
                        *pStepMask = static_cast<uint8>( *pStepMask | ( 1u << direction ) );
                }
            }
        }
    }

    bool NavGrid::hasLineOfSight( const int2& from, const int2& to ) const
    {
        // 슈퍼커버 선 — 선이 모서리를 정확히 지나면 양옆 칸을 모두 본다(대각선 틈 빠지기 막기).
        int32       x      = from._x;
        int32       y      = from._y;
        const int32 deltaX = MathUtil::abs( to._x - from._x );
        const int32 deltaY = MathUtil::abs( to._y - from._y );
        const int32 stepX  = to._x > from._x ? 1 : -1;
        const int32 stepY  = to._y > from._y ? 1 : -1;
        int32       error  = deltaX - deltaY;
        if ( isWalkable( x, y ) == false )
            return false;
        for ( int32 stepIndex = 0; stepIndex < deltaX + deltaY; ++stepIndex )
        {
            const int32 doubled = 2 * error;
            if ( -deltaY < doubled && doubled < deltaX )
            {
                // 정확히 모서리 — 대각선 한 걸음 대신 두 이웃이 다 열려 있어야 한다.
                if ( isWalkable( x + stepX, y ) == false || isWalkable( x, y + stepY ) == false )
                    return false;
                error -= deltaY;
                error += deltaX;
                x += stepX;
                y += stepY;
                ++stepIndex;
            }
            else if ( doubled > -deltaY )
            {
                error -= deltaY;
                x += stepX;
            }
            else
            {
                error += deltaX;
                y += stepY;
            }
            if ( isWalkable( x, y ) == false )
                return false;
        }
        return true;
    }

    bool NavGrid::tryGetNearestWalkable( const int2& cell, int32 maxRadius, int2& outCell ) const
    {
        if ( isWalkable( cell ) )
        {
            outCell = cell;
            return true;
        }
        // 고리로 넓혀 간다 — 같은 고리 안에서는 실제 거리(제곱)가 가장 짧은 칸.
        for ( int32 radius = 1; radius <= maxRadius; ++radius )
        {
            int32 bestDistance = constant::InvalidIndex::kInt32;
            for ( int32 dy = -radius; dy <= radius; ++dy )
            {
                for ( int32 dx = -radius; dx <= radius; ++dx )
                {
                    if ( MathUtil::max( MathUtil::abs( dx ), MathUtil::abs( dy ) ) != radius || isWalkable( cell._x + dx, cell._y + dy ) == false )
                        continue;
                    const int32 distance = dx * dx + dy * dy;
                    if ( bestDistance < 0 || distance < bestDistance )
                    {
                        bestDistance = distance;
                        outCell      = int2{ cell._x + dx, cell._y + dy };
                    }
                }
            }
            if ( bestDistance >= 0 )
                return true;
        }
        return false;
    }
} // namespace sw

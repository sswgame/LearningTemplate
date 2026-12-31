#include "pch.h"

#include "Game/Framework/Runtime/Character/Navigation/GridPathfinder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Game/Framework/Runtime/Character/Navigation/NavAgent.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

namespace sw
{
    GridPathfinder::GridPathfinder()
        : _listCostSoFar{}
        , _listParent{}
        , _listGeneration{}
        , _listOpen{}
        , _generation{ 0 }
        , _pCachedGrid{ nullptr }
        , _gridRevision{ 0xffffffffu }
        , _gridCellCount{ 0 }
        , _minCellCost{ 1.0f }
        , _lastExpansionCount{ 0 }
    {
    }

    void GridPathfinder::prepare( const NavGrid& grid )
    {
        const int32 cellCount  = grid.getWidth() * grid.getHeight();
        const bool  bOtherGrid = &grid != _pCachedGrid || cellCount != _gridCellCount;
        if ( cellCount != _gridCellCount )
        {
            _gridCellCount = cellCount;
            _listCostSoFar.assign( static_cast<size_t>( cellCount ), 0.0f );
            _listParent.assign( static_cast<size_t>( cellCount ), int32{ constant::InvalidIndex::kInt32 } );
            _listGeneration.assign( static_cast<size_t>( cellCount ), 0u );
            _generation = 0;
        }
        if ( bOtherGrid || grid.getRevision() != _gridRevision )
        {
            _pCachedGrid  = &grid;
            _gridRevision = grid.getRevision();
            uint8 minCost = kNavBlockedCost;
            for ( int32 y = 0; y < grid.getHeight(); ++y )
            {
                for ( int32 x = 0; x < grid.getWidth(); ++x )
                {
                    minCost = MathUtil::min( minCost, grid.getCost( x, y ) );
                }
            }
            _minCellCost = static_cast<float32>( minCost == kNavBlockedCost ? 1 : minCost );
        }
        // 세대 번호 — 칸마다 "보았음(_stamp)" · "닫힘(_stamp + 1)" 을 쓰므로 2 씩 오른다. 감기면 한 번 비운다.
        _generation += 2;
        if ( _generation < 2 )
        {
            _listGeneration.assign( _listGeneration.size(), 0u );
            _generation = 2;
        }
        _listOpen.clear();
    }

    float32 GridPathfinder::computeHeuristic( const int2& from, const int2& to ) const
    {
        const int32 dx       = MathUtil::abs( to._x - from._x );
        const int32 dy       = MathUtil::abs( to._y - from._y );
        const int32 straight = MathUtil::max( dx, dy ) - MathUtil::min( dx, dy );
        const int32 diagonal = MathUtil::min( dx, dy );
        return _minCellCost * ( static_cast<float32>( straight ) + MathUtil::kSqrt2 * static_cast<float32>( diagonal ) );
    }

    float32 GridPathfinder::computeNearestHeuristic( const NavGrid& grid, const PathQuery& query ) const
    {
        if ( grid.isInside( query._goal ) == false || grid.isWalkable( query._goal ) )
            return 0.0f;
        // 고리 r 의 칸은 휴리스틱이 r 칸보다 작지 않다. 시작 칸은 걸을 수 있으므로 그 값이 첫 상한이다.
        float32 nearest = computeHeuristic( query._start, query._goal );
        for ( int32 radius = 1; _minCellCost * static_cast<float32>( radius ) < nearest; ++radius )
        {
            for ( int32 dy = -radius; dy <= radius; ++dy )
            {
                const bool  bFullRow = MathUtil::abs( dy ) == radius; // 위아래 줄은 모든 칸, 가운데 줄은 양 끝만 고리다
                const int32 step     = bFullRow ? 1 : 2 * radius;
                for ( int32 dx = -radius; dx <= radius; dx += step )
                {
                    const int2 cell{ query._goal._x + dx, query._goal._y + dy };
                    if ( grid.isWalkable( cell ) )
                        nearest = MathUtil::min( nearest, computeHeuristic( cell, query._goal ) );
                }
            }
        }
        return nearest;
    }

    GridPathResult GridPathfinder::buildPath( const NavGrid& grid, const PathQuery& query, vector<int2>& outListCell )
    {
        outListCell.clear();
        _lastExpansionCount = 0;
        if ( grid.isWalkable( query._start ) == false )
            return GridPathResult::InvalidStart;
        prepare( grid );
        // 막힌 목표(광물 · 건물 칸)에는 닿을 수 없어, 끊지 않으면 갈 수 있는 칸을 모두 펼친 뒤에야 부분 경로를 낸다.
        const float32 nearestHeuristic = computeNearestHeuristic( grid, query );

        const int32 width       = grid.getWidth();
        const int32 startIndex  = grid.computeIndex( query._start );
        const bool  bGoalInside = grid.isInside( query._goal );
        const int32 goalIndex   = bGoalInside ? grid.computeIndex( query._goal ) : int32{ constant::InvalidIndex::kInt32 };

        _listCostSoFar[static_cast<size_t>( startIndex )]  = 0.0f;
        _listParent[static_cast<size_t>( startIndex )]     = constant::InvalidIndex::kInt32;
        _listGeneration[static_cast<size_t>( startIndex )] = _generation;
        _listOpen.push_back( OpenEntry{ computeHeuristic( query._start, query._goal ), startIndex } );

        int32       bestIndex      = startIndex;
        float32     bestHeuristic  = computeHeuristic( query._start, query._goal );
        bool        bReached       = false;
        const int32 directionCount = query._bAllowDiagonal != SW_FALSE ? 8 : 4;
        while ( _listOpen.empty() == false )
        {
            std::pop_heap( _listOpen.begin(), _listOpen.end(), &OpenEntry::isWorse );
            const OpenEntry current = _listOpen.back();
            _listOpen.pop_back();
            uint32& currentGeneration = _listGeneration[static_cast<size_t>( current._index )];
            if ( currentGeneration == _generation + 1 )
                continue; // 더 싼 길로 이미 닫혔다(힙의 낡은 항목)
            currentGeneration = _generation + 1;

            if ( current._index == goalIndex )
            {
                bestIndex = current._index;
                bReached  = true;
                break;
            }
            const int2    cell{ current._index % width, current._index / width };
            const float32 heuristic = computeHeuristic( cell, query._goal );
            if ( heuristic < bestHeuristic )
            {
                bestHeuristic = heuristic;
                bestIndex     = current._index;
            }
            ++_lastExpansionCount;
            const bool bBudgetSpent = query._maxExpansions > 0 && _lastExpansionCount >= query._maxExpansions;
            // 더 가까운 칸은 없다. 고르는 칸은 먼저 닫힌 가장 가까운 칸이고 닫힌 칸의 부모는 바뀌지 않으므로, 끝까지 펼친 것과 같은 경로다.
            if ( bBudgetSpent || bestHeuristic <= nearestHeuristic )
                break;

            const float32 costSoFar = _listCostSoFar[static_cast<size_t>( current._index )];
            for ( int32 direction = 0; direction < directionCount; ++direction )
            {
                if ( grid.canStep( cell, direction ) == false )
                    continue;
                const int2  next           = GridTopology::getNeighbor( cell, direction ); // 앞 넷이 직교, 뒤 넷이 대각선
                const bool  bDiagonal      = direction >= 4;
                const int32 nextIndex      = grid.computeIndex( next );
                uint32&     nextGeneration = _listGeneration[static_cast<size_t>( nextIndex )];
                if ( nextGeneration == _generation + 1 )
                    continue;
                const float32 stepCost = static_cast<float32>( grid.getCost( next._x, next._y ) ) * ( bDiagonal ? MathUtil::kSqrt2 : 1.0f );
                const float32 newCost  = costSoFar + stepCost;
                if ( nextGeneration == _generation && newCost >= _listCostSoFar[static_cast<size_t>( nextIndex )] )
                    continue;
                nextGeneration                                   = _generation;
                _listCostSoFar[static_cast<size_t>( nextIndex )] = newCost;
                _listParent[static_cast<size_t>( nextIndex )]    = current._index;
                _listOpen.push_back( OpenEntry{ newCost + computeHeuristic( next, query._goal ), nextIndex } );
                std::push_heap( _listOpen.begin(), _listOpen.end(), &OpenEntry::isWorse );
            }
        }

        if ( bReached == false && query._bAcceptPartial == SW_FALSE )
            return GridPathResult::NoPath;

        for ( int32 index = bestIndex; index >= 0; index = _listParent[static_cast<size_t>( index )] )
        {
            outListCell.push_back( int2{ index % width, index / width } );
            if ( index == startIndex )
                break;
        }
        VectorUtil::reverse( outListCell );
        if ( query._bSmooth != SW_FALSE )
            smoothPath( grid, outListCell );
        return bReached ? GridPathResult::Found : GridPathResult::Partial;
    }

    void GridPathfinder::smoothPath( const NavGrid& grid, vector<int2>& inoutListCell ) const
    {
        // 줄 당기기 — 지금 칸에서 시선이 닿는 가장 먼 칸으로 건너뛴다. 값이 다른 칸(길 · 늪)을 가로지를 수 있으므로 값이 다 같은 구간에서 가장 잘 맞는다.
        if ( inoutListCell.size() <= 2 )
            return;
        // 앞으로 한 칸씩 — 기준점에서 다음 칸이 안 보이면 지금 칸을 꺾는 점으로 남긴다. 시선 검사가 칸 수만큼이라 긴 경로도 선형이다.
        vector<int2> listSmoothed;
        listSmoothed.reserve( inoutListCell.size() );
        listSmoothed.push_back( inoutListCell[0] );
        size_t anchor = 0;
        for ( size_t cellIndex = 1; cellIndex + 1 < inoutListCell.size(); ++cellIndex )
        {
            if ( grid.hasLineOfSight( inoutListCell[anchor], inoutListCell[cellIndex + 1] ) )
                continue;
            listSmoothed.push_back( inoutListCell[cellIndex] );
            anchor = cellIndex;
        }
        listSmoothed.push_back( inoutListCell.back() );
        inoutListCell.swap( listSmoothed );
    }

    void GridPathfinder::makeWorldPath( const NavGrid& grid, const vector<int2>& listCell, vector<float3>& outListPoint )
    {
        outListPoint.clear();
        outListPoint.reserve( listCell.size() );
        for ( const int2& cell : listCell )
        {
            outListPoint.push_back( grid.computeCellCenter( cell ) );
        }
    }

    GridPathSolver::GridPathSolver( const NavGrid& grid )
        : _pGrid{ &grid }
        , _listPathfinder{}
        , _pChunkPathfinder{ nullptr }
    {
    }

    void GridPathSolver::prepareBatch( vector<Job>& /*inoutListJob*/, uint32 chunkCount )
    {
        if ( _listPathfinder.size() < chunkCount )
            _listPathfinder.resize( chunkCount );
        _pChunkPathfinder = _listPathfinder.data();
    }

    void GridPathSolver::solve( Job& inoutJob, uint32 chunkIndex )
    {
        inoutJob._result = NavAgent::planPath( *_pGrid, _pChunkPathfinder[chunkIndex], inoutJob._from, inoutJob._target, inoutJob._listPoint );
    }
} // namespace sw

#include "pch.h"

#include "Game/Framework/Runtime/Character/Navigation/FlowField.h"

#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

namespace sw
{
    namespace
    {
        constexpr int32 kGoalSnapRadius = 16;

        constexpr float32 kFlowFieldUnreached = -1.0f;
    } // namespace

    FlowField::FlowField()
        : _listDistance{}
        , _listDirection{}
        , _listOpen{}
        , _listStepMask{}
        , _topology{}
        , _pGrid{ nullptr }
        , _gridRevision{ 0xffffffffu }
    {
    }

    int32 FlowField::build( const NavGrid& grid, const vector<int2>& listGoal )
    {
        _topology              = GridTopology( grid.getWidth(), grid.getHeight() );
        _pGrid                 = &grid;
        _gridRevision          = grid.getRevision();
        const size_t cellCount = static_cast<size_t>( _topology.getCellCount() );
        _listDistance.assign( cellCount, kFlowFieldUnreached );
        _listDirection.assign( cellCount, kNoDirection );
        _listOpen.clear();
        grid.buildStepMask( _listStepMask );
        // 셀 × 방향만큼 도는 아래 두 순회는 포인터로 읽는다(검사 구성의 벡터 읽기는 원소마다 원자 계수기를 적는다). 이웃 번호는 걸음 비트가 켜진 방향에만 더해 격자를 벗어나지 않는다
        float32* const     pDistance = _listDistance.data();
        const uint8* const pStepMask = _listStepMask.data();
        int32              arrNeighborOffset[GridTopology::kNeighborCount]{};
        for ( int32 direction = 0; direction < GridTopology::kNeighborCount; ++direction )
        {
            arrNeighborOffset[direction] = GridTopology::kArrOffset[direction]._y * _topology._width + GridTopology::kArrOffset[direction]._x;
        }
        for ( const int2& goal : listGoal )
        {
            if ( grid.isWalkable( goal ) == false )
                continue;
            pDistance[grid.computeIndex( goal )] = 0.0f;
            OpenEntry::push( _listOpen, 0.0f, grid.computeIndex( goal ) );
        }

        // 거꾸로 퍼진다 — 이웃 n 에서 이 칸 c 로 오는 비용은 c 에 들어가는 값이다(경로 찾기와 같은 비용).
        int32 reachedCount = 0;
        while ( _listOpen.empty() == false )
        {
            const OpenEntry current = OpenEntry::pop( _listOpen );
            if ( current._cost > pDistance[current._index] )
                continue;
            ++reachedCount;
            const int2    cell      = _topology.toCell( current._index );
            const float32 enterCost = static_cast<float32>( grid.getCost( cell._x, cell._y ) );
            for ( int32 direction = 0; direction < GridTopology::kNeighborCount; ++direction )
            {
                if ( ( pStepMask[current._index] & ( 1u << direction ) ) == 0 )
                    continue;
                const int32   nextIndex = current._index + arrNeighborOffset[direction];
                const float32 distance  = current._cost + enterCost * ( direction >= GridTopology::kOrthogonalCount ? MathUtil::kSqrt2 : 1.0f );
                float32&      slot      = pDistance[nextIndex];
                if ( 0.0f <= slot && slot <= distance )
                    continue;
                slot = distance;
                OpenEntry::push( _listOpen, distance, nextIndex );
            }
        }

        // 방향 — 거리가 가장 작은 이웃(갈 수 있는 걸음만).
        int8* const pDirection = _listDirection.data();
        for ( int32 index = 0; index < _topology.getCellCount(); ++index )
        {
            if ( pDistance[index] <= 0.0f )
                continue; // 목적지이거나 닿지 못했다
            float32 bestDistance = pDistance[index];
            for ( int32 direction = 0; direction < GridTopology::kNeighborCount; ++direction )
            {
                if ( ( pStepMask[index] & ( 1u << direction ) ) == 0 )
                    continue;
                const float32 neighborDistance = pDistance[index + arrNeighborOffset[direction]];
                if ( 0.0f <= neighborDistance && neighborDistance < bestDistance )
                {
                    bestDistance      = neighborDistance;
                    pDirection[index] = static_cast<int8>( direction );
                }
            }
        }
        return reachedCount;
    }

    int32 FlowField::buildToCell( const NavGrid& grid, const int2& goal )
    {
        int2 target = goal;
        // 근처에 걸을 셀이 없으면 막힌 목표 그대로다 — `build` 가 막힌 목표를 건너뛰어 빈 흐름장이 된다.
        (void)grid.tryGetNearestWalkable( goal, kGoalSnapRadius, target );
        vector<int2> listGoal;
        listGoal.push_back( target );
        return build( grid, listGoal );
    }

    int8 FlowField::getDirectionIndex( const int2& cell ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( cell );
        return cellIndex.has_value() ? _listDirection[*cellIndex] : kNoDirection;
    }

    int2 FlowField::getNextCell( const int2& cell ) const
    {
        const int8 direction = getDirectionIndex( cell );
        if ( direction == kNoDirection )
            return cell;
        return GridTopology::getNeighbor( cell, direction );
    }

    float3 FlowField::sampleDirection( const NavGrid& grid, const float3& worldPosition ) const
    {
        const int2 cell      = grid.computeCell( worldPosition );
        const int8 direction = getDirectionIndex( cell );
        if ( direction == kNoDirection )
            return float3{ 0.0f, 0.0f, 0.0f };
        // 다음 칸 가운데를 향한다 — 칸 안의 어디에 있든 칸 사이를 미끄러지지 않고 가운데로 모인다.
        const float3 toNext = grid.computeCellCenter( getNextCell( cell ) ) - worldPosition;
        return float3{ toNext._x, 0.0f, toNext._z }.normalizedOr( float3{}, MathUtil::kEpsilon );
    }

    bool FlowField::isStale( const NavGrid& grid ) const
    {
        return &grid != _pGrid || grid.getRevision() != _gridRevision || grid.getWidth() != _topology._width || grid.getHeight() != _topology._height;
    }

    const FlowField* FlowFieldCache::acquire( const NavGrid& grid, const int2& goal )
    {
        Slot* pFree = nullptr;
        for ( Slot& slot : _listSlot )
        {
            if ( slot._userCount > 0 && slot._goal == goal )
            {
                ++slot._userCount;
                return &slot._field;
            }
            if ( slot._userCount == 0 && pFree == nullptr )
                pFree = &slot;
        }
        if ( pFree == nullptr )
            pFree = &_listSlot.emplace_back();
        pFree->_goal      = goal;
        pFree->_userCount = 1;
        SW_PROFILE_SCOPE( "GT.FlowField.acquire" ); // 처음 가는 목적지의 흐름장은 명령을 받은 자리에서 구한다(락스텝이라 미루지 않는다)
        (void)pFree->_field.buildToCell( grid, goal );
        return &pFree->_field;
    }

    void FlowFieldCache::release( const FlowField* pField )
    {
        for ( Slot& slot : _listSlot )
        {
            if ( &slot._field == pField && slot._userCount > 0 )
            {
                --slot._userCount;
                return;
            }
        }
    }

    void FlowFieldCache::refreshStale( const NavGrid& grid, TaskSubsystem* pTasks )
    {
        vector<Slot*> listStale;
        for ( Slot& slot : _listSlot )
        {
            if ( slot._userCount > 0 && slot._field.isStale( grid ) )
                listStale.push_back( &slot );
        }
        TaskSubsystem::parallelFor( pTasks, span<Slot*>( listStale ), ParallelSchedule::byCost(), [&grid]( uint32 /*index*/, Slot*& pSlot )
        { (void)pSlot->_field.buildToCell( grid, pSlot->_goal ); } );
    }
} // namespace sw

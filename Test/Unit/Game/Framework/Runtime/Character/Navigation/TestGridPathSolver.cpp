// GridPathSolverTest — 격자 경로 요청 줄(`PathRequestQueue<GridPathSolver>`)이 동기 길(`NavAgent::planPath`)과 같은 경로를 내고, 구간을 나눠도 결과가 같다(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/World/Navigation/PathRequestQueue.h"

#include "Game/Framework/Runtime/Character/Navigation/FlowField.h"
#include "Game/Framework/Runtime/Character/Navigation/GridPathfinder.h"
#include "Game/Framework/Runtime/Character/Navigation/NavAgent.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestGridPathSolver )

namespace
{
    /** @brief 12 × 12 격자, 가운데 세로 벽(맨 아래 두 줄만 열림)을 깝니다. 격자를 만들지 못하면 false 입니다. */
    [[nodiscard]] bool makeWalledGrid( sw::NavGrid& outGrid )
    {
        if ( outGrid.initialize( 12, 12, 1.0f, sw::float3{ 0.0f, 0.0f, 0.0f } ) == false )
            return false;
        for ( int32 y = 2; y < 12; ++y )
        {
            outGrid.setBlocked( 6, y, true );
        }
        return true;
    }

    /** @brief 셀 하나씩 이어진 경로가 치르는 값(들어가는 셀 값 × 걸음 길이의 합)입니다. */
    float32 computePathCost( const sw::NavGrid& grid, const sw::vector<sw::int2>& listCell )
    {
        float32 cost = 0.0f;
        for ( size_t index = 1; index < listCell.size(); ++index )
        {
            const bool bDiagonal = listCell[index]._x != listCell[index - 1]._x && listCell[index]._y != listCell[index - 1]._y;
            cost += static_cast<float32>( grid.getCost( listCell[index]._x, listCell[index]._y ) ) * ( bDiagonal ? sw::MathUtil::kSqrt2 : 1.0f );
        }
        return cost;
    }
} // namespace

/**
 * @brief [GridPathSolverTest] 줄로 푼 경로는 동기로 구한 경로와 점마다 같다 — 요청 순서 · 구간 수와 상관없다(결정적 고정 걸음이 그대로 쓴다)
 */
SW_TEST_CASE( GridPathSolverTest, QueuedPathsMatchSynchronousPaths )
{
    sw::NavGrid grid;
    SW_REQUIRE_TRUE( makeWalledGrid( grid ) );
    sw::GridPathSolver                       solver{ grid };
    sw::PathRequestQueue<sw::GridPathSolver> queue{ solver };

    sw::vector<sw::float3>                                       listFrom;
    sw::vector<sw::float3>                                       listTarget;
    sw::vector<sw::PathRequestQueue<sw::GridPathSolver>::Handle> listHandle;
    for ( int32 index = 0; index < 40; ++index )
    {
        const sw::float3 from{ 0.5f + static_cast<float32>( index % 5 ), 0.0f, 0.5f + static_cast<float32>( index % 11 ) };
        const sw::float3 target{ 11.5f - static_cast<float32>( index % 4 ), 0.0f, 11.5f - static_cast<float32>( index % 7 ) };
        sw::GridPathSolver::Job job;
        job._from   = from;
        job._target = target;
        listFrom.push_back( from );
        listTarget.push_back( target );
        listHandle.push_back( queue.request( std::move( job ) ) );
    }
    queue.launch( "Test", nullptr, sw::PathRequestQueue<sw::GridPathSolver>::kNoLaunchLimit );
    (void)queue.complete();

    sw::GridPathfinder pathfinder;
    for ( size_t index = 0; index < listHandle.size(); ++index )
    {
        sw::GridPathSolver::Job job;
        SW_REQUIRE_TRUE( queue.takeResult( listHandle[index], job ) == sw::AsyncLoadState::Ready );
        sw::vector<sw::float3>   listExpected;
        const sw::GridPathResult expected = sw::NavAgent::planPath( grid, pathfinder, listFrom[index], listTarget[index], listExpected );
        SW_EXPECT_TRUE( job._result == expected );
        SW_REQUIRE_EQUAL( listExpected.size(), job._listPoint.size() );
        for ( size_t pointIndex = 0; pointIndex < listExpected.size(); ++pointIndex )
        {
            SW_EXPECT_NEAR( listExpected[pointIndex]._x, job._listPoint[pointIndex]._x, 1.0e-6f );
            SW_EXPECT_NEAR( listExpected[pointIndex]._z, job._listPoint[pointIndex]._z, 1.0e-6f );
        }
    }
}

/**
 * @brief [GridPathSolverTest] 막힌 칸에서 시작하면 경로가 없다(`InvalidStart`) — 요청자는 그 결과로 걸을 수 있는 칸으로 민다(RTS `snapToWalkable`)
 */
SW_TEST_CASE( GridPathSolverTest, BlockedStartReportsNoPath )
{
    sw::NavGrid grid;
    SW_REQUIRE_TRUE( makeWalledGrid( grid ) );
    sw::GridPathSolver                       solver{ grid };
    sw::PathRequestQueue<sw::GridPathSolver> queue{ solver };
    sw::GridPathSolver::Job                  request;
    request._from                                           = sw::float3{ 6.5f, 0.0f, 6.5f }; // 벽 칸
    request._target                                         = sw::float3{ 0.5f, 0.0f, 0.5f };
    sw::PathRequestQueue<sw::GridPathSolver>::Handle handle = queue.request( std::move( request ) );
    queue.launch( "Test", nullptr, sw::PathRequestQueue<sw::GridPathSolver>::kNoLaunchLimit );
    (void)queue.complete();
    sw::GridPathSolver::Job job;
    SW_REQUIRE_TRUE( queue.takeResult( handle, job ) == sw::AsyncLoadState::Ready );
    SW_EXPECT_TRUE( job._result == sw::GridPathResult::InvalidStart );
    SW_EXPECT_TRUE( job._listPoint.empty() );
}

/**
 * @brief [GridPathSolverTest] 결함: 막힌 칸(광물 · 건물)이 목표면 닿을 수 없는 칸을 찾느라 갈 수 있는 칸을 모두 펼친 뒤에야 부분 경로를 냈다(RTS 일꾼의 채집 · 반납마다 격자 전체).
 *        가장 가까운 칸에 닿는 순간 멈추고, 경로는 그 칸을 바로 물은 것과 값이 같다.
 */
SW_TEST_CASE( GridPathSolverTest, BlockedGoalStopsAtTheNearestCell )
{
    constexpr int32 kSize = 64;
    for ( const int32 blockRadius : { 0, 1 } )
    {
        sw::NavGrid grid;
        SW_REQUIRE_TRUE( grid.initialize( kSize, kSize, 1.0f, sw::float3{ 0.0f, 0.0f, 0.0f } ) );
        const sw::int2 goal{ 40, 40 };
        grid.setAreaCost( goal._x - blockRadius, goal._y - blockRadius, goal._x + blockRadius, goal._y + blockRadius, sw::kNavBlockedCost );

        sw::GridPathfinder            pathfinder;
        sw::GridPathfinder::PathQuery query;
        query._start   = sw::int2{ 2, 5 };
        query._goal    = goal;
        query._bSmooth = SW_FALSE;
        sw::vector<sw::int2> listPartial;
        SW_REQUIRE_TRUE( pathfinder.buildPath( grid, query, listPartial ) == sw::GridPathResult::Partial );
        SW_REQUIRE_FALSE( listPartial.empty() );
        const sw::int2 end = listPartial.back();
        SW_EXPECT_EQUAL( blockRadius + 1, sw::MathUtil::abs( end._x - goal._x ) + sw::MathUtil::abs( end._y - goal._y ) ); // 막힌 사각형 바로 밖, 목표와 같은 줄
        SW_EXPECT_TRUE( sw::test::ReflectedFieldRead::read<uint32>( pathfinder, "_lastExpansionCount" ) < static_cast<uint32>( kSize * kSize / 4 ) );

        query._goal = end;
        sw::vector<sw::int2> listDirect;
        SW_REQUIRE_TRUE( pathfinder.buildPath( grid, query, listDirect ) == sw::GridPathResult::Found );
        SW_EXPECT_NEAR( computePathCost( grid, listDirect ), computePathCost( grid, listPartial ), 1.0e-2f );
    }
}

/** @brief [GridPathSolverTest] 목표 곁의 걸을 수 있는 칸이 벽 안쪽이라 닿지 못하면, 일찍 멈추지 않고 벽 밖의 가장 가까운 칸까지 간다 */
SW_TEST_CASE( GridPathSolverTest, WalledOffGoalStillReachesTheNearestOutsideCell )
{
    sw::NavGrid grid;
    SW_REQUIRE_TRUE( grid.initialize( 32, 32, 1.0f, sw::float3{ 0.0f, 0.0f, 0.0f } ) );
    const sw::int2 goal{ 20, 20 };
    grid.setAreaCost( 17, 17, 23, 23, sw::kNavBlockedCost );
    grid.setAreaCost( 18, 18, 22, 22, sw::kNavDefaultCost ); // 벽 고리 안쪽은 걸을 수 있다
    grid.setBlocked( goal._x, goal._y, true );

    sw::GridPathfinder            pathfinder;
    sw::GridPathfinder::PathQuery query;
    query._start = sw::int2{ 2, 2 };
    query._goal  = goal;
    sw::vector<sw::int2> listCell;
    SW_REQUIRE_TRUE( pathfinder.buildPath( grid, query, listCell ) == sw::GridPathResult::Partial );
    SW_REQUIRE_FALSE( listCell.empty() );
    SW_EXPECT_EQUAL( 4, sw::MathUtil::abs( listCell.back()._x - goal._x ) + sw::MathUtil::abs( listCell.back()._y - goal._y ) );
}

/** @brief [GridPathSolverTest] 격자가 바뀐 뒤 흐름장을 워커에 나눠 다시 구해도 칸마다의 방향이 직렬과 같고, 낡은 것이 남지 않는다 */
SW_TEST_CASE( GridPathSolverTest, RefreshedFlowFieldIsTheSameOnWorkers )
{
    sw::NavGrid grid;
    SW_REQUIRE_TRUE( makeWalledGrid( grid ) );
    sw::TaskSubsystem pool;
    SW_REQUIRE_TRUE( pool.initialize( 4u ) );
    sw::FlowFieldCache               serialCache;
    sw::FlowFieldCache               parallelCache;
    sw::vector<const sw::FlowField*> listSerial;
    sw::vector<const sw::FlowField*> listParallel;
    for ( int32 index = 0; index < 8; ++index )
    {
        listSerial.push_back( serialCache.acquire( grid, sw::int2{ index, 11 - index } ) );
        listParallel.push_back( parallelCache.acquire( grid, sw::int2{ index, 11 - index } ) );
    }
    grid.setBlocked( 3, 3, true );
    serialCache.refreshStale( grid, nullptr );
    parallelCache.refreshStale( grid, &pool );
    uint32 mismatchCount = 0;
    for ( size_t index = 0; index < listSerial.size(); ++index )
    {
        SW_EXPECT_FALSE( listSerial[index]->isStale( grid ) );
        SW_EXPECT_FALSE( listParallel[index]->isStale( grid ) );
        for ( int32 cell = 0; cell < grid.getWidth() * grid.getHeight(); ++cell )
        {
            const sw::float3 position = grid.computeCellCenter( sw::int2{ cell % grid.getWidth(), cell / grid.getWidth() } );
            const sw::float3 serial   = listSerial[index]->sampleDirection( grid, position );
            const sw::float3 parallel = listParallel[index]->sampleDirection( grid, position );
            mismatchCount += serial._x == parallel._x && serial._z == parallel._z ? 0u : 1u;
        }
    }
    SW_EXPECT_EQUAL( 0u, mismatchCount );
}

SW_TEST_FILE_END()

/**
 * @file TestSpatialBench.cpp
 * @brief 공간 색인 둘(`SpatialHashGrid2D` · `BVHTree3D`)의 넣기 · 옮기기 · 원(구) 질의 비용입니다. 시간 문턱은 두지 않고 값을 로그(`SpatialBenchTest.*`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=SpatialBenchTest.*` 5 번, 줄마다 중앙값. 결과 수(`hits`)를 함께 찍어 최적화가 루프를 지우지 못하게 하고,
 *          색인을 바꾼 앞뒤가 같은 답을 냈는지 본다.
 *          셀 상한(`SpatialHashGrid2D::kMaxHandleCellCount`)을 넘는 큰 핸들은 목록 하나에 모인다. 큰 핸들을 0 · 100 · 1000 개 섞어, 옮기기 하나의 비용이 그 수를 따라 느는지 본다.
 */
#include "pch.h"

#include "Core/Container/SlotHandle.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/AABB.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Spatial/BVHTree3D.h"
#include "Core/Spatial/SpatialHashGrid2D.h"
#include "Core/Time/MonotonicClock.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Spatial/BVHTree3DTestAccess.h"
#include "Unit/Core/Spatial/SpatialHashGrid2DTestAccess.h"

SW_TEST_FILE_BEGIN( TestSpatialBench )
using namespace sw;

namespace
{
    struct SpatialBenchInternal
    {
        static constexpr uint32  kArrHandleCount[]      = { 1000, 10000, 100000 };
        static constexpr uint32  kArrLargeHandleCount[] = { 0, 100, 1000 };
        static constexpr uint32  kMoveRoundCount        = 4;
        static constexpr uint32  kQueryCount            = 2000;
        static constexpr float32 kSpacing               = 8.0f; ///< 핸들 하나 몫의 한 변(m). 수가 늘어도 밀도는 같다
        static constexpr float32 kBoxSize               = 2.0f;
        static constexpr float32 kLargeBoxSize          = SpatialHashGrid2D::kDefaultCellSize * 40.0f; ///< 41 x 41 셀이라 상한(1024)을 넘는다
        static constexpr float32 kMoveDistance          = SpatialHashGrid2D::kDefaultCellSize;         ///< 늘 셀을 넘는다(같은 셀 안 지름길을 타지 않는다)
        static constexpr float32 kQueryRadius           = 50.0f;
        static constexpr uint32  kLargeHandleBase       = 1000000; ///< 큰 핸들의 첫 번호

        static float32 computeSide( uint32 handleCount ) { return MathUtil::sqrt( static_cast<float32>( handleCount ) ) * kSpacing; }

        static vector<float2> makePoints( uint32 count, float32 side, uint32 seed )
        {
            DeterministicRandom32 random{ seed };
            vector<float2>        listPoint;
            listPoint.reserve( count );
            for ( uint32 index = 0; index < count; ++index )
            {
                const float32 x = random.nextRange( 0.0f, side );
                const float32 y = random.nextRange( 0.0f, side );
                listPoint.push_back( float2{ x, y } );
            }
            return listPoint;
        }

        static int64 toNanosPerOp( const Stopwatch& watch, uint64 opCount ) { return opCount != 0 ? watch.getElapsed().toNanoseconds() / static_cast<int64>( opCount ) : 0; }

        /** @brief @p listPoint 의 핸들을 한 셀만큼 오갔다가 돌려놓기를 되풀이하고 옮기기 하나의 ns 를 돌려줍니다. */
        static int64 measureGridMove( SpatialHashGrid2D& grid, const vector<float2>& listPoint, uint32 firstIndex, float32 boxSize )
        {
            const uint32    count = static_cast<uint32>( listPoint.size() );
            const Stopwatch watch;
            for ( uint32 round = 0; round < kMoveRoundCount; ++round )
            {
                const float32 offset = round % 2 == 0 ? kMoveDistance : 0.0f;
                for ( uint32 index = 0; index < count; ++index )
                {
                    const float32 x = listPoint[index]._x + offset;
                    const float32 y = listPoint[index]._y;
                    grid.update( SlotHandle::make( firstIndex + index, 1 ), x, y, x + boxSize, y + boxSize );
                }
            }
            return toNanosPerOp( watch, static_cast<uint64>( count ) * kMoveRoundCount );
        }

        static AABB makeBox( const float2& point, float32 offset )
        {
            const float32 x = point._x + offset;
            return AABB{
                {           x, 0.0f,            point._y},
                {x + kBoxSize, 2.0f, point._y + kBoxSize}
            };
        }
    };
} // namespace

/**
 * @brief [SpatialBenchTest] 격자에 1 천 · 1 만 · 10 만 개와 큰 핸들 0 · 100 · 1000 개를 넣고, 넣기 · 옮기기(작은 것과 큰 것) · 원 질의 하나의 비용(ns)을 잽니다.
 */
SW_TEST_CASE( SpatialBenchTest, GridMoveAndCircleQueryCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = SpatialBenchInternal;
    for ( const uint32 handleCount : Internal::kArrHandleCount )
    {
        const float32        side      = Internal::computeSide( handleCount );
        const vector<float2> listPoint = Internal::makePoints( handleCount, side, 17u );
        const vector<float2> listQuery = Internal::makePoints( Internal::kQueryCount, side, 23u );
        for ( const uint32 largeHandleCount : Internal::kArrLargeHandleCount )
        {
            const vector<float2> listLargePoint = Internal::makePoints( largeHandleCount, side, 29u );
            SpatialHashGrid2D    grid;
            const Stopwatch      insertWatch;
            for ( uint32 index = 0; index < handleCount; ++index )
            {
                const float2 point = listPoint[index];
                SpatialHashGrid2DTestAccess::insert( grid, SlotHandle::make( index, 1 ), point._x, point._y, point._x + Internal::kBoxSize, point._y + Internal::kBoxSize );
            }
            const int64 insertNanos = Internal::toNanosPerOp( insertWatch, handleCount );
            for ( uint32 index = 0; index < largeHandleCount; ++index )
            {
                const float2 point = listLargePoint[index];
                SpatialHashGrid2DTestAccess::insert( grid, SlotHandle::make( Internal::kLargeHandleBase + index, 1 ), point._x, point._y, point._x + Internal::kLargeBoxSize, point._y + Internal::kLargeBoxSize );
            }
            const int64 moveNanos      = Internal::measureGridMove( grid, listPoint, 0, Internal::kBoxSize );
            const int64 largeMoveNanos = Internal::measureGridMove( grid, listLargePoint, Internal::kLargeHandleBase, Internal::kLargeBoxSize );

            uint64             hitCount = 0;
            vector<SlotHandle> listHit;
            const Stopwatch    queryWatch;
            for ( const float2& center : listQuery )
            {
                grid.queryCircle( center._x, center._y, Internal::kQueryRadius, listHit );
                hitCount += listHit.size();
            }
            SW_LOG_INFO_ID( "SpatialBenchTest.GridCost", "grid %# handles + %# large: insert %# / move %# / move large %# / circle query %# ns (hits %#)", handleCount, largeHandleCount,
                            insertNanos, moveNanos, largeMoveNanos, Internal::toNanosPerOp( queryWatch, Internal::kQueryCount ), hitCount );
            SW_EXPECT_TRUE( hitCount > 0 );
            SW_EXPECT_EQUAL( size_t{ handleCount } + largeHandleCount, SpatialHashGrid2DTestAccess::getHandleCount( grid ) );
        }
    }
}

/**
 * @brief [SpatialBenchTest] BVH 에 1 천 · 1 만 · 10 만 개를 넣고, 넣기 · 옮기기 · 구 질의 하나와 일괄 구성의 비용(ns)을 잽니다.
 */
SW_TEST_CASE( SpatialBenchTest, BVHMoveAndSphereQueryCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = SpatialBenchInternal;
    for ( const uint32 handleCount : Internal::kArrHandleCount )
    {
        const float32        side      = Internal::computeSide( handleCount );
        const vector<float2> listPoint = Internal::makePoints( handleCount, side, 17u );
        const vector<float2> listQuery = Internal::makePoints( Internal::kQueryCount, side, 23u );
        BVHTree3D            tree;
        const Stopwatch      insertWatch;
        for ( uint32 index = 0; index < handleCount; ++index )
        {
            tree.insert( SlotHandle::make( index, 1 ), Internal::makeBox( listPoint[index], 0.0f ) );
        }
        const int64 insertNanos = Internal::toNanosPerOp( insertWatch, handleCount );

        const Stopwatch moveWatch;
        for ( uint32 round = 0; round < Internal::kMoveRoundCount; ++round )
        {
            const float32 offset = round % 2 == 0 ? Internal::kMoveDistance : 0.0f;
            for ( uint32 index = 0; index < handleCount; ++index )
            {
                tree.insert( SlotHandle::make( index, 1 ), Internal::makeBox( listPoint[index], offset ) ); // 있는 핸들의 insert 는 옮기기다
            }
        }
        const int64 moveNanos = Internal::toNanosPerOp( moveWatch, static_cast<uint64>( handleCount ) * Internal::kMoveRoundCount );

        uint64             hitCount = 0;
        vector<SlotHandle> listHit;
        const Stopwatch    queryWatch;
        for ( const float2& center : listQuery )
        {
            tree.querySphere( float3{ center._x, 1.0f, center._y }, Internal::kQueryRadius, listHit );
            hitCount += listHit.size();
        }
        const int64 queryNanos = Internal::toNanosPerOp( queryWatch, Internal::kQueryCount );

        vector<BVHTree3D::BuildItem> listItem;
        listItem.reserve( handleCount );
        for ( uint32 index = 0; index < handleCount; ++index )
        {
            listItem.push_back( BVHTree3D::BuildItem{ SlotHandle::make( index, 1 ), Internal::makeBox( listPoint[index], 0.0f ) } );
        }
        BVHTree3D       built;
        const Stopwatch buildWatch;
        built.build( std::move( listItem ) );
        SW_LOG_INFO_ID( "SpatialBenchTest.BVHCost", "bvh %# handles: insert %# / move %# / sphere query %# / build per handle %# ns (hits %#, height %#)", handleCount, insertNanos, moveNanos,
                        queryNanos, Internal::toNanosPerOp( buildWatch, handleCount ), hitCount, BVHTree3DTestAccess::getTreeHeight( tree ) );
        SW_EXPECT_TRUE( hitCount > 0 );
        SW_EXPECT_EQUAL( size_t{ handleCount }, BVHTree3DTestAccess::getHandleCount( tree ) );
        SW_EXPECT_EQUAL( size_t{ handleCount }, BVHTree3DTestAccess::getHandleCount( built ) );
    }
}

SW_TEST_FILE_END()

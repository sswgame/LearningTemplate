/**
 * @file TestTriangulationBench.cpp
 * @brief 다각형 삼각분할(`PolygonTriangulationUtil::triangulate`)의 비용입니다. 시간 문턱은 두지 않고 값을 로그(`TriangulationBenchTest.StarPolygonCost`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=TriangulationBenchTest.*` 5 번, 줄마다 중앙값.
 *          별 모양은 꼭짓점의 절반이 오목이라 귀 자르기가 후보마다 오목한 점을 다시 본다. 꼭짓점 수가 4 배가 될 때 몇 배가 되는지로 차수를 읽는다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Spatial/PolygonTriangulationUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTriangulationBench )
using namespace sw;

namespace
{
    /** @brief 별 하나와 그 안의 네모 구멍들입니다. */
    struct StarPolygon
    {
        vector<float2>         _listPoint{};
        vector<vector<uint32>> _listLoop{};
    };

    struct TriangulationBenchInternal
    {
        static constexpr uint32  kArrVertexCount[] = { 64, 256, 1024 };
        static constexpr uint32  kArrHoleCount[]   = { 0, 8 };
        static constexpr uint32  kTotalVertexCount = 1u << 16; ///< 크기마다 이만큼의 꼭짓점을 나눈다(되풀이 수 = 이것 / 꼭짓점 수)
        static constexpr float32 kOuterRadius      = 100.0f;
        static constexpr float32 kInnerRadius      = 60.0f;
        static constexpr float32 kHoleRingRadius   = 30.0f; ///< 구멍 가운데가 놓이는 원. 별의 안쪽 반지름보다 작아 바깥 고리와 만나지 않는다
        static constexpr float32 kHoleHalfSize     = 4.0f;

        static StarPolygon makeStar( uint32 vertexCount, uint32 holeCount )
        {
            StarPolygon    star;
            vector<uint32> listOuter;
            for ( uint32 index = 0; index < vertexCount; ++index )
            {
                const float32 angle  = MathUtil::kTwoPi * static_cast<float32>( index ) / static_cast<float32>( vertexCount );
                const float32 radius = index % 2 == 0 ? kOuterRadius : kInnerRadius;
                listOuter.push_back( static_cast<uint32>( star._listPoint.size() ) );
                star._listPoint.push_back( float2{ MathUtil::cos( angle ) * radius, MathUtil::sin( angle ) * radius } );
            }
            star._listLoop.push_back( std::move( listOuter ) );
            for ( uint32 holeIndex = 0; holeIndex < holeCount; ++holeIndex )
            {
                const float32 angle   = MathUtil::kTwoPi * static_cast<float32>( holeIndex ) / static_cast<float32>( holeCount );
                const float32 centerX = MathUtil::cos( angle ) * kHoleRingRadius;
                const float32 centerY = MathUtil::sin( angle ) * kHoleRingRadius;
                const uint32  first   = static_cast<uint32>( star._listPoint.size() );
                // 구멍은 바깥 고리(반시계)와 반대로 감는다
                star._listPoint.push_back( float2{ centerX - kHoleHalfSize, centerY - kHoleHalfSize } );
                star._listPoint.push_back( float2{ centerX - kHoleHalfSize, centerY + kHoleHalfSize } );
                star._listPoint.push_back( float2{ centerX + kHoleHalfSize, centerY + kHoleHalfSize } );
                star._listPoint.push_back( float2{ centerX + kHoleHalfSize, centerY - kHoleHalfSize } );
                star._listLoop.push_back( vector<uint32>{ first, first + 1, first + 2, first + 3 } );
            }
            return star;
        }
    };
} // namespace

/**
 * @brief [TriangulationBenchTest] 꼭짓점 64 · 256 · 1024 의 별과 구멍 0 · 8 개를 나누는 한 번의 비용(ns)을 잽니다.
 */
SW_TEST_CASE( TriangulationBenchTest, StarPolygonCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = TriangulationBenchInternal;
    for ( const uint32 holeCount : Internal::kArrHoleCount )
    {
        for ( const uint32 vertexCount : Internal::kArrVertexCount )
        {
            const StarPolygon star       = Internal::makeStar( vertexCount, holeCount );
            const uint32      roundCount = Internal::kTotalVertexCount / vertexCount;
            uint32            doneCount  = 0;
            uint64            indexCount = 0;
            vector<uint32>    listIndex;
            const Stopwatch   watch;
            for ( uint32 round = 0; round < roundCount; ++round )
            {
                listIndex.clear();
                doneCount += PolygonTriangulationUtil::triangulate( star._listPoint, star._listLoop, listIndex ) ? 1u : 0u;
                indexCount += listIndex.size();
            }
            const int64 nanos = watch.getElapsed().toNanoseconds() / static_cast<int64>( roundCount );
            SW_LOG_INFO_ID( "TriangulationBenchTest.StarPolygonCost", "star %# vertices, %# holes: %# ns per polygon, %# ns per vertex (indices %#)", vertexCount, holeCount, nanos,
                            nanos / static_cast<int64>( star._listPoint.size() ), indexCount );
            SW_EXPECT_EQUAL( roundCount, doneCount ); // 막힌 고리를 부채꼴로 때웠다면 귀 자르기를 잰 것이 아니다
        }
    }
}

SW_TEST_FILE_END()

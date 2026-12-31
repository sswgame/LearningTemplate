#include "pch.h"

#include "Core/Identity/SlotHandle.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/SurfaceBVH.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSurfaceBVH )

using namespace sw;

// 표면 BVH(SurfaceBVH)의 질의가 모든 삼각형을 훑은 답과 같은지 본다. 디바이스 없음(nogpu).

namespace
{
    struct SurfaceBVHTestInternal
    {
        static constexpr uint32 kCellCount = 8; ///< 물결 표면의 한 변 칸 수

        /** @brief 칸 간격 1 의 물결 표면입니다. 정점 · 모서리를 나누는 이웃 삼각형이 많아 거리가 같은 후보가 생긴다. */
        static void makeWaveSurface( vector<float3>& outListPosition, vector<uint32>& outListIndex )
        {
            for ( uint32 row = 0; row <= kCellCount; ++row )
            {
                for ( uint32 column = 0; column <= kCellCount; ++column )
                {
                    outListPosition.push_back( float3{ static_cast<float32>( column ), static_cast<float32>( row ), 0.25f * static_cast<float32>( ( column * 3u + row * 5u ) % 4u ) } );
                }
            }
            constexpr uint32 kStride = kCellCount + 1u;
            for ( uint32 row = 0; row < kCellCount; ++row )
            {
                for ( uint32 column = 0; column < kCellCount; ++column )
                {
                    const uint32 corner = row * kStride + column;
                    outListIndex.insert( outListIndex.end(), { corner, corner + 1u, corner + kStride + 1u, corner, corner + kStride + 1u, corner + kStride } );
                }
            }
        }

        /** @brief 표면 위 · 아래 · 바깥에 고르게 놓은 질의 점들입니다. 반 칸 격자라 정점 · 모서리 바로 위(거리가 같은 삼각형 여럿)도 밟는다. */
        static vector<float3> makeQueryPoints()
        {
            vector<float3> listPoint;
            for ( int32 row = -4; row <= 20; ++row )
            {
                for ( int32 column = -4; column <= 20; ++column )
                {
                    for ( const float32 height : { -3.0f, 0.125f, 0.5f, 6.0f } )
                    {
                        listPoint.push_back( float3{ 0.5f * static_cast<float32>( column ), 0.5f * static_cast<float32>( row ), height } );
                    }
                }
            }
            return listPoint;
        }
    };
} // namespace

/**
 * @brief [SurfaceBVHTest] 반지름을 넓혀 가며 찾은 최근접 점이 전수 검색의 거리와 같고, 거리가 같은 삼각형 가운데 고르는 것도 한 번에 훑은 답과 같은지 검증
 */
SW_TEST_CASE( SurfaceBVHTest, ClosestPointMatchesExhaustiveSearch )
{
    using Internal = SurfaceBVHTestInternal;
    vector<float3> listPosition;
    vector<uint32> listIndex;
    Internal::makeWaveSurface( listPosition, listIndex );
    SurfaceBVH surface;
    surface.build( listPosition, listIndex );

    constexpr float32  kMaxDistance = 4.0f;
    constexpr float32  kSingleSweep = 16.0f; // 첫 단계 반지름이 최대 거리의 1/16 이라, 이만큼 넓게 물으면 첫 단계가 kMaxDistance 를 한 번에 훑는다
    vector<SlotHandle> listScratch;
    uint32             foundCount  = 0;
    uint32             missedCount = 0;
    uint32             tiedCount   = 0;
    for ( const float3& point : Internal::makeQueryPoints() )
    {
        float32 nearestSquared = MathUtil::kMaxFloat;
        uint32  nearestCount   = 0;
        for ( size_t first = 0; first < listIndex.size(); first += 3 )
        {
            float32       u               = 0.0f;
            float32       v               = 0.0f;
            const float3  closest         = CharacterGeometryUtil::findClosestPointOnTriangle( point, listPosition[listIndex[first]], listPosition[listIndex[first + 1]], listPosition[listIndex[first + 2]], u, v );
            const float32 distanceSquared = float3::getDistanceSquared( point, closest );
            if ( distanceSquared < nearestSquared )
                nearestCount = 0;
            nearestSquared = MathUtil::min( nearestSquared, distanceSquared );
            nearestCount += distanceSquared == nearestSquared ? 1u : 0u;
        }
        const optional<SurfaceBVH::ClosestPoint> found = surface.findClosestPoint( point, kMaxDistance, listScratch );
        SW_REQUIRE_EQUAL( nearestSquared <= kMaxDistance * kMaxDistance, found.has_value() );
        if ( found.has_value() == false )
        {
            ++missedCount;
            continue;
        }
        ++foundCount;
        tiedCount += nearestCount > 1u ? 1u : 0u;
        SW_EXPECT_NEAR( MathUtil::sqrt( nearestSquared ), found->_distance, 1.0e-6f );
        const optional<SurfaceBVH::ClosestPoint> swept = surface.findClosestPoint( point, kMaxDistance * kSingleSweep, listScratch );
        SW_REQUIRE_TRUE( swept.has_value() );
        SW_EXPECT_EQUAL( swept->_triangle, found->_triangle );
        SW_EXPECT_TRUE( swept->_point == found->_point );
        SW_EXPECT_TRUE( swept->_normal == found->_normal );
        SW_EXPECT_TRUE( swept->_distance == found->_distance );
        SW_EXPECT_TRUE( swept->_baryU == found->_baryU && swept->_baryV == found->_baryV );
    }
    // 음성 대조: 찾은 점 · 못 찾은 점 · 거리가 같은 삼각형이 여럿인 점을 모두 밟아야 비교가 뜻이 있다.
    SW_EXPECT_TRUE( foundCount > 0u );
    SW_EXPECT_TRUE( missedCount > 0u );
    SW_EXPECT_TRUE( tiedCount > 0u );
}

/**
 * @brief [SurfaceBVHTest] 처음 맞은 삼각형에서 멈추는 `hasHit` 이 가장 가까운 맞음을 찾는 질의와 같은 답을 내는지 검증. 방향이 0 이면 맞지 않는다
 */
SW_TEST_CASE( SurfaceBVHTest, HasHitMatchesNearestHit )
{
    using Internal = SurfaceBVHTestInternal;
    vector<float3> listPosition;
    vector<uint32> listIndex;
    Internal::makeWaveSurface( listPosition, listIndex );
    SurfaceBVH surface;
    surface.build( listPosition, listIndex );

    vector<SlotHandle> listScratch;
    uint32             hitCount  = 0;
    uint32             missCount = 0;
    for ( const float3& point : Internal::makeQueryPoints() )
    {
        for ( const float3& direction : { float3{ 0.0f, 0.0f, 1.0f }, float3{ 0.0f, 0.0f, -1.0f }, float3{ 1.0f, 0.5f, -0.25f } } )
        {
            for ( const float32 maxDistance : { 0.5f, 4.0f, 20.0f } )
            {
                const bool bHit = surface.findNearestHit( point, direction, maxDistance, listScratch ).has_value();
                SW_EXPECT_EQUAL( bHit, surface.hasHit( point, direction, maxDistance, listScratch ) );
                hitCount += bHit ? 1u : 0u;
                missCount += bHit ? 0u : 1u;
            }
        }
    }
    SW_EXPECT_TRUE( hitCount > 0u );
    SW_EXPECT_TRUE( missCount > 0u );
    SW_EXPECT_FALSE( surface.hasHit( float3{ 1.25f, 1.5f, 6.0f }, float3::Zero, 20.0f, listScratch ) );
}

/**
 * @brief [SurfaceBVHTest] 다시 지으면 앞 표면은 남지 않고, 삼각형 목록이 앞과 같으면 다시 짓지 않는지 검증
 */
SW_TEST_CASE( SurfaceBVHTest, RebuildReplacesTheSurface )
{
    const vector<float3> listNear = {
        float3{0.0f, 0.0f, 1.0f},
        float3{1.0f, 0.0f, 1.0f},
        float3{0.0f, 1.0f, 1.0f}
    };
    vector<float3> listFar = listNear;
    for ( float3& position : listFar )
    {
        position._z = 3.0f;
    }
    const float3       origin{ 0.25f, 0.25f, 0.0f };
    vector<SlotHandle> listScratch;
    SurfaceBVH         surface;
    SW_EXPECT_FALSE( surface.hasHit( origin, float3::UnitZ, 10.0f, listScratch ) ); // 짓기 전에는 비어 있다
    SW_EXPECT_TRUE( surface.rebuildFromTriangles( listNear ) );
    SW_EXPECT_FALSE( surface.rebuildFromTriangles( listNear ) );
    SW_EXPECT_TRUE( surface.hasHit( origin, float3::UnitZ, 2.0f, listScratch ) );
    SW_EXPECT_TRUE( surface.rebuildFromTriangles( listFar ) );
    SW_EXPECT_FALSE( surface.hasHit( origin, float3::UnitZ, 2.0f, listScratch ) );
    SW_EXPECT_TRUE( surface.hasHit( origin, float3::UnitZ, 4.0f, listScratch ) );
}

SW_TEST_FILE_END()

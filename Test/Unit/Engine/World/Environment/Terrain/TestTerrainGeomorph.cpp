// 지형 지오모프 — 정점에 구워 둔 섞기 값이 거친 LOD 메시의 높이와 같고, 섞는 구간이 LOD 교체 임계값에서 끝난다. 디바이스 없음(nogpu).
//
// GPU 쪽(terrain.hlsl 의 computeWorldPositionOffset)은 여기서 돌지 않는다. 그 식이 읽는 정점 값과 "거친 높이로 옮긴 정점이 거친 메시 위에 놓인다"는 성질을 CPU 에서 본다.
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Environment/Terrain/TerrainMeshBuilder.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/Core/RHIFormat.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTerrainGeomorph )

using namespace sw;

namespace
{
    struct TerrainGeomorphTestUtil
    {
        /** @brief 파동 높이장입니다(셀 1 m, 한 변 @p resolution 샘플). */
        static TerrainHeightfield makeField( uint32 resolution )
        {
            HeightfieldAsset data;
            data._resolution = resolution;
            data._heights.resize( static_cast<size_t>( resolution ) * resolution );
            for ( uint32 sampleZ = 0; sampleZ < resolution; ++sampleZ )
            {
                for ( uint32 sampleX = 0; sampleX < resolution; ++sampleX )
                {
                    const float32 height                                                    = 0.5f + 0.4f * MathUtil::sin( static_cast<float32>( sampleX ) * 0.55f ) * MathUtil::cos( static_cast<float32>( sampleZ ) * 0.45f );
                    data._heights[static_cast<size_t>( sampleZ ) * resolution + sampleX] = static_cast<uint16>( height * 65535.0f );
                }
            }
            TerrainHeightfield field;
            const float32      extent = static_cast<float32>( resolution - 1 );
            (void)field.initialize( data, float3{}, float2{ extent, extent }, 0.0f, 10.0f ); // 테스트 준비 — 실패하면 뒤 단언이 드러낸다
            return field;
        }

        /** @brief 삼각형 목록(청크 로컬 xz)에서 점 (x, z) 의 높이를 구합니다. 어느 삼각형에도 없으면 false 입니다. */
        static bool sampleMeshHeight( const vector<MeshVertex>& vertices, float32 x, float32 z, float32& outHeight )
        {
            for ( size_t index = 0; index + 2 < vertices.size(); index += 3 )
            {
                const MeshVertex& a           = vertices[index];
                const MeshVertex& b           = vertices[index + 1];
                const MeshVertex& c           = vertices[index + 2];
                const float32     determinant = ( b._positionArray[2] - c._positionArray[2] ) * ( a._positionArray[0] - c._positionArray[0] ) +
                                            ( c._positionArray[0] - b._positionArray[0] ) * ( a._positionArray[2] - c._positionArray[2] );
                if ( MathUtil::abs( determinant ) < 1.0e-9f )
                    continue;
                const float32     weightA  = ( ( b._positionArray[2] - c._positionArray[2] ) * ( x - c._positionArray[0] ) + ( c._positionArray[0] - b._positionArray[0] ) * ( z - c._positionArray[2] ) ) / determinant;
                const float32     weightB  = ( ( c._positionArray[2] - a._positionArray[2] ) * ( x - c._positionArray[0] ) + ( a._positionArray[0] - c._positionArray[0] ) * ( z - c._positionArray[2] ) ) / determinant;
                const float32     weightC  = 1.0f - weightA - weightB;
                constexpr float32 kSlack   = -MathUtil::kLooseEpsilon;
                const bool        bOutside = weightA < kSlack || weightB < kSlack || weightC < kSlack;
                if ( bOutside )
                    continue;
                outHeight = weightA * a._positionArray[1] + weightB * b._positionArray[1] + weightC * c._positionArray[1];
                return true;
            }
            return false;
        }

        /** @brief 정점의 UV 가 돌려주는 샘플 좌표입니다. */
        static void findSample( const MeshVertex& vertex, float32 last, uint32& outSampleX, uint32& outSampleZ )
        {
            outSampleX = MathUtil::roundToInt<uint32>( vertex._uvArray[0] * last );
            outSampleZ = MathUtil::roundToInt<uint32>( vertex._uvArray[1] * last );
        }
    };
} // namespace

/**
 * @brief [TerrainGeomorphTest] 정점에 거친 LOD 높이와의 차이 · 섞기 구간 · 청크 상자를 굽는다 - 거친 격자 위의 정점은 0 이고 사이의 정점은 거친 메시의 높이로 가는 차이다
 * @details 변이: 대각선을 (x+1, z)-(x, z+1) 로 바꿔 평균하면 두 축 사이 정점의 차이가 어긋나 거친 메시 높이 비교가 진다.
 */
SW_TEST_CASE( TerrainGeomorphTest, BakedDeltaMovesVerticesOntoTheCoarserMesh )
{
    const TerrainHeightfield field = TerrainGeomorphTestUtil::makeField( 33 );
    TerrainChunkLayout       layout;
    SW_REQUIRE_TRUE( TerrainMeshBuilder::makeLayout( 33, 16, layout ) );
    const uint32       neighbors[4]       = { 0, 0, 0, 0 };
    const uint32       coarseNeighbors[4] = { 1, 1, 1, 1 };
    vector<MeshVertex> fineList;
    vector<MeshVertex> coarseList;
    TerrainMeshBuilder::makeChunkVertices( field, layout, 0, 0, 0, neighbors, fineList );
    TerrainMeshBuilder::makeChunkVertices( field, layout, 0, 0, 1, coarseNeighbors, coarseList );
    SW_REQUIRE_TRUE( fineList.empty() == false );
    TerrainMeshBuilder::applyGeomorph( field, layout, 0, 0, 0, 40.0f, fineList );

    constexpr float32 kLODDistance = 40.0f;
    const float32     last         = 32.0f;
    uint32            morphedCount = 0;
    for ( const MeshVertex& vertex : fineList )
    {
        uint32 sampleX{ 0 };
        uint32 sampleZ{ 0 };
        TerrainGeomorphTestUtil::findSample( vertex, last, sampleX, sampleZ );
        const bool bOnCoarseGrid = sampleX % 2 == 0 && sampleZ % 2 == 0;
        if ( bOnCoarseGrid )
        {
            SW_EXPECT_NEAR( 0.0f, vertex._colorArray[0], 0.0f );
            continue;
        }
        ++morphedCount;
        // 거친 메시 위의 같은 (x, z) 높이(청크 로컬)와 같은 차이여야 한다 - 메시 둘의 정점은 같은 이동 기준이다.
        float32 coarseHeight{ 0.0f };
        SW_REQUIRE_TRUE( TerrainGeomorphTestUtil::sampleMeshHeight( coarseList, vertex._positionArray[0], vertex._positionArray[2], coarseHeight ) );
        SW_EXPECT_NEAR( coarseHeight, vertex._positionArray[1] + vertex._colorArray[0], 1.0e-4f );
    }
    SW_EXPECT_TRUE( morphedCount > 0u );

    // 섞기 구간과 청크 상자(월드) - 청크 (0, 0) 은 0..16 m, 중앙 샘플 (8, 8) 의 높이가 지면이다.
    const MeshVertex& first = fineList[0];
    SW_EXPECT_NEAR( kLODDistance * TerrainMeshBuilder::kMorphStartRatio, first._colorArray[1], 1.0e-4f );
    SW_EXPECT_NEAR( kLODDistance * TerrainMeshBuilder::kMorphEndRatio, first._colorArray[2], 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, first._colorArray[3], 1.0e-4f );    // 최소 x
    SW_EXPECT_NEAR( 0.0f, first._tangents[0], 1.0e-4f );  // 최소 z
    SW_EXPECT_NEAR( 16.0f, first._tangents[1], 1.0e-4f ); // 최대 x
    SW_EXPECT_NEAR( 16.0f, first._tangents[2], 1.0e-4f ); // 최대 z
    SW_EXPECT_NEAR( field.getSampleHeight( 8, 8 ), first._tangents[3], 1.0e-4f );

    // 섞기 끝은 거친 LOD 로 바뀌는 가장 가까운 거리(임계값 × (1 - 히스테리시스))와 같다 - 바뀌는 순간 이미 거친 모양이다.
    SW_EXPECT_NEAR( 1.0f - TerrainMeshBuilder::kLODHysteresis, TerrainMeshBuilder::kMorphEndRatio, 1.0e-6f );
}

/**
 * @brief [TerrainGeomorphTest] 섞기 구간은 LOD 마다 임계값(LOD 거리 × 2^LOD)을 따르고, 더 거친 LOD 가 없는 청크는 섞지 않는다
 */
SW_TEST_CASE( TerrainGeomorphTest, MorphRangeFollowsTheLODAndTheCoarsestLODNeverMorphs )
{
    const TerrainHeightfield field = TerrainGeomorphTestUtil::makeField( 33 );
    TerrainChunkLayout       layout;
    SW_REQUIRE_TRUE( TerrainMeshBuilder::makeLayout( 33, 16, layout ) );
    const uint32 neighbors[4] = { 0, 0, 0, 0 };

    vector<MeshVertex> lod2List;
    TerrainMeshBuilder::makeChunkVertices( field, layout, 1, 1, 2, neighbors, lod2List );
    SW_REQUIRE_TRUE( lod2List.empty() == false );
    TerrainMeshBuilder::applyGeomorph( field, layout, 1, 1, 2, 40.0f, lod2List );
    SW_EXPECT_NEAR( 40.0f * 4.0f * TerrainMeshBuilder::kMorphStartRatio, lod2List[0]._colorArray[1], 1.0e-3f ); // 임계값 160 m
    SW_EXPECT_NEAR( 40.0f * 4.0f * TerrainMeshBuilder::kMorphEndRatio, lod2List[0]._colorArray[2], 1.0e-3f );
    SW_EXPECT_NEAR( 16.0f, lod2List[0]._colorArray[3], 1.0e-4f );   // 청크 (1, 1) 의 최소 x
    SW_EXPECT_NEAR( 16.0f, lod2List[0]._tangents[0], 1.0e-4f ); // 최소 z

    vector<MeshVertex> coarsestList;
    TerrainMeshBuilder::makeChunkVertices( field, layout, 0, 0, layout._maxLOD, neighbors, coarsestList );
    SW_REQUIRE_TRUE( coarsestList.empty() == false );
    TerrainMeshBuilder::applyGeomorph( field, layout, 0, 0, layout._maxLOD, 40.0f, coarsestList );
    for ( const MeshVertex& vertex : coarsestList )
    {
        SW_EXPECT_NEAR( 0.0f, vertex._colorArray[0], 0.0f );
        SW_EXPECT_TRUE( vertex._colorArray[1] >= 1.0e29f ); // 어떤 거리도 닿지 않는다
    }
}

SW_TEST_FILE_END()

// MeshletSetTest — 그릴 인덱스 흐름을 meshlet 으로 나눈 결과가 흐름 전체를 빈틈없이 덮고, 경계 · 원뿔이 삼각형을 담는지 봅니다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/Mesh/MeshletSet.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMeshletSet )

using namespace sw;

/** @brief [MeshletSetTest] meshlet 은 정지 메시이고 삼각형이 문턱 이상일 때만 만든다 */
SW_TEST_CASE( MeshletSetTest, OnlyLargeStaticMeshesAreEligible )
{
    // 평면 45 칸 = 4050 삼각형, 46 칸 = 4232 삼각형(문턱 4096).
    SW_EXPECT_FALSE( MeshletSet::isEligible( *PrimitiveMeshBuilder::createBuiltinPlane( 45u ) ) );
    SW_EXPECT_TRUE( MeshletSet::isEligible( *PrimitiveMeshBuilder::createBuiltinPlane( 46u ) ) );
}

/**
 * @brief [MeshletSetTest] meshlet 은 인덱스 흐름을 순서대로 덮고 경계를 넘지 않으며, 경계 구가 그 정점을 담고 원뿔 축이 면의 앞을 본다
 * @details 원뿔 축이 +Y 가 아니면 감는 방향 규약이 뒤집혀 앞을 보는 meshlet 이 빠진다. 낮은 단계 인덱스는 그릴 정점 번호(LOD 0 뒤)다.
 */
SW_TEST_CASE( MeshletSetTest, CoversTheDrawStreamWithoutCrossingBoundaries )
{
    const shared_ptr<Mesh>    mesh       = PrimitiveMeshBuilder::createBuiltinPlane( 64u );
    const vector<MeshVertex>& listVertex = mesh->getCPUView().getVertices();
    const vector<uint32>&     listIndex  = mesh->getIndices();
    SW_REQUIRE_TRUE( listVertex.size() >= 3u );

    const uint32     lod0IndexCount  = static_cast<uint32>( listIndex.size() );
    const uint32     lod0VertexCount = static_cast<uint32>( listVertex.size() );
    const MeshVertex arrLODVertex[3] = { listVertex[listIndex[0]], listVertex[listIndex[1]], listVertex[listIndex[2]] };
    const uint32     arrLODIndex[3]  = { lod0VertexCount, lod0VertexCount + 1u, lod0VertexCount + 2u };
    const uint32     arrBoundary[3]  = { 300u, lod0IndexCount, lod0IndexCount + 3u };

    MeshletSet meshlets;
    meshlets.build( listVertex, span<const MeshVertex>( arrLODVertex, 3u ), listIndex, span<const uint32>( arrLODIndex, 3u ), span<const uint32>( arrBoundary, 3u ) );

    uint32 covered = 0;
    for ( const shadermath::GPUMeshlet& meshlet : meshlets._listMeshlet )
    {
        SW_REQUIRE_TRUE( meshlet._firstIndex == covered );
        SW_REQUIRE_TRUE( meshlet._indexCount > 0u && meshlet._indexCount % 3u == 0u );
        SW_REQUIRE_TRUE( meshlet._indexCount <= MeshletSet::kTrianglesPerMeshlet * 3u );
        const uint32 end = meshlet._firstIndex + meshlet._indexCount;
        for ( const uint32 boundary : arrBoundary )
        {
            SW_EXPECT_FALSE( meshlet._firstIndex < boundary && boundary < end );
        }
        SW_EXPECT_TRUE( meshlet._coneAxis._y > 0.99f );
        for ( uint32 index = meshlet._firstIndex; index < end; ++index )
        {
            const uint32 vertex   = index < lod0IndexCount ? listIndex[index] : arrLODIndex[index - lod0IndexCount];
            const float3 position = vertex < lod0VertexCount ? listVertex[vertex].getPosition() : arrLODVertex[vertex - lod0VertexCount].getPosition();
            SW_REQUIRE_TRUE( ( position - meshlet._center ).getLength() <= meshlet._radius + 1.0e-4f );
        }
        covered = end;
    }
    SW_EXPECT_EQUAL( lod0IndexCount + 3u, covered );

    // find 는 meshlet 경계에 딱 맞는 범위만 낸다.
    SW_EXPECT_EQUAL( size_t{ 2 }, meshlets.find( 0u, 300u ).size() );
    SW_EXPECT_FALSE( meshlets.find( 300u, lod0IndexCount - 300u ).empty() );
    SW_EXPECT_EQUAL( size_t{ 1 }, meshlets.find( lod0IndexCount, 3u ).size() );
    SW_EXPECT_TRUE( meshlets.find( 3u, 192u ).empty() );
    SW_EXPECT_TRUE( meshlets.find( 0u, lod0IndexCount + 6u ).empty() );
    SW_EXPECT_TRUE( meshlets.find( 0u, 0u ).empty() );
}

SW_TEST_FILE_END()

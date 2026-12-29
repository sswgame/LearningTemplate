#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMeshUVDensity )

// UV 밀도(텍스처 밉 스트리밍의 우선도) — UV 한 단위가 덮는 메시 공간 길이. 같은 크기라도 UV 를 촘촘히 펼치면 작아지고, UV 가 없으면 0 이다.

using namespace sw;

namespace
{
    struct MeshUVDensityTestUtil
    {
        /** @brief 한 변 @p size m 의 사각형(삼각형 둘), UV 는 0 .. @p uvExtent 입니다. */
        static void makeQuad( float32 size, float32 uvExtent, vector<MeshVertex>& outVertices, vector<uint32>& outIndices )
        {
            const float32 corners[4][2] = {
                {0.0f, 0.0f},
                {1.0f, 0.0f},
                {1.0f, 1.0f},
                {0.0f, 1.0f},
            };
            outVertices.clear();
            for ( const auto& corner : corners )
            {
                MeshVertex vertex{};
                vertex._positions[0] = corner[0] * size;
                vertex._positions[2] = corner[1] * size;
                vertex._uvs[0]       = corner[0] * uvExtent;
                vertex._uvs[1]       = corner[1] * uvExtent;
                outVertices.push_back( vertex );
            }
            outIndices = { 0u, 1u, 2u, 0u, 2u, 3u };
        }
    };
} // namespace

/** @brief [MeshUVDensityTest] 메시는 정점을 받을 때 UV 한 단위의 길이를 든다 */
SW_TEST_CASE( MeshUVDensityTest, MeshKeepsTheDensityOfItsVertices )
{
    vector<MeshVertex> vertices;
    vector<uint32>     indices;
    MeshUVDensityTestUtil::makeQuad( 3.0f, 1.0f, vertices, indices );
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setGeometryWithTangents( vector<MeshVertex>( vertices ), vector<uint32>( indices ) ) );
    SW_EXPECT_NEAR( 3.0, mesh->getUVDensity(), 1e-5 );
}

SW_TEST_FILE_END()

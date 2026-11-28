/**
 * @file TestGPUSceneBuilderPartition.cpp
 * @brief 불투명 나누기 정렬(`GPUSceneBuilder::rebuildPartitionTables`)의 동률 순서입니다. 씬 없이 후보 배열을 직접 채워 돌린다.
 * @details 띠 · 차례 · 퍼뮤테이션이 같은 후보는 메시 · 머티리얼 · 인스턴스를 처음 쓴 칸 번호로 줄 선다. 힙 주소 순서로 서면 같은 장면이 프로세스마다 다른 그리기 순서를 낸다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/RenderState/BlendFactor.h"
#include "Engine/Renderer/Scene/GPUSceneBuilder.h"

namespace sw
{
    /** @brief 안을 보는 테스트 창구입니다(`friend`). */
    struct GPUSceneBuilderTestAccess
    {
        /** @brief 칸마다 메시 하나인 불투명 후보(머티리얼 없음)를 싣고 나누기를 돌린 뒤, 정렬된 후보 칸 번호를 돌려줍니다. */
        static vector<uint32> partitionOpaque( GPUSceneBuilder& builder, const vector<shared_ptr<Mesh>>& listMeshPerSlot )
        {
            builder._listScratchCandidate.clear();
            builder._listPrimitiveToCandidate.clear();
            for ( uint32 slot = 0; slot < static_cast<uint32>( listMeshPerSlot.size() ); ++slot )
            {
                GPUSceneBuilder::DrawCandidate candidate;
                candidate._mesh      = listMeshPerSlot[slot];
                candidate._blendMode = static_cast<uint32>( BlendMode::Opaque );
                builder._listScratchCandidate.push_back( std::move( candidate ) );
                builder._listPrimitiveToCandidate.push_back( slot );
            }
            builder.rebuildPartitionTables();
            return builder._listScratchOpaqueIdx;
        }
    };
} // namespace sw

using namespace sw;

/**
 * @brief [GPUSceneBuilderPartitionTest] 다른 키가 모두 같으면 메시를 처음 쓴 칸 순서로 서고, 같은 메시는 칸 번호 순으로 이웃한다
 * @details 주소가 큰 메시를 앞 칸에 둔다. 포인터 값으로 줄 세우면 칸 1(주소가 작은 메시)이 먼저 와 이 테스트가 진다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, TiesFollowFirstSlotNotAddress )
{
    shared_ptr<Mesh> meshA = Mesh::create( MeshCPUAccess::Keep );
    shared_ptr<Mesh> meshB = Mesh::create( MeshCPUAccess::Keep );
    if ( std::less<const Mesh*>{}( meshA.get(), meshB.get() ) )
        std::swap( meshA, meshB ); // meshA 가 주소가 큰 쪽이다
    GPUSceneBuilder      builder;
    const vector<uint32> listOrder = GPUSceneBuilderTestAccess::partitionOpaque( builder, vector<shared_ptr<Mesh>>{ meshA, meshB, meshA } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listOrder.size() );
    SW_EXPECT_EQUAL( 0u, listOrder[0] );
    SW_EXPECT_EQUAL( 2u, listOrder[1] );
    SW_EXPECT_EQUAL( 1u, listOrder[2] );
}

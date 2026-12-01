/**
 * @file TestGPUSceneBuilderPartition.cpp
 * @brief 불투명 나누기 정렬(`GPUSceneBuilder::rebuildPartitionTables`)의 동률 순서와 후보 배치 키 · 내용의 경계입니다. 씬 없이 후보를 직접 채워 돌린다.
 * @details 띠 · 차례 · 퍼뮤테이션이 같은 후보는 메시 · 머티리얼 · 인스턴스를 처음 쓴 칸 번호로 줄 선다. 힙 주소 순서로 서면 같은 장면이 프로세스마다 다른 그리기 순서를 낸다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/RenderState/RenderState.h"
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
        /**
         * @brief 패스 · 레이어 플래그만 다른 두 후보가 배치 키는 같고 내용만 다른지(제자리 갱신 길), 그리고 칸에 실리는 플래그를 돌려줍니다.
         * @details 배치 키가 같으면 빌더는 배치를 다시 나누지 않고 바뀐 칸만 올린다(`refreshInstancesInPlace`).
         */
        static bool isPayloadOnlyChange( uint32 flagsBefore, uint32 flagsAfter, uint32& outUploadedFlags )
        {
            GPUSceneBuilder::DrawCandidate before;
            before._mesh                         = Mesh::create( MeshCPUAccess::Keep );
            before._blendMode                    = static_cast<uint32>( BlendMode::Opaque );
            before._instanceFlags                = flagsBefore;
            GPUSceneBuilder::DrawCandidate after = before;
            after._instanceFlags                 = flagsAfter;
            GPUInstance uploaded;
            GPUSceneBuilder::fillPayload( after, uploaded );
            outUploadedFlags = uploaded._instanceFlags;
            return before.hasSameBatchKey( after ) && before != after;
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

/**
 * @brief [GPUSceneBuilderPartitionTest] 같은 칸 배치를 주소 순서가 반대인 메시로 두 번 나눠도 그리기 순서가 같다
 * @details 프로세스마다 힙 주소가 다른 것을 한 프로세스 안에서 흉내 낸다. 첫 번째는 칸 0 의 메시 주소가 크고, 두 번째는 작다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, SameSlotsGiveSameOrderWhateverTheAddresses )
{
    shared_ptr<Mesh> meshHigh = Mesh::create( MeshCPUAccess::Keep );
    shared_ptr<Mesh> meshLow  = Mesh::create( MeshCPUAccess::Keep );
    if ( std::less<const Mesh*>{}( meshHigh.get(), meshLow.get() ) )
        std::swap( meshHigh, meshLow );
    GPUSceneBuilder      builderHighFirst;
    GPUSceneBuilder      builderLowFirst;
    const vector<uint32> listHighFirst = GPUSceneBuilderTestAccess::partitionOpaque( builderHighFirst, vector<shared_ptr<Mesh>>{ meshHigh, meshLow, meshLow, meshHigh } );
    const vector<uint32> listLowFirst  = GPUSceneBuilderTestAccess::partitionOpaque( builderLowFirst, vector<shared_ptr<Mesh>>{ meshLow, meshHigh, meshHigh, meshLow } );
    const vector<uint32> listExpected{ 0u, 3u, 1u, 2u };
    SW_REQUIRE_EQUAL( listExpected.size(), listHighFirst.size() );
    SW_REQUIRE_EQUAL( listExpected.size(), listLowFirst.size() );
    for ( size_t index = 0; index < listExpected.size(); ++index )
    {
        SW_EXPECT_EQUAL( listExpected[index], listHighFirst[index] );
        SW_EXPECT_EQUAL( listExpected[index], listLowFirst[index] );
    }
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 그림자 · 레이어를 바꾼 후보는 배치 키가 같아 배치를 다시 나누지 않고, 바뀐 플래그가 인스턴스 칸에 실린다
 * @details 변이: 플래그를 배치 키(`hasSameBatchKeyExceptMesh`)에 넣으면 그림자 토글마다 다시 나누고, `operator==` 에서 빼면 칸을 올리지 않아 GPU 가 옛 플래그로 거른다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, InstanceFlagChangeIsPayloadOnly )
{
    const uint32 noShadow = GPUInstance::makeFlags( true, false, true, GPUInstance::kDefaultLayerMask, GPUInstance::kDefaultChannelMask );
    uint32       uploaded = 0;
    SW_EXPECT_TRUE( GPUSceneBuilderTestAccess::isPayloadOnlyChange( GPUInstance::kDefaultFlags, noShadow, uploaded ) );
    SW_EXPECT_EQUAL( noShadow, uploaded );
    const uint32 layer5 = GPUInstance::makeFlags( true, true, true, 1u << 5, GPUInstance::kDefaultChannelMask );
    SW_EXPECT_TRUE( GPUSceneBuilderTestAccess::isPayloadOnlyChange( GPUInstance::kDefaultFlags, layer5, uploaded ) );
    SW_EXPECT_EQUAL( layer5, uploaded );
}

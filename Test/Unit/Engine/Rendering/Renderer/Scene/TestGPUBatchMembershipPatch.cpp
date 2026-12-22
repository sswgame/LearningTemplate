// GPUBatchMembershipPatchTest — 배치 구성원만 고치는 차례 다시 쓰기: 빠진 칸은 빼고 들어온 칸은 그 배치의 칸 순 자리에 넣으며(도착 차례와 무관), 뒤 배치의 차례 · 가시 구간이 밀리고 LOD 단계 배치는 머리만큼의 가시 구간을 받는다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUBatchMembershipPatch.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUTestBatch.h"

SW_TEST_FILE_BEGIN( TestGPUBatchMembershipPatch )

using namespace sw;

/**
 * @brief [GPUBatchMembershipPatchTest] 앞 배치에서 하나 빠지고 뒤 배치에 둘 들어오면 각 배치의 구성원만 바뀌고 뒤 배치의 구간이 밀린다
 * @details 지난 차례의 배치 안은 칸 순이다(다시 나누기가 그렇게 놓는다).
 */
SW_TEST_CASE( GPUBatchMembershipPatchTest, LeaveAndEnterRewriteOnlyMembers )
{
    using Util = test::GPUTestBatch;
    // 배치 0 = 칸 {1, 4, 7}, 배치 1 = 칸 {2, 5}. 칸 1 이 빠지고 칸 9 · 칸 0 이 배치 1 에 들어온다(넣는 순서와 무관하게 남은 구성원과 칸 순으로 섞인다).
    vector<GPUMeshBatch>    listBatch{ Util::make( 0u, 3u ), Util::make( 3u, 2u ) };
    const vector<uint32>    listOldOrder{ 1u, 4u, 7u, 2u, 5u };
    GPUBatchMembershipPatch patch;
    patch.reset( 10u );
    patch.markLeave( 0u, 1u );
    patch.addEnter( 1u, 9u );
    patch.addEnter( 1u, 0u );
    vector<uint32> listOrder;
    patch.rewriteOrder( listBatch.data(), 2u, 2u, listOldOrder, listOrder );

    const vector<uint32> listExpected{ 4u, 7u, 0u, 2u, 5u, 9u };
    SW_REQUIRE_TRUE( listOrder == listExpected );
    SW_EXPECT_EQUAL( 0u, listBatch[0]._instanceBase );
    SW_EXPECT_EQUAL( 2u, listBatch[0]._instanceCount );
    SW_EXPECT_EQUAL( 2u, listBatch[1]._instanceBase );
    SW_EXPECT_EQUAL( 4u, listBatch[1]._instanceCount );
    SW_EXPECT_EQUAL( 2u, listBatch[1]._visibleBase );
    SW_EXPECT_EQUAL( 4u, listBatch[1]._visibleCapacity );
}

/**
 * @brief [GPUBatchMembershipPatchTest] 키가 바뀌어 빠짐 · 들어옴이 둘 다인 칸은 옛 자리에서 빠지고 새 배치의 칸 순 자리에 한 번만 선다
 */
SW_TEST_CASE( GPUBatchMembershipPatchTest, KeyChangedSlotMovesToItsNewBatch )
{
    using Util = test::GPUTestBatch;
    vector<GPUMeshBatch>    listBatch{ Util::make( 0u, 2u ), Util::make( 2u, 1u ) };
    const vector<uint32>    listOldOrder{ 0u, 1u, 2u };
    GPUBatchMembershipPatch patch;
    patch.reset( 3u );
    patch.markLeave( 0u, 1u );
    patch.addEnter( 1u, 1u );
    SW_EXPECT_EQUAL( static_cast<uint32>( GPUBatchMembershipPatch::kLeave | GPUBatchMembershipPatch::kEnter ), static_cast<uint32>( patch.getFlags()[1] ) );
    vector<uint32> listOrder;
    patch.rewriteOrder( listBatch.data(), 2u, 2u, listOldOrder, listOrder );

    const vector<uint32> listExpected{ 0u, 1u, 2u };
    SW_REQUIRE_TRUE( listOrder == listExpected );
    SW_EXPECT_EQUAL( 1u, listBatch[0]._instanceCount );
    SW_EXPECT_EQUAL( 2u, listBatch[1]._instanceCount );
}

/**
 * @brief [GPUBatchMembershipPatchTest] 같은 구성원이면 칸이 들어온 빌드 · 차례가 달라도 배치 차례가 같다(비동기 에셋 도착 차례가 그리기 차례로 남지 않는다)
 * @details 한 번에 칸 {0, 2, 4} 가 든 배치와, 칸 2 뒤에 4 · 0 이 차례로 늦게 들어온 배치는 다시 나누기와 같은 칸 순이어야 한다.
 */
SW_TEST_CASE( GPUBatchMembershipPatchTest, ArrivalHistoryDoesNotChangeOrder )
{
    using Util    = test::GPUTestBatch;
    auto enterOne = []( vector<GPUMeshBatch>& ioListBatch, vector<uint32>& ioListOrder, uint32 slot )
    {
        GPUBatchMembershipPatch patch;
        patch.reset( 5u );
        patch.addEnter( 0u, slot );
        vector<uint32> listOrder;
        patch.rewriteOrder( ioListBatch.data(), 1u, 1u, ioListOrder, listOrder );
        ioListOrder.swap( listOrder );
    };
    vector<GPUMeshBatch> listBatch{ Util::make( 0u, 1u ) };
    vector<uint32>       listOrder{ 2u };
    enterOne( listBatch, listOrder, 4u );
    enterOne( listBatch, listOrder, 0u );

    const vector<uint32> listExpected{ 0u, 2u, 4u };
    SW_REQUIRE_TRUE( listOrder == listExpected );
    SW_EXPECT_EQUAL( 3u, listBatch[0]._instanceCount );
}

/**
 * @brief [GPUBatchMembershipPatchTest] LOD 그룹 머리에 들어오면 뒤의 단계 배치는 인스턴스 구간이 비고 가시 구간이 머리만큼 늘며, 그 뒤 배치의 가시 구간이 밀린다
 * @details 컬링은 단계 배치의 가시 구간에 그 단계로 고른 인스턴스를 쓴다 — 머리보다 짧으면 넘친 인스턴스가 버려진다.
 */
SW_TEST_CASE( GPUBatchMembershipPatchTest, LODLevelBatchesFollowTheirHead )
{
    using Util = test::GPUTestBatch;
    // 배치 0 = LOD 머리(칸 {0, 1}), 배치 1 = 단계 배치(인스턴스 없음, 가시 2), 배치 2 = 보통 배치(칸 {2}).
    vector<GPUMeshBatch> listBatch{ Util::make( 0u, 2u, 2u ), Util::make( 2u, 0u ), Util::make( 2u, 1u ) };
    listBatch[1]._visibleBase     = 2u;
    listBatch[1]._visibleCapacity = 2u;
    listBatch[2]._visibleBase     = 4u;
    const vector<uint32>    listOldOrder{ 0u, 1u, 2u };
    GPUBatchMembershipPatch patch;
    patch.reset( 4u );
    patch.addEnter( 0u, 3u );
    vector<uint32> listOrder;
    patch.rewriteOrder( listBatch.data(), 3u, 3u, listOldOrder, listOrder );

    SW_EXPECT_EQUAL( 3u, listBatch[0]._instanceCount );
    SW_EXPECT_EQUAL( 3u, listBatch[1]._instanceBase );
    SW_EXPECT_EQUAL( 0u, listBatch[1]._instanceCount );
    SW_EXPECT_EQUAL( 3u, listBatch[1]._visibleBase );
    SW_EXPECT_EQUAL( 3u, listBatch[1]._visibleCapacity );
    SW_EXPECT_EQUAL( 3u, listBatch[2]._instanceBase );
    SW_EXPECT_EQUAL( 6u, listBatch[2]._visibleBase );
    SW_EXPECT_EQUAL( 1u, listBatch[2]._visibleCapacity );
}

/**
 * @brief [GPUBatchMembershipPatchTest] 처음 보는 키의 칸은 불투명 끝에 새로 붙인 배치로 들어가고 앞 배치의 구간 · 번호는 그대로다(다시 나누지 않는다)
 * @details 새 배치는 빈 구간으로 붙는다 — 새 배치 시작(`freshBatchBegin`)을 넘기지 않으면 빈 배치를 LOD 단계 배치로 읽어 가시 구간을 앞 머리만큼 잡는다(음성 대조).
 */
SW_TEST_CASE( GPUBatchMembershipPatchTest, FreshBatchAppendsWithoutShiftingOthers )
{
    using Util = test::GPUTestBatch;
    // 배치 0 = 칸 {0, 1}, 배치 1(새로 붙임, 빈 구간) ← 칸 1 이 키를 바꿔 옮기고 칸 2 가 새로 들어온다.
    const vector<uint32> listOldOrder{ 0u, 1u };
    auto                 run = [&listOldOrder]( uint32 freshBatchBegin, vector<GPUMeshBatch>& outListBatch, vector<uint32>& outListOrder )
    {
        outListBatch = { Util::make( 0u, 2u ), Util::make( 2u, 0u ) };
        GPUBatchMembershipPatch patch;
        patch.reset( 3u );
        patch.markLeave( 0u, 1u );
        patch.addEnter( 1u, 2u );
        patch.addEnter( 1u, 1u );
        patch.rewriteOrder( outListBatch.data(), 2u, freshBatchBegin, listOldOrder, outListOrder );
    };
    vector<GPUMeshBatch> listBatch;
    vector<uint32>       listOrder;
    run( 1u, listBatch, listOrder );
    const vector<uint32> listExpected{ 0u, 1u, 2u };
    SW_REQUIRE_TRUE( listOrder == listExpected );
    SW_EXPECT_EQUAL( 0u, listBatch[0]._instanceBase );
    SW_EXPECT_EQUAL( 1u, listBatch[0]._instanceCount );
    SW_EXPECT_EQUAL( 1u, listBatch[1]._instanceBase );
    SW_EXPECT_EQUAL( 2u, listBatch[1]._instanceCount );
    SW_EXPECT_EQUAL( 1u, listBatch[1]._visibleBase );
    SW_EXPECT_EQUAL( 2u, listBatch[1]._visibleCapacity );

    // 음성 대조 — 새 배치라고 알리지 않으면 빈 구간을 LOD 단계로 읽어 가시 구간이 앞 머리(1)만큼이다.
    run( 2u, listBatch, listOrder );
    SW_EXPECT_EQUAL( 1u, listBatch[1]._visibleCapacity );
}

/**
 * @brief [GPUBatchMembershipPatchTest] 여러 배치에서 빠짐 · 들어옴이 섞여도 남은 구성원을 칸 순으로 다시 놓은 차례와 같고, `reset` 뒤에는 지난 표시가 남지 않는다
 */
SW_TEST_CASE( GPUBatchMembershipPatchTest, MixedChangesMatchFreshOrder )
{
    using Util = test::GPUTestBatch;
    // 배치 0 = {0, 3, 6, 9}, 배치 1 = {1, 4, 7}, 배치 2 = {2, 5}(그대로).
    vector<GPUMeshBatch>    listBatch{ Util::make( 0u, 4u ), Util::make( 4u, 3u ), Util::make( 7u, 2u ) };
    const vector<uint32>    listOldOrder{ 0u, 3u, 6u, 9u, 1u, 4u, 7u, 2u, 5u };
    GPUBatchMembershipPatch patch;
    patch.reset( 12u );
    patch.markLeave( 1u, 7u );
    patch.markLeave( 0u, 9u );
    patch.markLeave( 0u, 0u );
    patch.addEnter( 1u, 11u );
    patch.addEnter( 0u, 8u );
    patch.addEnter( 1u, 0u );
    patch.addEnter( 0u, 10u );
    vector<uint32> listOrder;
    patch.rewriteOrder( listBatch.data(), 3u, 3u, listOldOrder, listOrder );

    const vector<uint32> listExpected{ 3u, 6u, 8u, 10u, 0u, 1u, 4u, 11u, 2u, 5u };
    SW_REQUIRE_TRUE( listOrder == listExpected );
    SW_EXPECT_EQUAL( 4u, listBatch[1]._instanceBase );
    SW_EXPECT_EQUAL( 4u, listBatch[1]._instanceCount );
    SW_EXPECT_EQUAL( 8u, listBatch[2]._instanceBase );

    patch.reset( 12u );
    for ( const uint8 flag : patch.getFlags() )
    {
        SW_EXPECT_EQUAL( 0u, static_cast<uint32>( flag ) );
    }
}

SW_TEST_FILE_END()

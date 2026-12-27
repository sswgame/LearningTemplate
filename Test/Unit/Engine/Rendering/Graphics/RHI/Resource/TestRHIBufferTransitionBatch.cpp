#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransitionBatch.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestRHIBufferTransitionBatch )

using namespace sw;

/** @brief [RHIBufferTransitionBatchTest] 같은 버퍼는 하나로 합쳐 나중 상태가 이기고, 핸들 0 은 넣지 않습니다. */
SW_TEST_CASE( RHIBufferTransitionBatchTest, MergesSameBufferAndSkipsNull )
{
    RHIBufferTransitionBatch batch;
    batch.add( RHIBufferHandle{ 7 }, RHIBufferState::UnorderedAccess );
    batch.add( nullptr, RHIBufferState::UnorderedAccess );
    batch.add( RHIBufferHandle{ 9 }, RHIBufferState::UnorderedAccess );
    batch.add( RHIBufferHandle{ 7 }, RHIBufferState::IndirectArgument );

    const vector<RHIBufferTransition>& pendingList = batch.getPending();
    SW_REQUIRE_EQUAL( pendingList.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_EQUAL( pendingList[0]._buffer, static_cast<RHIBufferHandle>( 7 ) );
    SW_EXPECT_TRUE( pendingList[0]._state == RHIBufferState::IndirectArgument );
    SW_EXPECT_EQUAL( pendingList[1]._buffer, static_cast<RHIBufferHandle>( 9 ) );
}

/** @brief [RHIBufferTransitionBatchTest] 한 단계의 전이는 `transitionBuffers` 한 번으로 나가고, 빈 묶음은 아무것도 내지 않습니다. */
SW_TEST_CASE( RHIBufferTransitionBatchTest, FlushIssuesOneCall )
{
    test::FakeRHICommandList commands{ 0 };
    RHIBufferTransitionBatch batch;
    batch.flush( commands );
    SW_EXPECT_EQUAL( commands._transitionBatchCount, 0u );

    batch.add( RHIBufferHandle{ 1 }, RHIBufferState::UnorderedAccess );
    batch.add( RHIBufferHandle{ 2 }, RHIBufferState::UnorderedAccess );
    batch.add( RHIBufferHandle{ 3 }, RHIBufferState::UnorderedAccess );
    batch.flush( commands );
    SW_EXPECT_EQUAL( commands._transitionBatchCount, 1u );
    SW_EXPECT_EQUAL( commands._transitionCount, 3u );
    SW_EXPECT_TRUE( batch.getPending().empty() );
}

SW_TEST_FILE_END()

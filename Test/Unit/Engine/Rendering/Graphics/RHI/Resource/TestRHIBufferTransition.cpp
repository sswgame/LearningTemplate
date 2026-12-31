#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"

#include "Core/Memory/LinearAllocator.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestRHIBufferTransition )

using namespace sw;

/** @brief [RHIBufferTransitionBatchTest] 같은 버퍼는 하나로 합쳐 나중 상태가 이기고, 핸들 0 은 넣지 않습니다. */
SW_TEST_CASE( RHIBufferTransitionBatchTest, MergesSameBufferAndSkipsNull )
{
    LinearAllocator          arena;
    RHIBufferTransitionBatch batch{ arena };
    batch.add( RHIBufferHandle{ 7 }, RHIBufferState::UnorderedAccess );
    batch.add( nullptr, RHIBufferState::UnorderedAccess );
    batch.add( RHIBufferHandle{ 9 }, RHIBufferState::UnorderedAccess );
    batch.add( RHIBufferHandle{ 7 }, RHIBufferState::IndirectArgument );

    const RHIBufferTransitionBatch::TransitionList& listPending = batch.getPending();
    SW_REQUIRE_EQUAL( listPending.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_EQUAL( listPending[0]._buffer, static_cast<RHIBufferHandle>( 7 ) );
    SW_EXPECT_TRUE( listPending[0]._state == RHIBufferState::IndirectArgument );
    SW_EXPECT_EQUAL( listPending[1]._buffer, static_cast<RHIBufferHandle>( 9 ) );
}

/** @brief [RHIBufferTransitionBatchTest] 한 단계의 전이는 `transitionBuffers` 한 번으로 나가고, 빈 묶음은 아무것도 내지 않습니다. */
SW_TEST_CASE( RHIBufferTransitionBatchTest, FlushIssuesOneCall )
{
    test::FakeRHICommandList commands{ 0 };
    LinearAllocator          arena;
    RHIBufferTransitionBatch batch{ arena };
    batch.flush( commands );
    SW_EXPECT_EQUAL( commands._transitionBatchCount, 0u );

    batch.add( RHIBufferHandle{ 1 }, RHIBufferState::UnorderedAccess );
    batch.add( RHIBufferHandle{ 2 }, RHIBufferState::UnorderedAccess );
    batch.add( RHIBufferHandle{ 3 }, RHIBufferState::UnorderedAccess );
    batch.flush( commands );
    SW_EXPECT_EQUAL( commands._transitionBatchCount, 1u );
    SW_EXPECT_EQUAL( commands._transitionCount, 3u );
    SW_EXPECT_TRUE( batch.getPending().empty() );

    // 비운 뒤 다시 넣은 버퍼는 새 전이다.
    batch.add( RHIBufferHandle{ 1 }, RHIBufferState::IndirectArgument );
    SW_EXPECT_EQUAL( batch.getPending().size(), static_cast<size_t>( 1 ) );
}

/** @brief [RHIBufferTransitionBatchTest] 칸 표가 여러 번 자라도 같은 버퍼는 하나로 남고, 넣은 차례와 나중 상태가 지켜지며, 힙을 쓰지 않습니다. */
SW_TEST_CASE( RHIBufferTransitionBatchTest, ManyBuffersStayMergedWithoutHeap )
{
    constexpr uint64                  kBufferCount = 768;
    LinearAllocator                   arena{ 256 * 1024 };
    SW_REQUIRE_NOT_NULL( arena.allocate( 1 ) ); // 아레나의 첫 블록은 세지 않는다
    const test::ScopedAllocationCount counter;
    RHIBufferTransitionBatch          batch{ arena };
    for ( uint64 index = 1; index <= kBufferCount; ++index )
    {
        batch.add( RHIBufferHandle{ index }, RHIBufferState::UnorderedAccess );
        batch.add( RHIBufferHandle{ ( index + 1 ) / 2 }, RHIBufferState::IndirectArgument ); // 앞서 넣은 버퍼
    }
    const uint64 allocationCount = counter.getCount();

    const RHIBufferTransitionBatch::TransitionList& listPending = batch.getPending();
    SW_REQUIRE_EQUAL( listPending.size(), static_cast<size_t>( kBufferCount ) );
    for ( uint64 index = 1; index <= kBufferCount; ++index )
    {
        const RHIBufferTransition& transition = listPending[static_cast<size_t>( index - 1 )];
        const RHIBufferState       expected   = index <= kBufferCount / 2 ? RHIBufferState::IndirectArgument : RHIBufferState::UnorderedAccess;
        SW_EXPECT_EQUAL( transition._buffer, RHIBufferHandle{ index } );
        SW_EXPECT_TRUE( transition._state == expected );
    }
    if constexpr ( test::ScopedAllocationCount::kCountsAreActive && kUsesStdContainers == false )
        SW_EXPECT_EQUAL( uint64{ build::kDoChecks ? 2u : 0u }, allocationCount ); // 검사 구성은 아레나 벡터(목록 · 칸 표)마다 반복자 세대 칸 하나를 힙에 잡는다
}

SW_TEST_FILE_END()

// IDAllocator 두 정책 — Monotonic: 0 을 내주지 않고 1 부터 늘며 저장한 다음 값으로 되돌린다. Reuse: 빈 슬롯 LIFO 재사용과 이중 반납 거절.
#include "pch.h"

#include "Core/Container/IDAllocator.h"
#include "Core/Container/deque.h"
#include "Core/TestFramework/ScopedAssertCapture.h"
#include "Core/TestFramework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    enum class TestTicketID : uint32
    {
    };

    using ReuseAllocator = IDAllocator<uint32, IDPolicy::Reuse>;
} // namespace

SW_TEST_CASE( IDAllocatorTest, StartsAtOneAndNeverRepeats )
{
    IDAllocator<uint32> allocator;
    const uint32        first  = allocator.allocate();
    const uint32        second = allocator.allocate();
    SW_EXPECT_EQUAL( 1u, first );
    SW_EXPECT_EQUAL( 2u, second );
    SW_EXPECT_EQUAL( 3u, allocator.getNextValue() );
}

SW_TEST_CASE( IDAllocatorTest, TypedIDRestoresSavedNextValue )
{
    IDAllocator<TestTicketID> allocator;
    SW_EXPECT_TRUE( allocator.allocate() != IDAllocator<TestTicketID>::kInvalid );
    const uint32 savedNext = allocator.getNextValue();

    IDAllocator<TestTicketID> reloaded;
    reloaded.restore( savedNext );
    SW_EXPECT_EQUAL( savedNext, static_cast<uint32>( reloaded.allocate() ) );
}

/** @brief 손으로 쓰던 `_nextID{ 1 }` · `_nextID++` 를 옮겨도 값 줄이 같다(직렬화 · 네트로 나가는 id 가 바뀌지 않는다). */
SW_TEST_CASE( IDAllocatorTest, MonotonicMatchesHandWrittenCounter )
{
    IDAllocator<uint64> allocator;
    uint64              handNext{ 1 };
    for ( int32 index = 0; index < 100; ++index )
        SW_EXPECT_EQUAL( handNext++, allocator.allocate() );
    SW_EXPECT_EQUAL( handNext, allocator.getNextValue() );
}

/**
 * @brief [IDAllocatorTest] Reuse: 빈 슬롯은 마지막에 반납된 것부터(LIFO) 다시 나가고, 없으면 등록 컨테이너 크기가 새 인덱스다
 * @details 등록 컨테이너는 `size()` 만 읽으므로 deque 도 된다.
 */
SW_TEST_CASE( IDAllocatorTest, ReuseHandsOutLastReleasedSlotFirst )
{
    ReuseAllocator freeList;
    uint32         popped{ 77u };
    SW_EXPECT_FALSE( freeList.tryPop( popped ) );
    SW_EXPECT_EQUAL( 77u, popped );

    deque<int32> listRegistered;
    listRegistered.push_back( 0 );
    listRegistered.push_back( 0 );
    listRegistered.push_back( 0 );
    SW_EXPECT_EQUAL( 3u, freeList.reserve( listRegistered ) );

    freeList.push( 0u );
    freeList.push( 2u );
    SW_EXPECT_EQUAL( 2u, freeList.reserve( listRegistered ) );
    SW_EXPECT_TRUE( freeList.tryPop( popped ) );
    SW_EXPECT_EQUAL( 0u, popped );
    SW_EXPECT_TRUE( freeList.empty() );

    // 저장본 되돌리기: 스택 순서(끝이 다음에 나간다)가 그대로다.
    freeList.restore( vector<uint32>{ 5u, 1u } );
    SW_EXPECT_EQUAL( size_t( 2 ), freeList.getIndices().size() );
    SW_EXPECT_EQUAL( 1u, freeList.reserve( listRegistered ) );
}

/**
 * @brief [IDAllocatorTest] Reuse: 이미 빈 슬롯을 다시 반납하면 거절한다
 * @details 거절하지 않으면 빈 칸 스택에 같은 인덱스가 두 번 들어가 다음 두 할당이 그 인덱스를 서로 다른 대상에 발급한다.
 *          Debug 에서는 단언이 멈추므로 단언 가로채기 안에서 부른다.
 */
SW_TEST_CASE( IDAllocatorTest, ReuseRejectsDoubleRelease )
{
    vector<uint32> listRegistered;
    ReuseAllocator freeList;

    const uint32 indexA = freeList.allocate( listRegistered, 100u );
    const uint32 indexB = freeList.allocate( listRegistered, 200u );
    SW_REQUIRE_TRUE( indexA != indexB );

    SW_EXPECT_EQUAL( 100u, freeList.release( listRegistered, indexA, 0u ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), freeList.size() );

    {
        test::ScopedAssertCapture assertCapture;
        SW_EXPECT_EQUAL( 0u, freeList.release( listRegistered, indexA, 0u ) );
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
    }
    SW_EXPECT_TRUE_MSG( freeList.size() == 1, "double release pushed the same index twice" );

    const uint32 reused = freeList.allocate( listRegistered, 300u );
    const uint32 fresh  = freeList.allocate( listRegistered, 400u );
    SW_EXPECT_EQUAL( indexA, reused );
    SW_EXPECT_TRUE_MSG( fresh != reused, "the same index was issued twice" );
    SW_EXPECT_TRUE( fresh != indexB );

    // 범위 밖은 조용히 무시한다(단언도 없다).
    SW_EXPECT_EQUAL( 0u, freeList.release( listRegistered, 9999u, 0u ) );
}

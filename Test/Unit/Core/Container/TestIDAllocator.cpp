// IDAllocator 세 정책 — Monotonic · AtomicMonotonic: 0 을 내주지 않고 1 부터 늘며 저장한 다음 값으로 되돌린다(원자 판은 여러 스레드에서도 겹치지 않는다).
// Reuse: 빈 슬롯 LIFO 재사용과 이중 반납 거절.
#include "pch.h"

#include "Core/Concurrency/thread.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/deque.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestIDAllocator )

using namespace sw;

namespace
{
    enum class TestTicketID : uint32
    {
    };

    using ReuseAllocator  = IDAllocator<uint32, IDPolicy::Reuse>;
    using AtomicAllocator = IDAllocator<uint32, IDPolicy::AtomicMonotonic>;
} // namespace

/** @brief 원자 판도 첫 값이 1 이고 다음 값 · 되돌리기 · 정해 둔 id 밀기가 Monotonic 과 같다. */
SW_TEST_CASE( IDAllocatorTest, AtomicStartsAtOneLikeMonotonic )
{
    AtomicAllocator     atomicAllocator;
    IDAllocator<uint32> plainAllocator;
    for ( int32 index = 0; index < 10; ++index )
    {
        SW_EXPECT_EQUAL( plainAllocator.allocate(), atomicAllocator.allocate() );
    }
    SW_EXPECT_EQUAL( 11u, atomicAllocator.getNextValue() );

    // 정해 둔 id 는 다음 값을 그 뒤로 밀고, 이미 지난 id 는 다음 값을 되돌리지 않는다.
    atomicAllocator.reserve( 40u );
    plainAllocator.reserve( 40u );
    SW_EXPECT_EQUAL( 41u, atomicAllocator.getNextValue() );
    SW_EXPECT_EQUAL( 41u, plainAllocator.getNextValue() );
    atomicAllocator.reserve( 5u );
    plainAllocator.reserve( 5u );
    SW_EXPECT_EQUAL( 41u, atomicAllocator.allocate() );
    SW_EXPECT_EQUAL( 41u, plainAllocator.allocate() );

    atomicAllocator.restore( 7u );
    SW_EXPECT_EQUAL( 7u, atomicAllocator.allocate() );
}

/**
 * @brief [IDAllocatorTest] 값이 끝까지 차 감기면 0(무효)을 내주는 자리에서 단언한다 — 두 판 모두
 * @details Debug 에서는 단언이 멈추므로 단언 가로채기 안에서 부른다.
 */
SW_TEST_CASE( IDAllocatorTest, WrapToZeroAsserts )
{
    constexpr uint32 kLast = ~uint32( 0 );
    AtomicAllocator  atomicAllocator;
    atomicAllocator.restore( kLast );
    IDAllocator<uint32> plainAllocator;
    plainAllocator.restore( kLast );
    SW_EXPECT_EQUAL( kLast, atomicAllocator.allocate() );
    SW_EXPECT_EQUAL( kLast, plainAllocator.allocate() );

    test::ScopedAssertCapture assertCapture;
    (void)atomicAllocator.allocate();
    (void)plainAllocator.allocate();
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 2u, assertCapture.getCount() );
}

/** @brief 여러 스레드가 잠금 없이 받아도 id 가 겹치지 않고 0 이 없으며, 1 부터 빈틈없이 채운다. */
SW_TEST_CASE( IDAllocatorTest, AtomicIDsAreUniqueAcrossThreads )
{
    constexpr int32 kThreadCount  = 4;
    constexpr int32 kIDsPerThread = 5000;
    AtomicAllocator allocator;

    vector<vector<uint32>> listThreadIDs( kThreadCount );
    {
        vector<thread> listThread;
        for ( int32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
        {
            vector<uint32>& listIDs = listThreadIDs[static_cast<size_t>( threadIndex )];
            listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&allocator, &listIDs]
            {
                listIDs.reserve( kIDsPerThread );
                for ( int32 index = 0; index < kIDsPerThread; ++index )
                {
                    listIDs.push_back( allocator.allocate() );
                }
            } );
        }
    } // 스레드는 범위를 나가며 합류한다

    constexpr uint32 kTotal = static_cast<uint32>( kThreadCount * kIDsPerThread );
    vector<uint8>    listSeen( kTotal + 1, 0 );
    bool             bAllValid = true;
    for ( const vector<uint32>& listIDs : listThreadIDs )
    {
        for ( const uint32 id : listIDs )
        {
            const bool bInRange = id != 0 && id <= kTotal;
            bAllValid           = bAllValid && bInRange && listSeen[bInRange ? id : 0] == 0;
            if ( bInRange )
                listSeen[id] = 1;
        }
    }
    SW_EXPECT_TRUE_MSG( bAllValid, "an id was zero, out of range or issued twice" );
    SW_EXPECT_EQUAL( kTotal + 1, allocator.getNextValue() );
}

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
    {
        SW_EXPECT_EQUAL( handNext++, allocator.allocate() );
    }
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

SW_TEST_FILE_END()

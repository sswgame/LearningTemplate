/**
 * @file TestConcurrentQueue.cpp
 * @brief ConcurrentQueue 의 넘침 정책(`QueueFullPolicy::Overflow`) — 링 용량을 넘겨도 넣기가 실패하지 않고, 한 생산자의 차례(FIFO)가 링 → 넘침 경계에서도 지켜지며,
 *        여러 스레드가 넣고 꺼내도 잃는 것이 없다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Concurrency/thread.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

namespace sw
{
    /** @brief 안을 보는 테스트 창구입니다(`friend`). */
    struct ConcurrentQueueTestAccess
    {
        template <typename TQueue>
        static uint32 getOverflowCount( const TQueue& queue )
        {
            return queue._overflow.getCount();
        }

        /** @brief 넘침 목록 저장소의 길이입니다(이미 꺼낸 앞부분 포함). */
        template <typename TQueue>
        static size_t getOverflowStorageCount( const TQueue& queue )
        {
            ScopedLock<mutex> lock{ queue._overflow._overflowMutex };
            return queue._overflow._listOverflow.size();
        }
    };

    /** @brief 넘침 정책 큐입니다. */
    template <typename T, uint32 Capacity>
    using OverflowTestQueue = ConcurrentQueue<T, Capacity, QueueMode::MultiProducerMultiConsumer, QueueFullPolicy::Overflow>;
} // namespace sw

SW_TEST_FILE_BEGIN( TestConcurrentQueue )

/**
 * @brief [ConcurrentQueueTest] 넘침 큐에 링 용량의 세 배를 넣어도 모두 들어가고, 한 생산자가 넣은 차례대로 나온다
 */
SW_TEST_CASE( ConcurrentQueueTest, OverflowPastRingCapacityKeepsEveryItemInOrder )
{
    sw::OverflowTestQueue<uint32, 16> queue;
    constexpr uint32                  kCount = 16 * 3;
    for ( uint32 index = 0; index < kCount; ++index )
    {
        queue.enqueue( index );
    }
    SW_EXPECT_TRUE( sw::ConcurrentQueueTestAccess::getOverflowCount( queue ) > 0u );
    SW_EXPECT_FALSE( queue.empty() );
    SW_EXPECT_EQUAL( kCount, queue.size() );

    uint32 expected = 0;
    uint32 item     = 0;
    while ( queue.dequeue( item ) )
    {
        SW_EXPECT_EQUAL( expected, item );
        ++expected;
    }
    SW_EXPECT_EQUAL( kCount, expected );
    SW_EXPECT_TRUE( queue.empty() );
    SW_EXPECT_EQUAL( 0u, sw::ConcurrentQueueTestAccess::getOverflowCount( queue ) );

    // 넘침을 다 비운 뒤에는 다시 링으로 들어간다
    queue.enqueue( 7u );
    SW_EXPECT_EQUAL( 0u, sw::ConcurrentQueueTestAccess::getOverflowCount( queue ) );
    SW_REQUIRE_TRUE( queue.dequeue( item ) );
    SW_EXPECT_EQUAL( 7u, item );
}

/**
 * @brief [ConcurrentQueueTest] 넘침 큐에 여러 생산자 · 소비자가 링보다 훨씬 많이 넣고 꺼내도 모든 항목이 정확히 한 번 나온다
 */
SW_TEST_CASE( ConcurrentQueueTest, OverflowConcurrentProducersAndConsumersLoseNothing )
{
    sw::OverflowTestQueue<uint32, 64> queue;
    constexpr uint32                  kProducerCount = 4;
    constexpr uint32                  kPerProducer   = 5000;
    constexpr uint32                  kTotal         = kProducerCount * kPerProducer;
    sw::vector<sw::atomic<uint32>>    listSeen( kTotal );
    sw::atomic<uint32>                takenCount{ 0 };
    sw::atomic<uint32>* const         pSeen = listSeen.data(); // 스레드 전에 한 번 — vector 의 non-const 접근은 경쟁 감지에서 쓰기로 센다(원소는 atomic 이다)

    sw::vector<sw::thread> listThread;
    for ( uint32 producer = 0; producer < kProducerCount; ++producer )
    {
        listThread.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&queue, producer]()
        {
            for ( uint32 index = 0; index < kPerProducer; ++index )
            {
                queue.enqueue( producer * kPerProducer + index );
            }
        } );
    }
    for ( uint32 consumer = 0; consumer < 2; ++consumer )
    {
        listThread.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&queue, pSeen, &takenCount]()
        {
            uint32 item = 0;
            while ( takenCount.load( std::memory_order_acquire ) < kTotal )
            {
                if ( queue.dequeue( item ) )
                {
                    pSeen[item].fetch_add( 1, std::memory_order_relaxed );
                    takenCount.fetch_add( 1, std::memory_order_acq_rel );
                }
                else
                {
                    sw::ThreadUtil::yield();
                }
            }
        } );
    }
    for ( sw::thread& worker : listThread )
    {
        worker.join();
    }

    uint32 wrongCount = 0;
    for ( uint32 index = 0; index < kTotal; ++index )
    {
        if ( listSeen[index].load() != 1u )
            ++wrongCount;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );
    SW_EXPECT_TRUE( queue.empty() );
}

/**
 * @brief [ConcurrentQueueTest] 넘침 목록이 끝내 비지 않아도 꺼낸 앞부분을 당겨 저장소가 남은 수에 비례한다(감사 K — 다 비어야만 비워져 목록이 계속 자랐다)
 * @details 넘침에 항목을 남긴 채 하나 꺼내고 하나 넣기를 2 만 번 되풀이한다. 넘침은 한 번도 비지 않고, 차례(FIFO)는 당긴 뒤에도 그대로다.
 */
SW_TEST_CASE( ConcurrentQueueTest, OverflowStorageStaysProportionalWhenNeverFullyDrained )
{
    sw::OverflowTestQueue<uint32, 16> queue;
    constexpr uint32                  kBacklogCount = 16 + 256;
    constexpr uint32                  kRoundCount   = 20000;
    for ( uint32 index = 0; index < kBacklogCount; ++index )
    {
        queue.enqueue( index );
    }

    uint32 next     = kBacklogCount;
    uint32 expected = 0;
    uint32 item     = 0;
    for ( uint32 round = 0; round < kRoundCount; ++round )
    {
        SW_REQUIRE_TRUE( queue.dequeue( item ) );
        SW_REQUIRE_EQUAL( expected, item );
        ++expected;
        queue.enqueue( next );
        ++next;
    }
    const uint32 overflowCount = sw::ConcurrentQueueTestAccess::getOverflowCount( queue );
    const size_t storageCount  = sw::ConcurrentQueueTestAccess::getOverflowStorageCount( queue );
    SW_EXPECT_TRUE( overflowCount > 0u );
    SW_EXPECT_TRUE_MSG( storageCount <= size_t{ 2 } * overflowCount + 64, "넘침 저장소가 남은 수의 두 배를 넘었다 — 꺼낸 앞부분을 당기지 않는다" );

    while ( queue.dequeue( item ) )
    {
        SW_REQUIRE_EQUAL( expected, item );
        ++expected;
    }
    SW_EXPECT_EQUAL( next, expected );
    SW_EXPECT_EQUAL( size_t{ 0 }, sw::ConcurrentQueueTestAccess::getOverflowStorageCount( queue ) );
}

SW_TEST_FILE_END()

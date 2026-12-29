// WorkStealingDeque — 소유자 LIFO · 도둑 FIFO, 동시 push/pop/steal 에서 항목이 사라지거나 겹치지 않는다.
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/vector.h"
#include "Core/Task/WorkStealingDeque.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestWorkStealingDeque )

using namespace sw;

/**
 * @brief [WorkStealingDequeTest] WorkStealingDeque LIFO push/pop 및 FIFO steal 동작 검증
 */
SW_TEST_CASE( WorkStealingDequeTest, PushPopSteal )
{
    sw::WorkStealingDeque<int32> deque( 16 );

    // 빈 덱에서 pop / steal 실패 검증
    int32 outValue = 0;
    SW_EXPECT_FALSE( deque.pop( outValue ) );
    SW_EXPECT_FALSE( deque.steal( outValue ) );

    // 1) 소유자 LIFO push & pop
    SW_EXPECT_TRUE( deque.push( 100 ) );
    SW_EXPECT_TRUE( deque.push( 200 ) );
    SW_EXPECT_TRUE( deque.push( 300 ) );

    // LIFO pop -> 300
    SW_EXPECT_TRUE( deque.pop( outValue ) );
    SW_EXPECT_EQUAL( 300, outValue );

    // 2) 타 스레드 FIFO steal -> 100
    SW_EXPECT_TRUE( deque.steal( outValue ) );
    SW_EXPECT_EQUAL( 100, outValue );

    // 마지막 남은 원소 -> 200
    SW_EXPECT_TRUE( deque.pop( outValue ) );
    SW_EXPECT_EQUAL( 200, outValue );

    // 다시 빈 상태
    SW_EXPECT_FALSE( deque.pop( outValue ) );
    SW_EXPECT_FALSE( deque.steal( outValue ) );
}

/**
 * @brief [WorkStealingDequeTest] WorkStealingDeque 멀티스레드 동시 Push/Pop 및 다중 Steal 무결성 스트레스 검증
 */
SW_TEST_CASE( WorkStealingDequeTest, MultiThreadStress )
{
    constexpr int32              kTotalItems = 1000;
    constexpr int32              kStealCount = 3;
    sw::WorkStealingDeque<int32> deque( 2048 );

    sw::atomic<bool>  bProducerDone{ false };
    sw::atomic<int64> totalSumPopped{ 0 };
    sw::atomic<int32> totalCountPopped{ 0 };
    sw::atomic<int64> totalSumStolen{ 0 };
    sw::atomic<int32> totalCountStolen{ 0 };

    // 1) 3개 Stealer 스레드
    sw::vector<sw::thread> listStealer;
    listStealer.reserve( kStealCount );
    for ( int32 stealerIndex = 0; stealerIndex < kStealCount; ++stealerIndex )
    {
        listStealer.emplace_back( ThreadTestAccess::getKey(), "TestWorker",
                                   [&]()
        {
            int32 item = 0;
            while ( bProducerDone.load( std::memory_order_acquire ) == false || deque.steal( item ) )
            {
                if ( deque.steal( item ) )
                {
                    totalSumStolen.fetch_add( item, std::memory_order_relaxed );
                    totalCountStolen.fetch_add( 1, std::memory_order_relaxed );
                }
                else
                {
                    ThreadUtil::yield();
                }
            }
        } );
    }

    // 2) Producer (Owner) 스레드: push 하면서 간헐적 pop
    int64 expectedSum = 0;
    for ( int32 index = 1; index <= kTotalItems; ++index )
    {
        expectedSum += index;
        deque.push( index );
        if ( ( index % 3 ) == 0 )
        {
            int32 popped = 0;
            if ( deque.pop( popped ) )
            {
                totalSumPopped.fetch_add( popped, std::memory_order_relaxed );
                totalCountPopped.fetch_add( 1, std::memory_order_relaxed );
            }
        }
    }

    // 남은 항목 owner가 pop
    int32 remaining = 0;
    while ( deque.pop( remaining ) )
    {
        totalSumPopped.fetch_add( remaining, std::memory_order_relaxed );
        totalCountPopped.fetch_add( 1, std::memory_order_relaxed );
    }

    bProducerDone.store( true, std::memory_order_release );

    for ( sw::thread& stealer : listStealer )
    {
        stealer.join();
    }

    // 최종 합산 및 개수 일치 검증 (유실 또는 중복 0건)
    const int32 totalProcessedCount = totalCountPopped.load() + totalCountStolen.load();
    const int64 totalProcessedSum   = totalSumPopped.load() + totalSumStolen.load();

    SW_EXPECT_EQUAL( kTotalItems, totalProcessedCount );
    SW_EXPECT_EQUAL( expectedSum, totalProcessedSum );
}

SW_TEST_FILE_END()

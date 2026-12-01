/**
 * @file TestQueueBench.cpp
 * @brief 스레드 사이 큐(단일 생산자 · 단일 소비자 링, 다중 생산자 · 다중 소비자 링, 넘침 목록이 받는 링)로 항목 하나를 넘기는 비용(ns)입니다.
 *        시간 문턱은 두지 않고 값을 로그(`QueueBenchTest.TransferCost`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=QueueBenchTest.*` 5 번, 줄마다 중앙값. 큐 정책을 한 형식으로 합치기 전과 뒤를 같은 줄로 견준다.
 *          넣는 쪽은 가득 차면 다시 시도하고, 꺼내는 쪽은 비었으면 다시 시도한다(넘침 큐는 가득 차지 않는다).
 */
#include "pch.h"

#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/TestFramework/TestCaseRegistration.h"
#include "Core/Time/MonotonicClock.h"

#include <thread>

namespace sw
{
    namespace
    {
        /** @brief 한 번 잰 값입니다. */
        struct QueueBenchResult
        {
            int64 _nanosPerItem{ 0 };
            bool  _bEveryItemArrived{ false }; ///< 꺼낸 항목의 합이 넣은 합과 같다
        };

        struct QueueBenchInternal
        {
            /** @brief 생산자 하나가 넣는 항목 수입니다. */
            static constexpr uint32 kItemsPerProducer = 1000000;
            /** @brief 링 용량입니다(엔진 큐의 흔한 크기). */
            static constexpr uint32 kCapacity = 1024;

            /**
             * @brief 생산자 @p producerCount · 소비자 같은 수로 모든 항목을 넘기고 항목 하나의 평균 ns 를 잽니다.
             * @param push 넣기(실패하면 false)
             * @param pop  꺼내기(비었으면 false)
             */
            template <typename TPush, typename TPop>
            static QueueBenchResult measure( uint32 producerCount, TPush push, TPop pop )
            {
                const uint64        totalCount = static_cast<uint64>( kItemsPerProducer ) * producerCount;
                atomic<uint64>      poppedCount{ 0 };
                atomic<uint64>      checksum{ 0 };
                const Stopwatch     watch;
                vector<std::thread> listThread;
                for ( uint32 producerIndex = 0; producerIndex < producerCount; ++producerIndex )
                {
                    listThread.emplace_back( [&push]()
                    {
                        for ( uint32 itemIndex = 0; itemIndex < kItemsPerProducer; ++itemIndex )
                        {
                            while ( push( static_cast<uint64>( itemIndex ) ) == false )
                            {
                                std::this_thread::yield();
                            }
                        }
                    } );
                    listThread.emplace_back( [&pop, &poppedCount, &checksum, totalCount]()
                    {
                        uint64 localSum = 0;
                        while ( poppedCount.load( std::memory_order_relaxed ) < totalCount )
                        {
                            uint64 item = 0;
                            if ( pop( item ) )
                            {
                                localSum += item;
                                poppedCount.fetch_add( 1, std::memory_order_relaxed );
                            }
                            else
                            {
                                std::this_thread::yield();
                            }
                        }
                        checksum.fetch_add( localSum, std::memory_order_relaxed );
                    } );
                }
                for ( std::thread& thread : listThread )
                {
                    thread.join();
                }
                const uint64     expectedSum = static_cast<uint64>( kItemsPerProducer ) * ( kItemsPerProducer - 1 ) / 2 * producerCount;
                QueueBenchResult result;
                result._nanosPerItem      = watch.getElapsed().toNanoseconds() / static_cast<int64>( totalCount );
                result._bEveryItemArrived = checksum.load() == expectedSum;
                return result;
            }
        };
    } // namespace
} // namespace sw

using namespace sw;

/**
 * @brief [QueueBenchTest] 단일 생산자 · 단일 소비자 링, 다중 생산자 · 다중 소비자 링(생산자 1 · 2 · 4), 넘침 목록이 받는 링(생산자 1 · 2 · 4)의 항목 하나 비용(ns)입니다.
 */
SW_TEST_CASE( QueueBenchTest, TransferCost, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = QueueBenchInternal;
    {
        using Queue                   = ConcurrentQueue<uint64, Internal::kCapacity, QueueMode::SingleProducerSingleConsumer>;
        unique_ptr<Queue>      pQueue = make_unique<Queue>();
        const QueueBenchResult result = Internal::measure( 1, [&]( uint64 item )
        { return pQueue->enqueue( item ); }, [&]( uint64& outItem )
        { return pQueue->dequeue( outItem ); } );
        SW_LOG_INFO_ID( "QueueBenchTest.TransferCost", "spsc 1 producer: %# ns per item", result._nanosPerItem );
        SW_EXPECT_TRUE( result._bEveryItemArrived );
    }
    static constexpr uint32 kArrProducerCount[] = { 1, 2, 4 };
    for ( const uint32 producerCount : kArrProducerCount )
    {
        using Queue                   = ConcurrentQueue<uint64, Internal::kCapacity>;
        unique_ptr<Queue>      pQueue = make_unique<Queue>();
        const QueueBenchResult result = Internal::measure( producerCount, [&]( uint64 item )
        { return pQueue->enqueue( item ); },
                                                           [&]( uint64& outItem )
        { return pQueue->dequeue( outItem ); } );
        SW_LOG_INFO_ID( "QueueBenchTest.TransferCost", "mpmc %# producers: %# ns per item", producerCount, result._nanosPerItem );
        SW_EXPECT_TRUE( result._bEveryItemArrived );
    }
    for ( const uint32 producerCount : kArrProducerCount )
    {
        using Queue                   = ConcurrentQueue<uint64, Internal::kCapacity, QueueMode::MultiProducerMultiConsumer, QueueFullPolicy::Overflow>;
        unique_ptr<Queue>      pQueue = make_unique<Queue>();
        const QueueBenchResult result = Internal::measure( producerCount, [&]( uint64 item )
        {
            pQueue->enqueue( item );
            return true;
        }, [&]( uint64& outItem )
        { return pQueue->dequeue( outItem ); } );
        SW_LOG_INFO_ID( "QueueBenchTest.TransferCost", "overflow %# producers: %# ns per item", producerCount, result._nanosPerItem );
        SW_EXPECT_TRUE( result._bEveryItemArrived );
    }
}

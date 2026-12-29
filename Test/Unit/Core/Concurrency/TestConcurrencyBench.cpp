/**
 * @file TestConcurrencyBench.cpp
 * @brief 스레드 1 · 4 · 16 이 한 자원(잠금, 잠금 없는 객체 풀, 슬롯 핸들 표, 비동기 로그 백엔드)을 다툴 때의 비용과, 넘침 큐에 밀린 항목이 남은 채 도는 비용입니다.
 *        시간 문턱은 두지 않고 값을 로그(`ConcurrencyBenchTest.*`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=ConcurrencyBenchTest.*` 5 번, 줄마다 중앙값.
 *          값은 모든 스레드가 함께 끝낸 시간을 전체 횟수로 나눈 것이다. 경쟁이 없으면 스레드 수가 늘수록 줄고, 한 줄로 서면 그대로이거나 는다.
 */
#include "pch.h"

#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Base/atomic.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/vector.h"
#include "Core/Log/Backend/AsyncLogBackend.h"
#include "Core/Log/LogRecord.h"
#include "Core/Log/Logger.h"
#include "Core/Log/Output/ConsoleLogOutput.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/LockFreeObjectPool.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Concurrency/thread.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/Task/LockFreeObjectPoolTestAccess.h"

SW_TEST_FILE_BEGIN( TestConcurrencyBench )
using namespace sw;

namespace
{
    struct ConcurrencyBenchInternal
    {
        static constexpr int32 kArrThreadCount[] = { 1, 4, 16 };
        static constexpr int32 kTotalCount       = 1600000; ///< 스레드가 나눠 맡는 전체 횟수(스레드 수로 나누어떨어진다)

        /**
         * @brief 스레드 @p threadCount 개가 @p job( 횟수 ) 를 함께 시작해 모두 끝낸 시간(ns)입니다. 스레드를 만드는 시간은 빼고 잽니다.
         * @param totalCount 스레드가 똑같이 나눠 맡는 횟수
         */
        template <typename TJob>
        static int64 measure( int32 threadCount, int32 totalCount, TJob job )
        {
            atomic<int32>       readyCount{ 0 };
            atomic<bool>        bStarted{ false };
            vector<thread> listThread;
            for ( int32 threadIndex = 0; threadIndex < threadCount; ++threadIndex )
            {
                listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&job, &readyCount, &bStarted, countPerThread = totalCount / threadCount]()
                {
                    readyCount.fetch_add( 1 );
                    while ( bStarted.load( std::memory_order_acquire ) == false )
                    {
                        ThreadUtil::yield();
                    }
                    job( countPerThread );
                } );
            }
            while ( readyCount.load() < threadCount )
            {
                ThreadUtil::yield();
            }
            const Stopwatch watch;
            bStarted.store( true, std::memory_order_release );
            for ( thread& worker : listThread )
            {
                worker.join();
            }
            return watch.getElapsed().toNanoseconds();
        }
    };
} // namespace

/**
 * @brief [ConcurrencyBenchTest] 스핀 락을 잡아 수를 하나 올리고 놓는 비용(ns)을 스레드 1 · 4 · 16 에서 잽니다.
 */
SW_TEST_CASE( ConcurrencyBenchTest, SpinLockCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = ConcurrencyBenchInternal;
    for ( const int32 threadCount : Internal::kArrThreadCount )
    {
        spin_lock    spinLock;
        int64       counter = 0;
        const int64 nanos   = Internal::measure( threadCount, Internal::kTotalCount, [&]( int32 count )
        {
            for ( int32 index = 0; index < count; ++index )
            {
                scoped_lock<spin_lock> lock{ spinLock };
                ++counter;
            }
        } );
        SW_EXPECT_EQUAL( static_cast<int64>( Internal::kTotalCount ), counter );
        SW_LOG_INFO_ID( "ConcurrencyBenchTest.SpinLockCost", "%# threads: %# ns per lock", threadCount, nanos / Internal::kTotalCount );
    }
}

/**
 * @brief [ConcurrencyBenchTest] 뮤텍스를 잡았다 놓는 비용과, 공유 잠금으로 읽기만 하는 비용 · 64 번에 한 번 쓰는 비용(ns)을 스레드 1 · 4 · 16 에서 잽니다.
 */
SW_TEST_CASE( ConcurrencyBenchTest, MutexAndSharedLockCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                     = ConcurrencyBenchInternal;
    static constexpr int32 kWriteEvery = 64;
    for ( const int32 threadCount : Internal::kArrThreadCount )
    {
        mutex       plain;
        spin_lock   shared;
        int64       counter    = 0;
        const int64 mutexNanos = Internal::measure( threadCount, Internal::kTotalCount, [&]( int32 count )
        {
            for ( int32 index = 0; index < count; ++index )
            {
                scoped_lock<mutex> lock{ plain };
                ++counter;
            }
        } );
        SW_EXPECT_EQUAL( static_cast<int64>( Internal::kTotalCount ), counter );

        atomic<int64> readSum{ 0 };
        const int64   readNanos = Internal::measure( threadCount, Internal::kTotalCount, [&]( int32 count )
        {
            int64 localSum = 0;
            for ( int32 index = 0; index < count; ++index )
            {
                shared_lock<spin_lock> lock{ shared };
                localSum += counter;
            }
            readSum.fetch_add( localSum );
        } );
        SW_EXPECT_EQUAL( static_cast<int64>( Internal::kTotalCount ) * Internal::kTotalCount, readSum.load() );

        const int64 mixedNanos = Internal::measure( threadCount, Internal::kTotalCount, [&]( int32 count )
        {
            int64 localSum = 0;
            for ( int32 index = 0; index < count; ++index )
            {
                if ( index % kWriteEvery == 0 )
                {
                    scoped_lock<spin_lock> lock{ shared };
                    ++counter;
                }
                else
                {
                    shared_lock<spin_lock> lock{ shared };
                    localSum += counter;
                }
            }
            readSum.fetch_add( localSum );
        } );
        SW_LOG_INFO_ID( "ConcurrencyBenchTest.MutexAndSharedLockCost", "%# threads: mutex %# / shared read %# / shared with 1 of 64 writes %# ns", threadCount,
                        mutexNanos / Internal::kTotalCount, readNanos / Internal::kTotalCount, mixedNanos / Internal::kTotalCount );
    }
}

/**
 * @brief [ConcurrencyBenchTest] 잠금 없는 객체 풀에서 하나를 꺼냈다 돌려주는 비용(ns)을 스레드 1 · 4 · 16 에서 잽니다. 풀이 스레드 수보다 커 바닥나지 않습니다.
 */
SW_TEST_CASE( ConcurrencyBenchTest, ObjectPoolCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = ConcurrencyBenchInternal;
    for ( const int32 threadCount : Internal::kArrThreadCount )
    {
        LockFreeObjectPool<int32, 256> pool;
        atomic<int32>                  missCount{ 0 };
        const int64                    nanos = Internal::measure( threadCount, Internal::kTotalCount, [&]( int32 count )
        {
            for ( int32 index = 0; index < count; ++index )
            {
                int32* pItem = pool.allocate( index );
                if ( pItem == nullptr )
                    missCount.fetch_add( 1 );
                pool.free( pItem );
            }
        } );
        SW_EXPECT_EQUAL( 0, missCount.load() );
        SW_EXPECT_EQUAL( 0u, LockFreeObjectPoolTestAccess::getActiveCount( pool ) );
        SW_LOG_INFO_ID( "ConcurrencyBenchTest.ObjectPoolCost", "%# threads: %# ns per allocate + free", threadCount, nanos / Internal::kTotalCount );
    }
}

/**
 * @brief [ConcurrencyBenchTest] 슬롯 핸들 표에서 넣고 지우는 비용과 찾기만 하는 비용(ns)을 스레드 1 · 4 · 16 에서 잽니다. 넣기 · 지우기는 뮤텍스 하나를 다투고 찾기는 잠금이 없습니다.
 */
SW_TEST_CASE( ConcurrencyBenchTest, SlotHandleTableCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                    = ConcurrencyBenchInternal;
    static constexpr int32 kLiveCount = 1024;
    for ( const int32 threadCount : Internal::kArrThreadCount )
    {
        SlotHandleTable<int32> table;
        vector<SlotHandle>     listLive;
        for ( int32 index = 0; index < kLiveCount; ++index )
        {
            listLive.push_back( table.insert( 1 ) );
        }
        atomic<int64> foundSum{ 0 };
        const int64   findNanos = Internal::measure( threadCount, Internal::kTotalCount, [&]( int32 count )
        {
            int64 localSum = 0;
            for ( int32 index = 0; index < count; ++index )
            {
                const int32* const pValue = table.find( listLive[static_cast<size_t>( index % kLiveCount )] );
                localSum += pValue != nullptr ? *pValue : 0;
            }
            foundSum.fetch_add( localSum );
        } );
        SW_EXPECT_EQUAL( static_cast<int64>( Internal::kTotalCount ), foundSum.load() );

        atomic<int64> erasedCount{ 0 };
        const int64   changeNanos = Internal::measure( threadCount, Internal::kTotalCount, [&]( int32 count )
        {
            int64 localCount = 0;
            for ( int32 index = 0; index < count; ++index )
            {
                localCount += table.erase( table.insert( index ) ) ? 1 : 0;
            }
            erasedCount.fetch_add( localCount );
        } );
        SW_EXPECT_EQUAL( static_cast<int64>( Internal::kTotalCount ), erasedCount.load() );
        SW_LOG_INFO_ID( "ConcurrencyBenchTest.SlotHandleTableCost", "%# threads: find %# / insert + erase %# ns", threadCount, findNanos / Internal::kTotalCount, changeNanos / Internal::kTotalCount );
    }
}

/**
 * @brief [ConcurrencyBenchTest] 비동기 로그 백엔드에 한 줄을 남기는 비용(ns)을 스레드 1 · 4 · 16 에서 잽니다. 큐(4096 칸)에 다 들어가는 1600 줄과, 큐가 차 쓰는 스레드가 자리를 기다리는 16 만 줄을 견줍니다.
 */
SW_TEST_CASE( ConcurrencyBenchTest, LogWriteCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal                          = ConcurrencyBenchInternal;
    static constexpr int32 kArrLineCount[] = { 1600, 160000 };
    for ( const int32 threadCount : Internal::kArrThreadCount )
    {
        for ( const int32 lineCount : kArrLineCount )
        {
            ConsoleLogOutput::setMuted( true ); // 줄을 테스트 출력에 쏟지 않는다. 파일에는 쓴다
            AsyncLogBackend logger( test::TestRunner::makeScratchPath( "concurrency_bench.log" ) );
            logger.initialize();
            const int64 writeNanos = Internal::measure( threadCount, lineCount, [&logger]( int32 count )
            {
                for ( int32 index = 0; index < count; ++index )
                {
                    logger.writeEvent( LogEvent{ LogLevel::Info, "Test", "ConcurrencyBenchTest.LogWriteCost line of a usual length", source_location::current() } );
                }
            } );
            const Stopwatch flushWatch;
            logger.shutdown();
            const int64 flushNanos = flushWatch.getElapsed().toNanoseconds();
            ConsoleLogOutput::setMuted( false );
            SW_LOG_INFO_ID( "ConcurrencyBenchTest.LogWriteCost", "%# threads, %# lines: %# ns per line, shutdown flush %# ns", threadCount, lineCount, writeNanos / lineCount, flushNanos );
        }
    }
}

/**
 * @brief [ConcurrencyBenchTest] 넘침 큐에 밀린 항목이 0 · 1 천 · 10 만 개 남은 채로 하나 넣고 하나 꺼내기를 이어 갈 때의 비용(ns)과, 끝에 모두 비우는 비용을 잽니다.
 * @details 꺼낸 앞부분을 당기지 않으면 넘침 목록이 넣은 수만큼 자라 재할당과 메모리가 는다.
 */
SW_TEST_CASE( ConcurrencyBenchTest, OverflowQueueBacklogCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Queue                             = ConcurrentQueue<uint64, 1024, QueueMode::MultiProducerMultiConsumer, QueueFullPolicy::Overflow>;
    static constexpr int32 kRingCount       = 1024;
    static constexpr int32 kArrBacklog[]    = { 0, 1000, 100000 };
    static constexpr int32 kSteadyPairCount = 2000000;
    for ( const int32 backlogCount : kArrBacklog )
    {
        const unique_ptr<Queue> pQueue    = make_unique<Queue>();
        const int32             heldCount = backlogCount > 0 ? kRingCount + backlogCount : 0;
        for ( int32 index = 0; index < heldCount; ++index )
        {
            pQueue->enqueue( uint64{ 1 } );
        }
        uint64          sum = 0;
        const Stopwatch steadyWatch;
        for ( int32 index = 0; index < kSteadyPairCount; ++index )
        {
            pQueue->enqueue( uint64{ 1 } );
            uint64 item = 0;
            if ( pQueue->dequeue( item ) )
                sum += item;
        }
        const int64     steadyNanos = steadyWatch.getElapsed().toNanoseconds() / kSteadyPairCount;
        const Stopwatch flushWatch;
        uint64          item = 0;
        while ( pQueue->dequeue( item ) )
        {
            sum += item;
        }
        const int64 flushNanos = flushWatch.getElapsed().toNanoseconds();
        SW_EXPECT_EQUAL( static_cast<uint64>( kSteadyPairCount ) + static_cast<uint64>( heldCount ), sum );
        SW_LOG_INFO_ID( "ConcurrencyBenchTest.OverflowQueueBacklogCost", "%# items behind the ring: enqueue + dequeue %# ns, final flush %# ns", backlogCount, steadyNanos, flushNanos );
    }
}

SW_TEST_FILE_END()

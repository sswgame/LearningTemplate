// TaskSubsystemBenchTest — 의존 사슬 · 팬아웃 · 중첩 대기 모양마다 태스크 하나의 비용(ns)과 워커별 실행 수를 잰다(연속 실행 · 훔치기 대상 고르기의 효과 확인).
#include "pch.h"

#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/TestFramework/TestCaseRegistration.h"
#include "Core/Time/MonotonicClock.h"

/**
 * @file TestTaskSubsystemBench.cpp
 * @brief 시간 문턱은 두지 않고 값을 로그(`TaskSubsystemBenchTest.Shape`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=TaskSubsystemBenchTest.*` 5 번, 줄마다 중앙값을 견준다.
 *          판정: 바꾸기 전후 ns per task 의 중앙값 차이가 다섯 번의 퍼짐(최대 - 최소)보다 작으면 잡음이다.
 *          워커별 실행 수(min · max)는 일이 한 워커에 몰리는지 본다. 대기하는 메인 스레드가 도운 수는 따로 적는다.
 */
namespace sw
{
    namespace
    {
        /** @brief 모양 하나를 몇 번 재서 중앙값을 낼지입니다. */
        constexpr uint32 kRepeatCount = 5;
        /** @brief 사슬 하나의 길이입니다. 연속 실행 상한(16)보다 훨씬 길게 잡아 상한에서 큐로 돌아가는 비용도 들어가게 한다. */
        constexpr uint32 kChainLength = 20000;
        /** @brief 팬아웃 한 회차에서 뿌리 하나가 푸는 후속 수입니다. */
        constexpr uint32 kFanOutWidth = 256;
        /** @brief 팬아웃 회차 수입니다. */
        constexpr uint32 kFanOutRoundCount = 64;
        /** @brief 팬아웃 · 중첩 대기 태스크 하나가 도는 시간입니다. 빈 본문이면 훔치기가 일보다 비싸 고르기의 차이가 묻힌다. */
        constexpr Duration kLeafJob = Duration::fromMicroseconds( 1 );
        /** @brief 중첩 대기 바깥 태스크 수입니다. 바깥 하나가 안쪽 스테이지 하나를 만들고 기다린다. */
        constexpr uint32 kNestedOuterCount = 512;
        /** @brief 중첩 대기 바깥 하나가 기다리는 안쪽 태스크 수입니다. */
        constexpr uint32 kNestedInnerCount = 8;

        /** @brief 스레드 슬롯 칸 수입니다. 워커 상한(64) + 도우미 상한(`kMaxHelperThreadCount`)을 담는다. */
        constexpr uint32 kMaxSlotCount = 64 + TaskSubsystem::kMaxHelperThreadCount;

        /** @brief 실행 수를 스레드 슬롯(`getCurrentThreadScratchSlot`)마다 센다. */
        struct ExecutionCounter
        {
            atomic<uint32> _arrCount[kMaxSlotCount]{}; ///< 여러 스레드가 쓴다 — 레이스 탐지기가 붙은 sw::array 대신 C 배열(Core/Container/array.h 머리말)

            void record( TaskSubsystem& manager ) { _arrCount[manager.getCurrentThreadScratchSlot()].fetch_add( 1, std::memory_order_relaxed ); }
        };

        struct TaskSubsystemBenchInternal
        {
            static void spin( Duration length )
            {
                const MonotonicNanoseconds start = MonotonicClock::now();
                while ( MonotonicClock::now() - start < length )
                {
                    sw::cpuPause();
                }
            }

            /** @brief 사슬 하나를 지어 머리를 내고 끝까지 기다린 시간(ns)입니다. 짓는 시간은 빼고 잰다. */
            static int64 measureChain( TaskSubsystem& manager, ExecutionCounter& counter )
            {
                ExecutionCounter*  pCounter = &counter;
                TaskSubsystem*     pManager = &manager;
                vector<TaskHandle> listLink;
                listLink.reserve( kChainLength );
                for ( uint32 index = 0; index < kChainLength; ++index )
                {
                    listLink.push_back( manager.emplaceTask( "BenchChain", SW_DELEGATE_LAMBDA( TaskDelegate, [pManager, pCounter]()
                    { pCounter->record( *pManager ); } ) ) );
                    if ( index > 0 )
                        SW_EXPECT_TRUE( listLink[index - 1].runBefore( listLink.back() ) );
                }
                for ( uint32 index = 1; index < kChainLength; ++index )
                {
                    listLink[index].submit();
                }
                const Stopwatch watch;
                listLink[0].submit();
                manager.waitAll( "TaskSubsystemBenchTest" );
                return watch.getElapsed().toNanoseconds();
            }

            /** @brief 뿌리 하나 → 후속 `kFanOutWidth` 개를 `kFanOutRoundCount` 번 돈 시간(ns)입니다. 회차마다 끝까지 기다린다. */
            static int64 measureFanOut( TaskSubsystem& manager, ExecutionCounter& counter )
            {
                ExecutionCounter* pCounter = &counter;
                TaskSubsystem*    pManager = &manager;
                int64             totalNanos{ 0 };
                for ( uint32 round = 0; round < kFanOutRoundCount; ++round )
                {
                    TaskHandle root = manager.emplaceTask( "BenchFanOutRoot", SW_DELEGATE_LAMBDA( TaskDelegate, [pManager, pCounter]()
                    { pCounter->record( *pManager ); } ) );
                    for ( uint32 index = 0; index < kFanOutWidth; ++index )
                    {
                        TaskHandle leaf = manager.emplaceTask( "BenchFanOutLeaf", SW_DELEGATE_LAMBDA( TaskDelegate, [pManager, pCounter]()
                        {
                            spin( kLeafJob );
                            pCounter->record( *pManager );
                        } ) );
                        SW_EXPECT_TRUE( root.runBefore( leaf ) );
                        leaf.submit();
                    }
                    const Stopwatch watch;
                    root.submit();
                    manager.waitAll( "TaskSubsystemBenchTest" );
                    totalNanos += watch.getElapsed().toNanoseconds();
                }
                return totalNanos;
            }

            /** @brief 바깥 태스크마다 안쪽 스테이지를 만들고 그 안에서 `waitStage` 로 기다리는 일을 끝까지 돈 시간(ns)입니다. */
            static int64 measureNestedWait( TaskSubsystem& manager, ExecutionCounter& counter )
            {
                ExecutionCounter* pCounter = &counter;
                TaskSubsystem*    pManager = &manager;
                const Stopwatch   watch;
                for ( uint32 outerIndex = 0; outerIndex < kNestedOuterCount; ++outerIndex )
                {
                    TaskHandle outer = manager.emplaceTask( "BenchNestedOuter", SW_DELEGATE_LAMBDA( TaskDelegate, [pManager, pCounter]()
                    {
                        TaskStageHandle innerStage = pManager->createStage();
                        for ( uint32 innerIndex = 0; innerIndex < kNestedInnerCount; ++innerIndex )
                        {
                            TaskHandle inner = pManager->emplaceTask( "BenchNestedInner", SW_DELEGATE_LAMBDA( TaskDelegate, [pManager, pCounter]()
                            {
                                spin( kLeafJob );
                                pCounter->record( *pManager );
                            } ) );
                            innerStage.addTask( inner );
                            inner.submit();
                        }
                        pManager->waitStage( innerStage );
                        pCounter->record( *pManager );
                    } ) );
                    outer.submit();
                }
                manager.waitAll( "TaskSubsystemBenchTest" );
                return watch.getElapsed().toNanoseconds();
            }
        };

        using MeasureFunction = int64 ( * )( TaskSubsystem&, ExecutionCounter& );

        /** @brief 모양 하나를 `kRepeatCount` 번 재고 태스크 하나당 ns 의 중앙값 · 최소 · 최대와 워커별 실행 수를 로그로 남깁니다. */
        void reportShape( TaskSubsystem& manager, const utf8* pShapeName, MeasureFunction pMeasure, uint32 taskCountPerRun )
        {
            SW_REQUIRE_TRUE( manager.getScratchSlotCount() <= kMaxSlotCount );
            ExecutionCounter counter{};
            vector<int64>    listNanosPerTask;
            for ( uint32 repeat = 0; repeat < kRepeatCount; ++repeat )
            {
                listNanosPerTask.push_back( pMeasure( manager, counter ) / static_cast<int64>( taskCountPerRun ) );
            }
            std::sort( listNanosPerTask.begin(), listNanosPerTask.end() );

            const uint32 workerCount = manager.getWorkerCount();
            uint32       minCount    = 0xFFFFFFFFu;
            uint32       maxCount    = 0;
            for ( uint32 slot = 0; slot < workerCount; ++slot )
            {
                const uint32 count = counter._arrCount[slot].load( std::memory_order_relaxed );
                minCount           = MathUtil::min( minCount, count );
                maxCount           = MathUtil::max( maxCount, count );
            }
            uint32 helperCount = 0;
            for ( uint32 slot = workerCount; slot < kMaxSlotCount; ++slot )
            {
                helperCount += counter._arrCount[slot].load( std::memory_order_relaxed );
            }
            SW_LOG_INFO_ID( "TaskSubsystemBenchTest.Shape", "%#: %# workers, %# ns per task (median, min %#, max %#), per-worker runs min %# max %#, helper runs %#", pShapeName, workerCount,
                            listNanosPerTask[kRepeatCount / 2], listNanosPerTask.front(), listNanosPerTask.back(), minCount, maxCount, helperCount );
        }
    } // namespace
} // namespace sw

using namespace sw;

/**
 * @brief [TaskSubsystemBenchTest] 사슬(빈 본문 2 만 개) · 팬아웃(뿌리 1 → 1 us 후속 256 개 × 64 회) · 중첩 대기(바깥 512 개가 안쪽 1 us 태스크 8 개를 waitStage)의 태스크당 ns 입니다.
 * @details 워커 수는 기본(코어 수 - 2)이다. 메인 스레드는 `waitAll` 로 기다리며 돕는다(helper runs).
 */
SW_TEST_CASE( TaskSubsystemBenchTest, Shape, ._tags = "bench", ._disabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 0 ) );
    reportShape( manager, "chain", &TaskSubsystemBenchInternal::measureChain, kChainLength );
    reportShape( manager, "fan-out", &TaskSubsystemBenchInternal::measureFanOut, kFanOutRoundCount * ( kFanOutWidth + 1 ) );
    reportShape( manager, "nested-wait", &TaskSubsystemBenchInternal::measureNestedWait, kNestedOuterCount * ( kNestedInnerCount + 1 ) );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    manager.shutdown();
}

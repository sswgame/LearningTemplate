// TaskSubsystem — 실행 · 의존성 · 병렬 분할 · 태스크 그룹 · 메인 스레드 친화도 · 취소 · 동시 제출 · 사이클 거부 · 태그 상속 · 비용 분할 · 초기화 중 다른 스레드의 질의 · future 후속 여럿 · 값 타입 검사(스케줄러가 지킬 약속만 본다).
// 케이스마다 지역 매니저를 세운다(엔진의 매니저는 건드리지 않는다). `waitAll( owner )` 은 기한이 없다 — 멈추는 결함은 케이스 시한(`kDefaultCaseTimeout`)이 이름과 함께 끊는다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskArgs.h"
#include "Core/Task/TaskFuture.h"
#include "Core/Task/TaskNode.h"
#include "Core/Task/TaskProfileListener.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/Clock.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/Stopwatch.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/Task/TaskSubsystemTestAccess.h"

namespace sw
{
    /** @struct TaskFutureTestAccess @brief `TaskFuture` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TaskFutureTestAccess
    {
        template <typename T>
        static TaskFuture<vector<T>> whenAll( const vector<TaskFuture<T>>& listFuture )
        {
            return TaskFuture<T>::whenAll( listFuture );
        }
    };

    /** @struct TaskHandleTestAccess @brief `TaskHandle` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TaskHandleTestAccess
    {
        static Priority getPriority( const TaskHandle& self )
        {
            return self._pNode != nullptr ? self._pNode->_priority : Priority::Normal;
        }
        static TaskHandle then( TaskHandle& self, const TaskDelegate& nextTaskDelegate, TaskThreadAffinity affinity = TaskThreadAffinity::Any ) { return self.then( nextTaskDelegate, affinity ); }

        static bool isCancelled( const TaskHandle& self )
        {
            return self._pNode != nullptr && self._pNode->_bCancelled.load( std::memory_order_acquire );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestTaskSubsystem )

namespace
{
    /** @brief 테스트가 쓰는 최대 대기 시간. 정상 동작은 수 밀리초면 끝난다. */
    constexpr sw::Duration kWaitTimeout = sw::Duration::fromSeconds( 5 );

    /** @brief 워커 수를 고정해 둔다 — 코어 수에 따라 답이 갈리면 안 되는 것만 본다. */
    constexpr uint32 kWorkerCount = 4;

    /** @brief 돌 때 `sequence` 의 다음 번호를 `outOrder` 에 적는 태스크를 만듭니다(순서를 번호로 본다). */
    sw::TaskHandle makeOrderedTask( sw::TaskSubsystem& manager, const utf8* pName, sw::atomic<int32>& sequence, sw::atomic<int32>& outOrder )
    {
        return manager.emplaceTask( pName, SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&sequence, &outOrder]()
        {
            outOrder.store( sequence.fetch_add( 1 ) + 1, std::memory_order_release );
        } ) );
    }

    /** @brief 누수 탐침이 한 번에 붙드는 태스크 그룹 수. 풀이 재사용하지 못하게 전부 동시에 쥔다. */
    constexpr uint32 kLeakProbeGroupCount = 32;

    /** @brief 모두 깨우기 탐침의 워커 수. 워커가 많을수록 다시 잠든 워커를 쫓는 결함이 잘 드러난다. */
    constexpr uint32 kWakeProbeWorkerCount = 12;

    /** @brief 모두 깨우기 탐침이 부르는 횟수. */
    constexpr uint32 kWakeProbeCallCount = 2000;

    /** @brief 모두 깨우기 탐침의 전체 시간 상한(밀리초). 정상 동작은 WSL 에서도 수백 밀리초 안에 끝난다. */
    constexpr int64 kWakeProbeLimitMilli = 5000;

    /**
     * @brief 매니저를 하나 세워 태스크 그룹을 @p groupCount 개 동시에 쥐었다 놓고 부숩니다.
     * @details 동시에 쥐는 것이 핵심이다 — 하나씩 쥐었다 놓으면 풀이 같은 노드를 돌려써서 한 개만 난다.
     */
    void runTaskGroupLifetimeCycle( uint32 groupCount )
    {
        sw::TaskSubsystem manager;
        if ( manager.initialize( kWorkerCount ) == false )
            return;
        {
            sw::vector<sw::TaskGroupHandle> listTaskGroup;
            listTaskGroup.reserve( groupCount );
            for ( uint32 index = 0; index < groupCount; ++index )
            {
                listTaskGroup.push_back( manager.createTaskGroup() );
            }
        }
        manager.shutdown();
    }

    /**
     * @brief `parallelFor` 가 본문을 부른 구간 [start, end) 를 부른 차례대로 적습니다.
     * @details 가벼운 일의 비용을 측정하는 시계(3 us 임계값)를 기록이 늘리지 않게 잠금 없이 고정 칸에 쓴다(`fetch_add` 한 번 + 저장 한 번). 나뉜 부분은 여러 스레드가 부른다.
     */
    struct CostCallRecorder
    {
        static constexpr uint32 kCapacity = 256;

        sw::atomic<uint32> _count{ 0 };
        sw::atomic<uint64> _arrCall[kCapacity]{}; ///< 여러 스레드가 쓴다 — 레이스 탐지기가 붙은 sw::array 대신 C 배열(Core/Container/array.h 머리말)

        void record( uint32 start, uint32 end )
        {
            const uint32 slot = _count.fetch_add( 1, std::memory_order_relaxed );
            if ( slot < kCapacity )
                _arrCall[slot].store( ( static_cast<uint64>( start ) << 32 ) | end, std::memory_order_relaxed );
        }

        /** @brief 부른 차례의 구간 목록입니다(호출이 모두 끝난 뒤에 읽는다). */
        sw::vector<sw::pair<uint32, uint32>> list() const
        {
            sw::vector<sw::pair<uint32, uint32>> listCall;
            const uint32                         count = sw::MathUtil::min( _count.load(), kCapacity );
            for ( uint32 index = 0; index < count; ++index )
            {
                const uint64 packed = _arrCall[index].load();
                listCall.emplace_back( static_cast<uint32>( packed >> 32 ), static_cast<uint32>( packed & 0xFFFFFFFFu ) );
            }
            return listCall;
        }
    };

    /** @brief 부를 때마다 정해진 만큼 가는 가짜 시계입니다. 호출 스레드 하나만 부르므로 잠금이 필요 없다(`ManualClock` 은 손으로 밀어야 해 비용 재기 루프 안에서 갈 수 없다). */
    class SteppingClock final : public sw::IClock
    {
    public:
        explicit SteppingClock( int64 stepNanos )
            : _stepNanos{ stepNanos }
            , _nowNanos{ 0 }
        {
        }

        sw::MonotonicNanoseconds now() const noexcept override
        {
            _nowNanos += _stepNanos;
            return sw::MonotonicNanoseconds{ _nowNanos };
        }

    private:
        int64         _stepNanos;
        mutable int64 _nowNanos;
    };

    /** @brief 프로파일 훅으로 열린 구간 종류의 표지입니다(비트 = `TaskProfileListener::ZoneType`) — 훅은 함수 포인터라 캡처가 없어 파일 정적 칸으로 받는다. */
    sw::atomic<uint32> s_startedZoneTypeMask{ 0 };

    sw::TaskProfileListener::Zone markZoneStarted( const utf8*, sw::TaskProfileListener::ZoneType type )
    {
        s_startedZoneTypeMask.fetch_or( 1u << static_cast<uint32>( type ), std::memory_order_acq_rel );
        return {}; // 구간을 열지 않는다 — 닫는 쪽이 불리지 않는다
    }

    void ignoreZoneEnd( const sw::TaskProfileListener::Zone& )
    {
    }

    /** @brief 구간 표지를 남기는 훅입니다. 케이스는 표지를 비운 뒤 `TaskProfileListener::bind` 으로 걸고, 시간 대신 이 사건으로 순서를 맞춘다. */
    const sw::TaskProfileListener kZoneStartProbe{ &markZoneStarted, &ignoreZoneEnd };

    /** @brief @p type 구간이 한 번이라도 열렸으면 true 입니다. */
    bool isZoneStarted( sw::TaskProfileListener::ZoneType type )
    {
        return ( s_startedZoneTypeMask.load( std::memory_order_acquire ) & ( 1u << static_cast<uint32>( type ) ) ) != 0;
    }

    /** @brief @p type 구간이 열릴 때까지 이 스레드를 붙듭니다. 시한은 멈춘 실행을 잡는 그물일 뿐이고, 판정은 부르는 쪽이 `isZoneStarted` 로 한다. */
    void waitUntilZoneStarted( sw::TaskProfileListener::ZoneType type )
    {
        (void)sw::test::TestRunner::waitUntil( [type]()
        { return isZoneStarted( type ); }, kWaitTimeout );
    }

    /** @brief 큐 용량을 넘겨 넣는 탐침의 상태입니다. 자식은 넣은 차례 번호를 들고 돌며, 우선순위 큐(High · Low)는 FIFO 라 그 차례대로 돌아야 한다. */
    struct QueueOverflowTestState
    {
        // 용량(High 1024 · Low 1024 · 워커 데크 4096 + Normal 전역 4096, `TaskSubsystem.h`)을 넉넉히 넘긴다.
        static constexpr int32 kHighCount   = 1024 * 2 + 16;
        static constexpr int32 kLowCount    = 1024 * 2 + 16;
        static constexpr int32 kNormalCount = 4096 * 2 + 64;
        static constexpr int32 kTotalCount  = kHighCount + kLowCount + kNormalCount;

        sw::atomic<int32>  _highNext{ 0 };
        sw::atomic<int32>  _lowNext{ 0 };
        sw::atomic<int32>  _highOutOfOrderCount{ 0 };
        sw::atomic<int32>  _lowOutOfOrderCount{ 0 };
        sw::atomic<int32>  _normalRanCount{ 0 };
        sw::atomic<int32>  _doneCount{ 0 };
        sw::atomic<uint32> _allDoneWord{ 0 }; ///< 마지막 자식이 1 로 세우고 깨운다(메인은 태스크를 돕지 않는 Futex 로 기다린다)

        void finishOne()
        {
            if ( _doneCount.fetch_add( 1, std::memory_order_acq_rel ) + 1 != kTotalCount )
                return;
            _allDoneWord.store( 1, std::memory_order_release );
            sw::Futex::wakeAll( _allDoneWord );
        }
    };

    /** @brief 이 스레드의 스택에 지금 겹쳐 있는 `DeepNestedWait` 본문 수입니다(스레드마다 따로 센다). */
    thread_local uint32 t_nestedWaitBodyDepth = 0;

    /** @brief 깊은 중첩 대기 케이스의 공유 상태입니다. */
    struct DeepNestedWaitTestState
    {
        static constexpr uint32 kDepth = 48; ///< 돕기 상한(16)의 세 배. 워커 4 가 상한까지 겹쳐 담을 수 있는 깊이(4 × 17) 안이다(메인은 제 그룹의 첫 고리만 집을 수 있다)

        sw::TaskSubsystem* _pManager{ nullptr };
        sw::atomic<uint32> _maxBodyDepth{ 0 };
        sw::atomic<uint32> _ranCount{ 0 };

        /** @brief @p level 의 본문입니다. 다음 고리를 태스크 그룹 하나에 넣고 그 태스크 그룹을 기다린다. 기다리는 스레드는 다음 고리를 도와 스택에 쌓는다. */
        void runLevel( uint32 level )
        {
            ++t_nestedWaitBodyDepth;
            uint32 observed = _maxBodyDepth.load( std::memory_order_relaxed );
            while ( observed < t_nestedWaitBodyDepth && _maxBodyDepth.compare_exchange_weak( observed, t_nestedWaitBodyDepth, std::memory_order_relaxed ) == false )
            {
            }
            _ranCount.fetch_add( 1, std::memory_order_relaxed );
            if ( level + 1 < kDepth )
            {
                DeepNestedWaitTestState* pTestState = this;
                sw::TaskGroupHandle      taskGroup  = _pManager->createTaskGroup();
                sw::TaskHandle           next       = _pManager->emplaceTask( "DeepNestedWait", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [pTestState, level]()
                { pTestState->runLevel( level + 1 ); } ) );
                taskGroup.addTask( next );
                next.submit();
                _pManager->waitTaskGroup( taskGroup, "TaskManagerTest" );
            }
            --t_nestedWaitBodyDepth;
        }
    };

    /** @brief 본문에서 다음 태스크를 자식으로 만드는 사슬입니다. 부모는 자식이 끝나야 끝나므로 맨 끝 태스크의 완료가 사슬 전체를 거슬러 올라간다. */
    struct DeepChildChainTestState
    {
        static constexpr uint32 kDepth = 100000;

        sw::TaskSubsystem* _pManager{ nullptr };
        sw::atomic<uint32> _ranCount{ 0 };

        void runLink()
        {
            if ( _ranCount.fetch_add( 1, std::memory_order_acq_rel ) + 1 >= kDepth )
                return;
            sw::TaskHandle child = _pManager->emplaceTask( "DeepChildChain", SW_DELEGATE_METHOD( sw::TaskDelegate, &DeepChildChainTestState::runLink, this ) );
            child.submit();
        }
    };
} // namespace

/**
 * @brief 낸 일은 반드시 돌고 waitAll 이 그것을 보장한다
 */
SW_TEST_CASE( TaskManagerTest, SubmittedTaskRunsBeforeWaitAllReturns )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<int32> ranCount{ 0 };
    for ( int32 index = 0; index < 32; ++index )
    {
        sw::TaskHandle handle = manager.emplaceTask( "Unit", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
        {
            ranCount.fetch_add( 1, std::memory_order_relaxed );
        } ) );
        handle.submit();
    }

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_EQUAL( 32, ranCount.load() );

    manager.shutdown();
}

/**
 * @brief 기한을 받은 waitAll 은 남은 태스크가 있으면 기한에서 false 로 돌아오고, 남은 것이 없으면 기한이 지났어도 true 다
 * @details 가짜 시계(`ManualClock`)로 기한을 정해 실제 시간을 기다리지 않는다. 태스크는 래치(Futex 워드)가 풀릴 때까지 붙들린다.
 */
SW_TEST_CASE( TaskManagerTest, WaitAllWithDeadlineStopsWhileTasksRemain )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<uint32> latch{ 0 };
    sw::TaskHandle     handle = manager.emplaceTask( "HeldByLatch", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&latch]()
    {
        while ( latch.load( std::memory_order_acquire ) == 0 )
        {
            sw::Futex::wait( latch, 0 );
        }
    } ) );
    handle.submit();

    sw::ManualClock clock{ sw::MonotonicMilliseconds{ 0 } };
    SW_EXPECT_FALSE( manager.waitAll( "TaskManagerTest", sw::Deadline::after( clock, sw::Duration::zero() ) ) );
    SW_EXPECT_EQUAL( 1u, manager.getActiveTaskCount() );
    SW_EXPECT_EQUAL( sw::string{ "HeldByLatch" }, manager.describeUnfinishedTask() );

    latch.store( 1, std::memory_order_release );
    sw::Futex::wakeAll( latch );
    SW_EXPECT_TRUE( manager.waitAll( "TaskManagerTest", sw::Deadline::after( clock, sw::Duration::fromSeconds( 3600 ) ) ) );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_TRUE( manager.waitAll( "TaskManagerTest", sw::Deadline::after( clock, sw::Duration::zero() ) ) );

    manager.shutdown();
}

/**
 * @brief runBefore 로 건 순서가 지켜진다
 * @details 후속 태스크는 선행이 끝난 뒤에만 돌아야 한다. 순서를 직접 보려고 선행이 깃발을
 *          세우고 후속이 그 깃발을 확인한다.
 */
SW_TEST_CASE( TaskManagerTest, PrecedeKeepsTheDependencyOrder )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<bool> bFirstDone{ false };
    sw::atomic<bool> bSecondSawFirst{ false };
    sw::atomic<bool> bSecondRan{ false };

    sw::TaskHandle first = manager.emplaceTask( "First", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bFirstDone]()
    {
        sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 5 ) );
        bFirstDone.store( true, std::memory_order_release );
    } ) );

    sw::TaskHandle second = manager.emplaceTask( "Second", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bFirstDone, &bSecondSawFirst, &bSecondRan]()
    {
        bSecondSawFirst.store( bFirstDone.load( std::memory_order_acquire ), std::memory_order_release );
        bSecondRan.store( true, std::memory_order_release );
    } ) );

    SW_REQUIRE_TRUE( first.runBefore( second ) );
    first.submit();
    second.submit();

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_TRUE( bSecondRan.load() );
    SW_EXPECT_TRUE( bSecondSawFirst.load() );

    manager.shutdown();
}

/**
 * @brief 이미 제출한 태스크에 선행을 더 걸어도 그 태스크는 한 번만 돈다
 * @details 의존성 수는 제출로 0 이 되어 큐에 가고, 뒤늦은 `runBefore` 가 수를 1 로 올린 뒤 선행이 끝나며 다시 0 을
 *          지난다. 노드의 "큐에 넣었다" 문(`_bScheduled`)이 그 두 번째를 막는다.
 *
 *          선행은 본문이 도는 동안 건다. 본문이 끝난 뒤라면 완료 처리가 호출 대상을 이미 비워서, 문이 없어도 두 번째
 *          실행은 빈 본문을 돌 뿐이라 보이지 않는다. 본문이 도는 동안이면 두 번째 실행이
 *          다른 워커에서 같은 본문을 동시에 돈다.
 */
SW_TEST_CASE( TaskManagerTest, PrecedeAfterSubmitDoesNotRunTheTaskTwice )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<int32> lateRunCount{ 0 };
    sw::atomic<bool>  bLateStarted{ false };
    sw::atomic<bool>  bLateReleased{ false };

    // 본문은 문이 열릴 때까지 붙든다 — 선행을 거는 동안 본문이 돌고 있음을 잠의 길이가 아니라 문으로 보장한다
    // (예전에는 20 ms 를 잤다 — 메인이 그보다 늦게 깨면 본문이 이미 끝나 `runBefore` 가 졌다).
    sw::TaskHandle late = manager.emplaceTask( "Late", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&lateRunCount, &bLateStarted, &bLateReleased]()
    {
        lateRunCount.fetch_add( 1, std::memory_order_relaxed );
        bLateStarted.store( true, std::memory_order_release );
        (void)sw::test::TestRunner::waitUntil( [&bLateReleased]()
        { return bLateReleased.load( std::memory_order_acquire ); } );
    } ) );
    late.submit();

    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&bLateStarted]()
    { return bLateStarted.load( std::memory_order_acquire ); } ) );

    sw::TaskHandle early   = manager.emplaceTask( "Early", SW_DELEGATE_LAMBDA( sw::TaskDelegate, []() {} ) );
    const bool     bLinked = early.runBefore( late );
    early.submit();
    bLateReleased.store( true, std::memory_order_release ); // 실패해도 본문을 풀어 waitAll 이 돌아오게 한 뒤 단언한다
    SW_REQUIRE_TRUE( bLinked );

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_EQUAL( 1, lateRunCount.load() );

    manager.shutdown();
}

/**
 * @brief isCompleted 는 본문과 그 안에서 만든 자식이 모두 끝난 뒤에만 true 다
 * @details 제출 전 · 본문은 끝났지만 자식이 남은 동안 · 모두 끝난 뒤를 차례로 본다. 두 번째가 핵심이다 — 본문만 보고
 *          "끝났다" 고 하면 자식이 쓰는 중인 것을 호출자가 읽는다. 빈 핸들은 기다릴 것이 없으니 true 다.
 */
SW_TEST_CASE( TaskManagerTest, IsCompletedWaitsForTheBodyAndItsChildren )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    SW_EXPECT_TRUE( sw::TaskHandle{}.isCompleted() );

    sw::atomic<bool> bParentBodyDone{ false };
    sw::atomic<bool> bReleaseChild{ false };

    sw::TaskHandle parent = manager.emplaceTask( "Parent", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &bParentBodyDone, &bReleaseChild]()
    {
        sw::TaskHandle child = manager.emplaceTask( "Child", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bReleaseChild]()
        {
            while ( bReleaseChild.load( std::memory_order_acquire ) == false )
            {
                sw::ThreadUtil::yield();
            }
        } ) );
        child.submit();
        bParentBodyDone.store( true, std::memory_order_release );
    } ) );
    SW_EXPECT_FALSE( parent.isCompleted() );
    parent.submit();

    SW_EXPECT_TRUE( sw::test::TestRunner::waitUntil( [&bParentBodyDone]()
    { return bParentBodyDone.load( std::memory_order_acquire ); }, kWaitTimeout ) );
    SW_EXPECT_FALSE( parent.isCompleted() );

    bReleaseChild.store( true, std::memory_order_release );
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_TRUE( parent.isCompleted() );

    manager.shutdown();
}

/**
 * @brief 병렬 분할이 모든 인덱스를 정확히 한 번씩 덮는다
 * @details 빠뜨리면 조용히 일부가 계산되지 않고, 겹치면 같은 자리를 두 번 쓴다. 둘 다 결과가
 *          "대체로 맞아" 보이므로 인덱스별 횟수를 세어야 드러난다.
 */
SW_TEST_CASE( TaskManagerTest, ParallelCoversEveryIndexExactlyOnce )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr uint32              kCount = 1000;
    sw::vector<sw::atomic<int32>> listHit( kCount );

    // 워커 안에서는 `sw::vector` 를 첨자로 만지지 않는다. `operator[]` 에 레이스 탐지기가
    // 붙어 있어서, 여러 워커가 동시에 들어오면 그것이 먼저 울린다(진짜 레이스는 없다 —
    // 원소가 원자라 원소별 접근은 안전하다). 시작 전에 주소만 한 번 받아 둔다.
    sw::atomic<int32>* pHit = listHit.data();

    sw::TaskHandle handle = sw::TaskSubsystemTestAccess::emplaceParallel( manager, "Cover", kCount,
                                                                          SW_DELEGATE_LAMBDA( sw::ParallelTaskDelegate, [pHit]( uint32 index )
    {
        pHit[index].fetch_add( 1, std::memory_order_relaxed );
    } ) );
    handle.submit();

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );

    uint32 missedCount{ 0 };
    uint32 doubledCount{ 0 };
    for ( uint32 index = 0; index < kCount; ++index )
    {
        const int32 hitCount = pHit[index].load();
        if ( hitCount == 0 )
            ++missedCount;
        else if ( hitCount > 1 )
            ++doubledCount;
    }
    SW_EXPECT_EQUAL( 0u, missedCount );
    SW_EXPECT_EQUAL( 0u, doubledCount );

    manager.shutdown();
}

/**
 * @brief 블록 분할도 범위를 빠짐없이 한 번씩 덮는다
 * @details 청크 경계는 `[start, end)` 라 끝을 하나 더 세거나 덜 세기 쉬운 자리다.
 */
SW_TEST_CASE( TaskManagerTest, ParallelBlockCoversTheWholeRangeExactlyOnce )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr uint32              kBeginIndex = 7;
    constexpr uint32              kEndIndex   = 1007;
    sw::vector<sw::atomic<int32>> listHit( kEndIndex );

    // 위 케이스와 같은 이유로 주소를 미리 받는다(`operator[]` 의 레이스 탐지기를 피한다).
    sw::atomic<int32>* pHit = listHit.data();

    sw::TaskHandle handle = manager.emplaceParallelBlock( kBeginIndex, kEndIndex,
                                                          SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [pHit]( uint32 start, uint32 end )
    {
        for ( uint32 index = start; index < end; ++index )
        {
            pHit[index].fetch_add( 1, std::memory_order_relaxed );
        }
    } ) );
    handle.submit();

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );

    uint32 wrongCount{ 0 };
    for ( uint32 index = 0; index < kEndIndex; ++index )
    {
        const int32 expectedCount = ( index >= kBeginIndex ) ? 1 : 0;
        if ( pHit[index].load() != expectedCount )
            ++wrongCount;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );

    manager.shutdown();
}

/**
 * @brief 태스크 그룹 대기는 그 태스크 그룹의 일이 모두 끝난 뒤에 돌아온다
 */
SW_TEST_CASE( TaskManagerTest, WaitTaskGroupReturnsOnlyAfterEveryTaskIsDone )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr int32   kTaskCount = 24;
    sw::atomic<int32> doneCount{ 0 };

    sw::TaskGroupHandle taskGroup = manager.createTaskGroup();
    for ( int32 index = 0; index < kTaskCount; ++index )
    {
        sw::TaskHandle handle = manager.emplaceTask( "GroupJob", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&doneCount]()
        {
            sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 1 ) );
            doneCount.fetch_add( 1, std::memory_order_release );
        } ) );
        taskGroup.addTask( handle );
        handle.submit();
    }

    manager.waitTaskGroup( taskGroup, "TaskManagerTest" );

    // 돌아온 시점에 이미 다 끝나 있어야 한다 — 여기서 더 기다리지 않는다.
    SW_EXPECT_EQUAL( kTaskCount, doneCount.load( std::memory_order_acquire ) );
    SW_EXPECT_TRUE( manager.isTaskGroupComplete( taskGroup ) );

    manager.waitAll( "TaskManagerTest" );
    manager.shutdown();
}

// 결함: 상한을 넘는 워커 수(`-workers=1000`)가 알림 없이 64 로 잘렸다. 명시한 수가 상한을 넘으면 초기화가 거절한다.
SW_TEST_CASE( TaskManagerTest, TooManyWorkersIsRefusedNotCut )
{
    sw::TaskSubsystem manager;
    {
        SW_EXPECT_LOG( "TaskSubsystem.TooManyWorkers" );
        SW_EXPECT_FALSE( manager.initialize( sw::TaskSubsystem::kMaxWorkerCount + 1 ) );
    }
    SW_EXPECT_EQUAL( 0u, manager.getWorkerCount() );
}

/**
 * @brief 태스크는 태스크 그룹 하나에만 완료를 알린다 — 다른 태스크 그룹에 또 넣으면 거절하고, 두 태스크 그룹이 기다려야 하면 뒤에 도는 빈 태스크를 쓴다
 * @details 예전에는 두 번째 태스크 그룹이 첫 번째를 덮어 첫 태스크 그룹의 남은 수가 영영 줄지 않았다(에디터 백그라운드 잡 — 정지 대기가 끝나지 않았다).
 */
SW_TEST_CASE( TaskManagerTest, TaskReportsToOneTaskGroupOnly )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::TaskGroupHandle firstGroup  = manager.createTaskGroup();
    sw::TaskGroupHandle secondGroup = manager.createTaskGroup();
    sw::TaskHandle      job         = manager.emplaceTask( "GroupJob", sw::TaskDelegate{} );
    firstGroup.addTask( job );
    firstGroup.addTask( job ); // 같은 태스크 그룹에 두 번 — 남은 수는 하나다
    {
        SW_EXPECT_LOG( "Task.GroupAlreadySet" ); // a task already in a group must not be moved to another
        secondGroup.addTask( job );
    }
    sw::TaskHandle marker = manager.emplaceTask( "GroupMarker", sw::TaskDelegate{} );
    SW_REQUIRE_TRUE( marker.runAfter( job ) );
    secondGroup.addTask( marker );
    marker.submit();
    job.submit();

    manager.waitTaskGroup( firstGroup, "TaskManagerTest" );
    manager.waitTaskGroup( secondGroup, "TaskManagerTest" );
    SW_EXPECT_TRUE( manager.isTaskGroupComplete( firstGroup ) );
    SW_EXPECT_TRUE( manager.isTaskGroupComplete( secondGroup ) );

    manager.waitAll( "TaskManagerTest" );
    manager.shutdown();
}

/**
 * @brief 이미 끝난 태스크는 태스크 그룹에 넣지 않는다 — 넣으면 남은 수가 내려가지 않아 그 태스크 그룹 대기가 끝나지 않는다
 */
SW_TEST_CASE( TaskManagerTest, FinishedTaskIsNotAddedToATaskGroup )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::TaskHandle job = manager.emplaceTask( "FinishedJob", sw::TaskDelegate{} );
    job.submit();
    manager.waitAll( "TaskManagerTest" );

    sw::TaskGroupHandle taskGroup = manager.createTaskGroup();
    {
        SW_EXPECT_LOG( "Task.GroupAfterSchedule" );
        taskGroup.addTask( job );
    }
    SW_EXPECT_EQUAL( 0u, manager.getTaskGroupPendingCount( taskGroup ) );
    manager.waitTaskGroup( taskGroup, "TaskManagerTest" ); // 넣었다면 여기서 끝나지 않는다
    manager.shutdown();
}

/**
 * @brief 제출했지만 선행을 기다려 아직 큐에 없는 태스크도 태스크 그룹에 넣지 않고, 두 번째 제출은 선행보다 먼저 돌게 하지 않는다
 */
SW_TEST_CASE( TaskManagerTest, SubmittedTaskWaitingOnAPrerequisiteIsNotAddedOrSubmittedAgain )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<bool> bPrerequisiteDone{ false };
    sw::atomic<bool> bRanBeforePrerequisite{ false };
    sw::TaskHandle   prerequisite = manager.emplaceTask( "Prerequisite", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bPrerequisiteDone]()
    { bPrerequisiteDone.store( true ); } ) );
    sw::TaskHandle   follower     = manager.emplaceTask( "Follower", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
    { bRanBeforePrerequisite.store( bPrerequisiteDone.load() == false ); } ) );
    SW_REQUIRE_TRUE( prerequisite.runBefore( follower ) );
    follower.submit(); // 선행이 남아 큐에 들어가지 않는다

    sw::TaskGroupHandle taskGroup = manager.createTaskGroup();
    {
        SW_EXPECT_LOG( "Task.GroupAfterSchedule" );
        taskGroup.addTask( follower );
    }
    SW_EXPECT_EQUAL( 0u, manager.getTaskGroupPendingCount( taskGroup ) );
    {
        SW_EXPECT_LOG( "Task.SubmittedTwice" );
        follower.submit(); // 풀었다면 선행 몫까지 내려 지금 돈다
    }
    SW_EXPECT_FALSE( follower.isCompleted() );

    prerequisite.submit();
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_TRUE( follower.isCompleted() );
    SW_EXPECT_FALSE( bRanBeforePrerequisite.load() );
    manager.shutdown();
}

/**
 * @brief 멈추는 중이거나 초기화 전의 매니저에서 whenAny 는 빈 핸들을 돌려준다(후속 노드가 없는데 의존 수를 적지 않는다)
 */
SW_TEST_CASE( TaskManagerTest, WhenAnyOnAStoppedManagerReturnsAnEmptyHandle )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );
    sw::TaskHandle input = manager.emplaceTask( "WhenAnyInput", sw::TaskDelegate{} );

    SW_EXPECT_LOG( "Task.EmplaceRefused" );
    sw::TaskSubsystem                idleManager; // 초기화하지 않았다 — 노드를 만들지 못한다
    const sw::vector<sw::TaskHandle> listInput{ input };
    const sw::TaskHandle             next = sw::TaskSubsystemTestAccess::whenAny( idleManager, listInput, sw::TaskDelegate{} );
    SW_EXPECT_FALSE( next.isValid() );

    input.submit();
    manager.waitAll( "TaskManagerTest" );
    manager.shutdown();
}

/**
 * @brief 워커가 태스크 안에서 waitTaskGroup( owner ) 로 잠든 뒤 밖에서 그 태스크 그룹의 일을 넣으면 워커가 곧 깨어 그 일을 돕는다
 * @details 브로드캐스트로 잠든 워커는 유휴 비트를 올리지 않아, 워커 하나 구성에서 넣은 일이 진단 간격(10 초)이 지나야 돌았다. 메인은 매니저 대기를 쓰지 않는다(쓰면 메인이 그 일을 돕는다).
 *          워커가 잠들기 전에 일이 들어가면 결함을 놓칠 수는 있어도 옳은 구현이 지지는 않는다.
 */
SW_TEST_CASE( TaskManagerTest, WorkerWaitingOnATaskGroupWakesForJobSubmittedLater )
{
    constexpr sw::Duration kFinish = sw::Duration::fromSeconds( 5 ); // 진단 간격(10 초)보다 짧다
    sw::TaskSubsystem      manager;
    SW_REQUIRE_TRUE( manager.initialize( 1 ) );

    sw::TaskGroupHandle taskGroup = manager.createTaskGroup();
    sw::TaskHandle      inner     = manager.emplaceTask( "GroupInner", sw::TaskDelegate{} );
    taskGroup.addTask( inner );
    sw::atomic<bool> bWaiting{ false };
    sw::atomic<bool> bOuterDone{ false };
    sw::TaskHandle   outer = manager.emplaceTask( "GroupOuter", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
    {
        bWaiting.store( true );
        manager.waitTaskGroup( taskGroup, "TaskManagerTest" );
        bOuterDone.store( true );
    } ) );
    outer.submit();
    // 워커가 스핀 예산을 넘겨 브로드캐스트에 잠들 때(또는 잠들려 할 때) 넣는다 — 그 뒤에 넣은 일은 깨우기가 있어야만 돈다.
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&bWaiting, &manager]()
    { return bWaiting.load() && sw::TaskSubsystemTestAccess::getBroadcastParkedWorkerCount( manager ) == 1; } ) );
    inner.submit();
    SW_EXPECT_TRUE( sw::test::TestRunner::waitUntil( [&bOuterDone]()
    { return bOuterDone.load(); }, kFinish ) );

    manager.waitAll( "TaskManagerTest" );
    manager.shutdown();
}

/**
 * @brief 메인 스레드 친화도 작업은 메인 스레드에서만, dispatch 로만 돈다
 * @details 워커가 집어가면 그 작업이 기대한 스레드 규약(렌더 컨텍스트 · UI 등)이 깨진다.
 *          dispatch 를 부르기 전에는 돌지 않아야 하고, 돈 스레드가 메인이어야 한다.
 */
SW_TEST_CASE( TaskManagerTest, MainThreadTaskRunsOnlyOnTheMainThread )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<bool> bRan{ false };
    sw::atomic<bool> bRanOnMainThread{ false };

    sw::TaskHandle handle = manager.emplaceTask( "MainOnly",
                                                 SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &bRan, &bRanOnMainThread]()
    {
        bRanOnMainThread.store( manager.isMainThread(), std::memory_order_release );
        bRan.store( true, std::memory_order_release );
    } ),
                                                 sw::TaskThreadAffinity::MainThread );
    handle.submit();

    // 워커들이 집어갈 틈을 준다 — 그래도 돌면 안 된다.
    sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 20 ) );
    SW_EXPECT_FALSE( bRan.load( std::memory_order_acquire ) );

    manager.dispatchMainThreadTasks();

    SW_EXPECT_TRUE( bRan.load( std::memory_order_acquire ) );
    SW_EXPECT_TRUE( bRanOnMainThread.load( std::memory_order_acquire ) );

    manager.waitAll( "TaskManagerTest" );
    manager.shutdown();
}

/**
 * @brief 취소한 일은 돌지 않고, 그래도 waitAll 이 돌아온다
 * @details 취소가 카운터를 어긋나게 하면 `waitAll` 이 영영 돌아오지 않는다 — 그쪽이 더 큰
 *          문제라 "안 돌았다" 와 "그래도 끝났다" 를 함께 본다.
 */
SW_TEST_CASE( TaskManagerTest, CancelledTaskDoesNotRunAndStillCompletes )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<bool> bRan{ false };
    sw::TaskHandle   handle = manager.emplaceTask( "Cancelled", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bRan]()
    {
        bRan.store( true, std::memory_order_release );
    } ) );

    SW_EXPECT_TRUE( handle.cancel() );
    SW_EXPECT_TRUE( sw::TaskHandleTestAccess::isCancelled( handle ) );
    handle.submit();

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_FALSE( bRan.load( std::memory_order_acquire ) );

    manager.shutdown();
}

/**
 * @brief whenAll 은 모든 선행이 끝난 뒤 한 번만 돈다
 */
SW_TEST_CASE( TaskManagerTest, WhenAllRunsOnceAfterEveryDependency )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr int32   kDependencyCount = 8;
    sw::atomic<int32> finishedCount{ 0 };
    sw::atomic<int32> continuationCount{ 0 };
    sw::atomic<int32> observedAtContinuation{ -1 };

    sw::vector<sw::TaskHandle> listTask;
    listTask.reserve( kDependencyCount );
    for ( int32 index = 0; index < kDependencyCount; ++index )
    {
        listTask.push_back( manager.emplaceTask( "Dep", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&finishedCount]()
        {
            sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 2 ) );
            finishedCount.fetch_add( 1, std::memory_order_release );
        } ) ) );
    }

    sw::TaskHandle joined = sw::TaskSubsystemTestAccess::whenAll( manager, listTask,
                                                                  SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&finishedCount, &continuationCount, &observedAtContinuation]()
    {
        observedAtContinuation.store( finishedCount.load( std::memory_order_acquire ), std::memory_order_release );
        continuationCount.fetch_add( 1, std::memory_order_release );
    } ) );

    for ( sw::TaskHandle& task : listTask )
    {
        task.submit();
    }
    joined.submit();

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_EQUAL( 1, continuationCount.load() );
    SW_EXPECT_EQUAL( kDependencyCount, observedAtContinuation.load() );

    manager.shutdown();
}

/**
 * @brief 태스크 안에서 다른 태스크 그룹을 기다려도 멈추지 않는다
 * @details 워커가 대기에 들어가면 그 워커가 처리했어야 할 작업이 갈 곳을 잃는다 — 그래서
 *          `waitTaskGroup` 는 자면서 기다리지 않고 다른 일을 도와 실행한다(work helping).
 *          그 장치가 빠지면 워커 수보다 깊게 중첩되는 순간 전부 서로를 기다린다.
 */
SW_TEST_CASE( TaskManagerTest, NestedWaitInsideATaskDoesNotStall )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 2 ) ); // 워커보다 깊게 중첩시키려고 일부러 적게 잡는다

    constexpr int32   kOuterCount = 4;
    sw::atomic<int32> innerDoneCount{ 0 };

    sw::TaskGroupHandle outerGroup = manager.createTaskGroup();
    for ( int32 outerIndex = 0; outerIndex < kOuterCount; ++outerIndex )
    {
        sw::TaskHandle outer = manager.emplaceTask( "Outer", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &innerDoneCount]()
        {
            sw::TaskGroupHandle innerGroup = manager.createTaskGroup();
            for ( int32 innerIndex = 0; innerIndex < 3; ++innerIndex )
            {
                sw::TaskHandle inner = manager.emplaceTask( "Inner", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&innerDoneCount]()
                {
                    innerDoneCount.fetch_add( 1, std::memory_order_release );
                } ) );
                innerGroup.addTask( inner );
                inner.submit();
            }
            manager.waitTaskGroup( innerGroup, "TaskManagerTest" );
        } ) );
        outerGroup.addTask( outer );
        outer.submit();
    }

    manager.waitTaskGroup( outerGroup, "TaskManagerTest" );
    SW_EXPECT_EQUAL( kOuterCount * 3, innerDoneCount.load( std::memory_order_acquire ) );

    manager.waitAll( "TaskManagerTest" );
    manager.shutdown();
}

/**
 * @brief 여러 스레드가 동시에 밀어 넣어도 하나도 잃지 않는다
 * @details 워커 로컬 큐가 가득 차면 전역 큐로 흘려보내는 경로가 있다(`WorkStealingDeque::push`
 *          는 늘리지 않고 false 를 돌려준다). 그 흘려보내기가 새면 작업이 조용히 사라진다.
 */
SW_TEST_CASE( TaskManagerTest, ConcurrentSubmitLosesNothing )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr int32   kProducerCount = 4;
    constexpr int32   kPerProducer   = 500;
    sw::atomic<int32> ranCount{ 0 };

    sw::vector<sw::thread> listProducer;
    listProducer.reserve( kProducerCount );
    for ( int32 producerIndex = 0; producerIndex < kProducerCount; ++producerIndex )
    {
        listProducer.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&manager, &ranCount]()
        {
            for ( int32 index = 0; index < kPerProducer; ++index )
            {
                sw::TaskHandle handle = manager.emplaceTask( "Flood", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
                {
                    ranCount.fetch_add( 1, std::memory_order_relaxed );
                } ) );
                handle.submit();
            }
        } );
    }
    for ( sw::thread& producer : listProducer )
    {
        producer.join();
    }

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_EQUAL( kProducerCount * kPerProducer, ranCount.load() );

    manager.shutdown();
}

/**
 * @brief 부서진 매니저는 자기 태스크 그룹 노드를 돌려놓는다
 * @details 풀 소멸자가 태스크 그룹을 지워야 한다. 태스크 그룹은 재사용되므로 돌고 있는 동안에는 새지 않고, 새는 것은
 *          프로세스가 끝날 때다 — 그래서 빠뜨려도 윈도우에서는 아무 테스트도 지지 않고 리눅스 CI 의 LeakSanitizer 만
 *          보고한다(`TaskGroup` + 태스크 목록 + 조건변수의 뮤텍스).
 *
 *          여기서는 살아 있는 할당 수로 같은 것을 본다: 매니저를 세워 태스크 그룹을 여럿 동시에 쥐었다 부수는
 *          한 바퀴를 돌고, 그 전후의 살아 있는 할당 수가 제자리로 돌아오는지 본다. 첫 바퀴는 워밍업이다 —
 *          로거·스레드 런타임이 한 번만 잡는 것들을 측정하지 않기 위해서다.
 */
SW_TEST_CASE( TaskManagerTest, DestroyedManagerReturnsItsTaskGroupNodes )
{
    sw::MemoryProfiler* pMemory = sw::test::TestRunner::findRunMemoryProfiler();
    SW_REQUIRE_NOT_NULL( pMemory );

    runTaskGroupLifetimeCycle( kLeakProbeGroupCount ); // 워밍업

    const bool bWasTracking = pMemory->isTrackingEnabled();
    pMemory->setTrackingEnabled( true );
    const uint64 before = pMemory->getLiveAllocationCount();
    runTaskGroupLifetimeCycle( kLeakProbeGroupCount );
    const uint64 after = pMemory->getLiveAllocationCount();
    pMemory->setTrackingEnabled( bWasTracking );

    // 태스크 그룹 하나가 새면 그 안의 목록·뮤텍스까지 따라 남으므로 새면 태스크 그룹 수보다 크게 벌어진다.
    // 임계값을 태스크 그룹 수로 둔 것은 로거가 아직 안 비운 메시지 같은 잡음을 결함으로 읽지 않기 위해서다.
    const uint64                                     leaked = after > before ? after - before : 0;
    sw::StringBuilder<sw::constant::buffer::kMax256> textBuilder;
    textBuilder.appendFormat( "%# live allocations remain after the manager is destroyed - %# listTaskGroup were not returned", leaked, kLeakProbeGroupCount );
    SW_EXPECT_TRUE_MSG( leaked < kLeakProbeGroupCount,
                        textBuilder.toString() );
}

/**
 * @brief 매니저보다 오래 산 태스크 · 태스크 그룹 핸들은 그 뒤에도 노드를 읽고 놓을 수 있고, 마지막 핸들이 풀을 돌려놓는다
 * @details 핸들의 노드는 매니저의 풀에 있다. 풀이 매니저와 함께 사라지면 뒤늦게 놓이는 핸들이 해제된 메모리의 참조 수를 내린다
 *          (핸들을 든 씬이 매니저보다 늦게 내려가는 순서). 그래서 풀은 핸들이 남아 있는 동안 살고, 마지막 핸들이 놓일 때 사라져야 한다 —
 *          매니저가 사라질 때 풀이 사라지면 "핸들을 놓을 때 줄어드는 할당" 이 0 이다.
 */
SW_TEST_CASE( TaskManagerTest, HandlesOutlivingTheManagerKeepTheirNodes )
{
    sw::MemoryProfiler* pMemory = sw::test::TestRunner::findRunMemoryProfiler();
    SW_REQUIRE_NOT_NULL( pMemory );
    const bool bWasTracking = pMemory->isTrackingEnabled();
    pMemory->setTrackingEnabled( true );

    sw::TaskHandle      task;
    sw::TaskGroupHandle taskGroup;
    {
        sw::TaskSubsystem manager;
        SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );
        task = manager.emplaceTask( "OutlivesManager", SW_DELEGATE_LAMBDA( sw::TaskDelegate, []() {} ) );
        task.setPriority( sw::Priority::High );
        taskGroup = manager.createTaskGroup();
        taskGroup.addTask( task );
        task.submit();
        manager.waitTaskGroup( taskGroup, "TaskManagerTest" );
        manager.waitAll( "TaskManagerTest" );
        SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    }

    SW_EXPECT_TRUE_MSG( task.isCompleted(), "매니저가 사라진 뒤 핸들의 노드를 읽을 수 없습니다" );
    SW_EXPECT_TRUE_MSG( sw::TaskHandleTestAccess::getPriority( task ) == sw::Priority::High, "매니저가 사라진 뒤 핸들의 노드를 읽을 수 없습니다" );
    const uint64 heldCount     = pMemory->getLiveAllocationCount();
    task                       = sw::TaskHandle{};
    taskGroup                  = sw::TaskGroupHandle{};
    const uint64 releasedCount = pMemory->getLiveAllocationCount();
    pMemory->setTrackingEnabled( bWasTracking );

    // 풀 하나 · 태스크 슬랩 하나 · 태스크 그룹 하나가 마지막 핸들과 함께 돌아가야 한다.
    const uint64                                     returnedCount = heldCount > releasedCount ? heldCount - releasedCount : 0;
    sw::StringBuilder<sw::constant::buffer::kMax256> textBuilder;
    textBuilder.appendFormat( "only %# allocations were returned with the last handle - the pool went away with the manager", returnedCount );
    SW_EXPECT_TRUE_MSG( returnedCount >= 3,
                        textBuilder.toString() );
}

/**
 * @brief 태스크 그룹을 기다리다 잠든 메인 스레드는 메인 전용 작업이 생기면 깨어난다
 * @details 메인은 자기 워드 하나에 잠든다. 그 태스크 그룹의 워커 태스크가 뒤늦게 `MainThread` 친화도 태스크를 같은
 *          태스크 그룹에 넣으면, 그 작업은 메인만 돌릴 수 있으므로 메인을 깨우지 않으면 둘 다 영원히 기다린다.
 *          조건 변수 하나에 `notify_one` 을 쓰면 엉뚱한 스레드가 깨어 멈춘다 — 그래서 메인이 잠들기 전에
 *          자기 슬롯을 적어 두고 메인 작업을 넣는 쪽이 그 슬롯을 깨운다. 그 길이 끊기면 이 케이스는 CTest 타임아웃으로 진다.
 */
SW_TEST_CASE( TaskManagerTest, MainThreadTaskWakesParkedMainThread )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<bool>    bMainTaskRan{ false };
    sw::atomic<bool>    bMainTaskRanOnMain{ false };
    sw::TaskGroupHandle taskGroup = manager.createTaskGroup( "ParkedMainGroup" ); // 이름이 있어야 대기 구간 훅이 불린다

    s_startedZoneTypeMask.store( 0, std::memory_order_relaxed );
    const sw::Subscription probe = sw::TaskProfileListener::bind( &kZoneStartProbe );

    sw::TaskHandle worker = manager.emplaceTask( "LateMainSpawner", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &taskGroup, &bMainTaskRan, &bMainTaskRanOnMain]()
    {
        // 메인이 태스크 그룹 대기에 들어간 뒤에(사건 — 대기 구간 훅) 메인 작업을 만든다. 예전에는 20 ms 를 자며 메인이 이미 기다린다고 가정해, 부하에서 메인이
        // 늦으면 대기 전에 넣은 쉬운 길만 돌았다. 대기에 든 뒤 스핀(수 us)을 지나 잠들었는지는 사건으로 볼 수 없어 짧은 잠을 더한다 — 옳은 구현은 잠의 길이와
        // 무관하게 통과하고, 잠은 잠든 길을 덮을 확률만 높인다.
        waitUntilZoneStarted( sw::TaskProfileListener::ZoneType::WaitTaskGroup );
        sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 5 ) );
        sw::TaskHandle mainTask = manager.emplaceTask( "LateMain",
                                                       SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &bMainTaskRan, &bMainTaskRanOnMain]()
        {
            bMainTaskRanOnMain.store( manager.isMainThread(), std::memory_order_release );
            bMainTaskRan.store( true, std::memory_order_release );
        } ),
                                                       sw::TaskThreadAffinity::MainThread );
        taskGroup.addTask( mainTask );
        mainTask.submit();
    } ) );
    taskGroup.addTask( worker );
    worker.submit();

    manager.waitTaskGroup( taskGroup, "TaskManagerTest" );

    SW_EXPECT_TRUE( isZoneStarted( sw::TaskProfileListener::ZoneType::WaitTaskGroup ) );
    SW_EXPECT_TRUE( bMainTaskRan.load( std::memory_order_acquire ) );
    SW_EXPECT_TRUE( bMainTaskRanOnMain.load( std::memory_order_acquire ) );

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    manager.shutdown();
}

/**
 * @brief 워커 태스크 안의 parallelFor 도 구간을 빠짐없이 한 번씩 덮고 돌아온다
 * @details 워커 안에서 부르면 티켓이 그 워커의 덱에 들어가고, 조인은 그 워커의 슬롯에 잠든다 — 메인에서 부를 때와
 *          다른 길이다. 워커가 하나뿐이어도(남이 훔쳐 갈 수 없어도) 자기 티켓을 스스로 집어 끝나야 한다.
 */
SW_TEST_CASE( TaskManagerTest, RunParallelInsideWorkerTaskCoversEveryIndex )
{
    for ( uint32 workerCount = 1; workerCount <= kWorkerCount; workerCount += 3 )
    {
        sw::TaskSubsystem manager;
        SW_REQUIRE_TRUE( manager.initialize( workerCount ) );

        constexpr uint32              kCount = 2048;
        sw::vector<sw::atomic<int32>> listHit( kCount );
        sw::atomic<int32>*            pHit = listHit.data();
        sw::atomic<bool>              bReturned{ false };

        sw::TaskHandle outer = manager.emplaceTask( "NestedParallel", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, pHit, &bReturned]()
        {
            sw::TaskSubsystem::parallelFor( &manager, kCount, sw::ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [pHit]( uint32 start, uint32 end )
            {
                for ( uint32 index = start; index < end; ++index )
                {
                    pHit[index].fetch_add( 1, std::memory_order_relaxed );
                }
            } ) );
            bReturned.store( true, std::memory_order_release );
        } ) );
        outer.submit();

        manager.waitAll( "TaskManagerTest" );
        SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
        SW_EXPECT_TRUE( bReturned.load( std::memory_order_acquire ) );

        uint32 wrongCount = 0;
        for ( uint32 index = 0; index < kCount; ++index )
        {
            if ( pHit[index].load() != 1 )
                ++wrongCount;
        }
        SW_EXPECT_EQUAL( 0u, wrongCount );

        manager.shutdown();
    }
}

/**
 * @brief 메인 스레드의 `parallelFor` 합류는 어느 줄의 일도 돕지 않는다
 * @details 합류가 기다리는 것은 다른 스레드가 돌고 있는 청크뿐이다. 그 사이 남의 태스크(Low 는 에셋 파싱, Normal 은 오디오 렌더, High 는 물리 스텝의 Jolt 잡)를 집으면
 *          그 태스크가 끝날 때까지 합류가 늦어진다 — 게임 스레드의 짧은 병렬 구간에 남의 시간이 섞인다.
 *          태스크는 워커의 첫 청크 안에서 넣는다. 먼저 넣으면 깨어난 워커가 그것부터 집어 티켓을 가져갈 워커가 없다(호출 스레드가 자기 청크를 다 가져가
 *          합류가 바로 끝나 재현되지 않는다). 태스크를 넣은 청크는 호출 스레드가 합류 대기에 들 때까지(대기 구간 훅) 끝나지 않고 그 뒤 10 ms 를 더 붙들어,
 *          부하와 무관하게 호출 스레드가 기다리는 동안 줄에 일이 있게 한다.
 */
SW_TEST_CASE( TaskManagerTest, RunParallelJoinOnMainDoesNotHelpQueuedTasks )
{
    constexpr uint32 kRoundCount      = 5;
    constexpr uint32 kQueuedTaskCount = 8;
    constexpr uint32 kChunkCount      = 12;

    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 2 ) );

    const sw::Subscription probe = sw::TaskProfileListener::bind( &kZoneStartProbe );
    const sw::Priority     arrPriority[]{ sw::Priority::Low, sw::Priority::Normal, sw::Priority::High };
    for ( const sw::Priority priority : arrPriority )
    {
        sw::atomic<uint32> queuedOnJoiningThreadCount{ 0 };
        sw::atomic<bool>   bJoining{ false };
        for ( uint32 round = 0; round < kRoundCount; ++round )
        {
            sw::atomic<bool> bQueuedSubmitted{ false };
            s_startedZoneTypeMask.store( 0, std::memory_order_relaxed );
            bJoining.store( true, std::memory_order_release );
            sw::TaskSubsystem::parallelFor( &manager, kChunkCount, sw::ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [&manager, &bQueuedSubmitted, &bJoining, &queuedOnJoiningThreadCount, priority]( uint32, uint32 )
            {
                if ( manager.isMainThread() )
                {
                    sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 1 ) );
                    return;
                }
                if ( bQueuedSubmitted.exchange( true ) == false )
                {
                    for ( uint32 queuedIndex = 0; queuedIndex < kQueuedTaskCount; ++queuedIndex )
                    {
                        sw::TaskHandle queued = manager.emplaceTask( "QueuedProbe", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &bJoining, &queuedOnJoiningThreadCount]()
                        {
                            if ( manager.isMainThread() && bJoining.load( std::memory_order_acquire ) )
                                queuedOnJoiningThreadCount.fetch_add( 1, std::memory_order_relaxed );
                            sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 3 ) );
                        } ) );
                        queued.setPriority( priority );
                        queued.submit();
                    }
                    // 호출 스레드가 합류 대기에 들 때까지(사건 — 대기 구간 훅) 이 청크를 붙든다. 그 뒤 잠은 대기 중인 호출 스레드 앞에 일을 놓아 두는 창이다.
                    waitUntilZoneStarted( sw::TaskProfileListener::ZoneType::WaitJoin );
                }
                sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 10 ) );
            } ) );
            bJoining.store( false, std::memory_order_release );
            manager.waitAll( "TaskManagerTest" );
            SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
        }
        SW_EXPECT_EQUAL( 0u, queuedOnJoiningThreadCount.load() );
    }
    manager.shutdown();
}

/**
 * @brief `ParallelSchedule::withPriority( High )` 의 티켓은 먼저 넣은 Normal 태스크보다 앞에 선다
 * @details 하나뿐인 워커를 붙든 채 Normal 태스크를 넣고, 메인의 첫 청크가 워커를 놓은 뒤 다른 청크가 돌 때까지 기다린다 — 그 청크는 워커만 돌릴 수 있다.
 *          변이: 정한 우선순위를 버리면 티켓이 Normal 줄 끝에 서서 워커가 태스크를 먼저 돈다.
 */
SW_TEST_CASE( TaskManagerTest, ParallelForWithHighPriorityRunsBeforeQueuedNormalTasks )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 1 ) );

    sw::atomic<bool> bHolding{ false };
    sw::atomic<bool> bRelease{ false };
    sw::atomic<bool> bQueuedRan{ false };
    sw::atomic<bool> bWorkerChunkRan{ false };
    sw::atomic<bool> bQueuedRanFirst{ false };

    sw::TaskHandle holder = manager.emplaceTask( "HoldWorker", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bHolding, &bRelease]()
    {
        bHolding.store( true );
        while ( bRelease.load() == false )
        {
            sw::ThreadUtil::yield();
        }
    } ) );
    holder.submit();
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&bHolding]()
    { return bHolding.load(); } ) );
    sw::TaskHandle queued = manager.emplaceTask( "QueuedNormal", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bQueuedRan]()
    { bQueuedRan.store( true ); } ) );
    queued.submit();

    const sw::ParallelSchedule schedule = sw::ParallelSchedule::serialBelow( 2 ).withPriority( sw::Priority::High );
    sw::TaskSubsystem::parallelFor( &manager, 2, schedule, SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [&]( uint32, uint32 )
    {
        if ( manager.isMainThread() == false )
        {
            bQueuedRanFirst.store( bQueuedRan.load() );
            bWorkerChunkRan.store( true );
            return;
        }
        bRelease.store( true );
        (void)sw::test::TestRunner::waitUntil( [&bWorkerChunkRan]()
        { return bWorkerChunkRan.load(); } );
    } ) );
    SW_EXPECT_TRUE( bWorkerChunkRan.load() );
    SW_EXPECT_FALSE( bQueuedRanFirst.load() );

    manager.waitAll( "TaskManagerTest" );
    manager.shutdown();
}

/**
 * @brief 워커가 아닌 스레드의 태스크 그룹 대기는 줄 앞에 선 남의 태스크를 건너뛰고 제 그룹의 일만 대신 돈다 — 워커가 하나도 돕지 않아도 끝난다
 * @details 하나뿐인 워커는 대기가 돌아온 뒤에야 놓아준다. 줄마다 남의 태스크를 먼저 넣고 제 태스크 하나와 병렬 블록 하나를 그 뒤에 넣는다.
 *          변이: 대기가 큐에서 꺼내면 남의 태스크가 메인에서 돌고, 병렬 블록을 준비 목록에 올리지 않으면 청크를 돌릴 스레드가 없어 붙들린 워커의 시한까지 멈춘다.
 *          끝에서 줄에 남은 제 태스크의 항목이 나와도 본문은 다시 돌지 않는다.
 */
SW_TEST_CASE( TaskManagerTest, TaskGroupWaitOnMainRunsOnlyItsOwnGroup )
{
    constexpr uint32  kBlockCount = 64;
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 1 ) );

    for ( const bool bJoin : { true, false } )
    {
        sw::atomic<bool> bHolding{ false };
        sw::atomic<bool> bRelease{ false };
        sw::atomic<bool> bHolderTimedOut{ false };
        sw::TaskHandle   holder = manager.emplaceTask( "HoldWorker", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bHolding, &bRelease, &bHolderTimedOut]()
        {
            bHolding.store( true );
            if ( sw::test::TestRunner::waitUntil( [&bRelease]()
            { return bRelease.load(); } ) == false )
                bHolderTimedOut.store( true );
        } ) );
        holder.submit();
        SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&bHolding]()
        { return bHolding.load(); } ) );

        sw::atomic<uint32>  foreignCount{ 0 };
        sw::atomic<uint32>  ownCount{ 0 };
        sw::atomic<uint32>  blockItemCount{ 0 };
        sw::TaskGroupHandle taskGroup = manager.createTaskGroup();
        const sw::Priority  arrPriority[]{ sw::Priority::High, sw::Priority::Normal, sw::Priority::Low };
        for ( const sw::Priority priority : arrPriority )
        {
            sw::TaskHandle foreign = manager.emplaceTask( "ForeignProbe", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&foreignCount]()
            { foreignCount.fetch_add( 1 ); } ) );
            foreign.setPriority( priority );
            foreign.submit();

            sw::TaskHandle own = manager.emplaceTask( "OwnProbe", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ownCount]()
            { ownCount.fetch_add( 1 ); } ) );
            own.setPriority( priority );
            taskGroup.addTask( own );
            own.submit();
        }
        sw::TaskHandle block = manager.emplaceParallelBlock( 0, kBlockCount, SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [&blockItemCount]( uint32 start, uint32 end )
        { blockItemCount.fetch_add( end - start ); } ) );
        taskGroup.addTask( block );
        block.submit();

        if ( bJoin )
            manager.joinTaskGroup( taskGroup, "TaskManagerTest" );
        else
            manager.waitTaskGroup( taskGroup, "TaskManagerTest" );
        SW_EXPECT_EQUAL( 0u, foreignCount.load() );
        SW_EXPECT_EQUAL( 3u, ownCount.load() );
        SW_EXPECT_EQUAL( kBlockCount, blockItemCount.load() );
        SW_EXPECT_FALSE( bHolderTimedOut.load() );

        bRelease.store( true );
        manager.waitAll( "TaskManagerTest" );
        SW_EXPECT_EQUAL( 3u, foreignCount.load() );
        SW_EXPECT_EQUAL( 3u, ownCount.load() );
        SW_EXPECT_EQUAL( kBlockCount, blockItemCount.load() );
    }
    manager.shutdown();
}

/**
 * @brief 큐에서 꺼내는 워커와 준비 목록에서 가져가는 대기 스레드가 겨뤄도 그룹의 태스크는 한 번씩만 돈다
 * @details 변이: `_bClaimed` 로 가르지 않으면 같은 태스크가 두 번 돌고 남은 수가 어긋난다. 같은 그룹을 이어 쓰므로 준비 목록에 낡은 항목이 남는 것도 여기서 진다.
 *          대기 스레드가 권리를 참조보다 먼저 가져가면 풀로 돌아간 노드를 되살려 멎거나 죽는다.
 */
SW_TEST_CASE( TaskManagerTest, TaskGroupWaitRacingWorkersRunsEachTaskOnce )
{
    constexpr uint32  kRoundCount = 200;
    constexpr uint32  kTaskCount  = 64;
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::vector<sw::atomic<uint32>> listRunCount( kTaskCount );
    sw::atomic<uint32>*            pRunCount = listRunCount.data();
    sw::TaskGroupHandle            taskGroup = manager.createTaskGroup();
    for ( uint32 round = 0; round < kRoundCount; ++round )
    {
        for ( uint32 taskIndex = 0; taskIndex < kTaskCount; ++taskIndex )
        {
            sw::TaskHandle task = manager.emplaceTask( "RaceProbe", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [pRunCount, taskIndex]()
            { pRunCount[taskIndex].fetch_add( 1, std::memory_order_relaxed ); } ) );
            taskGroup.addTask( task );
            task.submit();
        }
        manager.joinTaskGroup( taskGroup, "TaskManagerTest" );
    }
    uint32 wrongCount = 0;
    for ( uint32 taskIndex = 0; taskIndex < kTaskCount; ++taskIndex )
    {
        if ( pRunCount[taskIndex].load() != kRoundCount )
            ++wrongCount;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    manager.shutdown();
}

/**
 * @brief 워커가 모두 바쁠 때 메인의 joinTaskGroup 는 Low 일을 집지 않는다
 * @details 하나뿐인 워커는 태스크 그룹 태스크에 묶여 있어 Low 일을 돌릴 수 있는 스레드는 합류 중인 메인뿐이다. 태스크는 메인이 합류에 든 뒤에도 잠깐 머문다.
 *          변이: 메인의 합류가 큐의 일을 도우면 첫 걸음에 Low 를 돌린다. 태스크 그룹 합류로 잠든 메인은 새 일에 깨지 않으므로 일은 합류 전에 넣는다.
 */
SW_TEST_CASE( TaskManagerTest, JoinTaskGroupLeavesLowTasksWhenWorkersAreBusy )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 1 ) );

    sw::atomic<bool>   bBlockerStarted{ false };
    sw::atomic<bool>   bJoining{ false };
    sw::atomic<uint32> lowOnMainCount{ 0 };
    sw::atomic<uint32> lowRunCount{ 0 };

    sw::TaskGroupHandle taskGroup = manager.createTaskGroup();
    sw::TaskHandle      blocker   = manager.emplaceTask( "JoinBlocker", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
    {
        bBlockerStarted.store( true );
        // 시한이 지나면 그만둔다 — 아래 단언이 진다.
        if ( sw::test::TestRunner::waitUntil( [&bJoining]()
        { return bJoining.load(); } ) )
            sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 20 ) );
    } ) );
    taskGroup.addTask( blocker );
    blocker.submit();
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&bBlockerStarted]()
    { return bBlockerStarted.load(); } ) );

    sw::TaskHandle low = manager.emplaceTask( "BackgroundIOProbe", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &lowOnMainCount, &lowRunCount]()
    {
        if ( manager.isMainThread() )
            lowOnMainCount.fetch_add( 1 );
        lowRunCount.fetch_add( 1 );
    } ) );
    low.setPriority( sw::Priority::Low );
    low.submit();

    bJoining.store( true );
    manager.joinTaskGroup( taskGroup, "TaskManagerTest" );
    // waitAll 은 Low 를 돕는다 — 그 전에 읽는다. 합류가 끝난 뒤 워커가 Low 를 돌리는 것은 정상이다.
    SW_EXPECT_EQUAL( 0u, lowOnMainCount.load() );

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 1u, lowRunCount.load() );
    manager.shutdown();
}

/**
 * @brief launchBackground 로 낸 일은 프레임 안의 합류(joinTaskGroup)가 집지 않고, 제 그룹의 waitTaskGroup 이 끝까지 기다린다
 * @details 하나뿐인 워커는 합류하는 그룹의 태스크에 묶여 있다. 변이: 메인의 합류가 남의 그룹을 도우면 본문을 돌리고, 그룹에 넣지 않으면 waitTaskGroup 이 바로 돌아온다.
 */
SW_TEST_CASE( TaskManagerTest, LaunchBackgroundIsLeftByJoinsAndFinishedByItsGroup )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 1 ) );

    sw::atomic<bool>    bBlockerStarted{ false };
    sw::atomic<bool>    bJoining{ false };
    sw::TaskGroupHandle frameTaskGroup = manager.createTaskGroup();
    sw::TaskHandle      blocker        = manager.emplaceTask( "JoinBlocker", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bBlockerStarted, &bJoining]()
    {
        bBlockerStarted.store( true );
        if ( sw::test::TestRunner::waitUntil( [&bJoining]()
        { return bJoining.load(); } ) )
            sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 20 ) );
    } ) );
    frameTaskGroup.addTask( blocker );
    blocker.submit();
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&bBlockerStarted]()
    { return bBlockerStarted.load(); } ) );

    sw::atomic<uint32>   onJoiningMainCount{ 0 };
    sw::atomic<uint32>   runCount{ 0 };
    sw::TaskGroupHandle  backgroundTaskGroup;
    const sw::TaskHandle background = manager.launchBackground( backgroundTaskGroup, "BackgroundProbe", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &bJoining, &onJoiningMainCount, &runCount]()
    {
        if ( manager.isMainThread() && bJoining.load() )
            onJoiningMainCount.fetch_add( 1 );
        runCount.fetch_add( 1 );
    } ) );
    SW_EXPECT_TRUE( background.isValid() );
    SW_REQUIRE_TRUE( backgroundTaskGroup.isValid() );

    bJoining.store( true );
    manager.joinTaskGroup( frameTaskGroup, "TaskManagerTest" );
    bJoining.store( false );
    SW_EXPECT_EQUAL( 0u, onJoiningMainCount.load() );

    manager.waitTaskGroup( backgroundTaskGroup, "TaskManagerTest" );
    SW_EXPECT_EQUAL( 1u, runCount.load() );
    manager.shutdown();
}

/**
 * @brief 메인 친화도의 병렬 부모는 청크가 워커에서 다 돈 뒤 메인에서만 완료된다
 * @details 청크는 워커가 돌고(티켓), 부모 노드만 `MainThread` 다. 부모는 그룹이 끝나야 준비되고, 준비돼도 워커가
 *          집어가면 안 된다 — `dispatchMainThreadTasks` 를 부르기 전에는 태스크 그룹이 끝나지 않아야 한다.
 */
SW_TEST_CASE( TaskManagerTest, ParallelParentWithMainAffinityCompletesOnMainOnly )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr uint32              kCount = 512;
    sw::vector<sw::atomic<int32>> listHit( kCount );
    sw::atomic<int32>*            pHit = listHit.data();

    sw::TaskGroupHandle taskGroup = manager.createTaskGroup();
    sw::TaskHandle      handle    = sw::TaskSubsystemTestAccess::emplaceParallel( manager, "MainParentGroup", kCount,
                                                                                  SW_DELEGATE_LAMBDA( sw::ParallelTaskDelegate, [pHit]( uint32 index )
    {
        pHit[index].fetch_add( 1, std::memory_order_relaxed );
    } ),
                                                                                  sw::TaskThreadAffinity::MainThread );
    taskGroup.addTask( handle );
    handle.submit();

    // 청크는 워커가 끝내지만 부모는 메인 큐에서 기다린다 — 여기서 태스크 그룹이 끝나 있으면 워커가 부모를 집어간 것이다.
    SW_EXPECT_TRUE( sw::test::TestRunner::waitUntil( [pHit]()
    {
        for ( uint32 index = 0; index < kCount; ++index )
        {
            if ( pHit[index].load( std::memory_order_acquire ) != 1 )
                return false;
        }
        return true;
    }, kWaitTimeout ) );
    sw::MonotonicClock::sleep( sw::Duration::fromMilliseconds( 5 ) );
    SW_EXPECT_FALSE( manager.isTaskGroupComplete( taskGroup ) );

    manager.dispatchMainThreadTasks();
    SW_EXPECT_TRUE( manager.isTaskGroupComplete( taskGroup ) );

    manager.waitTaskGroup( taskGroup, "TaskManagerTest" );
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    manager.shutdown();
}

/**
 * @brief 모두 깨우기는 부른 순간 잠들어 있던 워커만 깨우고 돌아온다
 * @details 할 일 없이 깨어난 워커는 스핀(2 us) 뒤 곧바로 다시 잠든다. 루프가 워커 하나를 깨울 때마다 유휴 마스크를
 *          새로 읽으면 그렇게 다시 잠든 워커를 또 깨운다. 깨우기 시스템 호출이 그 스핀보다 느린 곳(WSL)에서는 마스크가 비는
 *          순간이 좀처럼 오지 않아 호출 한 번이 수십 초를 돈다. 작업 없이 여러 번 불러 전체 시간이 상한 안인지 본다.
 *          상한을 넘으면 그 자리에서 멈춘다.
 */
SW_TEST_CASE( TaskManagerTest, WakeAllDoesNotChaseWorkersThatSleepAgain )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWakeProbeWorkerCount ) );

    const sw::Stopwatch stopwatch;
    int64               elapsedMilli = 0;
    uint32              callCount    = 0;
    for ( ; callCount < kWakeProbeCallCount && elapsedMilli < kWakeProbeLimitMilli; ++callCount )
    {
        sw::TaskSubsystemTestAccess::wakeSleepingWorkers( manager );
        elapsedMilli = stopwatch.getElapsed().toMilliseconds();
    }
    sw::StringBuilder<sw::constant::buffer::kMax256> textBuilder;
    textBuilder.appendFormat( "%# wake-all calls took %# ms - it chases workers that went back to sleep", callCount, elapsedMilli );
    SW_EXPECT_TRUE_MSG( elapsedMilli < kWakeProbeLimitMilli,
                        textBuilder.toString() );

    manager.shutdown();
}

/**
 * @brief 이미 끝난 태스크에 `runBefore` · `whenAll` · `whenAny` 로 후속을 붙여도 후속은 돈다(유실 없음).
 * @details 완료 쪽이 후속 목록을 훑고 난 뒤 붙은 후속은 영영 풀리지 않아 `waitAll` 과 종료가 멈춘다. 그래서 끝난 태스크의 목록은 닫혀
 *          있고, 붙이려는 쪽은 "이미 끝남" 을 듣고 의존을 되돌린다(언리얼 FGraphEvent 와 같다).
 */
SW_TEST_CASE( TaskManagerTest, SuccessorAddedAfterCompletionStillRuns )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::TaskHandle first = manager.emplaceTask( "First", SW_DELEGATE_LAMBDA( sw::TaskDelegate, []() {} ) );
    first.submit();
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_REQUIRE_TRUE( first.isCompleted() );

    sw::atomic<int32> ranCount{ 0 };
    sw::TaskHandle    late = manager.emplaceTask( "Late", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
    {
        ranCount.fetch_add( 1 );
    } ) );
    SW_REQUIRE_TRUE( first.runBefore( late ) );
    late.submit();

    sw::vector<sw::TaskHandle> listDone{ first };
    sw::TaskHandle             all = sw::TaskSubsystemTestAccess::whenAll( manager, listDone, SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
    {
        ranCount.fetch_add( 1 );
    } ) );
    all.submit();
    sw::TaskHandle any = sw::TaskSubsystemTestAccess::whenAny( manager, listDone, SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
    {
        ranCount.fetch_add( 1 );
    } ) );
    any.submit();

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_TRUE_MSG( manager.getActiveTaskCount() == 0, "끝난 태스크에 붙인 후속이 풀리지 않았습니다" );
    SW_EXPECT_EQUAL( 3, ranCount.load() );
    manager.shutdown();
}

/**
 * @brief 유효한 핸들이 하나도 없는 `whenAny`, 만들기만 하고 제출하지 않고 버린 태스크가 `waitAll` 을 막지 않는다.
 */
SW_TEST_CASE( TaskManagerTest, AbandonedTasksDoNotBlockWaitAll )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<int32> ranCount{ 0 };
    {
        sw::vector<sw::TaskHandle> listInvalid{ sw::TaskHandle{}, sw::TaskHandle{} };
        sw::TaskHandle             any = sw::TaskSubsystemTestAccess::whenAny( manager, listInvalid, SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
        {
            ranCount.fetch_add( 1 );
        } ) );
        any.submit();
    }
    {
        // 만들고 선행까지 걸었지만 제출하지 않고 핸들을 버린다. 후속(제출됨)은 버려진 선행을 "취소로 끝남" 으로 보고 돈다.
        sw::TaskHandle abandoned = manager.emplaceTask( "Abandoned", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
        {
            ranCount.fetch_add( 100 );
        } ) );
        sw::TaskHandle follower  = manager.emplaceTask( "Follower", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
        {
            ranCount.fetch_add( 1 );
        } ) );
        SW_REQUIRE_TRUE( abandoned.runBefore( follower ) );
        follower.submit();
    }

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_TRUE_MSG( manager.getActiveTaskCount() == 0, "버려진 태스크가 waitAll 을 막았습니다" );
    SW_EXPECT_EQUAL( 2, ranCount.load() );
    manager.shutdown();
}

/**
 * @brief 병렬 그룹의 본문(청크)은 부모에 건 `runAfter` 를 기다리고, 취소하면 돌지 않는다.
 * @details `emplaceParallel` 이 만드는 순간 티켓을 올리면 본문이 선행보다 먼저 돌고 취소도 듣지 않는다.
 */
SW_TEST_CASE( TaskManagerTest, ParallelBodyWaitsForPrerequisiteAndHonoursCancel )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<bool>  bPrerequisiteDone{ false };
    sw::atomic<int32> earlyChunkCount{ 0 };
    sw::atomic<int32> chunkCount{ 0 };

    sw::TaskHandle prerequisite = manager.emplaceTask( "Prerequisite", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bPrerequisiteDone]()
    { bPrerequisiteDone.store( true, std::memory_order_release ); } ) );
    sw::TaskHandle group        = sw::TaskSubsystemTestAccess::emplaceParallel( manager, "LatchedGroup", 256, SW_DELEGATE_LAMBDA( sw::ParallelTaskDelegate, [&bPrerequisiteDone, &earlyChunkCount, &chunkCount]( uint32 )
    {
        if ( bPrerequisiteDone.load( std::memory_order_acquire ) == false )
            earlyChunkCount.fetch_add( 1 );
        chunkCount.fetch_add( 1 );
    } ) );
    SW_REQUIRE_TRUE( group.runAfter( prerequisite ) );
    group.submit();
    // 선행은 모든 워커가 큐를 보고 쉰 뒤에 넣는다. 본문이 선행보다 먼저 풀렸다면 그 사이에 워커가 집어 돈다.
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&manager]()
    { return sw::TaskSubsystemTestAccess::getIdleWorkerCount( manager ) == manager.getWorkerCount(); } ) );
    prerequisite.submit();
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_EQUAL( 0, earlyChunkCount.load() );
    SW_EXPECT_EQUAL( 256, chunkCount.load() );

    sw::atomic<int32> cancelledChunkCount{ 0 };
    sw::TaskHandle    cancelled = sw::TaskSubsystemTestAccess::emplaceParallel( manager, "CancelledGroup", 64, SW_DELEGATE_LAMBDA( sw::ParallelTaskDelegate, [&cancelledChunkCount]( uint32 )
    {
        cancelledChunkCount.fetch_add( 1 );
    } ) );
    cancelled.cancel();
    cancelled.submit();
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_EQUAL( 0, cancelledChunkCount.load() );

    manager.shutdown();
}

/**
 * @brief 사이클을 만드는 의존(직접 · 간접 · 자기 자신)은 걸리지 않고 오류로 알리며, `waitAll` 은 멈추지 않는다.
 * @details 사이클이 걸리면 후속의 의존 수가 영영 0 이 되지 않아 `waitAll` 이 멈춘다. 거부된 뒤에도 이미 걸린 의존(A→B→C)은 순서대로 돈다.
 */
SW_TEST_CASE( TaskManagerTest, DependencyCycleIsRejectedAndDoesNotHangWaitAll )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<int32> sequence{ 0 };
    sw::atomic<int32> orderA{ 0 };
    sw::atomic<int32> orderB{ 0 };
    sw::atomic<int32> orderC{ 0 };
    sw::TaskHandle    taskA = makeOrderedTask( manager, "A", sequence, orderA );
    sw::TaskHandle    taskB = makeOrderedTask( manager, "B", sequence, orderB );
    sw::TaskHandle    taskC = makeOrderedTask( manager, "C", sequence, orderC );
    SW_REQUIRE_TRUE( taskA.runBefore( taskB ) );
    SW_REQUIRE_TRUE( taskB.runBefore( taskC ) );
    {
        SW_EXPECT_LOG( "Task.DependencyCycle" );     // dependency cycles must be rejected
        SW_EXPECT_FALSE( taskB.runBefore( taskA ) ); // 직접: A→B→A
        SW_EXPECT_FALSE( taskC.runBefore( taskA ) ); // 간접: A→B→C→A
        SW_EXPECT_FALSE( taskA.runAfter( taskC ) );  // runAfter 도 같다
        SW_EXPECT_FALSE( taskA.runBefore( taskA ) ); // 자기 자신
    }

    taskC.submit();
    taskB.submit();
    taskA.submit();
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_TRUE_MSG( manager.getActiveTaskCount() == 0, "거부된 사이클 간선이 waitAll 을 막았습니다" );
    SW_EXPECT_TRUE( 0 < orderA.load() );
    SW_EXPECT_TRUE( orderA.load() < orderB.load() );
    SW_EXPECT_TRUE( orderB.load() < orderC.load() );

    manager.shutdown();
}

/**
 * @brief `whenAny` 가 돌려준 후속을 그 입력의 선행으로 거는 간선(입력 → 트리거 → 후속 → 입력)은 사이클로 거부되고 `waitAll` 이 멈추지 않는다.
 * @details 트리거 → 후속은 후속 목록의 간선이 아니라 숨은 후속 칸(`TaskNode::_pAnyOfSuccessor`)이다 — 검사가 그 칸을 따라가지 않으면 이 간선이 걸리고 영영 돌지 않는다.
 */
SW_TEST_CASE( TaskManagerTest, WhenAnyContinuationCannotRunBeforeItsInput )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<int32>                sequence{ 0 };
    sw::atomic<int32>                orderA{ 0 };
    sw::atomic<int32>                orderB{ 0 };
    sw::atomic<int32>                ranCount{ 0 };
    sw::TaskHandle                   taskA = makeOrderedTask( manager, "A", sequence, orderA );
    sw::TaskHandle                   taskB = makeOrderedTask( manager, "B", sequence, orderB );
    const sw::vector<sw::TaskHandle> listInput{ taskA, taskB };
    sw::TaskHandle                   any = sw::TaskSubsystemTestAccess::whenAny( manager, listInput, SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
    { ranCount.fetch_add( 1 ); } ) );
    {
        SW_EXPECT_LOG( "Task.DependencyCycle" ); // a whenAny continuation must not run before its input
        SW_EXPECT_FALSE( any.runBefore( taskA ) );
        SW_EXPECT_FALSE( taskB.runAfter( any ) );
    }

    any.submit();
    taskA.submit();
    taskB.submit();
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_TRUE_MSG( manager.getActiveTaskCount() == 0, "거부된 whenAny 사이클 간선이 waitAll 을 막았습니다" );
    SW_EXPECT_EQUAL( 1, ranCount.load() );

    manager.shutdown();
}

/**
 * @brief 다이아몬드(A→B,C→D)는 사이클이 아니고, 사이클을 거부한 뒤에도 정상 그래프는 순서대로 돈다.
 */
SW_TEST_CASE( TaskManagerTest, DiamondIsNotACycleAndSurvivesARejectedEdge )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<int32> sequence{ 0 };
    sw::atomic<int32> orderA{ 0 };
    sw::atomic<int32> orderB{ 0 };
    sw::atomic<int32> orderC{ 0 };
    sw::atomic<int32> orderD{ 0 };
    sw::TaskHandle    taskA = makeOrderedTask( manager, "A", sequence, orderA );
    sw::TaskHandle    taskB = makeOrderedTask( manager, "B", sequence, orderB );
    sw::TaskHandle    taskC = makeOrderedTask( manager, "C", sequence, orderC );
    sw::TaskHandle    taskD = makeOrderedTask( manager, "D", sequence, orderD );
    SW_REQUIRE_TRUE( taskA.runBefore( taskB ) );
    SW_REQUIRE_TRUE( taskA.runBefore( taskC ) );
    SW_REQUIRE_TRUE( taskB.runBefore( taskD ) );
    SW_REQUIRE_TRUE( taskC.runBefore( taskD ) );
    {
        SW_EXPECT_LOG( "Task.DependencyCycle" ); // a back edge of the diamond must be rejected
        SW_EXPECT_FALSE( taskD.runBefore( taskA ) );
    }

    taskD.submit();
    taskC.submit();
    taskB.submit();
    taskA.submit();
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_TRUE( orderA.load() < orderB.load() );
    SW_EXPECT_TRUE( orderA.load() < orderC.load() );
    SW_EXPECT_TRUE( orderB.load() < orderD.load() );
    SW_EXPECT_TRUE( orderC.load() < orderD.load() );

    manager.shutdown();
}

/**
 * @brief 겹치는 다이아몬드가 깊어도 사이클 검사는 노드마다 한 번만 본다(방문 집합).
 * @details 방문 집합이 없으면 40 단 사다리의 경로 수가 2^40 이라 검사가 끝나지 않는다. 사이클이 없는 간선(새 태스크 → 사다리 맨 앞)을
 *          걸어 사다리를 끝까지 훑게 한다.
 */
SW_TEST_CASE( TaskManagerTest, CycleCheckVisitsEachNodeOnceOnOverlappingDiamonds )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr int32 kLadderSteps = 40;

    sw::atomic<int32>          ranCount{ 0 };
    sw::vector<sw::TaskHandle> listTask;
    const sw::TaskDelegate     countRun = SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
    {
        ranCount.fetch_add( 1 );
    } );

    sw::TaskHandle head = manager.emplaceTask( "Head", countRun );
    listTask.push_back( head );
    sw::TaskHandle joint = head;
    for ( int32 step = 0; step < kLadderSteps; ++step )
    {
        sw::TaskHandle left      = manager.emplaceTask( "Left", countRun );
        sw::TaskHandle right     = manager.emplaceTask( "Right", countRun );
        sw::TaskHandle nextJoint = manager.emplaceTask( "Joint", countRun );
        SW_REQUIRE_TRUE( joint.runBefore( left ) );
        SW_REQUIRE_TRUE( joint.runBefore( right ) );
        SW_REQUIRE_TRUE( left.runBefore( nextJoint ) );
        SW_REQUIRE_TRUE( right.runBefore( nextJoint ) );
        listTask.push_back( left );
        listTask.push_back( right );
        listTask.push_back( nextJoint );
        joint = nextJoint;
    }

    // 새 태스크 → 사다리 맨 앞. 사다리 전체(경로 2^40)를 훑어도 새 태스크에는 닿지 않으므로 사이클이 아니다.
    sw::TaskHandle before = manager.emplaceTask( "BeforeHead", countRun );
    listTask.push_back( before );
    const sw::Deadline checkDeadline = sw::Deadline::after( sw::ClockReference::realTime(), kWaitTimeout );
    SW_REQUIRE_TRUE( before.runBefore( head ) );
    SW_EXPECT_FALSE_MSG( checkDeadline.isExpired(), "겹치는 다이아몬드에서 사이클 검사가 노드를 되풀이해 훑었습니다" );

    for ( sw::TaskHandle& task : listTask )
    {
        task.submit();
    }
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_EQUAL( static_cast<int32>( listTask.size() ), ranCount.load() );

    manager.shutdown();
}

/**
 * @brief 이미 끝난 선행에 걸기, 끝난 쪽이 낀 간선, 빈 핸들은 사이클이 아니다.
 */
SW_TEST_CASE( TaskManagerTest, DependencyOnCompletedTaskIsNotACycle )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<int32> sequence{ 0 };
    sw::atomic<int32> orderA{ 0 };
    sw::atomic<int32> orderB{ 0 };
    sw::TaskHandle    taskA = makeOrderedTask( manager, "A", sequence, orderA );
    sw::TaskHandle    taskB = makeOrderedTask( manager, "B", sequence, orderB );
    SW_REQUIRE_TRUE( taskA.runBefore( taskB ) );
    taskB.submit();
    taskA.submit();
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_REQUIRE_TRUE( taskA.isCompleted() );
    SW_REQUIRE_TRUE( taskB.isCompleted() );

    // 끝난 선행에 새 후속을 건다 — 의존은 이미 채워져 후속은 바로 돈다.
    sw::atomic<int32> orderLate{ 0 };
    sw::TaskHandle    taskLate = makeOrderedTask( manager, "Late", sequence, orderLate );
    SW_EXPECT_TRUE( taskA.runBefore( taskLate ) );
    taskLate.submit();

    // 둘 다 끝난 쪽끼리는 반대 방향 간선을 걸어도 아무도 기다리지 않는다 — 사이클로 막지 않는다.
    SW_EXPECT_TRUE( taskB.runBefore( taskA ) );

    // 빈 핸들은 걸 의존이 없다. 사이클 오류가 아니다.
    SW_EXPECT_FALSE( taskA.runBefore( sw::TaskHandle{} ) );
    SW_EXPECT_FALSE( sw::TaskHandle{}.runBefore( taskA ) );

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_TRUE_MSG( manager.getActiveTaskCount() == 0, "끝난 선행에 건 후속이 풀리지 않았습니다" );
    SW_EXPECT_TRUE( 0 < orderLate.load() );

    manager.shutdown();
}

/**
 * @brief 서로 반대 방향의 간선을 동시에 걸어도 하나만 걸리고 하나는 사이클로 거부된다.
 * @details 검사와 걸기가 한 잠금 안에 있지 않으면 두 스레드가 서로의 간선을 못 보고 둘 다 통과해 `waitAll` 이 멈춘다.
 */
SW_TEST_CASE( TaskManagerTest, OppositeEdgesAddedConcurrentlyNeverBothSucceed )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr int32 kRoundCount = 64;
    {
        SW_EXPECT_LOG( "Task.DependencyCycle" ); // opposite edges race; exactly one is rejected
        for ( int32 round = 0; round < kRoundCount; ++round )
        {
            sw::TaskHandle taskA = manager.emplaceTask( "A", SW_DELEGATE_LAMBDA( sw::TaskDelegate, []() {} ) );
            sw::TaskHandle taskB = manager.emplaceTask( "B", SW_DELEGATE_LAMBDA( sw::TaskDelegate, []() {} ) );

            sw::atomic<bool>  bGo{ false };
            sw::atomic<int32> linkedCount{ 0 };
            sw::thread        otherSide( sw::ThreadTestAccess::getKey(), "TestWorker", [&]()
            {
                while ( bGo.load( std::memory_order_acquire ) == false )
                {
                    sw::ThreadUtil::yield();
                }
                if ( taskB.runBefore( taskA ) )
                    linkedCount.fetch_add( 1 );
            } );
            bGo.store( true, std::memory_order_release );
            if ( taskA.runBefore( taskB ) )
                linkedCount.fetch_add( 1 );
            otherSide.join();

            SW_EXPECT_EQUAL( 1, linkedCount.load() );
            taskA.submit();
            taskB.submit();
        }
    }
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_TRUE_MSG( manager.getActiveTaskCount() == 0, "동시에 건 반대 방향 간선이 둘 다 통과해 waitAll 이 멈췄습니다" );

    manager.shutdown();
}

/**
 * @brief 본문 안에서 만든 자식을 부모의 후속으로 거는 일(`부모.runBefore( 자식 )`)은 사이클이라 거부된다. 부모는 자식의 완료를 기다리므로 걸면 `waitAll` 이 멈춘다.
 * @details 자식 → 부모 완료 기다림은 후속 목록의 간선이 아니어서 `_pParent` 사슬로 따로 검사한다. 손자도 같다. 형제끼리의 간선은 사이클이 아니다.
 */
SW_TEST_CASE( TaskManagerTest, ParentCannotRunBeforeItsOwnDescendant )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<int32> childRejectedCount{ 0 };
    sw::atomic<int32> grandchildRejectedCount{ 0 };
    sw::atomic<int32> siblingLinkedCount{ 0 };
    sw::atomic<int32> ranCount{ 0 };
    sw::TaskHandle    parent;
    {
        SW_EXPECT_LOG( "Task.DependencyCycle" ); // a parent cannot run before its own child
        // 참조 여섯 개는 델리게이트 인라인 버퍼(40 B)를 넘는다 — 본문은 지역 람다에 두고 델리게이트는 그 참조 하나만 쥔다(waitAll 이 이 범위 안에서 끝난다).
        const auto parentBody = [&]()
        {
            sw::TaskHandle child   = manager.emplaceTask( "Child", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
            {
                ranCount.fetch_add( 1 );
            } ) );
            sw::TaskHandle sibling = manager.emplaceTask( "Sibling", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
            {
                ranCount.fetch_add( 1 );
            } ) );
            // 손자는 자식(`host`)의 본문 안에서 만든다. 부모 본문이 끝나도 도는 본문이라 부모의 지역 변수는 잡지 않는다.
            sw::TaskHandle host = manager.emplaceTask( "Host", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
            {
                sw::TaskHandle grandchild = manager.emplaceTask( "Grandchild", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
                {
                    ranCount.fetch_add( 1 );
                } ) );
                if ( parent.runBefore( grandchild ) == false )
                    grandchildRejectedCount.fetch_add( 1 );
                grandchild.submit();
            } ) );
            if ( parent.runBefore( child ) == false )
                childRejectedCount.fetch_add( 1 );
            if ( child.runBefore( sibling ) )
                siblingLinkedCount.fetch_add( 1 );
            sibling.submit();
            child.submit();
            host.submit();
        };
        parent = manager.emplaceTask( "Parent", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&parentBody]()
        { parentBody(); } ) );
        parent.submit();
        manager.waitAll( "TaskManagerTest" );
        SW_EXPECT_TRUE_MSG( manager.getActiveTaskCount() == 0, "부모 → 자식 간선이 걸려 waitAll 이 멈췄습니다" );
    }
    SW_EXPECT_EQUAL( 1, childRejectedCount.load() );
    SW_EXPECT_EQUAL( 1, grandchildRejectedCount.load() );
    SW_EXPECT_EQUAL( 1, siblingLinkedCount.load() );
    SW_EXPECT_EQUAL( 3, ranCount.load() );

    manager.shutdown();
}

/**
 * @brief `부모.runBefore( X )` 뒤 본문 안에서 `X.runBefore( 자식 )` 을 거는 간접 사이클(자식 → 부모 → X → 자식)은 거부되고 `waitAll` 이 멈추지 않는다.
 * @details X 는 부모 밖에서 만들어 부모의 자손이 아니다. 대상의 조상만 보는 검사는 이 사이클을 놓쳤다. 자식 → 부모를 후속과 같은 간선으로 따라가야 잡힌다.
 */
SW_TEST_CASE( TaskManagerTest, IndirectCycleThroughParentIsRejected )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<int32> rejectedCount{ 0 };
    sw::atomic<int32> ranCount{ 0 };
    sw::TaskHandle    outside = manager.emplaceTask( "Outside", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
    { ranCount.fetch_add( 1 ); } ) );
    sw::TaskHandle    parent;
    {
        SW_EXPECT_LOG( "Task.DependencyCycle" ); // child -> parent -> outside -> child must be rejected
        parent = manager.emplaceTask( "Parent", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
        {
            sw::TaskHandle child = manager.emplaceTask( "Child", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
            { ranCount.fetch_add( 1 ); } ) );
            if ( outside.runBefore( child ) == false )
                rejectedCount.fetch_add( 1 );
            child.submit();
        } ) );
        SW_REQUIRE_TRUE( parent.runBefore( outside ) );
        outside.submit();
        parent.submit();
        manager.waitAll( "TaskManagerTest" );
        SW_EXPECT_TRUE_MSG( manager.getActiveTaskCount() == 0, "부모를 지나는 간접 사이클이 걸려 waitAll 이 멈췄습니다" );
    }
    SW_EXPECT_EQUAL( 1, rejectedCount.load() );
    SW_EXPECT_EQUAL( 2, ranCount.load() );

    manager.shutdown();
}

/**
 * @brief 핸들로 정한 우선순위는 태스크 큐의 세 줄로 접힌다 - Highest 는 High, Lowest 는 Low 다.
 */
SW_TEST_CASE( TaskManagerTest, HandlePriorityFoldsIntoThreeQueues )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );
    {
        sw::TaskHandle handle = manager.emplaceTask( "Priority", SW_DELEGATE_LAMBDA( sw::TaskDelegate, []() {} ) );
        SW_EXPECT_TRUE( sw::TaskHandleTestAccess::getPriority( handle.setPriority( sw::Priority::Highest ) ) == sw::Priority::High );
        SW_EXPECT_TRUE( sw::TaskHandleTestAccess::getPriority( handle.setPriority( sw::Priority::Lowest ) ) == sw::Priority::Low );
        SW_EXPECT_TRUE( sw::TaskHandleTestAccess::getPriority( handle.setPriority( sw::Priority::Normal ) ) == sw::Priority::Normal );
    } // 제출하지 않은 핸들을 놓으면 취소된 태스크처럼 끝난다
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    manager.shutdown();
}

/**
 * @brief 종료 뒤(워커 없음)에 제출한 태스크는 큐 표시 · 큐 참조를 잡지 않는다 - 잡으면 아무 큐도 받지 않아 노드가 풀로 돌아가지 않는다.
 */
SW_TEST_CASE( TaskManagerTest, SubmitAfterShutdownDoesNotHoldQueueReference )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );
    sw::TaskHandle handle = manager.emplaceTask( "Late", SW_DELEGATE_LAMBDA( sw::TaskDelegate, []() {} ) );
    SW_REQUIRE_TRUE( handle.isValid() );
    sw::TaskSubsystemTestAccess::clear( manager ); // 강제 정리가 활성 수를 0 으로 놓아야 종료가 제출 안 된 핸들을 기다리지 않는다
    manager.shutdown();
    SW_REQUIRE_EQUAL( 0u, manager.getWorkerCount() );

    handle.submit();
    SW_EXPECT_FALSE( handle.getNode()->_bScheduled.load() );
    SW_EXPECT_EQUAL( 1, handle.getNode()->_refCount.load() ); // 핸들 몫뿐이다
}

/**
 * @brief 서로 다른 `TaskSubsystem`(= 다른 풀)의 태스크끼리는 간선을 걸지 않고 오류로 알린다.
 * @details 검사와 걸기를 지키는 잠금이 풀마다 하나라서, 다른 풀 사이의 반대 방향 간선을 동시에 걸면 서로를 못 보고 둘 다 통과한다 — 그 동시 정확성을 보증하지 못해 거부한다.
 */
SW_TEST_CASE( TaskManagerTest, DependencyAcrossManagersIsRejected )
{
    // 매니저는 전역 큐를 안에 품어 하나가 수백 KB 다 — 둘을 스택에 두면 Debug 메인 스레드 스택(1 MB)이 넘친다.
    const sw::unique_ptr<sw::TaskSubsystem> pFirstManager  = sw::make_unique<sw::TaskSubsystem>();
    const sw::unique_ptr<sw::TaskSubsystem> pSecondManager = sw::make_unique<sw::TaskSubsystem>();
    sw::TaskSubsystem&                      firstManager   = *pFirstManager;
    sw::TaskSubsystem&                      secondManager  = *pSecondManager;
    SW_REQUIRE_TRUE( firstManager.initialize( 1 ) );
    SW_REQUIRE_TRUE( secondManager.initialize( 1 ) );

    sw::atomic<int32> ranCount{ 0 };
    sw::TaskHandle    firstTask  = firstManager.emplaceTask( "First", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
    { ranCount.fetch_add( 1 ); } ) );
    sw::TaskHandle    secondTask = secondManager.emplaceTask( "Second", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
    { ranCount.fetch_add( 1 ); } ) );
    sw::TaskHandle    sameTask   = firstManager.emplaceTask( "Same", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&]()
    { ranCount.fetch_add( 1 ); } ) );
    {
        SW_EXPECT_LOG( "Task.DependencyCrossPool" ); // dependencies across task managers must be rejected
        SW_EXPECT_FALSE( firstTask.runBefore( secondTask ) );
        SW_EXPECT_FALSE( secondTask.runBefore( firstTask ) );
    }
    SW_EXPECT_TRUE( firstTask.runBefore( sameTask ) ); // 같은 매니저끼리는 그대로 걸린다

    firstTask.submit();
    sameTask.submit();
    secondTask.submit();
    firstManager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, firstManager.getActiveTaskCount() );
    secondManager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, secondManager.getActiveTaskCount() );
    SW_EXPECT_EQUAL( 3, ranCount.load() );

    firstManager.shutdown();
    secondManager.shutdown();
}

/**
 * @brief 취소는 후속에 전파되지 않는다 — 취소된 선행은 본문만 건너뛰고 후속은 돌며, 후속은 `isCancelled` 로 선행의 취소를 안다.
 */
SW_TEST_CASE( TaskManagerTest, CancelledPrerequisiteStillReleasesItsSuccessor )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<bool> bPrerequisiteBodyRan{ false };
    sw::atomic<bool> bSuccessorRan{ false };
    sw::atomic<bool> bSuccessorSawCancel{ false };
    sw::atomic<bool> bChainedRan{ false };

    sw::TaskHandle prerequisite = manager.emplaceTask( "Prerequisite", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bPrerequisiteBodyRan]()
    {
        bPrerequisiteBodyRan.store( true );
    } ) );
    sw::TaskHandle successor    = manager.emplaceTask( "Successor", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bSuccessorRan, &bSuccessorSawCancel, prerequisite]()
    {
        bSuccessorSawCancel.store( sw::TaskHandleTestAccess::isCancelled( prerequisite ) );
        bSuccessorRan.store( true );
    } ) );
    sw::TaskHandle chained      = sw::TaskHandleTestAccess::then( prerequisite, SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bChainedRan]()
    {
        bChainedRan.store( true );
    } ) );
    SW_REQUIRE_TRUE( prerequisite.runBefore( successor ) );

    prerequisite.cancel();
    successor.submit();
    chained.submit();
    prerequisite.submit();

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_TRUE_MSG( manager.getActiveTaskCount() == 0, "취소된 선행이 후속을 붙들었습니다" );
    SW_EXPECT_FALSE( bPrerequisiteBodyRan.load() );
    SW_EXPECT_TRUE( bSuccessorRan.load() );
    SW_EXPECT_TRUE( bSuccessorSawCancel.load() );
    SW_EXPECT_TRUE( bChainedRan.load() );

    manager.shutdown();
}

/**
 * @brief 끝나는 비워커 스레드가 돌려준 도우미 슬롯을 다음 스레드가 다시 쓴다.
 * @details 돌려받지 않으면 렌더 스레드를 다시 만들 때마다 새 칸을 받고, 상한(8)을 넘으면 칸을 나눠 써 스크래치가 겹친다.
 */
SW_TEST_CASE( TaskManagerTest, HelperSlotIsRecycledWhenThreadEnds )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    const uint32 helperLimit = manager.getScratchSlotCount();
    uint32       firstSlot   = ~0u;
    for ( uint32 threadIndex = 0; threadIndex < 20; ++threadIndex )
    {
        uint32     slot = ~0u;
        sw::thread helper( sw::ThreadTestAccess::getKey(), "TestWorker", [&manager, &slot]()
        {
            slot = manager.getOrCreateCurrentThreadScratchSlot();
            manager.releaseCurrentThreadHelperSlot();
        } );
        helper.join();
        SW_EXPECT_TRUE( slot < helperLimit );
        if ( threadIndex == 0 )
            firstSlot = slot;
        SW_EXPECT_EQUAL( firstSlot, slot );
    }
    manager.shutdown();
}

/**
 * @brief 태스크 · 병렬 청크는 만든 쪽의 할당 태그로 실행된다
 * @details 태그는 스레드 로컬이라 그대로 두면 워커에서 하는 할당(비동기 씬 로드 · 에셋 스트리밍)이 모두 Unknown 으로 샌다. 태스크 노드와 병렬
 *          그룹이 만든 스레드의 태그를 담아 실행하는 동안 그 태그를 쓴다. 기다리는 스레드가 대신 실행하는 경우도 본다 — 그 스레드의 태그(Mesh)가
 *          아니라 만든 쪽의 태그(Texture)여야 한다. `parallelFor` 은 호출 스레드의 첫 청크가 워커의 청크를 기다려, 워커 경로를 반드시 지난다.
 */
SW_TEST_CASE( TaskManagerTest, TaskInheritsCreatorMemoryTag )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr uint32  kCount = 256;
    sw::atomic<int32> taskRunCount{ 0 };
    sw::atomic<int32> taskWrongTagCount{ 0 };
    sw::atomic<int32> groupRunCount{ 0 };
    sw::atomic<int32> groupWrongTagCount{ 0 };

    sw::TaskHandle task;
    sw::TaskHandle group;
    {
        const sw::ScopedMemoryTag textureScope{ sw::MemoryTag::Texture };
        task  = manager.emplaceTask( "TagTask", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&taskRunCount, &taskWrongTagCount]()
        {
            if ( sw::Memory::getCurrentMemoryTag() != sw::MemoryTag::Texture )
                taskWrongTagCount.fetch_add( 1, std::memory_order_relaxed );
            taskRunCount.fetch_add( 1, std::memory_order_relaxed );
        } ) );
        group = sw::TaskSubsystemTestAccess::emplaceParallel( manager, "TagGroup", kCount, SW_DELEGATE_LAMBDA( sw::ParallelTaskDelegate, [&groupRunCount, &groupWrongTagCount]( uint32 )
        {
            if ( sw::Memory::getCurrentMemoryTag() != sw::MemoryTag::Texture )
                groupWrongTagCount.fetch_add( 1, std::memory_order_relaxed );
            groupRunCount.fetch_add( 1, std::memory_order_relaxed );
        } ) );
    }
    {
        // 이 스레드가 기다리며 대신 실행해도 Mesh 가 아니라 Texture 여야 한다.
        const sw::ScopedMemoryTag meshScope{ sw::MemoryTag::Mesh };
        task.submit();
        group.submit();
        manager.waitAll( "TaskManagerTest" );
        SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    }
    SW_EXPECT_EQUAL( 1, taskRunCount.load() );
    SW_EXPECT_EQUAL( 0, taskWrongTagCount.load() );
    SW_EXPECT_EQUAL( static_cast<int32>( kCount ), groupRunCount.load() );
    SW_EXPECT_EQUAL( 0, groupWrongTagCount.load() );

    sw::atomic<int32>    stackRunCount{ 0 };
    sw::atomic<int32>    stackWrongTagCount{ 0 };
    sw::atomic<int32>    workerChunkCount{ 0 };
    const sw::thread::id callerID = sw::ThreadUtil::getCurrentThreadID();
    {
        const sw::ScopedMemoryTag materialScope{ sw::MemoryTag::Material };
        sw::TaskSubsystem::parallelFor( &manager, kCount, sw::ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [&stackRunCount, &stackWrongTagCount, &workerChunkCount, callerID]( uint32 start, uint32 end )
        {
            if ( sw::ThreadUtil::getCurrentThreadID() == callerID )
            {
                // 워커가 청크 하나를 실행할 때까지 호출 스레드를 붙든다 — 청크가 모두 호출 스레드에서 돌면 상속을 보지 못한다.
                (void)sw::test::TestRunner::waitUntil( [&workerChunkCount]()
                { return workerChunkCount.load( std::memory_order_acquire ) != 0; }, kWaitTimeout );
            }
            else
            {
                workerChunkCount.fetch_add( 1, std::memory_order_acq_rel );
            }
            if ( sw::Memory::getCurrentMemoryTag() != sw::MemoryTag::Material )
                stackWrongTagCount.fetch_add( 1, std::memory_order_relaxed );
            stackRunCount.fetch_add( static_cast<int32>( end - start ), std::memory_order_relaxed );
        } ) );
    }
    SW_EXPECT_EQUAL( static_cast<int32>( kCount ), stackRunCount.load() );
    SW_EXPECT_TRUE( workerChunkCount.load() > 0 );
    SW_EXPECT_EQUAL( 0, stackWrongTagCount.load() );

    manager.shutdown();
}

/**
 * @brief `parallelFor` 는 가벼운 일도 무거운 일도 구간을 빠짐없이 한 번씩 덮는다
 * @details 앞 항목을 호출 스레드가 1, 2, 4, … 개씩 직접 돌고 나머지만 나누므로, 직렬로 끝나는 길과 나뉘는 길 모두 덮개가 정확해야 한다.
 */
SW_TEST_CASE( TaskManagerTest, RunParallelByCostCoversEveryIndexOnLightAndHeavyBodies )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    for ( const uint32 count : { 1u, 2u, 7u, 100u, 4096u, 100000u } )
    {
        for ( const bool bHeavy : { false, true } )
        {
            const uint32                  heavyCount = bHeavy ? sw::MathUtil::min( count, 256u ) : count;
            sw::vector<sw::atomic<int32>> listHit( heavyCount );
            sw::atomic<int32>*            pHit = listHit.data();
            sw::TaskSubsystem::parallelFor( &manager, heavyCount, sw::ParallelSchedule::byCost(), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [pHit, bHeavy]( uint32 start, uint32 end )
            {
                for ( uint32 index = start; index < end; ++index )
                {
                    pHit[index].fetch_add( 1, std::memory_order_relaxed );
                    if ( bHeavy )
                    {
                        const sw::Stopwatch spin;
                        while ( spin.getElapsed().toMicroseconds() < 20 )
                        {
                        }
                    }
                }
            } ) );
            uint32 wrongCount = 0;
            for ( uint32 index = 0; index < heavyCount; ++index )
            {
                if ( pHit[index].load() != 1 )
                    ++wrongCount;
            }
            SW_EXPECT_EQUAL( 0u, wrongCount );
        }
    }
    manager.shutdown();
}

/**
 * @brief `parallelFor`: 무거운 항목은 첫 항목에서 바로 나뉜다
 * @details 항목 하나가 100 us 의 바쁜 대기라 첫 호출만으로 경과가 비용 임계값(3 us)을 넘고, 남은 63 개의 예상 시간(6 ms 이상)이 직렬 예산을 넘는다. 이 판단은 시계가 단조라는 것에만 기대므로
 *          스레드가 실제로 깨어나는지(스케줄러)와 무관하게 결정적이다. 나뉘었다는 것은 호출 기록으로 본다: 첫 호출은 (0, 1) 이고, 남은 구간이 한 덩이 (1, 64) 로 직렬로 끝나지 않고
 *          여러 청크로 쪼개져 불린다. 고정 개수만큼 먼저 직렬로 돌았다면(앞 16 개) 첫 호출이 (0, 1) 이 아니거나 나머지가 한 덩이가 된다.
 */
SW_TEST_CASE( TaskManagerTest, RunParallelByCostSplitsHeavyItemsAtTheFirstItem )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    CostCallRecorder  recorder;
    CostCallRecorder* pRecorder = &recorder;
    sw::TaskSubsystem::parallelFor( &manager, 64, sw::ParallelSchedule::byCost(), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [pRecorder]( uint32 start, uint32 end )
    {
        pRecorder->record( start, end );
        for ( uint32 index = start; index < end; ++index )
        {
            const sw::Stopwatch spin;
            while ( spin.getElapsed().toMicroseconds() < 100 )
            {
            }
        }
    } ) );

    const sw::vector<sw::pair<uint32, uint32>> listCall = recorder.list();
    SW_REQUIRE_TRUE( listCall.empty() == false );
    SW_EXPECT_EQUAL( 0u, listCall.front().first );
    SW_EXPECT_EQUAL( 1u, listCall.front().second );
    SW_EXPECT_TRUE( listCall.size() >= 3u );
    bool bRestInOneBlock = false;
    for ( const sw::pair<uint32, uint32>& call : listCall )
    {
        if ( call.first == 1u && call.second == 64u )
            bRestInOneBlock = true;
    }
    SW_EXPECT_FALSE( bRestInOneBlock );
    manager.shutdown();
}

/**
 * @brief `parallelFor`: 아주 가벼운 일은 깨우지 않고 호출 스레드가 직렬로 끝낸다
 * @details 가짜 시계가 부를 때마다 1 ns 만 가므로 경과는 비용 임계값(3 us)에 닿지 않는다. 직렬 길은 구간을 1, 2, 4, … 개씩 차례로 부르므로 호출 기록이 정확히 그 열이면 나뉘지 않은 것이다.
 *          실제 시계를 쓰지 않아 호출 스레드 선점 잡음에 흔들리지 않는다.
 */
SW_TEST_CASE( TaskManagerTest, RunParallelByCostKeepsVeryLightJobsSerial )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr uint32                     kCount = 4000;
    sw::vector<sw::pair<uint32, uint32>> listExpected;
    for ( uint32 done = 0, chunk = 1; done < kCount; chunk *= 2 )
    {
        const uint32 end = sw::MathUtil::min( kCount, done + chunk );
        listExpected.emplace_back( done, end );
        done = end;
    }

    CostCallRecorder    recorder;
    CostCallRecorder*   pRecorder = &recorder;
    const SteppingClock clock{ 1 };
    sw::TaskSubsystem::parallelFor( &manager, kCount, sw::ParallelSchedule::byCost( clock ), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [pRecorder]( uint32 start, uint32 end )
    {
        pRecorder->record( start, end );
    } ) );
    SW_EXPECT_TRUE( recorder.list() == listExpected );
    manager.shutdown();
}

/**
 * @brief `parallelFor`: 시계가 첫 항목에서 임계값을 넘겼다고 하면 나머지를 나눈다
 * @details 가짜 시계가 부를 때마다 5 us 가므로 첫 호출 (0, 1) 뒤 경과 5 us, 남은 예상이 직렬 예산을 넘어 나머지가 한 덩이 (1, 4000) 으로 끝나지 않는다.
 */
SW_TEST_CASE( TaskManagerTest, RunParallelByCostSplitsWhenClockSaysCostly )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    CostCallRecorder    recorder;
    CostCallRecorder*   pRecorder = &recorder;
    const SteppingClock clock{ 5000 };
    sw::TaskSubsystem::parallelFor( &manager, 4000, sw::ParallelSchedule::byCost( clock ), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [pRecorder]( uint32 start, uint32 end )
    {
        pRecorder->record( start, end );
    } ) );

    const sw::vector<sw::pair<uint32, uint32>> listCall = recorder.list();
    SW_REQUIRE_TRUE( listCall.empty() == false );
    SW_EXPECT_EQUAL( 0u, listCall.front().first );
    SW_EXPECT_EQUAL( 1u, listCall.front().second );
    bool bRestInOneBlock = false;
    for ( const sw::pair<uint32, uint32>& call : listCall )
    {
        if ( call.first == 1u && call.second == 4000u )
            bRestInOneBlock = true;
    }
    SW_EXPECT_FALSE( bRestInOneBlock );
    SW_EXPECT_TRUE( listCall.size() >= 3u );
    manager.shutdown();
}

#if !defined( SW_SHIPPING )
/**
 * @brief describeUnfinishedTask 는 도는 태스크의 이름을 대고, 끝나면 빈 문자열이다
 */
SW_TEST_CASE( TaskManagerTest, DescribeUnfinishedTaskNamesTheRunningTask )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<bool> bStarted{ false };
    sw::atomic<bool> bRelease{ false };
    sw::TaskHandle   handle = manager.emplaceTask( "StuckProbe", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bStarted, &bRelease]()
    {
        bStarted.store( true, std::memory_order_release );
        (void)sw::test::TestRunner::waitUntil( [&bRelease]()
        { return bRelease.load( std::memory_order_acquire ); }, kWaitTimeout );
    } ) );
    handle.submit();

    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&bStarted]()
    { return bStarted.load( std::memory_order_acquire ); }, kWaitTimeout ) );
    SW_EXPECT_TRUE( manager.describeUnfinishedTask() == "StuckProbe" );

    bRelease.store( true, std::memory_order_release );
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    handle = sw::TaskHandle{};
    SW_EXPECT_TRUE( manager.describeUnfinishedTask().empty() );

    manager.shutdown();
}

/**
 * @brief 유휴 시계는 할 일이 없는 워커에서만 흐르고, 태스크를 도는 워커에서는 멈춘다. 풀의 합은 워커마다의 합과 같다
 * @details 같은 시각으로 두 번 읽지 않고 뒤 시각으로 읽어 견준다 — 놀고 있는 워커는 칸이 그대로여도 읽는 시각만큼 늘고, 일하는 워커는 어느 시각으로 읽어도 같다.
 */
SW_TEST_CASE( TaskManagerTest, IdleClockStopsWhileAWorkerRunsATask )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );
    const uint32 workerCount = manager.getWorkerCount();
    SW_REQUIRE_TRUE( workerCount > 1u );

    sw::atomic<uint32> busyWorker{ ~0u };
    sw::atomic<bool>   bRelease{ false };
    sw::TaskHandle     handle = manager.emplaceTask( "IdleClockProbe", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &busyWorker, &bRelease]()
    {
        busyWorker.store( manager.getOrCreateCurrentThreadScratchSlot(), std::memory_order_release );
        (void)sw::test::TestRunner::waitUntil( [&bRelease]()
        { return bRelease.load( std::memory_order_acquire ); }, kWaitTimeout );
    } ) );
    handle.submit();
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&busyWorker]()
    { return busyWorker.load( std::memory_order_acquire ) != ~0u; }, kWaitTimeout ) );
    const uint32 busy = busyWorker.load( std::memory_order_acquire );
    SW_REQUIRE_TRUE( busy < workerCount );

    const sw::MonotonicNanoseconds start = sw::MonotonicClock::now();
    const sw::MonotonicNanoseconds later = start + sw::Duration::fromSeconds( 1 );
    for ( uint32 workerIndex = 0; workerIndex < workerCount; ++workerIndex )
    {
        if ( workerIndex == busy )
        {
            SW_EXPECT_EQUAL( manager.getWorkerIdleNanos( busy, start ), manager.getWorkerIdleNanos( busy, later ) );
            continue;
        }
        // 막 선 워커는 아직 큐를 보기 전일 수 있어 놀기 시작할 때까지 기다린다.
        SW_EXPECT_TRUE( sw::test::TestRunner::waitUntil( [&manager, workerIndex, start, later]()
        { return manager.getWorkerIdleNanos( workerIndex, later ) - manager.getWorkerIdleNanos( workerIndex, start ) == sw::Duration::fromSeconds( 1 ).toNanoseconds(); }, kWaitTimeout ) );
    }
    // 워커 칸을 더한 뒤 풀 칸을 더하는 사이를 지나면 두 합이 같다.
    SW_EXPECT_TRUE( sw::test::TestRunner::waitUntil( [&manager, workerCount, later]()
    {
        int64 sumNanos{ 0 };
        for ( uint32 workerIndex = 0; workerIndex < workerCount; ++workerIndex )
        {
            sumNanos += manager.getWorkerIdleNanos( workerIndex, later );
        }
        return sumNanos == manager.getWorkerIdleNanos( later );
    }, kWaitTimeout ) );

    bRelease.store( true, std::memory_order_release );
    manager.waitAll( "TaskManagerTest" );
    manager.shutdown();
}

/**
 * @brief describeUnfinishedTask 는 만들기만 하고 제출하지 않은 태스크를 잡지 않는다
 */
SW_TEST_CASE( TaskManagerTest, DescribeUnfinishedTaskIgnoresUnsubmittedTask )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::TaskHandle handle = manager.emplaceTask( "NeverSubmitted", SW_DELEGATE_LAMBDA( sw::TaskDelegate, []() {} ) );
    SW_EXPECT_TRUE( manager.describeUnfinishedTask().empty() );

    handle = sw::TaskHandle{}; // 제출 없이 놓으면 취소로 완료 처리된다
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    manager.shutdown();
}
#endif

/**
 * @brief 잠든 풀에 깨우지 않고(`SubmitBatch`) High 큐 용량(1024)보다 많이 넣어도 끝난다(감사 C-4) — 범위가 끝날 때 한 번 깨운다
 * @details 큐가 가득 차면 넣는 스레드가 yield 만 하며 기다렸다 — 워커가 모두 잠들어 아무도 비우지 않아 영원히 돌았다. 지금은 넘침 목록이 받는다.
 */
SW_TEST_CASE( TaskManagerTest, SubmitBatchPastQueueCapacityFinishes )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );
    manager.waitAll( "TaskManagerTest" ); // 워커가 잠들게 둔다
    constexpr int32   kTaskCount = 2000;
    sw::atomic<int32> ranCount{ 0 };
    {
        sw::TaskSubsystem::SubmitBatch batch{ manager };
        for ( int32 index = 0; index < kTaskCount; ++index )
        {
            sw::TaskHandle handle = manager.emplaceTask( "Unit", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&ranCount]()
            {
                ranCount.fetch_add( 1, std::memory_order_relaxed );
            } ) );
            handle.setPriority( sw::Priority::High );
            batch.submit( handle );
        }
    }
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( kTaskCount, ranCount.load() );
    manager.shutdown();
}

/**
 * @brief `parallelFor` 의 합류는 아무도 집지 않은 티켓을 기다리지 않는다 — 워커가 모두 다른 일에 붙들려 있어도 호출 스레드가 혼자 끝내고, 줄 앞에 선 남의 태스크를 대신 돌지 않는다
 * @details 예전에는 합류가 티켓을 세어, 호출 스레드가 자기 티켓이 나올 때까지 앞에 선 태스크를 돌았고, 메인도 청크 사이마다 High 줄(물리 스텝의 Jolt 잡)을 비웠다. 워커는 합류가 돌아온 뒤에야 놓아준다.
 */
SW_TEST_CASE( TaskManagerTest, RunParallelDoesNotWaitForUnclaimedTickets )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 1 ) );

    sw::atomic<bool> bWorkerHeld{ false };
    sw::atomic<bool> bReleaseWorker{ false };
    sw::TaskHandle   holder = manager.emplaceTask( "HoldWorker", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&bWorkerHeld, &bReleaseWorker]()
    {
        bWorkerHeld.store( true, std::memory_order_release );
        while ( bReleaseWorker.load( std::memory_order_acquire ) == false )
        {
            sw::ThreadUtil::yield();
        }
    } ) );
    holder.submit();
    while ( bWorkerHeld.load( std::memory_order_acquire ) == false )
    {
        sw::ThreadUtil::yield();
    }

    sw::atomic<uint32> queuedRanCount{ 0 };
    const sw::Priority arrPriority[]{ sw::Priority::Normal, sw::Priority::High };
    for ( const sw::Priority priority : arrPriority )
    {
        sw::TaskHandle queued = manager.emplaceTask( "QueuedAhead", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&queuedRanCount]()
        {
            queuedRanCount.fetch_add( 1, std::memory_order_acq_rel );
        } ) );
        queued.setPriority( priority );
        queued.submit(); // 티켓보다 앞에 선다
    }

    sw::atomic<uint32> coveredCount{ 0 };
    sw::TaskSubsystem::parallelFor( &manager, 64, sw::ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [&coveredCount]( uint32 start, uint32 end )
    {
        coveredCount.fetch_add( end - start, std::memory_order_relaxed );
    } ) );
    SW_EXPECT_EQUAL( 64u, coveredCount.load() );
    SW_EXPECT_EQUAL( 0u, queuedRanCount.load( std::memory_order_acquire ) );

    bReleaseWorker.store( true, std::memory_order_release );
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 2u, queuedRanCount.load( std::memory_order_acquire ) );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    manager.shutdown(); // 남은 티켓은 그룹 참조만 놓는다 — 풀 단언(나간 그룹 0)이 지킨다
}

/**
 * @brief High 태스크 안의 `parallelFor` 은 자기 티켓을 같은 스레드에서 겹쳐 집지 않는다 — 워커가 많고 모두 붙들려 있어도 병렬 본문의 겹침이 한 겹이다
 * @details 예전에는 High 그룹의 청크 사이에서 High 줄을 비워, 아무도 집지 않은 자기 티켓을 본문 안에서 하나씩 겹쳐 돌았다(워커 수만큼 — 겹침 상한 단언 16). 워커 하나만 남기고
 *          모두 붙든 뒤 남은 하나가 High 태스크를 돈다. 겹침은 본문이 자기 스레드에서 다시 불린 수로 잰다.
 */
SW_TEST_CASE( TaskManagerTest, RunParallelInHighTaskDoesNotNestItsOwnTickets )
{
    constexpr uint32  kManyWorkerCount = 24; // 겹침 상한(16)보다 많다
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kManyWorkerCount ) );

    sw::atomic<uint32> heldCount{ 0 };
    sw::atomic<bool>   bReleaseWorkers{ false };
    for ( uint32 index = 0; index + 1 < kManyWorkerCount; ++index )
    {
        sw::TaskHandle holder = manager.emplaceTask( "HoldWorker", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&heldCount, &bReleaseWorkers]()
        {
            heldCount.fetch_add( 1, std::memory_order_acq_rel );
            while ( bReleaseWorkers.load( std::memory_order_acquire ) == false )
            {
                sw::MonotonicClock::sleep( sw::Duration::fromMicroseconds( 100 ) ); // 코어보다 많은 워커가 서로를 굶기지 않게
            }
        } ) );
        holder.submit();
    }
    while ( heldCount.load( std::memory_order_acquire ) + 1 < kManyWorkerCount )
    {
        sw::ThreadUtil::yield();
    }

    sw::atomic<uint32> coveredCount{ 0 };
    sw::atomic<int32>  depth{ 0 };
    sw::atomic<int32>  maxDepth{ 0 };
    sw::atomic<bool>   bHighDone{ false };
    sw::TaskHandle     high = manager.emplaceTask( "HighParallel", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &coveredCount, &depth, &maxDepth, &bHighDone]()
    {
        sw::TaskSubsystem::parallelFor( &manager, 1024, sw::ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [&coveredCount, &depth, &maxDepth]( uint32 start, uint32 end )
        {
            // 남은 워커는 하나라 본문은 이 스레드에서만 돈다 — 동시에 둘이면 겹친 것이다.
            const int32 now = depth.fetch_add( 1, std::memory_order_acq_rel ) + 1;
            if ( now > maxDepth.load( std::memory_order_relaxed ) )
                maxDepth.store( now, std::memory_order_relaxed );
            coveredCount.fetch_add( end - start, std::memory_order_relaxed );
            depth.fetch_sub( 1, std::memory_order_acq_rel );
        } ) );
        bHighDone.store( true, std::memory_order_release );
    } ) );
    high.setPriority( sw::Priority::High );
    high.submit();
    while ( bHighDone.load( std::memory_order_acquire ) == false )
    {
        sw::ThreadUtil::yield();
    }
    SW_EXPECT_EQUAL( 1024u, coveredCount.load() );
    SW_EXPECT_EQUAL( 1, maxDepth.load() );

    bReleaseWorkers.store( true, std::memory_order_release );
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    manager.shutdown();
}

/**
 * @brief 어느 우선순위의 태스크 안에서 부른 `parallelFor` 이든 구간을 빠짐없이 한 번씩 덮고 돌아온다(티켓은 그 태스크의 줄에 선다 — 세 줄 모두 다른 길이다)
 */
SW_TEST_CASE( TaskManagerTest, RunParallelInsideEachPriorityCoversEveryIndex )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 2 ) );

    constexpr uint32              kCount = 256;
    sw::vector<sw::atomic<int32>> listHit( kCount );
    sw::atomic<int32>*            pHit = listHit.data();
    const sw::Priority            arrPriority[]{ sw::Priority::High, sw::Priority::Normal, sw::Priority::Low };
    for ( const sw::Priority priority : arrPriority )
    {
        sw::TaskHandle outer = manager.emplaceTask( "PriorityParallel", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, pHit]()
        {
            sw::TaskSubsystem::parallelFor( &manager, kCount, sw::ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [pHit]( uint32 start, uint32 end )
            {
                for ( uint32 index = start; index < end; ++index )
                {
                    pHit[index].fetch_add( 1, std::memory_order_relaxed );
                }
            } ) );
        } ) );
        outer.setPriority( priority );
        outer.submit();
        manager.waitAll( "TaskManagerTest" );
    }
    uint32 wrongCount = 0;
    for ( uint32 index = 0; index < kCount; ++index )
    {
        wrongCount += pHit[index].load() != 3 ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );
    manager.shutdown();
}

/**
 * @brief `parallelFor` 는 항목마다 제 칸 하나를 건넨다 — 모든 칸이 한 번씩, 자기 번호로 채워진다(고정 임계 · 비용 측정 둘 다)
 */
SW_TEST_CASE( TaskManagerTest, RunParallelIntoFillsEverySlotWithItsOwnIndex )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );
    constexpr uint32   kCount = 4096;
    sw::vector<uint32> listFixed( kCount, 0u );
    sw::vector<uint32> listByCost( kCount, 0u );
    auto               fill = []( uint32 index, uint32& outSlot )
    { outSlot += index * 3u + 1u; };
    sw::TaskSubsystem::parallelFor( &manager, sw::span<uint32>( listFixed ), sw::ParallelSchedule::serialBelow( 1 ), fill );
    sw::TaskSubsystem::parallelFor( &manager, sw::span<uint32>( listByCost ), sw::ParallelSchedule::byCost(), fill );
    uint32 wrongCount = 0;
    for ( uint32 index = 0; index < kCount; ++index )
    {
        if ( listFixed[index] != index * 3u + 1u || listByCost[index] != index * 3u + 1u )
            ++wrongCount;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );
    manager.shutdown();
}

/**
 * @brief 풀이 없으면(nullptr) `parallelFor` 는 세 본문 모양 모두 부른 스레드에서 [0, count) 를 한 구간으로 돈다
 * @details 엔진 · 에디터 · 넷 키트가 저마다 두던 "관리자가 없으면 직렬" 을 입구 한 곳으로 옮겼다. 구간이 하나인지 · 칸이 모두 채워지는지 · 리듀스가 직렬과 같은지를 본다.
 */
SW_TEST_CASE( TaskManagerTest, ParallelForWithoutPoolRunsWholeRangeOnCaller )
{
    constexpr uint32                     kCount = 100;
    sw::vector<sw::pair<uint32, uint32>> listCall;
    sw::TaskSubsystem::parallelFor( nullptr, kCount, sw::ParallelSchedule::byCost(), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [&listCall]( uint32 start, uint32 end )
    { listCall.emplace_back( start, end ); } ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCall.size() );
    SW_EXPECT_EQUAL( 0u, listCall[0].first );
    SW_EXPECT_EQUAL( kCount, listCall[0].second );

    sw::vector<uint32> listSlot( kCount, 0u );
    sw::vector<uint32> listRange( kCount, 0u );
    sw::TaskSubsystem::parallelFor( nullptr, sw::span<uint32>( listSlot ), sw::ParallelSchedule::serialBelow( 1 ), []( uint32 index, uint32& outSlot )
    { outSlot = index + 1u; } );
    sw::TaskSubsystem::parallelFor( nullptr, kCount, sw::ParallelSchedule::serialBelow( 1 ), []( uint32 start, uint32 end, sw::span<uint32> outListRange )
    {
        for ( uint32 index = start; index < end; ++index )
        {
            outListRange[index - start] = index + 1u;
        }
    }, sw::span<uint32>( listRange ) );
    uint32 wrongCount = 0;
    for ( uint32 index = 0; index < kCount; ++index )
    {
        if ( listSlot[index] != index + 1u || listRange[index] != index + 1u )
            ++wrongCount;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );

    const auto addItem = []( uint32 index, uint32& inoutPartial )
    { inoutPartial += index; };
    const auto combine = []( uint32 left, uint32 right )
    { return left + right; };
    SW_EXPECT_EQUAL( kCount * ( kCount - 1u ) / 2u, sw::TaskSubsystem::parallelReduce( nullptr, kCount, 16u, 0u, addItem, combine ) );
}

/**
 * @brief `parallelReduce` 는 워커 수와 무관하게 같은 비트를 돌려준다 — 블록을 번호 순서로 접고 블록 순서로 합친 직렬 계산과 부동소수 합이 정확히 같다
 */
SW_TEST_CASE( TaskManagerTest, RunParallelReduceMatchesTheSerialBlockOrderBitForBit )
{
    constexpr uint32 kCount     = 20000;
    constexpr uint32 kBlockSize = 64;
    auto             addItem    = []( uint32 index, float32& inoutPartial )
    { inoutPartial += 1.0f / static_cast<float32>( index + 1u ); };
    auto combine = []( float32 left, float32 right )
    { return left + right; };

    float32 expected = 0.0f;
    for ( uint32 start = 0; start < kCount; start += kBlockSize )
    {
        float32 partial = 0.0f;
        for ( uint32 index = start; index < sw::MathUtil::min( kCount, start + kBlockSize ); ++index )
        {
            addItem( index, partial );
        }
        expected = ( start == 0 ) ? partial : combine( expected, partial );
    }

    for ( uint32 workerCount = 1; workerCount <= kWorkerCount; workerCount += 3 )
    {
        sw::TaskSubsystem manager;
        SW_REQUIRE_TRUE( manager.initialize( workerCount ) );
        for ( uint32 round = 0; round < 4; ++round )
        {
            const float32 actual = sw::TaskSubsystem::parallelReduce( &manager, kCount, kBlockSize, 0.0f, addItem, combine );
            SW_EXPECT_TRUE( actual == expected );
        }
        SW_EXPECT_TRUE( sw::TaskSubsystem::parallelReduce( &manager, 0u, kBlockSize, 7.0f, addItem, combine ) == 7.0f ); // 빈 범위는 항등원
        manager.shutdown();
    }
}

/** @brief `parallelCollect` 는 항목마다 0 개 이상 덧붙인 것을 직렬 반복과 같은 순서로 잇는다 */
SW_TEST_CASE( TaskManagerTest, RunParallelCollectKeepsTheSerialOrder )
{
    constexpr uint32 kCount  = 5000;
    const auto       collect = []( uint32 index, sw::vector<uint32>& outList )
    {
        for ( uint32 repeat = 0; repeat < index % 3u; ++repeat )
        {
            outList.push_back( index );
        }
    };
    sw::vector<uint32> listExpected;
    for ( uint32 index = 0; index < kCount; ++index )
    {
        collect( index, listExpected );
    }
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );
    SW_EXPECT_TRUE( listExpected == sw::TaskSubsystem::parallelCollect<uint32>( &manager, kCount, 16u, collect ) );
    SW_EXPECT_TRUE( listExpected == sw::TaskSubsystem::parallelCollect<uint32>( nullptr, kCount, 16u, collect ) );
    SW_EXPECT_TRUE( sw::TaskSubsystem::parallelCollect<uint32>( &manager, 0u, 16u, collect ).empty() );
    manager.shutdown();
}

/**
 * @brief `parallelSort` 는 풀 유무와 무관하게 `VectorUtil::sort` 와 같은 차례를 낸다
 * @details 구간 길이 64 에 빈 목록 · 구간 하나 · 딱 떨어지는 짝 · 짝 없는 끝 구간 · 토막 끝 구간을 넣는다. 변이: 합친 배열이 작업 배열에 남은 채 돌아오면(홀수 번 합침) 진다.
 */
SW_TEST_CASE( TaskManagerTest, RunParallelSortMatchesSerialSort )
{
    constexpr uint32 kRunLength = 64;
    const auto       isBefore   = []( uint32 valueA, uint32 valueB )
    { return valueA < valueB; };
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );
    sw::vector<uint32> listScratch; // 크기가 다른 정렬이 이어 써도 된다
    for ( const uint32 count : { 0u, 1u, 64u, 65u, 128u, 192u, 200u, 1024u, 5003u } )
    {
        sw::vector<uint32> listValue;
        for ( uint32 index = 0; index < count; ++index )
        {
            listValue.push_back( index * 2654435761u ); // 홀수 곱이라 값이 겹치지 않는다(전순서)
        }
        sw::vector<uint32> listExpected = listValue;
        sw::VectorUtil::sort( listExpected, isBefore );
        sw::vector<uint32> listSerial = listValue;
        sw::TaskSubsystem::parallelSort( &manager, listValue, listScratch, kRunLength, isBefore );
        sw::TaskSubsystem::parallelSort( nullptr, listSerial, listScratch, kRunLength, isBefore );
        SW_EXPECT_TRUE( listValue == listExpected );
        SW_EXPECT_TRUE( listSerial == listExpected );
    }
    manager.shutdown();
}

/**
 * @brief 호출 스레드가 제 청크를 다 돌고 남의 청크를 기다리면 합류 대기가 한 번 세지고, 읽으면 횟수 · 시간이 0 으로 돌아간다
 * @details 순서는 시간이 아니라 사건으로 맞춘다: 첫 워커 청크는 합류 대기 구간이 열릴 때(프로파일 훅 `WaitJoin`)까지 끝나지 않고, 호출 스레드의 청크는
 *          워커가 청크 하나를 잡을 때까지 끝나지 않는다. 그래서 부하 · 스케줄과 무관하게 호출 스레드는 반드시 남의 청크를 기다린다(예전에는 워커가 5 ms 자는 동안
 *          호출 스레드가 먼저 합류 자리에 닿는다고 가정해 묶음 검증의 부하에서 졌다).
 */
SW_TEST_CASE( TaskManagerTest, JoinWaitIsCountedAndTakeResetsTheStats )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );
    (void)manager.takeWaitStats();

    s_startedZoneTypeMask.store( 0, std::memory_order_relaxed );
    const sw::Subscription probe = sw::TaskProfileListener::bind( &kZoneStartProbe );

    sw::atomic<int32>    workerChunkCount{ 0 };
    const sw::thread::id callerID = sw::ThreadUtil::getCurrentThreadID();
    sw::TaskSubsystem::parallelFor( &manager, 64, sw::ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [&workerChunkCount, callerID]( uint32, uint32 )
    {
        if ( sw::ThreadUtil::getCurrentThreadID() != callerID )
        {
            // 첫 워커 청크는 호출 스레드가 합류 대기에 들어갈 때까지 붙든다.
            if ( workerChunkCount.fetch_add( 1, std::memory_order_acq_rel ) == 0 )
                waitUntilZoneStarted( sw::TaskProfileListener::ZoneType::WaitJoin );
            return;
        }
        // 호출 스레드 청크는 워커가 청크 하나를 잡을 때까지 붙든다 — 호출 스레드가 모든 청크를 혼자 돌면 기다릴 남의 청크가 없다.
        (void)sw::test::TestRunner::waitUntil( [&workerChunkCount]()
        { return workerChunkCount.load( std::memory_order_acquire ) != 0; }, kWaitTimeout );
    } ) );

    const sw::TaskSubsystem::WaitStats stats = manager.takeWaitStats();
    SW_EXPECT_TRUE( workerChunkCount.load() > 0 );
    SW_EXPECT_TRUE( isZoneStarted( sw::TaskProfileListener::ZoneType::WaitJoin ) );
    SW_EXPECT_EQUAL( uint64{ 1 }, stats._joinWaitCount );
    // 대기 시간의 크기는 단언하지 않는다 — 표지가 켜진 뒤 워커가 곧 끝나면 대기가 시계 한 눈금보다 짧을 수 있다(사건으로 보장할 수 없는 값). 읽으면 0 으로 돌아가는지만 본다.
    const sw::TaskSubsystem::WaitStats statsAfterTake = manager.takeWaitStats();
    SW_EXPECT_EQUAL( uint64{ 0 }, statsAfterTake._joinWaitCount );
    SW_EXPECT_EQUAL( uint64{ 0 }, statsAfterTake._joinWaitNanos );
    manager.shutdown();
}

/**
 * @brief 대기 계기는 `parallelFor` 를 부른 자리마다 부른 스레드와 워커가 돈 청크 수를 그대로 내고, 읽으면 비운다
 * @details 호출 스레드의 청크는 워커가 청크 하나를 잡을 때까지 끝나지 않으므로 부하와 무관하게 두 쪽이 모두 0 이 아니다.
 */
SW_TEST_CASE( TaskManagerTest, WaitStatsCountCallerAndWorkerChunksPerSite )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    sw::atomic<uint64>   callerChunkCount{ 0 };
    sw::atomic<uint64>   workerChunkCount{ 0 };
    const sw::thread::id callerID = sw::ThreadUtil::getCurrentThreadID();
    sw::TaskSubsystem::parallelFor( &manager, 64, sw::ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, [&callerChunkCount, &workerChunkCount, callerID]( uint32, uint32 )
    {
        if ( sw::ThreadUtil::getCurrentThreadID() != callerID )
        {
            workerChunkCount.fetch_add( 1, std::memory_order_acq_rel );
            return;
        }
        callerChunkCount.fetch_add( 1, std::memory_order_relaxed );
        (void)sw::test::TestRunner::waitUntil( [&workerChunkCount]()
        { return workerChunkCount.load( std::memory_order_acquire ) != 0; }, kWaitTimeout );
    } ) );

    const sw::TaskSubsystem::WaitStats stats = manager.takeWaitStats();
    SW_REQUIRE_TRUE( stats._listParallelForSite.size() == 1 );
    const sw::ParallelForSiteStats& site = stats._listParallelForSite[0];
    SW_EXPECT_TRUE( sw::StringUtil::startsWith( site._pName, "TestTaskSubsystem.cpp:" ) );
    SW_EXPECT_TRUE( workerChunkCount.load() > 0 );
    SW_EXPECT_EQUAL( workerChunkCount.load(), site._workerChunkCount );
    SW_EXPECT_EQUAL( callerChunkCount.load(), site._callerChunkCount );
    SW_EXPECT_TRUE( manager.takeWaitStats()._listParallelForSite.empty() );
    manager.shutdown();
}

/**
 * @brief 나누지 않고 돈 호출은 부른 스레드의 청크 하나로 세고, 같은 자리의 호출은 한 줄에 모이며, `parallelReduce` 는 안쪽이 아니라 부른 자리로 센다
 */
SW_TEST_CASE( TaskManagerTest, WaitStatsCountSerialRunsAtTheCallingSite )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr uint32 kItemCount   = 8;
    constexpr uint32 kRepeatCount = 3;
    for ( uint32 repeat = 0; repeat < kRepeatCount; ++repeat )
    {
        const sw::ParallelSchedule schedule = sw::ParallelSchedule::serialBelow( kItemCount + 1 ).withPriority( sw::Priority::High );
        sw::TaskSubsystem::parallelFor( &manager, kItemCount, schedule, SW_DELEGATE_LAMBDA( sw::ParallelBlockDelegate, []( uint32, uint32 ) {} ) );
    }
    const sw::TaskSubsystem::WaitStats serialStats = manager.takeWaitStats();
    SW_REQUIRE_TRUE( serialStats._listParallelForSite.size() == 1 );
    const uint32 serialSiteIndex = serialStats._listParallelForSite[0]._siteIndex;
    SW_EXPECT_EQUAL( uint64{ kRepeatCount }, serialStats._listParallelForSite[0]._callerChunkCount );
    SW_EXPECT_EQUAL( uint64{ 0 }, serialStats._listParallelForSite[0]._workerChunkCount );

    const auto addItem = []( uint32 index, uint32& partial )
    { partial += index; };
    const auto combine = []( uint32 lhs, uint32 rhs )
    { return lhs + rhs; };
    SW_EXPECT_EQUAL( 28u, sw::TaskSubsystem::parallelReduce( &manager, kItemCount, 1u, 0u, addItem, combine ) );
    const sw::TaskSubsystem::WaitStats reduceStats = manager.takeWaitStats();
    SW_REQUIRE_TRUE( reduceStats._listParallelForSite.size() == 1 );
    SW_EXPECT_TRUE( sw::StringUtil::startsWith( reduceStats._listParallelForSite[0]._pName, "TestTaskSubsystem.cpp:" ) );
    SW_EXPECT_TRUE( reduceStats._listParallelForSite[0]._siteIndex != serialSiteIndex );
    manager.shutdown();
}

/**
 * @brief `parallelFor` 는 구간마다 출력 여럿의 같은 구간 조각을 건넨다 — 모든 칸이 한 번씩 자기 번호로 채워지고, 빈 출력은 빈 조각으로 온다(고정 임계 · 비용 측정 둘 다)
 */
SW_TEST_CASE( TaskManagerTest, RunParallelRangeIntoHandsEachRangeItsOwnSlices )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );
    constexpr uint32  kCount = 5000;
    sw::atomic<int32> nonEmptyAbsentCount{ 0 };
    sw::atomic<int32> wrongSliceCount{ 0 };
    auto              fill = [&nonEmptyAbsentCount, &wrongSliceCount]( uint32 start, uint32 end, sw::span<uint32> outListIndex, sw::span<float32> outListHalf, sw::span<uint8> outAbsent )
    {
        if ( outAbsent.empty() == false )
            nonEmptyAbsentCount.fetch_add( 1, std::memory_order_relaxed );
        if ( outListIndex.size() != end - start || outListHalf.size() != end - start )
        {
            wrongSliceCount.fetch_add( 1, std::memory_order_relaxed );
            return;
        }
        for ( uint32 index = start; index < end; ++index )
        {
            outListIndex[index - start] += index + 1u;
            outListHalf[index - start] += static_cast<float32>( index ) * 0.5f;
        }
    };
    for ( uint32 round = 0; round < 2; ++round )
    {
        sw::vector<uint32>  listIndex( kCount, 0u );
        sw::vector<float32> listHalf( kCount, 0.0f );
        if ( round == 0 )
            sw::TaskSubsystem::parallelFor( &manager, kCount, sw::ParallelSchedule::serialBelow( 1 ), fill, sw::span<uint32>( listIndex ), sw::span<float32>( listHalf ), sw::span<uint8>{} );
        else
            sw::TaskSubsystem::parallelFor( &manager, kCount, sw::ParallelSchedule::byCost(), fill, sw::span<uint32>( listIndex ), sw::span<float32>( listHalf ), sw::span<uint8>{} );
        uint32 wrongCount = 0;
        for ( uint32 index = 0; index < kCount; ++index )
        {
            if ( listIndex[index] != index + 1u || listHalf[index] != static_cast<float32>( index ) * 0.5f )
                ++wrongCount;
        }
        SW_EXPECT_EQUAL( 0u, wrongCount );
    }
    SW_EXPECT_EQUAL( 0, nonEmptyAbsentCount.load() );
    SW_EXPECT_EQUAL( 0, wrongSliceCount.load() );
    manager.shutdown();
}

/**
 * @brief 워커가 하나뿐일 때 워커 안에서 큐 용량을 넘겨 넣어도 끝나고, 모두 한 번씩 · 우선순위 큐는 넣은 차례대로 돈다
 * @details 전역 큐는 링이 차면 넘침 목록이 받는다(`QueueFullPolicy::Overflow`) — 넣는 쪽이 유일한 워커여도 기다리지 않고, 링 → 넘침 차례로 꺼내 FIFO 가 남는다.
 *          예전에는 가득 찬 큐에서 넣는 워커가 그 자리에서 실행했고 겹침 상한(16)을 넘으면 다시 깨우고 양보만 했다. 메인은 태스크를 돕지 않는 Futex 로 기다린다 —
 *          `waitAll` 로 기다리면 메인이 큐를 비워 결함이 가려진다. 끝나지 않으면 케이스 시한이 이름과 함께 끊는다.
 */
SW_TEST_CASE( TaskManagerTest, WorkerSubmittingPastQueueCapacityFinishesInOrder )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 1 ) );

    QueueOverflowTestState  testState;
    QueueOverflowTestState* pTestState = &testState;
    sw::TaskHandle          producer   = manager.emplaceTask( "QueueOverflowProducer", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, pTestState]()
    {
        for ( int32 index = 0; index < QueueOverflowTestState::kHighCount; ++index )
        {
            sw::TaskHandle high = manager.emplaceTask( "OverflowHigh", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [pTestState, index]()
            {
                if ( pTestState->_highNext.fetch_add( 1, std::memory_order_relaxed ) != index )
                    pTestState->_highOutOfOrderCount.fetch_add( 1, std::memory_order_relaxed );
                pTestState->finishOne();
            } ) );
            high.setPriority( sw::Priority::High );
            high.submit();
        }
        for ( int32 index = 0; index < QueueOverflowTestState::kLowCount; ++index )
        {
            sw::TaskHandle low = manager.emplaceTask( "OverflowLow", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [pTestState, index]()
            {
                if ( pTestState->_lowNext.fetch_add( 1, std::memory_order_relaxed ) != index )
                    pTestState->_lowOutOfOrderCount.fetch_add( 1, std::memory_order_relaxed );
                pTestState->finishOne();
            } ) );
            low.setPriority( sw::Priority::Low );
            low.submit();
        }
        for ( int32 index = 0; index < QueueOverflowTestState::kNormalCount; ++index )
        {
            sw::TaskHandle normal = manager.emplaceTask( "OverflowNormal", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [pTestState]()
            {
                pTestState->_normalRanCount.fetch_add( 1, std::memory_order_relaxed );
                pTestState->finishOne();
            } ) );
            normal.submit();
        }
    } ) );
    producer.submit();

    while ( testState._allDoneWord.load( std::memory_order_acquire ) == 0 )
    {
        sw::Futex::wait( testState._allDoneWord, 0 );
    }
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_EQUAL( QueueOverflowTestState::kHighCount, testState._highNext.load() );
    SW_EXPECT_EQUAL( QueueOverflowTestState::kLowCount, testState._lowNext.load() );
    SW_EXPECT_EQUAL( QueueOverflowTestState::kNormalCount, testState._normalRanCount.load() );
    SW_EXPECT_EQUAL( 0, testState._highOutOfOrderCount.load() );
    SW_EXPECT_EQUAL( 0, testState._lowOutOfOrderCount.load() );
    manager.shutdown();
}

/**
 * @brief 워커가 아닌 스레드가 메인 스레드 큐 용량(1024)보다 많은 메인 전용 일을 넣어도 메인을 기다리지 않고 끝나고, 메인이 비우면 모두 한 번씩 돈다
 * @details 예전에는 메인 큐가 차면 넣는 스레드가 메인을 깨우고 양보하며 돌았다 — 메인이 그 스레드를 기다리고 있으면 둘 다 멈췄다. 여기서 메인은 넣는 스레드가
 *          끝나기를 먼저 기다린 뒤에야 비운다(그 순서가 예전에는 끝나지 않았다).
 */
SW_TEST_CASE( TaskManagerTest, MainThreadQueuePastCapacityDoesNotWaitForTheMainThread )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 1 ) );
    constexpr int32   kTaskCount = 1024 * 2 + 16;
    sw::atomic<int32> ranCount{ 0 };
    sw::atomic<int32> wrongThreadCount{ 0 };

    sw::thread producer{ sw::ThreadTestAccess::getKey(), "TestWorker", [&manager, &ranCount, &wrongThreadCount]()
    {
        for ( int32 index = 0; index < kTaskCount; ++index )
        {
            sw::TaskHandle handle = manager.emplaceTask( "MainOverflow", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &ranCount, &wrongThreadCount]()
            {
                if ( manager.isMainThread() == false )
                    wrongThreadCount.fetch_add( 1, std::memory_order_relaxed );
                ranCount.fetch_add( 1, std::memory_order_relaxed );
            } ),
                                                         sw::TaskThreadAffinity::MainThread );
            handle.submit();
        }
    } };
    producer.join(); // 메인은 아직 비우지 않는다 — 넣는 쪽이 메인을 기다리면 여기서 끝나지 않는다
    SW_EXPECT_EQUAL( 0, ranCount.load() );

    manager.dispatchMainThreadTasks();
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( kTaskCount, ranCount.load() );
    SW_EXPECT_EQUAL( 0, wrongThreadCount.load() );
    manager.shutdown();
}

/**
 * @brief 연속 실행 상한(16)보다 긴 사슬이 차례대로 돌고, 사슬 중간의 메인 전용 고리는 메인에서만, 곁가지 High 후속도 빠짐없이 돈다
 * @details 워커는 끝낸 태스크의 후속 하나를 큐 없이 이어 실행한다(`executeTask`). 메인 전용 · High 후속까지 이어 받으면 메인 큐 · 전역 큐의 계약이 깨지고,
 *          상한이 없으면 사슬이 끝날 때까지 High 큐를 보지 않는다. 워커 하나로 돌려 이어 실행 경로만 지나게 한다.
 */
SW_TEST_CASE( TaskManagerTest, ChainLongerThanContinuationLimitKeepsOrderAndAffinity )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( 1 ) );

    constexpr int32   kChainLength   = 100;
    constexpr int32   kMainLinkIndex = kChainLength / 2;
    sw::atomic<int32> nextLink{ 0 };
    sw::atomic<int32> outOfOrderCount{ 0 };
    sw::atomic<int32> highRanCount{ 0 };
    sw::atomic<int32> mainLinkOnMainCount{ 0 };

    sw::vector<sw::TaskHandle> listLink;
    listLink.reserve( kChainLength );
    for ( int32 index = 0; index < kChainLength; ++index )
    {
        const sw::TaskThreadAffinity affinity = index == kMainLinkIndex ? sw::TaskThreadAffinity::MainThread : sw::TaskThreadAffinity::Any;
        listLink.push_back( manager.emplaceTask( "ChainLink", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &nextLink, &outOfOrderCount, &mainLinkOnMainCount, index]()
        {
            if ( nextLink.fetch_add( 1, std::memory_order_acq_rel ) != index )
                outOfOrderCount.fetch_add( 1, std::memory_order_relaxed );
            if ( index == kMainLinkIndex && manager.isMainThread() )
                mainLinkOnMainCount.fetch_add( 1, std::memory_order_relaxed );
        } ),
                                                 affinity ) );
        if ( index > 0 )
            SW_REQUIRE_TRUE( listLink[static_cast<size_t>( index - 1 )].runBefore( listLink.back() ) );

        sw::TaskHandle high = manager.emplaceTask( "ChainSideHigh", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&highRanCount]()
        {
            highRanCount.fetch_add( 1, std::memory_order_relaxed );
        } ) );
        high.setPriority( sw::Priority::High );
        SW_REQUIRE_TRUE( listLink.back().runBefore( high ) );
        high.submit();
    }
    for ( sw::TaskHandle& link : listLink )
    {
        link.submit();
    }

    manager.waitAll( "TaskManagerTest" ); // 메인 전용 고리는 이 대기가 돌린다
    SW_EXPECT_EQUAL( kChainLength, nextLink.load() );
    SW_EXPECT_EQUAL( 0, outOfOrderCount.load() );
    SW_EXPECT_EQUAL( 1, mainLinkOnMainCount.load() );
    SW_EXPECT_EQUAL( kChainLength, highRanCount.load() );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    manager.shutdown();
}

/**
 * @brief 한 워커의 데크에 쌓인 일을 그 워커가 돕지 않고 붙들려 있어도 다른 워커가 모두 훔쳐 간다
 * @details 훔칠 곳은 마지막으로 훔친 워커부터, 그다음은 워커마다 다른 난수 자리부터 한 바퀴를 돈다(`tryTakeItem`). 시작 자리가 달라도 한 바퀴가 모든 데크를
 *          봐야 한다. 넣은 워커는 돕지 않는 스핀으로 기다려 제 데크를 비우지 않는다.
 */
SW_TEST_CASE( TaskManagerTest, OtherWorkersStealEveryItemFromABusyWorkerDeque )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    constexpr int32   kItemCount = 256;
    sw::atomic<int32> ranCount{ 0 };
    sw::atomic<int32> ranOnProducerCount{ 0 };
    sw::TaskHandle    producer = manager.emplaceTask( "StealProducer", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &ranCount, &ranOnProducerCount]()
    {
        const uint32 producerSlot = manager.getOrCreateCurrentThreadScratchSlot();
        for ( int32 index = 0; index < kItemCount; ++index )
        {
            sw::TaskHandle item = manager.emplaceTask( "StealItem", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [&manager, &ranCount, &ranOnProducerCount, producerSlot]()
            {
                if ( manager.getOrCreateCurrentThreadScratchSlot() == producerSlot )
                    ranOnProducerCount.fetch_add( 1, std::memory_order_relaxed );
                ranCount.fetch_add( 1, std::memory_order_release );
            } ) );
            item.submit();
        }
        (void)sw::test::TestRunner::waitUntil( [&ranCount]()
        { return ranCount.load( std::memory_order_acquire ) >= kItemCount; }, kWaitTimeout );
    } ) );
    producer.submit();

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( kItemCount, ranCount.load() );
    SW_EXPECT_EQUAL( 0, ranOnProducerCount.load() ); // 붙들린 동안 다 끝났으면 넣은 워커는 하나도 돌지 않았다
    manager.shutdown();
}

/**
 * @brief 태스크 안의 대기가 다음 고리를 돕고 그 고리가 다시 기다리는 재귀가 깊어도, 한 스레드의 스택에는 돕기 상한 + 1 겹까지만 쌓이고 끝난다
 * @details 상한이 없으면 기다리는 워커가 제 데크의 다음 고리를 꺼내 48 겹을 한 스택에 쌓는다. 상한에 닿은 스레드는 돕지 않고 기다리고, 남은 고리는 다른 워커가
 *          제 맨 아래에서 이어 받는다. 스레드 하나의 겹침은 맨 아래 본문 하나 + 도운 본문 `kMaxHelpDepth` 개까지다.
 */
SW_TEST_CASE( TaskManagerTest, DeepNestedWaitStaysWithinTheHelpDepthLimit )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    DeepNestedWaitTestState  testState;
    DeepNestedWaitTestState* pTestState = &testState;
    testState._pManager                 = &manager;
    sw::TaskGroupHandle rootGroup       = manager.createTaskGroup();
    sw::TaskHandle      root            = manager.emplaceTask( "DeepNestedWait", SW_DELEGATE_LAMBDA( sw::TaskDelegate, [pTestState]()
    { pTestState->runLevel( 0 ); } ) );
    rootGroup.addTask( root );
    root.submit();
    manager.waitTaskGroup( rootGroup, "TaskManagerTest" );

    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( DeepNestedWaitTestState::kDepth, testState._ranCount.load() );
    SW_EXPECT_TRUE( testState._maxBodyDepth.load() <= sw::TaskSubsystem::kMaxHelpDepth + 1 );
    manager.shutdown();
}

/**
 * @brief 초기화 · 종료가 도는 동안 다른 스레드가 메인 스레드 여부를 물어도 된다 - 다른 스레드는 메인이 아니다
 * @details 종료 중 로더 · IO 스레드가 `isMainThread` · `emplaceTask` 로 초기화 표시와 메인 스레드 ID 를 읽는 모양이다. 둘이 원자가 아니면 경합 감지기가 잡는다.
 *          `emplaceTask` 는 멈춘 매니저에서 경고를 남기므로 같은 칸을 읽는 `isMainThread` 로 본다.
 */
SW_TEST_CASE( TaskManagerTest, OtherThreadMayQueryWhileInitializeAndShutdownRun )
{
    sw::TaskSubsystem manager;
    sw::atomic<bool>  bStop{ false };
    sw::atomic<bool>  bSawMain{ false };
    sw::thread        queryThread( sw::ThreadTestAccess::getKey(), "TestWorker", [&manager, &bStop, &bSawMain]()
    {
        while ( bStop.load( std::memory_order_acquire ) == false )
        {
            if ( manager.isMainThread() )
                bSawMain.store( true, std::memory_order_relaxed );
        }
    } );
    for ( int32 round = 0; round < 20; ++round )
    {
        SW_REQUIRE_TRUE( manager.initialize( 2 ) );
        SW_EXPECT_TRUE( manager.isMainThread() );
        manager.shutdown();
    }
    bStop.store( true, std::memory_order_release );
    queryThread.join();
    SW_EXPECT_FALSE( bSawMain.load() );
}

/**
 * @brief 한 future 에 후속을 둘 걸면 둘 다 돈다 - 뒤에 건 후속이 앞의 것을 덮어 앞 결과 future 가 영영 끝나지 않는 일이 없다
 */
SW_TEST_CASE( TaskManagerTest, FutureRunsEveryContinuationAttachedBeforeReady )
{
    sw::TaskPromise<int32>                  promise;
    const sw::TaskFuture<int32>             future = promise.getFuture();
    const sw::TaskFuture<int32>             first  = future.then( []( const int32& value )
    { return value + 1; } );
    const sw::TaskFuture<int32>             second = future.then( []( const int32& value )
    { return value * 10; } );
    const sw::TaskFuture<sw::vector<int32>> all    = sw::TaskFutureTestAccess::whenAll( sw::vector<sw::TaskFuture<int32>>{ future } );
    promise.setValue( 4 );
    SW_REQUIRE_TRUE( first.isReady() );
    SW_REQUIRE_TRUE( second.isReady() );
    SW_REQUIRE_TRUE( all.isReady() );
    SW_EXPECT_EQUAL( 5, first.get() );
    SW_EXPECT_EQUAL( 40, second.get() );
    SW_EXPECT_EQUAL( 4, all.get()[0] );
}

/**
 * @brief 값을 넣지 않은 채 마지막 약속 핸들이 사라지면 그 future 는 버려진 것으로 끝난다 — 기다림이 돌아오고 준비됨은 거짓으로 남는다(감사 AF)
 * @details 예전에는 `wait` 가 영영 돌아오지 않았다. 버려진 future 에 건 후속은 불리지 않고 그 결과 future(`then` · `whenAll`)도 버려진다.
 */
SW_TEST_CASE( TaskManagerTest, PromiseDestroyedWithoutAValueEndsItsFutures )
{
    sw::TaskFuture<int32>             future;
    sw::TaskFuture<int32>             chained;
    sw::TaskFuture<sw::vector<int32>> all;
    int32                             continuationCallCount = 0;
    {
        sw::TaskPromise<int32> promise;
        future  = promise.getFuture();
        chained = future.then( [&continuationCallCount]( const int32& value )
        {
            ++continuationCallCount;
            return value + 1;
        } );
        all     = sw::TaskFutureTestAccess::whenAll( sw::vector<sw::TaskFuture<int32>>{ future } );
    }
    future.wait();
    chained.wait();
    all.wait();
    SW_EXPECT_FALSE( future.isReady() );
    SW_EXPECT_FALSE( chained.isReady() );
    SW_EXPECT_FALSE( all.isReady() );
    SW_EXPECT_FALSE( future.waitFor( sw::Duration::fromSeconds( 30 ) ) ); // 버려진 future 는 시한을 쓰지 않고 바로 false 다
    SW_EXPECT_EQUAL( 0, continuationCallCount );

    // 버려진 뒤에 건 후속도 불리지 않고 그 future 도 버려진다
    const sw::TaskFuture<int32> late = future.then( [&continuationCallCount]( const int32& value )
    {
        ++continuationCallCount;
        return value;
    } );
    late.wait();
    SW_EXPECT_FALSE( late.isReady() );
    SW_EXPECT_EQUAL( 0, continuationCallCount );
}

/**
 * @brief 약속은 복사해도 같은 약속이다 — 사본이 하나라도 남아 있으면 버려지지 않고, 남은 사본으로 값을 넣으면 future 가 준비된다
 */
SW_TEST_CASE( TaskManagerTest, PromiseCopyKeepsTheFuturePendingUntilTheLastHandle )
{
    sw::TaskFuture<int32>  future;
    sw::TaskPromise<int32> kept;
    {
        sw::TaskPromise<int32> original;
        future = original.getFuture();
        kept   = original;
    }
    SW_EXPECT_FALSE( future.isReady() );
    kept.setValue( 9 );
    SW_REQUIRE_TRUE( future.isReady() );
    SW_EXPECT_EQUAL( 9, future.get() );

    // 값을 넣은 뒤에 마지막 핸들이 사라져도 준비된 future 는 그대로다
    sw::TaskFuture<int32> filled;
    {
        sw::TaskPromise<int32> promise;
        filled = promise.getFuture();
        promise.setValue( 3 );
    }
    SW_REQUIRE_TRUE( filled.isReady() );
    SW_EXPECT_EQUAL( 3, filled.get() );
}

/**
 * @brief 본문에서 자식을 만드는 사슬이 10 만 겹이어도 맨 끝 자식의 완료가 스택을 넘치지 않고 조상을 모두 끝낸다(감사 X)
 * @details 완료 처리가 부모로 재귀하던 때는 사슬 깊이만큼 스택이 쌓였다. 이어 실행(`executeTask`)처럼 루프로 올라간다.
 */
SW_TEST_CASE( TaskManagerTest, DeepChildChainCompletesWithoutRecursingPerAncestor )
{
    sw::TaskSubsystem manager;
    SW_REQUIRE_TRUE( manager.initialize( kWorkerCount ) );

    DeepChildChainTestState testState;
    testState._pManager = &manager;
    sw::TaskHandle root = manager.emplaceTask( "DeepChildChain", SW_DELEGATE_METHOD( sw::TaskDelegate, &DeepChildChainTestState::runLink, &testState ) );
    root.submit();
    manager.waitAll( "TaskManagerTest" );
    SW_EXPECT_EQUAL( DeepChildChainTestState::kDepth, testState._ranCount.load() );
    SW_EXPECT_EQUAL( 0u, manager.getActiveTaskCount() );
    SW_EXPECT_TRUE( root.isCompleted() );
    manager.shutdown();
}

/**
 * @brief 크기가 같은 다른 타입으로 값을 읽으면 nullptr 이다 - `int32` 를 `float32` 로 읽어 비트를 다른 뜻으로 쓰지 않는다
 */
SW_TEST_CASE( TaskManagerTest, TaskValueRejectsSameSizedOtherType )
{
    const sw::TaskValue value{ int32{ 7 } };
    SW_REQUIRE_NOT_NULL( value.getPointer<int32>() );
    SW_EXPECT_EQUAL( 7, *value.getPointer<int32>() );
    SW_EXPECT_TRUE( value.getPointer<float32>() == nullptr );
    SW_EXPECT_TRUE( value.getPointer<uint32>() == nullptr );
}

SW_TEST_FILE_END()

#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/Queue/LockedSwapQueue.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/SpinLock.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Concurrency/ThreadName.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/vector.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestConcurrencyPrimitives )

using namespace sw;

namespace
{
    /** @brief 잠금 분석이 따라가지 못하는 시도(쥔 채 다시 시도, 결과를 값으로 보기)를 분석 밖에서 합니다. */
    struct SpinLockTestUtil
    {
        static bool tryLock( SpinLock& lock ) SW_NO_THREAD_SAFETY_ANALYSIS { return lock.try_lock(); }
        static void unlock( SpinLock& lock ) SW_NO_THREAD_SAFETY_ANALYSIS { lock.unlock(); }
    };
} // namespace

// ---------------------------------------------------------------------- 정지 신호

SW_TEST_CASE( StopTokenTest, DefaultTokenIsNeverStopped )
{
    const StopToken token;
    SW_EXPECT_FALSE( token.isStopRequested() );
}

SW_TEST_CASE( StopTokenTest, RequestReachesTokensAndOutlivesTheSource )
{
    StopToken token;
    {
        StopSource source;
        token = source.getToken();
        SW_EXPECT_FALSE( token.isStopRequested() );
        SW_EXPECT_FALSE( source.isStopRequested() );
        source.requestStop();
        SW_EXPECT_TRUE( source.isStopRequested() );
    }
    SW_EXPECT_TRUE( token.isStopRequested() ); // 원천이 사라져도 읽을 수 있다
}

SW_TEST_CASE( StopTokenTest, MovedFromSourceDoesNothing )
{
    StopSource source;
    StopSource moved = std::move( source );
    source.requestStop(); // NOLINT: 옮겨진 원천이 멈추지 않는지가 이 테스트다
    SW_EXPECT_FALSE( source.isStopRequested() );
    SW_EXPECT_FALSE( source.getToken().isStopRequested() );
    SW_EXPECT_FALSE( moved.isStopRequested() );
}

// ---------------------------------------------------------------------- 한 번 정하는 칸

SW_TEST_CASE( OnceInitTest, HoldsAValueUntilReset )
{
    OnceInit<int32> slot;
    SW_EXPECT_FALSE( slot.isSet() );
    SW_EXPECT_EQUAL( 0, slot.get() );
    slot.set( 7 );
    SW_EXPECT_TRUE( slot.isSet() );
    SW_EXPECT_EQUAL( 7, slot.get() );
    slot.reset();
    SW_EXPECT_FALSE( slot.isSet() );
    SW_EXPECT_EQUAL( 0, slot.get() );
    slot.set( 9 ); // 비운 뒤에는 다시 정할 수 있다
    SW_EXPECT_EQUAL( 9, slot.get() );
}

SW_TEST_CASE( OnceInitTest, ArrowReachesTheObjectThroughAnyPointerKind )
{
    struct Config
    {
        int32 _value{ 3 };
    };
    OnceInit<Config> byValue;
    byValue.set( Config{ 4 } );
    SW_EXPECT_EQUAL( 4, byValue->_value );

    Config            target{ 5 };
    OnceInit<Config*> byPointer;
    byPointer.set( &target );
    SW_EXPECT_EQUAL( 5, byPointer->_value );

    OnceInit<std::unique_ptr<Config>> byUnique;
    byUnique.set( std::make_unique<Config>( Config{ 6 } ) );
    SW_EXPECT_EQUAL( 6, byUnique->_value );

    OnceInit<std::shared_ptr<Config>> byShared;
    byShared.set( std::make_shared<Config>( Config{ 8 } ) );
    SW_EXPECT_EQUAL( 8, byShared->_value );
}

// ---------------------------------------------------------------------- 쌓고 통째로 가져가는 큐

SW_TEST_CASE( LockedSwapQueueTest, TakeAllReturnsInOrderAndEmptiesTheQueue )
{
    LockedSwapQueue<int32> queue;
    vector<int32>          listTaken;
    SW_EXPECT_TRUE( queue.isEmpty() );
    SW_EXPECT_FALSE( queue.takeAll( listTaken ) );

    queue.push( 1 );
    const int32 two = 2;
    queue.push( two );
    queue.pushRange( { 3, 4 } );
    SW_EXPECT_FALSE( queue.isEmpty() );
    SW_REQUIRE_TRUE( queue.takeAll( listTaken ) );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listTaken.size() );
    SW_EXPECT_EQUAL( 1, listTaken[0] );
    SW_EXPECT_EQUAL( 4, listTaken[3] );
    SW_EXPECT_TRUE( queue.isEmpty() );
}

// 가져간 저장소를 비워 다시 넘기면 번갈아 돌아 다시 할당하지 않는다.
SW_TEST_CASE( LockedSwapQueueTest, DrainedStorageIsReused )
{
    LockedSwapQueue<int32> queue;
    queue.reserve( 16 );
    vector<int32> listTaken;
    queue.push( 1 );
    SW_REQUIRE_TRUE( queue.takeAll( listTaken ) );
    const size_t capacity = listTaken.capacity();
    SW_EXPECT_TRUE( capacity >= 16u );
    listTaken.clear();
    queue.push( 2 );
    SW_REQUIRE_TRUE( queue.takeAll( listTaken ) );
    listTaken.clear();
    queue.push( 3 );
    SW_REQUIRE_TRUE( queue.takeAll( listTaken ) );
    SW_EXPECT_EQUAL( capacity, listTaken.capacity() );
}

SW_TEST_CASE( LockedSwapQueueTest, ClearDropsWhatIsPending )
{
    LockedSwapQueue<int32> queue;
    queue.push( 1 );
    queue.clear();
    SW_EXPECT_TRUE( queue.isEmpty() );
}

// 믿을 수 없는 쪽(네트워크)이 쌓는 큐는 용량에서 멈추고, 가져간 뒤에는 다시 받는다. 쌓인 대상의 갱신은 용량을 쓰지 않는다.
SW_TEST_CASE( BoundedLockedSwapQueueTest, PushStopsAtTheCapacity )
{
    BoundedLockedSwapQueue<int32> queue{ 2 };
    SW_EXPECT_EQUAL( size_t{ 2 }, queue.getCapacity() );
    SW_EXPECT_TRUE( queue.push( 1 ) );
    const int32 two = 2;
    SW_EXPECT_TRUE( queue.push( two ) );
    SW_EXPECT_FALSE( queue.push( 3 ) );
    SW_EXPECT_TRUE( queue.pushOrAssign( 20, []( int32 pending )
    { return pending == 2; } ) );
    SW_EXPECT_FALSE( queue.pushOrAssign( 5, []( int32 pending )
    { return pending == 5; } ) );
    vector<int32> listTaken;
    SW_REQUIRE_TRUE( queue.takeAll( listTaken ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listTaken.size() );
    SW_EXPECT_EQUAL( 20, listTaken[1] );
    SW_EXPECT_TRUE( queue.push( 4 ) );
}

// ---------------------------------------------------------------------- 잠금

SW_TEST_CASE( SpinLockTest, TryLockFailsWhileHeld )
{
    SpinLock lock;
    SW_EXPECT_FALSE( lock.isLocked() );
    SW_REQUIRE_TRUE( SpinLockTestUtil::tryLock( lock ) );
    SW_EXPECT_TRUE( lock.isLocked() );
    SW_EXPECT_FALSE( SpinLockTestUtil::tryLock( lock ) );
    SpinLockTestUtil::unlock( lock );
    SW_EXPECT_FALSE( lock.isLocked() );
}

SW_TEST_CASE( SpinLockTest, ProtectsACounterUnderContention )
{
    constexpr int32 kThreadCount = 4;
    constexpr int32 kAddCount    = 20000;
    SpinLock        lock;
    int32           counter = 0;
    {
        vector<thread> listThread;
        for ( int32 index = 0; index < kThreadCount; ++index )
        {
            listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&lock, &counter]
            {
                for ( int32 add = 0; add < kAddCount; ++add )
                {
                    ScopedLock<SpinLock> guard{ lock };
                    ++counter;
                }
            } );
        }
    }
    SW_EXPECT_EQUAL( kThreadCount * kAddCount, counter );
}

// 쥔 채 오래 머물면 기다리는 쪽은 스핀 예산(`SpinLock::kSpinLimit`)을 넘겨 잠든다. 풀 때 잠든 대기자가 차례로 모두 깨어나야 한다 —
// 깨어난 쪽이 "잠든 대기자 있음" 상태를 이어받지 않으면 나머지가 영영 잠들어 이 테스트가 끝나지 않는다.
SW_TEST_CASE( SpinLockTest, SleepingWaitersAllWakeAfterALongHold )
{
    constexpr int32 kWaiterCount = 8;
    SpinLock        lock;
    atomic<int32>   acquiredCount{ 0 };
    SW_REQUIRE_TRUE( SpinLockTestUtil::tryLock( lock ) );
    {
        vector<thread> listThread;
        for ( int32 index = 0; index < kWaiterCount; ++index )
        {
            listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&lock, &acquiredCount]
            {
                ScopedLock<SpinLock> guard{ lock };
                acquiredCount.fetch_add( 1, std::memory_order_relaxed );
            } );
        }
#if defined( SW_DO_CHECKS )
        // 대기자 모두가 잠든 뒤에 푼다. 지면 `EXPECT` 라 잠금은 풀고 스레드를 거둔다. 검사를 끈 구성은 수가 없어 바로 푼다(깨움 순서만 덜 본다).
        SW_EXPECT_TRUE( test::waitUntil( [&lock]()
        { return lock.getSleepingWaiterCount() == static_cast<uint32>( kWaiterCount ); } ) );
#endif
        SW_EXPECT_EQUAL( 0, acquiredCount.load( std::memory_order_relaxed ) );
        SW_EXPECT_TRUE( lock.isLocked() );
        SpinLockTestUtil::unlock( lock );
    }
    SW_EXPECT_EQUAL( kWaiterCount, acquiredCount.load( std::memory_order_relaxed ) );
    SW_EXPECT_FALSE( lock.isLocked() );
}

// 감사 C-5 의 모양: 구간 안에서 힙 할당(벡터 성장)과 양보가 돈다. 상호 배제가 깨지지 않고 넣은 수가 모두 남아야 한다.
// 스레드 수는 코어 수와 무관하게 고정한다. 쥔 채 양보하므로 코어가 남아도 기다리는 쪽이 스핀 예산을 넘겨 잠드는 길을 탄다. 코어 수 × 4 로 두면
// 16 코어에서 64 스레드 × 2000 구간이 되고, 병렬 ctest 가 코어를 나눠 쓰는 묶음 검증의 ASan 에서 30 초 시한을 넘겼다.
SW_TEST_CASE( SpinLockTest, OversubscribedSectionsWithHeapAllocationStayExclusive )
{
    constexpr int32 kThreadCount = 16;
    constexpr int32 kAddCount    = 500;
    constexpr int32 kYieldEvery  = 64;
    SpinLock        lock;
    vector<int32>   listValue;
    atomic<int32>   insideCount{ 0 };
    atomic<int32>   overlapCount{ 0 };
    {
        vector<thread> listThread;
        for ( int32 index = 0; index < kThreadCount; ++index )
        {
            listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&lock, &listValue, &insideCount, &overlapCount, index]
            {
                for ( int32 add = 0; add < kAddCount; ++add )
                {
                    ScopedLock<SpinLock> guard{ lock };
                    if ( insideCount.fetch_add( 1, std::memory_order_relaxed ) != 0 )
                        overlapCount.fetch_add( 1, std::memory_order_relaxed );
                    listValue.push_back( index );
                    if ( add % kYieldEvery == 0 )
                        ThreadUtil::yield(); // 쥔 채 양보해 다른 스레드가 스핀 예산을 넘기고 잠드는 길을 탄다
                    insideCount.fetch_sub( 1, std::memory_order_relaxed );
                }
            } );
        }
    }
    SW_EXPECT_EQUAL( 0, overlapCount.load( std::memory_order_relaxed ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( kThreadCount ) * kAddCount, listValue.size() );
    SW_EXPECT_FALSE( lock.isLocked() );
}

SW_TEST_CASE( ScopedLockTest, UniqueLockFollowsLockAndUnlock )
{
    SpinLock lock;
    {
        UniqueLock<SpinLock> guard{ lock };
        SW_EXPECT_TRUE( lock.isLocked() );
        guard.unlock();
        SW_EXPECT_FALSE( lock.isLocked() );
        guard.lock();
        SW_EXPECT_TRUE( lock.isLocked() );
    }
    SW_EXPECT_FALSE( lock.isLocked() );
}

SW_TEST_CASE( ScopedLockTest, DeferredUniqueLockReleasesOnlyWhatItHolds )
{
    SpinLock lock;
    {
        UniqueLock<SpinLock> guard{ lock, std::defer_lock };
        SW_EXPECT_FALSE( lock.isLocked() );
        SW_EXPECT_TRUE( guard.try_lock() );
    }
    SW_EXPECT_FALSE( lock.isLocked() );

    SW_REQUIRE_TRUE( SpinLockTestUtil::tryLock( lock ) ); // 남이 쥔 잠금
    {
        UniqueLock<SpinLock> guard{ lock, std::defer_lock };
        SW_EXPECT_FALSE( guard.try_lock() );
    }
    SW_EXPECT_TRUE( lock.isLocked() ); // 쥐지 못한 가드는 풀지 않는다
    SpinLockTestUtil::unlock( lock );
}

SW_TEST_CASE( ScopedLockTest, PairHoldsBoth )
{
    SpinLock first;
    SpinLock second;
    {
        ScopedLockPair<SpinLock> guard{ first, second };
        SW_EXPECT_TRUE( first.isLocked() );
        SW_EXPECT_TRUE( second.isLocked() );
    }
    SW_EXPECT_FALSE( first.isLocked() );
    SW_EXPECT_FALSE( second.isLocked() );
}

// 쥔 잠금 수는 Debug 만 센다. 로거가 0 을 단언하는 잎 잠금 규칙의 근거다.
SW_TEST_CASE( MutexTest, HeldLockDepthFollowsEveryKindOfLock )
{
    mutex            plain;
    shared_mutex     shared;
    constexpr uint32 kOne = build::kDoChecks ? 1u : 0u;
    const uint32     base = mutex::getHeldLockDepth();
    {
        ScopedLock<mutex> guard{ plain };
        SW_EXPECT_EQUAL( base + kOne, mutex::getHeldLockDepth() );
        {
            ScopedSharedLock<shared_mutex> sharedGuard{ shared };
            SW_EXPECT_EQUAL( base + kOne * 2, mutex::getHeldLockDepth() );
        }
        {
            const ScopedLeafLockExemption exemption;
            SW_EXPECT_EQUAL( 0u, mutex::getHeldLockDepth() );
        }
        SW_EXPECT_EQUAL( base + kOne, mutex::getHeldLockDepth() );
    }
    {
        ScopedLock<shared_mutex> exclusive{ shared };
        SW_EXPECT_EQUAL( base + kOne, mutex::getHeldLockDepth() );
    }
    SW_EXPECT_EQUAL( base, mutex::getHeldLockDepth() );
}

#if defined( SW_DO_CHECKS )
// 테스트 실행 파일이 세운 재진입 가드를 Engine 이미지의 `getHeldLockDepth` 가 본다. 표시가 이미지마다 따로면 훅 안의 잠금 수가 0 이 아니다.
SW_TEST_CASE( MutexTest, ReentryGuardIsSharedAcrossImages )
{
    mutex             plain;
    ScopedLock<mutex> guard{ plain };
    SW_REQUIRE_TRUE( mutex::getHeldLockDepth() > 0u );
    {
        const ScopedMutexHookReentry outer;
        SW_EXPECT_TRUE( static_cast<bool>( outer ) );
        SW_EXPECT_TRUE( ScopedMutexHookReentry::isInHook() );
        SW_EXPECT_EQUAL( 0u, mutex::getHeldLockDepth() );
        const ScopedMutexHookReentry inner;
        SW_EXPECT_FALSE( static_cast<bool>( inner ) ); // 바깥 가드가 섰다. 관찰자를 다시 부르지 않는다
    }
    SW_EXPECT_FALSE( ScopedMutexHookReentry::isInHook() );
    SW_EXPECT_TRUE( mutex::getHeldLockDepth() > 0u );
}

namespace
{
    /** @brief 같은 스레드의 재잠금을 일부러 만든다. 잠금 분석(-Wthread-safety)은 이 모양을 컴파일 때 막으므로 분석 밖에서 부른다. */
    struct ReentryTestUtil
    {
        static bool tryExclusive( mutex& lock ) SW_NO_THREAD_SAFETY_ANALYSIS { return lock.try_lock(); }
        static bool tryExclusive( shared_mutex& lock ) SW_NO_THREAD_SAFETY_ANALYSIS { return lock.try_lock(); }
        static bool tryShared( shared_mutex& lock ) SW_NO_THREAD_SAFETY_ANALYSIS { return lock.try_lock_shared(); }
        static void unlock( mutex& lock ) SW_NO_THREAD_SAFETY_ANALYSIS { lock.unlock(); }

        /** @brief @p scenario 대로 쥔 채 다시 잠근다. 검사가 멈추지 않으면 제 자신을 기다리거나 끝까지 와서 진다. */
        static void runScenario( const string& scenario ) SW_NO_THREAD_SAFETY_ANALYSIS
        {
            mutex        plain;
            shared_mutex shared;
            SpinLock     spin;
            if ( scenario == "mutex" )
            {
                plain.lock();
                plain.lock();
            }
            else if ( scenario == "exclusive-exclusive" )
            {
                shared.lock();
                shared.lock();
            }
            else if ( scenario == "exclusive-shared" )
            {
                shared.lock();
                shared.lock_shared();
            }
            else if ( scenario == "shared-exclusive" )
            {
                shared.lock_shared();
                shared.lock();
            }
            else if ( scenario == "shared-shared" )
            {
                shared.lock_shared();
                shared.lock_shared();
            }
            else if ( scenario == "spinlock" )
            {
                spin.lock();
                spin.lock();
            }
            else if ( scenario == "unlock-not-held" )
            {
                plain.unlock();
            }
        }
    };
} // namespace

/** @brief 쥔 스레드의 시도 잠그기는 시도하지 않고 false 다 — 크래시 경로의 `writeWithoutWaiting` 이 쥐었을지 모르는 잠금을 시도로 잡는다. 쥔 목록도 그대로다. */
SW_TEST_CASE( MutexTest, TryLockByTheHolderFailsWithoutStopping )
{
    mutex        plain;
    shared_mutex shared;
    const uint32 base = mutex::getHeldLockDepth();
    {
        ScopedLock<mutex> guard{ plain };
        SW_EXPECT_FALSE( ReentryTestUtil::tryExclusive( plain ) );
        SW_EXPECT_EQUAL( base + 1u, mutex::getHeldLockDepth() );
    }
    {
        ScopedLock<shared_mutex> guard{ shared };
        SW_EXPECT_FALSE( ReentryTestUtil::tryExclusive( shared ) );
        SW_EXPECT_FALSE( ReentryTestUtil::tryShared( shared ) );
    }
    {
        ScopedSharedLock<shared_mutex> guard{ shared };
        SW_EXPECT_FALSE( ReentryTestUtil::tryExclusive( shared ) );
        SW_EXPECT_FALSE( ReentryTestUtil::tryShared( shared ) );
        SW_EXPECT_EQUAL( base + 1u, mutex::getHeldLockDepth() );
    }
    SW_EXPECT_EQUAL( base, mutex::getHeldLockDepth() );
    SW_REQUIRE_TRUE( ReentryTestUtil::tryExclusive( plain ) ); // 풀린 뒤에는 얻는다
    ReentryTestUtil::unlock( plain );
}

/** @brief 잡은 차례와 다르게 풀어도 쥔 목록이 맞다(`ScopedLockPair` · `UniqueLock::unlock` 이 그렇게 푼다). 푼 잠금은 다시 잡을 수 있다. */
SW_TEST_CASE( MutexTest, OutOfOrderReleaseKeepsTheHeldList )
{
    mutex        first;
    mutex        second;
    shared_mutex third;
    const uint32 base = mutex::getHeldLockDepth();
    {
        UniqueLock<mutex>              firstGuard{ first };
        ScopedLock<mutex>              secondGuard{ second };
        ScopedSharedLock<shared_mutex> thirdGuard{ third };
        firstGuard.unlock(); // 맨 먼저 잡은 것을 먼저 푼다
        SW_EXPECT_EQUAL( base + 2u, mutex::getHeldLockDepth() );
        firstGuard.lock();
        SW_EXPECT_EQUAL( base + 3u, mutex::getHeldLockDepth() );
    }
    SW_EXPECT_EQUAL( base, mutex::getHeldLockDepth() );
}

/** @brief 자식 역할: 인자의 방식대로 쥔 채 다시 잠근다. 멈춰야 하며 여기 끝까지 오면 진다. */
SW_TEST_CHILD_ROLE( MutexTest, ReentryChild )
{
    ReentryTestUtil::runScenario( test::getChildRoleArgument() );
    SW_EXPECT_TRUE( false ); // 여기까지 오면 멈추지 않은 것이다
}

/**
 * @brief 같은 스레드의 재잠금(mutex 재귀, 쓰기 중 쓰기 · 공유, 공유 중 쓰기 · 공유, SpinLock 재귀)과 쥐지 않은 풀기는 교착 검출기를 켜지 않아도 그 자리에서 이유를 남기고 멈춘다.
 * @details 기동 중 `TypeRegistry::registerClass` 가 쓰기 잠금을 쥔 채 같은 `shared_mutex` 의 공유 조회로 들어가 교착했다. 검출기는 `-deadlock-detection` 실행에서만 돌고 공유 잠금을 보지 않아 잡지 못했다.
 */
SW_TEST_CASE( MutexTest, ReentryOnTheSameThreadStops, ._tags = "slow", ._timeout = Duration::fromSeconds( 900 ) )
{
    struct Expectation
    {
        const utf8* _pScenario;
        const utf8* _pMessage;
    };
    constexpr Expectation kArrExpectation[] = {
        {              "mutex", "is locked again by the thread that holds it (held exclusive, requested exclusive)"},
        {"exclusive-exclusive", "is locked again by the thread that holds it (held exclusive, requested exclusive)"},
        {   "exclusive-shared",    "is locked again by the thread that holds it (held exclusive, requested shared)"},
        {   "shared-exclusive",    "is locked again by the thread that holds it (held shared, requested exclusive)"},
        {      "shared-shared",       "is locked again by the thread that holds it (held shared, requested shared)"},
        {           "spinlock",                                                                          "SpinLock"},
        {    "unlock-not-held",                         "by a thread that does not hold it that way (held nothing)"},
    };
    for ( const Expectation& expectation : kArrExpectation )
    {
        const test::ChildRunResult child = test::runChildRole( "MutexTest.ReentryChild", expectation._pScenario, Duration::fromSeconds( 120 ) );
        SW_EXPECT_FALSE_MSG( child._bTimedOut, child.getOutputTail() );
        SW_EXPECT_TRUE_MSG( child._exitCode.has_value() && *child._exitCode != 0, child.getOutputTail() );
        SW_EXPECT_TRUE_MSG( StringUtil::contains( child._output, expectation._pMessage ), child.getOutputTail() );
    }
}
#endif

// 공유끼리는 함께 쥐고, 독점은 혼자 쥔다. 시도는 다른 스레드에서 한다(같은 스레드의 재잠금은 정의되지 않았다).
SW_TEST_CASE( MutexTest, SharedLocksCoexistExclusiveDoesNot )
{
    shared_mutex lock;
    atomic<bool> bSharedWhileShared{ false };
    atomic<bool> bExclusiveWhileShared{ true };
    atomic<bool> bSharedWhileExclusive{ true };
    {
        ScopedSharedLock<shared_mutex> guard{ lock };
        thread                         other{ ThreadTestAccess::getKey(), "TestWorker", [&]
        {
            const bool bShared = lock.try_lock_shared();
            bSharedWhileShared.store( bShared );
            if ( bShared )
                lock.unlock_shared();
            const bool bExclusive = lock.try_lock();
            bExclusiveWhileShared.store( bExclusive );
            if ( bExclusive )
                lock.unlock();
        } };
        other.join();
    }
    {
        ScopedLock<shared_mutex> guard{ lock };
        thread                   other{ ThreadTestAccess::getKey(), "TestWorker", [&]
        {
            const bool bShared = lock.try_lock_shared();
            bSharedWhileExclusive.store( bShared );
            if ( bShared )
                lock.unlock_shared();
        } };
        other.join();
    }
    SW_EXPECT_TRUE( bSharedWhileShared.load() );
    SW_EXPECT_FALSE( bExclusiveWhileShared.load() );
    SW_EXPECT_FALSE( bSharedWhileExclusive.load() );
}

// ---------------------------------------------------------------------- 퓨텍스

SW_TEST_CASE( FutexTest, ReturnsAtOnceWhenTheValueDiffers )
{
    atomic<uint32> word{ 1 };
    Futex::wait( word, 0 ); // 멈추면 테스트가 끝나지 않는다
    SW_EXPECT_TRUE( Futex::waitFor( word, 0, 10000 ) );
}

SW_TEST_CASE( FutexTest, WaitForTimesOutWhenNothingChanges )
{
    atomic<uint32> word{ 0 };
    bool           bTimedOut = false;
    // 이유 없이 깨어날 수 있으므로 몇 번 시도한다.
    for ( int32 attempt = 0; attempt < 5 && bTimedOut == false; ++attempt )
    {
        bTimedOut = Futex::waitFor( word, 0, 5 ) == false;
    }
    SW_EXPECT_TRUE( bTimedOut );
    Futex::wakeOne( word ); // 잠든 스레드가 없어도 괜찮다
    Futex::wakeAll( word );
}

SW_TEST_CASE( FutexTest, WakeAllReleasesEveryWaiter )
{
    constexpr uint32 kWaiterCount = 4;
    atomic<uint32>   word{ 0 };
    atomic<uint32>   arrived{ 0 };
    atomic<uint32>   released{ 0 };
    {
        vector<thread> listWaiter;
        for ( uint32 index = 0; index < kWaiterCount; ++index )
        {
            listWaiter.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&]
            {
                arrived.fetch_add( 1 );
                while ( word.load() == 0 ) // 약속대로 조건을 다시 확인한다
                {
                    Futex::wait( word, 0 );
                }
                released.fetch_add( 1 );
            } );
        }
        while ( arrived.load() < kWaiterCount )
        {
            ThreadUtil::yield();
        }
        word.store( 1 ); // 깨우는 쪽은 값을 먼저 바꾼다
        Futex::wakeAll( word );
    }
    SW_EXPECT_EQUAL( kWaiterCount, released.load() );
}

// ---------------------------------------------------------------------- 사건 수 · 스레드 역할

/**
 * @brief [EventCountTest] 대기자 여덟이 "준비 → 조건 확인 → 대기" 를 도는 사이에 알림이 끼어도 모두 바로 깨어난다
 * @details 수를 올린 뒤 조건을 보는 대기자와, 조건을 바꾼 뒤 수를 보는 `notifyAll` 이 짝을 이룬다. 한쪽 차례가 뒤집히면 알림을 놓친 대기자가
 *          대기 시한(1 분)을 다 채우고서야 깨어난다 — 그래서 모든 판이 그 시한보다 일찍 끝나는지 본다. 틈이 좁아 여러 판을 돌린다. 시한은 부하가 걸린 기계의 스레드 생성 시간과 헷갈리지 않을 만큼 길다.
 */
SW_TEST_CASE( EventCountTest, EveryWaiterWakesWhenNotifyRacesThePrepare )
{
    constexpr uint32           kWaiterCount    = 8;
    constexpr int32            kRoundCount     = 50;
    constexpr uint32           kWaitLimitMilli = 60000;
    uint32                     releasedTotal   = 0;
    const MonotonicNanoseconds begin           = MonotonicClock::now();
    for ( int32 round = 0; round < kRoundCount; ++round )
    {
        EventCount     event;
        atomic<bool>   bReady{ false };
        atomic<uint32> arrived{ 0 };
        atomic<uint32> released{ 0 };
        {
            vector<thread> listWaiter;
            for ( uint32 index = 0; index < kWaiterCount; ++index )
            {
                listWaiter.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&]
                {
                    arrived.fetch_add( 1 );
                    while ( bReady.load() == false )
                    {
                        const uint32 epoch = event.prepareWait();
                        if ( bReady.load() )
                        {
                            event.cancelWait();
                            break;
                        }
                        event.commitWait( epoch, kWaitLimitMilli );
                    }
                    released.fetch_add( 1 );
                } );
            }
            while ( arrived.load() < kWaiterCount )
            {
                ThreadUtil::yield();
            }
            bReady.store( true ); // 알리는 쪽은 조건을 먼저 바꾼다
            event.notifyAll();
        }
        releasedTotal += released.load();
    }
    SW_EXPECT_EQUAL( kWaiterCount * static_cast<uint32>( kRoundCount ), releasedTotal );
    SW_EXPECT_TRUE( MonotonicClock::now() - begin < Duration::fromMilliseconds( kWaitLimitMilli ) );
}

/** @brief [EventCountTest] 준비한 대기자가 있으면 알림이 세대를 올려 `commitWait` 가 잠들지 않고, 취소한 대기는 대기자 수를 되돌려 다음 알림이 세대를 올리지 않는다 */
SW_TEST_CASE( EventCountTest, NotifyBumpsTheEpochOnlyWhileSomeoneWaits )
{
    EventCount   event;
    const uint32 first = event.prepareWait();
    event.notifyAll();
    event.commitWait( first, 0 ); // 세대가 달라 바로 돌아온다 — 알림을 놓치면 무제한 대기라 테스트가 끝나지 않는다

    const uint32 second = event.prepareWait();
    SW_EXPECT_TRUE( second != first );
    event.cancelWait();
    event.notifyAll(); // 대기자가 없다
    const uint32 third = event.prepareWait();
    SW_EXPECT_EQUAL( second, third );
    event.cancelWait();
}

/** @brief [ThreadRoleTest] 빌린 범위 안에서는 빌린 스레드가 역할의 소유자이고, 범위가 끝나면 원래 소유자로 돌아가 빌렸던 스레드의 진입이 다시 단언이다(검사 구성) */
SW_TEST_CASE( ThreadRoleTest, BorrowedRoleReturnsToItsOwnerAfterTheScope )
{
    thread::id ownerThread{};
    {
        thread owner( ThreadTestAccess::getKey(), "TestWorker", [&ownerThread]
        { ownerThread = ThreadUtil::getCurrentThreadID(); } );
    } // 소멸자가 합류한다
    ThreadRole role;
    role.attachToThread( ownerThread ); // 이 스레드는 소유자가 아니다
    {
        const ScopedThreadRoleBorrow    borrow{ role };
        const test::ScopedAssertCapture capture;
        role.assertHeld();
        SW_EXPECT_EQUAL( 0u, capture.getCount() );
    }
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
    {
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
        const test::ScopedAssertCapture capture;
        role.assertHeld();
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
    }
    role.detach();
    const test::ScopedAssertCapture capture;
    role.assertHeld(); // 놓은 역할은 스레드를 확인하지 않는다
    SW_EXPECT_EQUAL( 0u, capture.getCount() );
}

// ---------------------------------------------------------------------- 스레드 이름 · 프로세서 수

SW_TEST_CASE( ThreadNameTest, NameIsReadBackOnTheSameThread )
{
    atomic<bool> bConstructorName{ false };
    atomic<bool> bAfter{ false };
    atomic<bool> bMatches{ false };
    atomic<bool> bEmptyKept{ false };
    {
        thread other{ ThreadTestAccess::getKey(), "SwCtorName", [&]
        {
            // 생성자가 준 이름을 진입점이 이미 붙였다(스레드 함수가 손으로 붙이지 않는다).
            utf8 arrName[64]{};
            bConstructorName.store( ThreadName::tryGetCurrentThreadName( arrName, sizeof( arrName ) ) && string_view( arrName ) == "SwCtorName" );
            ThreadName::setCurrentThreadName( "SwTestThread" );
            bAfter.store( ThreadName::tryGetCurrentThreadName( arrName, sizeof( arrName ) ) );
            bMatches.store( string_view( arrName ) == "SwTestThread" );
            ThreadName::setCurrentThreadName( nullptr );
            ThreadName::setCurrentThreadName( "" );
            (void)ThreadName::tryGetCurrentThreadName( arrName, sizeof( arrName ) );
            bEmptyKept.store( string_view( arrName ) == "SwTestThread" );
        } };
    }
    SW_EXPECT_TRUE( bConstructorName.load() );
    SW_EXPECT_TRUE( bAfter.load() );
    SW_EXPECT_TRUE( bMatches.load() );
    SW_EXPECT_TRUE( bEmptyKept.load() );
}

// OS 상한보다 긴 이름은 두 플랫폼 모두 붙이되 UTF-8 글자 경계에서 자른다(Windows 는 넘치면 이름을 아예 붙이지 않았고, 리눅스는 글자 가운데를 잘랐다).
SW_TEST_CASE( ThreadNameTest, LongNameIsTruncatedAtCharacterBoundary )
{
    static constexpr const utf8* kCharacter      = "\xEA\xB0\x80"; // U+AC00, 3 바이트
    static constexpr size_t      kCharacterBytes = 3;
    // 1 바이트 머리 뒤에 3 바이트 글자 70 개(211 바이트, UTF-16 71 단위). 두 플랫폼의 바이트 상한(63 · 15)이 글자 가운데에 걸리고 Windows 의 64 단위 칸도 넘는다.
    string longName = "a";
    for ( int32 index = 0; index < 70; ++index )
    {
        longName += kCharacter;
    }
    atomic<bool> bNamed{ false };
    atomic<bool> bWholeCharacters{ false };
    {
        thread other{ ThreadTestAccess::getKey(), "TestWorker", [&]
        {
            ThreadName::setCurrentThreadName( longName.c_str() );
            utf8 arrName[128]{};
            bNamed.store( ThreadName::tryGetCurrentThreadName( arrName, sizeof( arrName ) ) );
            const string_view name{ arrName };
            bWholeCharacters.store( name.size() > 1 && ( name.size() - 1 ) % kCharacterBytes == 0 && string_view( longName ).substr( 0, name.size() ) == name );
        } };
    }
    SW_EXPECT_TRUE( bNamed.load() );
    SW_EXPECT_TRUE( bWholeCharacters.load() );
}

// 받는 칸이 작으면 잘라서 끝낸다(넘치지 않는다).
SW_TEST_CASE( ThreadNameTest, SmallBufferIsTerminatedNotOverrun )
{
    atomic<bool> bTerminated{ false };
    {
        thread other{ ThreadTestAccess::getKey(), "TestWorker", [&]
        {
            ThreadName::setCurrentThreadName( "SwTestThread" );
            utf8 arrName[6];
            for ( utf8& letter : arrName )
            {
                letter = 'x';
            }
            (void)ThreadName::tryGetCurrentThreadName( arrName, 4 );
            bTerminated.store( arrName[4] == 'x' && arrName[5] == 'x' );
        } };
    }
    SW_EXPECT_TRUE( bTerminated.load() );
    utf8 arrUnused[1];
    SW_EXPECT_FALSE( ThreadName::tryGetCurrentThreadName( nullptr, 16 ) );
    SW_EXPECT_FALSE( ThreadName::tryGetCurrentThreadName( arrUnused, 0 ) );
}

// sw::atomic 은 복사되지 않고(다른 스레드가 쓰는 칸을 말없이 찢어 옮기지 않게) 이동만 된다. 리플렉션 칸용 reflected_atomic 만 복사된다.
static_assert( std::is_copy_constructible_v<sw::atomic<int32>> == false && std::is_copy_assignable_v<sw::atomic<int32>> == false, "sw::atomic must not be copyable" );
static_assert( std::is_nothrow_move_constructible_v<sw::atomic<int32>>, "sw::atomic stays movable for owner-only relocation" );
static_assert( std::is_copy_constructible_v<sw::reflected_atomic<bool>> && std::is_copy_assignable_v<sw::reflected_atomic<bool>>, "reflected_atomic is the copyable one" );

/**
 * @brief [AtomicTest] reflected_atomic 의 복사 · 대입은 저장된 값을 옮기고, 이동한 sw::atomic 은 값을 가진다
 */
SW_TEST_CASE( AtomicTest, ReflectedAtomicCopiesValueAndAtomicMoves )
{
    sw::reflected_atomic<bool> source{ true };
    sw::reflected_atomic<bool> copied{ source };
    SW_EXPECT_TRUE( copied.load() );
    sw::reflected_atomic<bool> assigned{ false };
    assigned = source;
    SW_EXPECT_TRUE( assigned.load() );
    source = false;
    SW_EXPECT_TRUE( copied.load() ); // 사본은 원본과 따로 산다

    sw::atomic<int32> original{ 7 };
    sw::atomic<int32> moved{ std::move( original ) };
    SW_EXPECT_EQUAL( 7, moved.load() );
}

SW_TEST_FILE_END()

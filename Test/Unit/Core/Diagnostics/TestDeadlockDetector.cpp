// DeadlockDetector — 잠금 관찰자 자리는 하나라 둘째 등록은 단언이고(엔진 검출기는 범위 동안 떼어 둔다), 떼면 되돌리며, 사이클 없는 계층 획득 · 역순 해제는 교착으로 보지 않는다.
// 공유 잠금은 주인이 여럿이다 — 공유 주인을 기다리는 독점 요청은 사이클이 되고, 공유 요청끼리는 서로 막지 않는다.
#include "pch.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Diagnostics/DeadlockDetector.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

#if defined( SW_DO_CHECKS ) // 탐지기 · 잠금 관찰자 칸은 검사 구성에만 있다(NoChecks · 배포에는 없다)
namespace sw
{
    /** @brief 탐지기 안을 보는 테스트 창구입니다(`friend`). */
    struct DeadlockDetectorTestAccess
    {
        static bool hasThreadState( DeadlockDetector& detector, std::thread::id threadID )
        {
            // 탐지기 자신에게 이 잠금을 알리지 않는다 — 알리면 얻은 뒤의 기록이 같은 잠금을 다시 잡는다(탐지기의 훅과 같은 가드).
            const MutexReentryGuard hookGuard;
            ScopedLock<mutex>       lock{ detector._mutex };
            return detector._mapThreadState.find( threadID ) != detector._mapThreadState.end();
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestDeadlockDetector )

using namespace sw;

namespace
{
    // 케이스 밖 수명 — 걸린 관찰자는 다른 스레드가 포인터를 읽은 뒤 부를 수 있어(`mutex::notify*`), 케이스가 끝나도 프로세스 끝까지 산다.
    DeadlockDetector s_deadlockDetectorUnderTest;

    /**
     * @brief 다른 스레드가 공유 락을 쥔 채 이 스레드의 락을 기다리는 상태를 탐지기에 적고, 이 스레드가 그 공유 락을 @p access 로 기다린다고 적습니다.
     *        실제 잠금이 아니라 기록이라 멈추지 않는다. 걸린 단언 수를 돌려준다.
     * @details 다른 스레드가 먼저 적고 끝난다. 이 스레드가 락을 쥔 채 합류하면 그 자체가 "쥔 채 join, 그 스레드는 그 락을 기다림" 사이클이다.
     */
    uint32 recordWaitOnSharedOwner( LockAccess access )
    {
        int32  sharedLock     = 0;
        int32  lockHeldByMain = 0;
        thread reader{ ThreadTestAccess::getKey(), "TestWorker", [&]
        {
            s_deadlockDetectorUnderTest.recordLockAttempt( &sharedLock, LockAccess::Shared );
            s_deadlockDetectorUnderTest.recordLockAcquired( &sharedLock, LockAccess::Shared );
            s_deadlockDetectorUnderTest.recordLockAttempt( &lockHeldByMain, LockAccess::Exclusive );
        } };
        reader.join();
        s_deadlockDetectorUnderTest.recordLockAttempt( &lockHeldByMain, LockAccess::Exclusive );
        s_deadlockDetectorUnderTest.recordLockAcquired( &lockHeldByMain, LockAccess::Exclusive );

        const test::ScopedAssertCapture capture;
        s_deadlockDetectorUnderTest.recordLockAttempt( &sharedLock, access );
        return capture.getCount();
    }
} // namespace

/**
 * @brief 계층 순서(A → B → C) 획득과 역순 해제는 교착이 아니다 — 교착이면 탐지기가 오류 로그를 남기고 단언하므로 케이스가 진다.
 * @details 엔진의 진단 서브시스템이 탐지기를 먼저 걸었으면(진단을 켠 실행) 범위 동안 떼어 두고 이 탐지기를 건다 — 관찰자는 하나라 그대로 걸면 이중 등록 단언이다.
 *          떼면 칸이 비고, 범위가 끝나면 엔진 검출기가 돌아온다.
 */
SW_TEST_CASE( DeadlockDetectorTest, HierarchicalAcquisitionIsNotADeadlock )
{
    const mutex::LockObserverSuspension hostSuspension = mutex::suspendLockObserver();
    const LockObserver* const           pBefore        = mutex::getLockObserver();
    SW_EXPECT_NULL( pBefore );
    s_deadlockDetectorUnderTest.initialize();
    SW_EXPECT_TRUE( mutex::getLockObserver() == &s_deadlockDetectorUnderTest.getLockObserver() );

    int32 arrLock[3]{};
    for ( int32& lock : arrLock )
    {
        s_deadlockDetectorUnderTest.recordLockAttempt( &lock, LockAccess::Exclusive );
        s_deadlockDetectorUnderTest.recordLockAcquired( &lock, LockAccess::Exclusive );
    }
    for ( int32 index = 2; index >= 0; --index )
    {
        s_deadlockDetectorUnderTest.recordLockReleased( &arrLock[index] );
    }

    s_deadlockDetectorUnderTest.shutdown();
    SW_EXPECT_TRUE( mutex::getLockObserver() == pBefore );
}

/**
 * @brief 잠금 관찰자는 하나다 — 걸린 동안 둘째 등록은 단언하고 앞 관찰자를 덮지 않는다
 */
SW_TEST_CASE( DeadlockDetectorTest, SecondLockObserverBindAsserts )
{
    const mutex::LockObserverSuspension hostSuspension = mutex::suspendLockObserver();
    s_deadlockDetectorUnderTest.initialize();
    {
        test::ScopedAssertCapture capture;
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 이중 등록 단언은 이 테스트가 보려는 대상이다
        DeadlockDetector second;
        second.initialize();
        SW_EXPECT_TRUE( mutex::getLockObserver() == &s_deadlockDetectorUnderTest.getLockObserver() );
        if ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 1u, capture.getCount() );
        second.shutdown(); // 빈 토큰이라 앞 관찰자를 떼지 않는다
        SW_EXPECT_TRUE( mutex::getLockObserver() == &s_deadlockDetectorUnderTest.getLockObserver() );
    }
    s_deadlockDetectorUnderTest.shutdown();
    SW_EXPECT_NULL( mutex::getLockObserver() );
}

/**
 * @brief 공유 주인이 내가 쥔 락을 기다리는데 내가 그 공유 락을 독점으로 기다리면 사이클이다(공유 잠금을 검출기가 보지 못하던 빈틈).
 */
SW_TEST_CASE( DeadlockDetectorTest, ExclusiveWaitOnASharedOwnerIsACycle )
{
    const mutex::LockObserverSuspension hostSuspension = mutex::suspendLockObserver();
    s_deadlockDetectorUnderTest.initialize();
    SW_EXPECT_LOG( "Deadlock.Detected" ); // 찾은 사이클의 보고가 이 테스트가 보려는 대상이다
    SW_EXPECT_EQUAL( 1u, recordWaitOnSharedOwner( LockAccess::Exclusive ) );
    s_deadlockDetectorUnderTest.shutdown();
}

/**
 * @brief 쥔 락을 모두 푼 스레드는 탐지기에 항목을 남기지 않는다 — 스레드를 자주 만들어도 표가 자라지 않고, 다시 쓰인 스레드 ID 가 옛 스택을 물려받지 않는다
 */
SW_TEST_CASE( DeadlockDetectorTest, ThreadWithoutHeldLocksLeavesNoState )
{
    const mutex::LockObserverSuspension hostSuspension = mutex::suspendLockObserver();
    s_deadlockDetectorUnderTest.initialize();
    int32           probeLock = 0;
    std::thread::id workerID{};
    bool            bTrackedWhileHeld = false;
    thread          worker{ ThreadTestAccess::getKey(), "TestWorker", [&]
    {
        workerID = std::this_thread::get_id();
        s_deadlockDetectorUnderTest.recordLockAttempt( &probeLock, LockAccess::Exclusive );
        s_deadlockDetectorUnderTest.recordLockAcquired( &probeLock, LockAccess::Exclusive );
        bTrackedWhileHeld = DeadlockDetectorTestAccess::hasThreadState( s_deadlockDetectorUnderTest, workerID );
        s_deadlockDetectorUnderTest.recordLockReleased( &probeLock );
    } };
    worker.join();
    SW_EXPECT_TRUE( bTrackedWhileHeld );
    SW_EXPECT_FALSE( DeadlockDetectorTestAccess::hasThreadState( s_deadlockDetectorUnderTest, workerID ) );
    s_deadlockDetectorUnderTest.shutdown();
}

/**
 * @brief 공유 요청은 공유 주인을 기다리지 않는다 — 같은 모양이라도 공유로 기다리면 사이클이 아니다.
 */
SW_TEST_CASE( DeadlockDetectorTest, SharedWaitOnASharedOwnerIsNotACycle )
{
    const mutex::LockObserverSuspension hostSuspension = mutex::suspendLockObserver();
    s_deadlockDetectorUnderTest.initialize();
    SW_EXPECT_EQUAL( 0u, recordWaitOnSharedOwner( LockAccess::Shared ) );
    s_deadlockDetectorUnderTest.shutdown();
}

SW_TEST_FILE_END()
#endif

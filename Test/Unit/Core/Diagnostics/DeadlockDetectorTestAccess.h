/**
 * @file DeadlockDetectorTestAccess.h
 * @brief 테스트가 `DeadlockDetector` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Diagnostics/DeadlockDetector.h"

#if defined( SW_SHIPPING )
    #error "DeadlockDetectorTestAccess.h is test-only"
#endif

namespace sw
{
    /** @brief 탐지기 안을 보는 테스트 창구입니다(`friend`). */
    struct DeadlockDetectorTestAccess
    {
        static bool hasThreadState( DeadlockDetector& detector, thread::id threadID )
        {
            // 탐지기 자신에게 이 잠금을 알리지 않는다 — 알리면 얻은 뒤의 기록이 같은 잠금을 다시 잡는다(탐지기의 훅과 같은 가드).
            const ScopedLockListenerReentry listenerGuard;
            scoped_lock<mutex>            lock{ detector._mutex };
            return ContainerUtil::contains( detector._mapThreadState, threadID );
        }
        static const LockListener& getLockListener( const DeadlockDetector& self ) { return self._lockListener; }
    };
} // namespace sw

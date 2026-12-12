#include "pch.h"

#include "Core/Concurrency/mutex.h"

#include "Core/Concurrency/RealtimeSection.h"
#include "Core/Concurrency/SpinLock.h" // `internal::getSpinLockOwnerToken` 의 SW_API 선언 — 없으면 내보내지 않는 함수로 정의된다
#include "Core/Concurrency/atomic.h"

namespace sw
{
    namespace
    {
#if defined( SW_DO_CHECKS )
        /** @brief 걸린 잠금 관찰자(교착 검출기)입니다. 잠금마다 acquire 읽기 하나입니다. */
        ObserverSlot<const LockObserver> s_lockObserverSlot{};

        /** @brief 이 스레드가 쥔 잠금 하나입니다. */
        struct HeldLock
        {
            const void* _pLock;
            LockAccess  _access;
        };
        /**
         * @brief 한 스레드가 함께 쥘 수 있는 `mutex` · `shared_mutex` 수입니다. 넘으면 멈춘다(목록 밖 잠금을 못 보는 채 이어 가지 않는다).
         * @details 가장 많이 쥐는 곳은 `hashed_string` 풀의 `clear`(샤드 32 + 전역 + 선언 이름 표)다. Abseil 의 쥔 잠금 목록은 40 칸이다.
         */
        constexpr uint32 kMaxHeldLockCount = 64;
        /** @brief 이 스레드가 쥔 `mutex` · `shared_mutex` 입니다. 앞 `t_heldLockDepth` 칸만 쓴다. 쥔 수가 몇 개뿐이라 선형으로 찾는다. */
        thread_local HeldLock t_arrHeldLock[kMaxHeldLockCount];
        /** @brief 이 스레드가 쥔 `mutex` · `shared_mutex` 수입니다(`mutex::getHeldLockDepth`). */
        thread_local uint32 t_heldLockDepth{ 0 };
        /** @brief 잎 잠금 규칙에서 뺀 범위의 깊이입니다(`ScopedLeafLockExemption`). 0 보다 크면 `getHeldLockDepth` 는 0 입니다. */
        thread_local uint32 t_leafLockExemptionDepth{ 0 };
        /** @brief 이 스레드가 잠금 관찰자 훅 안인지입니다(`MutexReentryGuard`). */
        thread_local bool t_bInHook{ false };
        /** @brief `SpinLock` 이 주인 스레드를 적는 값입니다(`internal::getSpinLockOwnerToken`). 주소만 쓴다(산 스레드마다 다르다). */
        thread_local uint8 t_spinLockOwnerToken{ 0 };

        /** @brief 이 스레드의 목록에서 @p pLock 칸입니다. 없으면 nullptr 입니다. */
        HeldLock* findHeldLock( const void* pLock )
        {
            for ( uint32 index = 0; index < t_heldLockDepth; ++index )
            {
                if ( t_arrHeldLock[index]._pLock == pLock )
                    return &t_arrHeldLock[index];
            }
            return nullptr;
        }

        const utf8* toText( LockAccess access )
        {
            return access == LockAccess::Shared ? "shared" : "exclusive";
        }
#endif
    } // namespace

#if defined( SW_DO_CHECKS )
    MutexReentryGuard::MutexReentryGuard()
        : _bEntered{ t_bInHook == false }
    {
        if ( _bEntered )
            t_bInHook = true;
    }

    MutexReentryGuard::~MutexReentryGuard()
    {
        if ( _bEntered )
            t_bInHook = false;
    }

    bool MutexReentryGuard::isInHook()
    {
        return t_bInHook;
    }
#endif

    ScopedLeafLockExemption::ScopedLeafLockExemption()
    {
#if defined( SW_DO_CHECKS )
        ++t_leafLockExemptionDepth;
#endif
    }

    ScopedLeafLockExemption::~ScopedLeafLockExemption()
    {
#if defined( SW_DO_CHECKS )
        --t_leafLockExemptionDepth;
#endif
    }
} // namespace sw

namespace sw
{
#if defined( SW_DO_CHECKS )
    mutex::LockObserverSubscription mutex::registerLockObserver( const LockObserver* pObserver )
    {
        return s_lockObserverSlot.bind( pObserver );
    }

    mutex::LockObserverSuspension mutex::suspendLockObserver()
    {
        return LockObserverSuspension{ s_lockObserverSlot };
    }

    const LockObserver* mutex::getLockObserver()
    {
        return s_lockObserverSlot.get();
    }

    atomic<bool> mutex::_s_bLockTracking{ false };

    void mutex::enableLockTracking()
    {
        _s_bLockTracking.store( true, std::memory_order_relaxed );
    }
#else
    void mutex::enableLockTracking()
    {
    }
#endif

    uint32 mutex::getHeldLockDepth()
    {
#if defined( SW_DO_CHECKS )
        if ( MutexReentryGuard::isInHook() )
            return 0;
        return t_leafLockExemptionDepth != 0 ? 0 : t_heldLockDepth;
#else
        return 0;
#endif
    }

#if defined( SW_DO_CHECKS )
    // 멈추는 보고는 잠금을 쥔 채 남긴다. 잎 잠금 규칙(로거의 쥔 잠금 단언)이 그 줄을 막지 않게 뺀다.
    void mutex::requireNotHeld( const void* pLock, LockAccess requested )
    {
        const HeldLock* const pHeld = findHeldLock( pLock );
        if ( pHeld == nullptr )
            return;
        const ScopedLeafLockExemption exemption;
        SW_LOW_LEVEL_FATAL( "lock %p is locked again by the thread that holds it (held %s, requested %s) - sw::mutex and sw::shared_mutex are not recursive, "
                            "so this thread would wait for itself forever. Release it before calling code that takes it again, or split out a *Locked function",
                            pLock, toText( pHeld->_access ), toText( requested ) );
    }

    bool mutex::isHeldByThisThread( const void* pLock )
    {
        return findHeldLock( pLock ) != nullptr;
    }

    void mutex::recordHeld( const void* pLock, LockAccess access )
    {
        if ( t_heldLockDepth >= kMaxHeldLockCount )
        {
            const ScopedLeafLockExemption exemption;
            SW_LOW_LEVEL_FATAL( "this thread holds %u sw::mutex / sw::shared_mutex at once - the held-lock list (%u) cannot check lock %p", t_heldLockDepth, kMaxHeldLockCount, pLock );
        }
        t_arrHeldLock[t_heldLockDepth] = HeldLock{ pLock, access };
        ++t_heldLockDepth;
        RealtimeSection::recordLock(); // 실시간 구간(오디오 장치 콜백)의 잠금을 센다 — 획득마다 여기를 지난다
    }

    void mutex::recordReleased( const void* pLock, LockAccess access )
    {
        HeldLock* const pHeld = findHeldLock( pLock );
        if ( pHeld == nullptr || pHeld->_access != access )
        {
            const ScopedLeafLockExemption exemption;
            SW_LOW_LEVEL_FATAL( "lock %p is released (%s) by a thread that does not hold it that way (held %s) - unlock it on the thread that locked it, with the matching unlock",
                                pLock, toText( access ), pHeld != nullptr ? toText( pHeld->_access ) : "nothing" );
        }
        // 푸는 차례는 잡은 차례와 다를 수 있다(`ScopedLockPair` · `UniqueLock::unlock`). 마지막 칸을 빈자리로 옮긴다.
        --t_heldLockDepth;
        *pHeld = t_arrHeldLock[t_heldLockDepth];
    }
#endif
} // namespace sw

namespace sw::internal
{
#if defined( SW_DO_CHECKS )
    const void* getSpinLockOwnerToken() noexcept
    {
        return &t_spinLockOwnerToken;
    }

    void reportSpinLockReentry( const void* pLock ) noexcept
    {
        const ScopedLeafLockExemption exemption;
        SW_LOW_LEVEL_FATAL( "SpinLock %p is locked again by the thread that holds it - SpinLock is not recursive, so this thread would wait for itself forever", pLock );
    }
#endif
} // namespace sw::internal

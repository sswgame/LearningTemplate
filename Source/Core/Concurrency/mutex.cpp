#include "pch.h"

#include "Core/Concurrency/mutex.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/ScopedRealtimeSection.h"

namespace sw
{
    namespace
    {
#if defined( SW_DO_CHECKS )
        /** @brief 걸린 잠금 관찰자(교착 검출기)입니다. 잠금마다 acquire 읽기 하나입니다. */
        Subscription::Target<const LockListener, Subscription::Capacity::Single> s_lockObserverTarget{};

        /** @brief 이 스레드가 쥔 잠금 하나입니다. */
        struct HeldLock
        {
            const void* _pLock;
            LockMode    _access;
        };
        /**
         * @brief 한 스레드가 함께 쥘 수 있는 `mutex` · `spin_lock` 수입니다. 넘으면 멈춘다(목록 밖 잠금을 못 보는 채 이어 가지 않는다).
         * @details Abseil 의 쥔 잠금 목록은 40 칸이다.
         */
        constexpr uint32 kMaxHeldLockCount = 64;
        /** @brief 이 스레드가 쥔 `mutex` · `spin_lock` 입니다. 앞 `t_heldLockDepth` 칸만 쓴다. 쥔 수가 몇 개뿐이라 선형으로 찾는다. */
        thread_local HeldLock t_arrHeldLock[kMaxHeldLockCount];
        /** @brief 이 스레드가 쥔 `mutex` · `spin_lock` 수입니다(`LockDiagnostics::getHeldLockDepth`). */
        thread_local uint32 t_heldLockDepth{ 0 };
        /** @brief 잎 잠금 규칙에서 뺀 범위의 깊이입니다(`ScopedLeafLockExemption`). 0 보다 크면 `getHeldLockDepth` 는 0 입니다. */
        thread_local uint32 t_leafLockExemptionDepth{ 0 };
        /** @brief 이 스레드가 잠금 관찰자 훅 안인지입니다(`ScopedLockListenerReentry`). */
        thread_local bool t_bInListener{ false };

        /** @brief 이 스레드의 목록에서 @p pLock 칸입니다. 없으면 nullptr 입니다. 푸는 것은 대개 마지막에 쥔 것이라 뒤에서부터 찾습니다. */
        HeldLock* findHeldLock( const void* pLock )
        {
            for ( uint32 index = t_heldLockDepth; index > 0; --index )
            {
                if ( t_arrHeldLock[index - 1]._pLock == pLock )
                    return &t_arrHeldLock[index - 1];
            }
            return nullptr;
        }

        const utf8* toText( LockMode access )
        {
            return access == LockMode::Shared ? "shared" : "exclusive";
        }
#endif
    } // namespace

#if defined( SW_DO_CHECKS )
    ScopedLockListenerReentry::ScopedLockListenerReentry()
        : _bEntered{ t_bInListener == false }
    {
        if ( _bEntered )
            t_bInListener = true;
    }

    ScopedLockListenerReentry::~ScopedLockListenerReentry()
    {
        if ( _bEntered )
            t_bInListener = false;
    }

    bool ScopedLockListenerReentry::isInListener()
    {
        return t_bInListener;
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

#if defined( SW_DO_CHECKS )
    Subscription LockDiagnostics::registerLockObserver( const LockListener* pObserver )
    {
        return s_lockObserverTarget.bind( pObserver );
    }

    LockDiagnostics::LockObserverSuspension LockDiagnostics::suspendLockObserver()
    {
        return LockObserverSuspension{ s_lockObserverTarget };
    }

    const LockListener* LockDiagnostics::getLockListener()
    {
        return s_lockObserverTarget.get();
    }

    void LockDiagnostics::enableLockTracking()
    {
        spin_lock::_s_bLockTracking.store( true, std::memory_order_relaxed );
    }
#else
    void LockDiagnostics::enableLockTracking()
    {
    }
#endif

    uint32 LockDiagnostics::getHeldLockDepth()
    {
#if defined( SW_DO_CHECKS )
        if ( ScopedLockListenerReentry::isInListener() )
            return 0;
        return t_leafLockExemptionDepth != 0 ? 0 : t_heldLockDepth;
#else
        return 0;
#endif
    }

#if defined( SW_DO_CHECKS )
    const LockMode* LockDiagnostics::findHeldMode( const void* pLock )
    {
        const HeldLock* const pHeld = findHeldLock( pLock );
        return pHeld != nullptr ? &pHeld->_access : nullptr;
    }

    // 멈추는 보고는 잠금을 쥔 채 남긴다. 잎 잠금 규칙(로거의 쥔 잠금 단언)이 그 줄을 막지 않게 뺀다.
    void LockDiagnostics::recordHeld( const void* pLock, LockMode access )
    {
        if ( t_heldLockDepth >= kMaxHeldLockCount )
        {
            const ScopedLeafLockExemption exemption;
            SW_LOW_LEVEL_FATAL( "this thread holds %u sw::mutex / sw::spin_lock at once - the held-lock list (%u) cannot check lock %p", t_heldLockDepth, kMaxHeldLockCount, pLock );
        }
        t_arrHeldLock[t_heldLockDepth] = HeldLock{ pLock, access };
        ++t_heldLockDepth;
        ScopedRealtimeSection::recordLock(); // 실시간 구간(오디오 장치 콜백)의 잠금을 센다 — 획득마다 여기를 지난다
    }

    void LockDiagnostics::recordReleased( const void* pLock, LockMode access )
    {
        HeldLock* const pHeld = findHeldLock( pLock );
        if ( pHeld == nullptr || pHeld->_access != access )
        {
            const ScopedLeafLockExemption exemption;
            SW_LOW_LEVEL_FATAL( "lock %p is released (%s) by a thread that does not hold it that way (held %s) - unlock it on the thread that locked it, with the matching unlock",
                                pLock, toText( access ), pHeld != nullptr ? toText( pHeld->_access ) : "nothing" );
        }
        // 푸는 차례는 잡은 차례와 다를 수 있다(잠금 여럿의 `scoped_lock` · `unique_lock::unlock`). 마지막 칸을 빈자리로 옮긴다.
        --t_heldLockDepth;
        *pHeld = t_arrHeldLock[t_heldLockDepth];
    }
#endif
} // namespace sw

#include "pch.h"

#include "Core/Concurrency/spin_lock.h"

#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/mutex.h"  // 쥔 잠금 목록 · 잠금 관찰자 · `ScopedLeafLockExemption`
#include "Core/Concurrency/thread.h" // `ThreadUtil::pauseCPU`

namespace sw
{
#if defined( SW_DO_CHECKS )
    namespace
    {
        /** @brief `spin_lock` 이 주인 스레드를 적는 값입니다(`spin_lock::getOwnerToken`). 주소만 쓴다(산 스레드마다 다르다). */
        thread_local uint8 t_spinLockOwnerToken{ 0 };
    } // namespace

    atomic<bool> spin_lock::_s_bLockTracking{ false };

    const void* spin_lock::getOwnerToken() noexcept
    {
        return &t_spinLockOwnerToken;
    }

    bool spin_lock::isHeldByThisThread() const
    {
        return _pOwnerToken.load( std::memory_order_relaxed ) == getOwnerToken() || mutex::isHeldByThisThread( this );
    }

    void spin_lock::stopIfHeldByThisThread( LockMode requested ) const
    {
        if ( isHeldByThisThread() == false )
            return;
        const bool                    bHeldExclusive = _pOwnerToken.load( std::memory_order_relaxed ) == getOwnerToken();
        const ScopedLeafLockExemption exemption;
        SW_LOW_LEVEL_FATAL( "lock %p is locked again by the thread that holds it (held %s, requested %s) - sw::mutex and sw::spin_lock are not recursive, "
                            "so this thread would wait for itself forever. Release it before calling code that takes it again, or split out a *Locked function",
                            static_cast<const void*>( this ), bHeldExclusive ? "exclusive" : "shared", requested == LockMode::Shared ? "shared" : "exclusive" );
    }

    void spin_lock::recordAcquired( LockMode mode )
    {
        if ( mode == LockMode::Exclusive )
            _pOwnerToken.store( getOwnerToken(), std::memory_order_relaxed );
        if ( _s_bLockTracking.load( std::memory_order_relaxed ) )
            mutex::notifyLockObserver( &LockHook::_pRecordAcquired, this, mode );
        if ( mode == LockMode::Shared )
            mutex::recordHeld( this, mode );
    }

    void spin_lock::recordSharedReleased()
    {
        mutex::recordReleased( this, LockMode::Shared );
        if ( _s_bLockTracking.load( std::memory_order_relaxed ) )
            notifyReleased( LockMode::Shared );
    }

    void spin_lock::notifyReleased( LockMode mode )
    {
        mutex::notifyLockObserver( &LockHook::_pRecordReleased, this, mode );
    }
#endif

    void spin_lock::lockSlow( LockMode mode )
    {
#if defined( SW_DO_CHECKS )
        stopIfHeldByThisThread( mode ); // 독점 재잠금은 늘 이 경로로 온다(잠겨 있으니 빠른 경로의 교환이 진다)
        if ( _s_bLockTracking.load( std::memory_order_relaxed ) )
            mutex::notifyLockObserver( &LockHook::_pRecordAttempt, this, mode ); // 기다리는 것은 이 경로뿐이다 — 바로 얻은 잠금은 획득만 알린다
#endif
        const bool   bShared    = mode == LockMode::Shared;
        const uint32 blockMask  = bShared ? kSharedBlockMask : ~kStateFree;
        const uint32 sleeperBit = bShared ? kSharedSleeperBit : kExclusiveSleeperBit;
        uint32       spin       = 0;
        uint32       backoff    = 1;
        bool         bSlept     = false;
        uint32       state      = _state.load( std::memory_order_relaxed );
        while ( true )
        {
            if ( ( state & blockMask ) == 0 )
            {
                // 잠에서 깬 독점은 다른 잠든 독점이 있는지 모르므로 "있음" 으로 얻는다. 그래야 그가 풀 때 다음 대기자를 깨운다(깨움 유실 방지).
                // 공유는 그럴 것이 없다. 공유 대기자가 있던 풀기는 모두를 깨운다.
                const uint32 acquired = bShared ? state + 1 : ( bSlept ? kExclusiveBit | kExclusiveSleeperBit : kExclusiveBit );
                if ( _state.compare_exchange_weak( state, acquired, std::memory_order_acquire, std::memory_order_relaxed ) )
                    return;
                continue;
            }
            if ( spin < kSpinLimit )
            {
                for ( uint32 pause = 0; pause < backoff; ++pause )
                {
                    ThreadUtil::pauseCPU();
                }
                spin += backoff;
                backoff = backoff < kBackoffLimit ? backoff * 2 : kBackoffLimit;
                state   = _state.load( std::memory_order_relaxed );
                continue;
            }
            if ( ( state & sleeperBit ) == 0 )
            {
                if ( _state.compare_exchange_weak( state, state | sleeperBit, std::memory_order_relaxed, std::memory_order_relaxed ) == false )
                    continue;
                state |= sleeperBit;
            }
#if defined( SW_DO_CHECKS )
            _sleepingWaiterCount.fetch_add( 1, std::memory_order_relaxed );
#endif
            Futex::wait( _state, state );
#if defined( SW_DO_CHECKS )
            _sleepingWaiterCount.fetch_sub( 1, std::memory_order_relaxed );
#endif
            bSlept = true;
            state  = _state.load( std::memory_order_relaxed );
        }
    }

    void spin_lock::wakeSleepers( uint32 previous )
    {
        // 풀기가 두 깃발을 함께 지웠다. 공유 대기자는 여럿이 함께 들어갈 수 있으므로 모두 깨우고, 다시 막힌 쪽은 제 깃발을 다시 세운다.
        if ( ( previous & kSharedSleeperBit ) != 0 )
            Futex::wakeAll( _state );
        else
            Futex::wakeOne( _state );
    }
} // namespace sw

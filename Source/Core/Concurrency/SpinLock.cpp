#include "pch.h"

#include "Core/Concurrency/SpinLock.h"

#include "Core/Concurrency/Futex.h"

namespace sw
{
    void SpinLock::lockSlow()
    {
#if defined( SW_DO_CHECKS )
        // 쥔 스레드의 재잠금은 늘 이 경로로 온다(잠겨 있으니 빠른 경로의 교환이 진다).
        if ( _pOwnerToken.load( std::memory_order_relaxed ) == internal::getSpinLockOwnerToken() )
            internal::reportSpinLockReentry( this );
#endif
        for ( uint32 spin = 0; spin < kSpinLimit; ++spin )
        {
            sw::cpuPause();
            uint32 expected = kStateFree;
            if ( _state.load( std::memory_order_relaxed ) == kStateFree &&
                 _state.compare_exchange_weak( expected, kStateLocked, std::memory_order_acquire, std::memory_order_relaxed ) )
                return;
        }
        // 잠에서 깬 쪽은 다른 잠든 대기자가 있는지 모르므로 "있음" 으로 얻는다. 그래야 그가 풀 때 다음 대기자를 깨운다(깨움 유실 방지).
        while ( _state.exchange( kStateLockedWithSleepers, std::memory_order_acquire ) != kStateFree )
        {
#if defined( SW_DO_CHECKS )
            _sleepingWaiterCount.fetch_add( 1, std::memory_order_relaxed );
#endif
            Futex::wait( _state, kStateLockedWithSleepers );
#if defined( SW_DO_CHECKS )
            _sleepingWaiterCount.fetch_sub( 1, std::memory_order_relaxed );
#endif
        }
    }

    void SpinLock::wakeSleeper()
    {
        Futex::wakeOne( _state );
    }
} // namespace sw

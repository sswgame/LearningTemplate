#include "pch.h"

#include "Core/Concurrency/SpinLock.h"

#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/mutex.h" // `ScopedLeafLockExemption` · `SW_LOW_LEVEL_FATAL`

namespace sw
{
#if defined( SW_DO_CHECKS )
    namespace
    {
        /** @brief `SpinLock` 이 주인 스레드를 적는 값입니다(`internal::getSpinLockOwnerToken`). 주소만 쓴다(산 스레드마다 다르다). */
        thread_local uint8 t_spinLockOwnerToken{ 0 };
    } // namespace
#endif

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

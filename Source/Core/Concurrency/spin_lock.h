/**
 * @file spin_lock.h
 * @brief 짧게 돌다가 주소 대기로 잠드는 적응형 잠금입니다. 독점과 공유(읽는 쪽 여럿) 두 방식으로 쥡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/scoped_lock.h"

namespace sw
{
    /** @brief 잠금을 쥐는 방식입니다. `spin_lock` 의 공유 잠금만 `Shared` 이고 나머지는 `Exclusive` 입니다. */
    enum class LockMode : uint8
    {
        Exclusive, ///< 혼자 쥔다(`lock`)
        Shared,    ///< 공유로 여럿이 함께 쥔다(`lock_shared`)
    };

    // ------------------------------------------------------------------------------
    // 1) spin_lock — 적응형 읽기 · 쓰기 잠금. 다툼이 없으면 원자 연산 하나, 있으면 kSpinLimit 번 pauseCPU 로 돌고, 그래도 못 얻으면 Futex 로 잠든다
    // ------------------------------------------------------------------------------
    /**
     * @class spin_lock
     * @brief 32 비트 상태 워드 하나로 된 적응형 잠금입니다. 짧게 돌다가 못 얻으면 그 워드의 주소에서 잠듭니다.
     * @details 순수 스핀(TTAS)이면 쥔 스레드가 선점될 때 기다리는 쪽 전부가 퀀텀 내내 코어를 태운다 — 코어보다 스레드가 많거나
     *          (Android big.LITTLE) 구간 안에서 힙 할당 · 사용자 생성자가 돌면 커진다. 언리얼이 `FCriticalSection` 스핀에서
     *          `UE::FMutex`(짧게 스핀한 뒤 주소 대기로 잠드는 잠금)로 옮긴 것과 같은 선택이다(잠든 깃발은 Drepper "Futexes Are Tricky" 의 mutex3).
     *          어느 방식이든 수십 us 뒤에는 잠들므로, 쥔 쪽이 파일을 읽는 동안에도 기다리는 쪽은 코어를 쓰지 않는다.
     *          공유 모드는 쓰기 우선이다: 기다리는 독점이 있으면 새 공유는 그 뒤에 선다(읽기가 이어져도 쓰기가 굶지 않는다).
     *          그래서 공유로 쥔 채 다시 공유로 잡으면 멈출 수 있고, 검사 구성은 그 재잠금을 늘 멈춘다.
     *          잠금 계약 분석(`SW_GUARDED_BY( _spinLock )`)이 보는 잠금이다 — 가드는 `scoped_lock<spin_lock>` · `shared_lock<spin_lock>`(`scoped_lock.h`).
     *          검사 구성은 독점이면 주인 스레드 값 하나를 적어 두고, 공유면 `mutex` 의 쥔 잠금 목록에 넣는다(주인이 여럿이라 값 하나로 못 적는다). 독점은 쥔 잠금 수에
     *          들지 않는다(다툼 없는 경로가 원자 연산 하나라 목록 비용이 구간보다 크다). 교착 검출기는 두 방식 모두 본다(`mutex::enableLockTracking`).
     *          상수 초기화된다(정적 객체 소멸자 안에서도 쓸 수 있다).
     */
    class SW_CAPABILITY( "spin_lock" ) spin_lock
    {
    public:
        /**
         * @brief 잠들기 전에 도는 `pauseCPU` 횟수(수십 us)입니다. 한 번에 도는 수는 1 에서 `kBackoffLimit` 까지 두 배씩 는다.
         * @details Config JSON 이 아니라 상수인 까닭: 설정을 읽기 전(정적 초기화) · 읽은 뒤(정적 소멸)에도 쓰는 Core 잠금이다. 언리얼 `FMutex` 도 상수다.
         *          값은 `ConcurrencyBenchTest` 로 골랐다: 64 번을 하나씩 돌던 때보다 16 스레드 다툼이 `spin_lock` 155 → 29, `mutex` 147 → 53 ns 다(짧은 구간에서 잠들고 깨우는 비용이 사라진다).
         */
        static constexpr uint32 kSpinLimit = 1024;
        /** @brief 상태를 한 번 다시 읽기 전에 도는 `pauseCPU` 의 상한입니다. 다투는 스레드들이 같은 캐시 줄을 매번 당겨 가지 않게 한다. */
        static constexpr uint32 kBackoffLimit = 64;

        /** @brief 해제 상태로 둡니다. */
        spin_lock() = default;
        /** @brief 잠금이 풀린 상태에서 파괴해야 합니다. */
        ~spin_lock() = default;

        /** @brief 복사를 금지합니다. */
        spin_lock( const spin_lock& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        spin_lock& operator=( const spin_lock& ) = delete;

        // 잠금 자신의 구현은 원자 변수를 다루므로 분석하지 않는다(SW_NO_THREAD_SAFETY_ANALYSIS).
        /** @brief 독점 락을 얻을 때까지 기다립니다. 짧게 돌고, 그래도 못 얻으면 잠듭니다. 검사 구성에서 이 스레드가 이미 쥐었으면(어느 방식이든) 멈춥니다. */
        void lock() SW_ACQUIRE_LOCK() SW_NO_THREAD_SAFETY_ANALYSIS
        {
            uint32 expected = kStateFree;
            if ( _state.compare_exchange_strong( expected, kExclusiveBit, std::memory_order_acquire, std::memory_order_relaxed ) == false )
                lockSlow( LockMode::Exclusive );
            recordAcquired( LockMode::Exclusive );
        }

        /** @brief 독점 락을 한 번만 시도합니다. 얻으면 true 입니다. 이 스레드가 이미 쥐었으면 false 입니다. */
        bool try_lock() SW_TRY_ACQUIRE_LOCK( true ) SW_NO_THREAD_SAFETY_ANALYSIS
        {
            uint32     expected = kStateFree;
            const bool bLocked  = ( _state.load( std::memory_order_relaxed ) == kStateFree ) &&
                                  _state.compare_exchange_strong( expected, kExclusiveBit, std::memory_order_acquire, std::memory_order_relaxed );
            if ( bLocked )
                recordAcquired( LockMode::Exclusive );
            return bLocked;
        }

        /** @brief 독점 락을 풉니다. 잠든 대기자가 있었으면 깨웁니다. */
        void unlock() SW_RELEASE_LOCK() SW_NO_THREAD_SAFETY_ANALYSIS
        {
#if defined( SW_DO_CHECKS )
            _pOwnerToken.store( nullptr, std::memory_order_relaxed );
            if ( _s_bLockTracking.load( std::memory_order_relaxed ) )
                notifyReleased( LockMode::Exclusive );
#endif
            const uint32 previous = _state.exchange( kStateFree, std::memory_order_release );
            if ( ( previous & kSleeperMask ) != 0 )
                wakeSleepers( previous );
        }

        /** @brief 공유 락을 얻을 때까지 기다립니다. 독점이 쥐었거나 기다리면 그 뒤에 섭니다. 검사 구성에서 이 스레드가 이미 쥐었으면(어느 방식이든) 멈춥니다. */
        void lock_shared() SW_ACQUIRE_SHARED_LOCK() SW_NO_THREAD_SAFETY_ANALYSIS
        {
#if defined( SW_DO_CHECKS )
            stopIfHeldByThisThread( LockMode::Shared ); // 다툼 경로로 미루지 않는다 — 기다리는 독점이 없으면 재잠금도 빠른 경로로 얻어 가끔만 멈춘다
#endif
            uint32 state = _state.load( std::memory_order_relaxed );
            if ( ( state & kSharedBlockMask ) != 0 ||
                 _state.compare_exchange_strong( state, state + 1, std::memory_order_acquire, std::memory_order_relaxed ) == false )
                lockSlow( LockMode::Shared );
            recordAcquired( LockMode::Shared );
        }

        /** @brief 공유 락을 기다리지 않고 시도합니다. 얻으면 true 입니다. 독점이 쥐었거나 기다리면, 또 검사 구성에서 이 스레드가 이미 쥐었으면 false 입니다. */
        bool try_lock_shared() SW_TRY_ACQUIRE_SHARED_LOCK( true ) SW_NO_THREAD_SAFETY_ANALYSIS
        {
#if defined( SW_DO_CHECKS )
            if ( isHeldByThisThread() )
                return false;
#endif
            uint32 state = _state.load( std::memory_order_relaxed );
            while ( ( state & kSharedBlockMask ) == 0 )
            {
                // 지는 것은 다른 공유가 수를 바꿨을 때다. 막힌 것이 아니므로 다시 한다.
                if ( _state.compare_exchange_weak( state, state + 1, std::memory_order_acquire, std::memory_order_relaxed ) )
                {
                    recordAcquired( LockMode::Shared );
                    return true;
                }
            }
            return false;
        }

        /** @brief 공유 락을 풉니다. 마지막 하나였고 잠든 대기자가 있었으면 깨웁니다. */
        void unlock_shared() SW_RELEASE_SHARED_LOCK() SW_NO_THREAD_SAFETY_ANALYSIS
        {
#if defined( SW_DO_CHECKS )
            recordSharedReleased();
#endif
            // 마지막 하나는 잠든 깃발까지 한 번에 지운다. 수를 빼고 나서 깃발을 따로 지우면 그 사이 다른 스레드가 잠금을 얻고 풀고 지울 수 있다(지운 메모리를 만진다).
            uint32 state = _state.load( std::memory_order_relaxed );
            uint32 released{ kStateFree };
            do
            {
                released = ( state & kSharedCountMask ) == 1 ? kStateFree : state - 1;
            } while ( _state.compare_exchange_weak( state, released, std::memory_order_release, std::memory_order_relaxed ) == false );
            if ( released == kStateFree && ( state & kSleeperMask ) != 0 )
                wakeSleepers( state );
        }

        /** @brief 지금 어느 방식으로든 잠겨 있는지 확인합니다. */
        bool isLocked() const
        {
            return _state.load( std::memory_order_relaxed ) != kStateFree;
        }

#if defined( SW_DO_CHECKS )
        /**
         * @brief 지금 잠들었거나 잠들려는 대기자 수입니다(검사 구성).
         * @details 테스트가 "모두 잠들었다" 를 사건으로 기다리는 창구다. 고정 시간을 자는 대신 이 수를 조건 대기한다(Testing "잠 대신 조건 대기").
         */
        uint32 getSleepingWaiterCount() const { return _sleepingWaiterCount.load( std::memory_order_relaxed ); }
#endif

    private:
        friend class mutex; ///< `mutex::enableLockTracking` 이 `_s_bLockTracking` 을 켠다

        // 다툼 경로 둘은 spin_lock.cpp 에 둔다. 다툼 없는 잠금 · 풀기는 인라인 그대로이고, 이 헤더를 읽는 TU 는 `Futex.h` 를 읽지 않는다(언리얼 `FMutex::LockSlow` · `WakeWaitingThread` 와 같은 자리).
        /** @brief 다툼이 있을 때의 경로입니다. 풀리기를 짧게 기다렸다가, 그래도 막혀 있으면 잠든 깃발을 세우고 잠듭니다. */
        SW_API void lockSlow( LockMode mode ) SW_NO_THREAD_SAFETY_ANALYSIS;
        /** @brief 풀기 직전 상태 @p previous 의 잠든 대기자를 깨웁니다. 공유 대기자가 있으면 모두, 독점뿐이면 하나입니다. */
        SW_API void wakeSleepers( uint32 previous );

#if defined( SW_DO_CHECKS )
        /** @brief 주인으로 적는 이 스레드의 값입니다. 산 스레드마다 다르다(Engine 이미지의 `spin_lock.cpp` 하나에 있다 — 헤더 `thread_local` 은 DLL 마다 따로 생긴다). */
        [[nodiscard]] static const void* getOwnerToken() noexcept;
        /** @brief 이 스레드가 어느 방식으로든 쥐었는지입니다. */
        [[nodiscard]] SW_API bool isHeldByThisThread() const;
        /** @brief 이 스레드가 이미 쥐었으면 이유를 남기고 멈춥니다. 기다리기 앞에서 부릅니다(뒤면 검사 전에 제 자신을 기다린다). */
        SW_API void stopIfHeldByThisThread( LockMode requested ) const;
        /** @brief 얻은 뒤 주인(독점) · 쥔 목록(공유)에 적고 교착 검출기에 알립니다. */
        SW_API void recordAcquired( LockMode mode );
        /** @brief 공유를 풀기 앞에서 쥔 목록에서 빼고 교착 검출기에 알립니다. 쥐지 않은 것을 풀면 멈춥니다. */
        SW_API void recordSharedReleased();
        /** @brief 풀기를 교착 검출기에 알립니다. 추적을 켠 실행에서만 부릅니다. */
        SW_API void notifyReleased( LockMode mode );
#else
        void recordAcquired( LockMode /*mode*/ ) {}
#endif

        static constexpr uint32 kStateFree           = 0;                                        ///< 풀림. 마지막 풀기가 깃발까지 지우므로 풀린 상태는 이 값뿐이다
        static constexpr uint32 kExclusiveBit        = 1u << 31;                                 ///< 독점으로 쥠
        static constexpr uint32 kSharedSleeperBit    = 1u << 30;                                 ///< 잠든(또는 잠들려는) 공유 대기자가 있을 수 있음
        static constexpr uint32 kExclusiveSleeperBit = 1u << 29;                                 ///< 잠든(또는 잠들려는) 독점 대기자가 있을 수 있음. 새 공유를 막는다
        static constexpr uint32 kSharedCountMask     = kExclusiveSleeperBit - 1;                 ///< 공유로 쥔 수
        static constexpr uint32 kSleeperMask         = kSharedSleeperBit | kExclusiveSleeperBit; ///< 푸는 쪽이 깨워야 하는 상태
        static constexpr uint32 kSharedBlockMask     = kExclusiveBit | kExclusiveSleeperBit;     ///< 새 공유를 막는 상태

#if defined( SW_DO_CHECKS )
        /** @brief 잠금을 교착 검출기에 알릴지입니다. 정의는 Engine 이미지의 `spin_lock.cpp` 하나다(모듈이 따로 갖지 않게 내보낸다). `mutex` 도 이 잠금 위에 있어 깃발은 하나다. */
        SW_API static atomic<bool> _s_bLockTracking;
#endif

        atomic<uint32> _state{ kStateFree }; ///< 상태이자 `Futex` 가 잠드는 워드
#if defined( SW_DO_CHECKS )
        atomic<uint32>      _sleepingWaiterCount{ 0 }; ///< `Futex` 대기에 들어간 대기자 수(`_pOwnerToken` 앞 4 바이트 채움 자리라 크기는 늘지 않는다)
        atomic<const void*> _pOwnerToken{ nullptr };   ///< 독점으로 쥔 스레드의 `getOwnerToken`(아니면 nullptr). 재잠금 검사만 읽는다
#endif
    };

} // namespace sw

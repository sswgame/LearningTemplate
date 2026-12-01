/**
 * @file LockFreeObjectPool.h
 * @brief 뮤텍스 없이 lock-free 큐 위에서 동작하는 객체 풀입니다.
 * @details 렌더 스레드와 워커 스레드가 객체를 자주 만들고 지울 때 생기는 병목을 줄이려고 만들었습니다.
 *
 * 내부 큐로 sw::ConcurrentQueue(다중 생산자 · 다중 소비자)를 씁니다.
 *   - acquire(): 여러 스레드(소비자)가 동시에 불러도 됩니다
 *   - release(): 여러 스레드(생산자)가 동시에 불러도 됩니다
 *
 * 소유권 모델:
 *   - acquire()    → T* 를 반환합니다(nullptr 이면 풀이 바닥났습니다)
 *   - release(T*&) → 소멸자를 부르고 풀에 돌려준 뒤, 포인터를 nullptr 로 만듭니다
 *     * 포인터를 참조로 받아 반납 직후 비우므로, 해제한 객체를 다시 쓰는 실수를 막습니다
 */
#pragma once
#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/array.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"

namespace sw
{
    /**
     * @class LockFreeObjectPool
     * @brief MPMC lock-free 객체 풀입니다. 최대 Capacity 개의 객체를 스레드 안전하게 재사용합니다.
     * @tparam T 풀링할 객체 타입
     * @tparam Capacity 풀에 미리 잡아 둘 최대 객체 수(ConcurrentQueue 의 요구 사항이라 2의 거듭제곱이어야 합니다)
     */
    // ------------------------------------------------------------------------------
    // 1) LockFreeObjectPool — acquire(placement new) / release(~T 뒤 큐에 반납)
    //    Capacity 는 2의 거듭제곱. 바닥나면 acquire 는 nullptr
    // ------------------------------------------------------------------------------
    template <typename T, uint32 Capacity = 512>
    /** @brief MPMC lock-free 객체 풀입니다. 저장 공간은 고정 배열입니다. */
    class LockFreeObjectPool
    {
        static_assert( ( Capacity & ( Capacity - 1 ) ) == 0,
                       "LockFreeObjectPool Capacity must be a power of 2 (ConcurrentQueue requirement)" );

    public:
        /**
         * @brief 반납할 슬롯이 나기를 기다릴 때 yield 만으로 버티는 횟수입니다. 그 뒤로는 짧게 잠듭니다.
         * @details 기다림을 끝내는 기준은 횟수가 아니라 시간입니다(아래 참고). 이 값은 "CPU 를 쓰면서 기다릴 구간"의 길이일
         *          뿐이라 정확할 필요가 없습니다.
         */
        static constexpr uint32 kReleaseYieldAttempt = 256;

        /**
         * @brief 반납할 슬롯이 나기를 기다리는 최대 시간(밀리초)입니다.
         * @details 횟수로 끊으면 안 됩니다. 코어가 적은 CI 러너에서 정상적인 반납이 단언에 걸려 프로세스가 죽습니다.
         *          `yield()` 1024번은 몇 마이크로초면 끝나지만, 슬롯을 가져간 소비자가 순번을
         *          공개하기 전에 선점되면 그 틈은 스케줄러 퀀텀(밀리초 단위) 동안 열려 있습니다. 시간으로 끊어야 "기계가 느린 것"과
         *          "정말 슬롯이 없는 것"을 구별할 수 있습니다. 여기에 걸리는 것은 버그 경로뿐이라 넉넉하게 줍니다.
         */
        static constexpr Duration kReleaseWait = Duration::fromSeconds( 1 );

        /** @brief 저장 공간의 슬롯을 모두 유휴 큐에 넣습니다. */
        LockFreeObjectPool()
        {
            for ( uint32 poolIndex = 0; poolIndex < Capacity; ++poolIndex )
            {
                T* pPointer = reinterpret_cast<T*>( &_arrStorage[poolIndex * sizeof( T )] );
                _freeQueue.enqueue( pPointer );
            }
        }

        /**
         * @brief 풀이 파괴되기 전에 모든 객체가 반납됐는지 확인합니다.
         * @warning SW_DEBUG 빌드에서는 누수를 일찍 찾도록 assert 합니다. acquire 한 채로 풀이 파괴되면 그 객체의 T 소멸자는 불리지 않습니다.
         */
        ~LockFreeObjectPool()
        {
            SW_ASSERT( getActiveCount() == 0 &&
                       "[LockFreeObjectPool] Objects are still acquired. "
                       "Release all objects before destroying the pool." );
        }

        /** @brief 복사를 금지합니다. */
        LockFreeObjectPool( const LockFreeObjectPool& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        LockFreeObjectPool& operator=( const LockFreeObjectPool& ) = delete;

        /**
         * @brief 풀에서 빈 객체 하나를 가져와 생성자를 부릅니다(placement new).
         * @tparam Args 생성자에 넘길 인자 타입들
         * @param args 생성자에 넘길 인자들
         * @return 쓸 수 있는 객체 포인터. 풀이 바닥났으면 nullptr 입니다.
         */
        template <typename... Args>
        SW_INLINE T* acquire( Args&&... args )
        {
            T* pPointer{ nullptr };
            if ( _freeQueue.dequeue( pPointer ) && pPointer != nullptr )
            {
                _arrSlotInUse[getSlotIndex( pPointer )].store( 1, std::memory_order_release );
                sw_placement_new( pPointer ) T( std::forward<Args>( args )... );
                _activeCount.fetch_add( 1, std::memory_order_relaxed );
                return pPointer;
            }
            return nullptr;
        }

        /**
         * @brief 이 풀의 저장 공간에서 나온 포인터인지 확인합니다(반납하기 전에 걸러 내는 용도).
         * @details 주소 범위와 슬롯 간격으로 판정하므로 기다릴 필요가 없습니다("슬롯이 나지 않는다"는 증상은 경합 중인 정상 반납과
         *          구별되지 않으므로 그것으로 알아내지 않습니다).
         * @note 이미 반납된 포인터는 여기서 가려내지 못합니다(범위 안에 있기 때문입니다). 그쪽은 슬롯마다 있는 "쓰는 중" 표시가 가려냅니다.
         */
        SW_INLINE bool isOwnerOf( const T* pPointer ) const
        {
            if ( pPointer == nullptr )
                return false;
            const uintptr_t base  = reinterpret_cast<uintptr_t>( _arrStorage );
            const uintptr_t value = reinterpret_cast<uintptr_t>( pPointer );
            if ( value < base || value >= base + static_cast<uintptr_t>( Capacity ) * sizeof( T ) )
                return false;
            // 슬롯 경계에 정확히 맞아야 한다. 블록 중간을 가리키는 포인터는 이 풀의 것이 아니다.
            return ( ( value - base ) % sizeof( T ) ) == 0;
        }

        /**
         * @brief 객체의 소멸자를 부르고 메모리를 풀에 돌려준 뒤, 포인터를 nullptr 로 만듭니다.
         * @param pPointer 반납할 객체 포인터(참조로 받아 반납 뒤 nullptr 로 만듭니다)
         * @note release 뒤 pPointer 은 반드시 nullptr 입니다. 해제한 객체를 다시 쓰는 실수를 막습니다.
         */
        SW_INLINE void release( T*& pPointer )
        {
            if ( pPointer == nullptr )
                return;

            // 다른 풀의 포인터라면 기다릴 이유가 없다. 바로, 정확하게 걸러 낸다.
            if ( isOwnerOf( pPointer ) == false )
            {
                SW_LOG_ASSERT( false, "LockFreeObjectPool::release: the pointer is not from this pool's storage." );
                pPointer = nullptr;
                return;
            }

            // 이중 반납은 슬롯의 "쓰는 중" 표시로 가려낸다. 소멸자를 부르기 전에 해야 한다. 자유 큐가 가득 찼는지로는 다른 블록이 나가 있을 때
            // 알아채지 못한다. 그러면 같은 블록이 자유 목록에 두 번 들어가고 소멸자도 두 번 돌며, 두 `acquire` 가 같은 메모리를 받아
            // 서로의 객체를 덮어쓴다(`ParallelGroupPool` 이 이 풀을 쓴다).
            if ( _arrSlotInUse[getSlotIndex( pPointer )].exchange( 0, std::memory_order_acq_rel ) == 0 )
            {
                SW_LOG_ASSERT( false, "LockFreeObjectPool::release: slot %# was already released (double release).", getSlotIndex( pPointer ) );
                pPointer = nullptr;
                return;
            }

            pPointer->~T();

            // "가득 찼다"는 응답이 곧 이중 반납을 뜻하지는 않는다. 내부 MPMC 큐(Vyukov)는 소비자가 슬롯을 가져간 뒤 그 슬롯의 순번을
            // 아직 공개하지 않은 짧은 순간에도 생산자에게 가득 찼다고 응답한다. 큐 칸이 블록 수의 두 배라(`_freeQueue`) 그 소비자가 `Capacity` 연산
            // 동안 멈춰 있을 때만 일어나고, 그 순간은 반드시 지나간다. 그러니 한 번 실패했다고 물러서면 안 된다. 물러서면 그 블록이 자유 목록으로 돌아가지 못해 풀이 조용히
            // 줄어들고, 오래 돌수록 `acquire` 가 nullptr 을 더 자주 반환한다.
            //
            // 여기까지 온 포인터는 이 풀의 블록이므로, 이미 반납된 것만 아니라면 슬롯은 반드시 난다. 그 하나를 가르는 기준이
            // 시간(kReleaseWait)이다.
            const Deadline deadline     = Deadline::after( SystemMonotonicClock::get(), kReleaseWait );
            uint32         attemptCount = 0;
            while ( _freeQueue.enqueue( pPointer ) == false )
            {
                ++attemptCount;
                if ( attemptCount <= kReleaseYieldAttempt )
                    ThreadUtil::yield();
                else
                    ThreadUtil::sleep( Duration::fromMicroseconds( 100 ) );

                if ( deadline.isExpired() == false )
                    continue;

                // 이중 반납은 위에서 걸러냈으므로 여기는 일어나면 안 되는 경로다. 카운트는 줄이지 않는다(`_activeCount` 를 줄이면 0 에서
                // 언더플로가 나 40억이 되고, 소멸자의 "모두 반납됐는가" 단언이 엉뚱한 결과를 낸다).
                SW_LOG_ASSERT( false, "LockFreeObjectPool::release: free queue stayed full for the whole wait." );
                pPointer = nullptr;
                return;
            }

            _activeCount.fetch_sub( 1, std::memory_order_relaxed );
            pPointer = nullptr; // 호출한 쪽이 실수로 다시 쓰지 못하게 바로 무효화한다
        }

        /** @brief 이 풀의 블록 포인터가 몇 번째 슬롯인지입니다(`owns` 를 먼저 거친 포인터만). */
        SW_INLINE uint32 getSlotIndex( const T* pPointer ) const
        {
            return static_cast<uint32>( ( reinterpret_cast<uintptr_t>( pPointer ) - reinterpret_cast<uintptr_t>( _arrStorage ) ) / sizeof( T ) );
        }

        /** @brief 지금 acquire 된 객체 수를 반환합니다. */
        SW_INLINE uint32 getActiveCount() const { return _activeCount.load( std::memory_order_relaxed ); }

        /** @brief 풀에 남은 빈 객체 수를 반환합니다. */
        SW_INLINE uint32 getAvailableCount() const
        {
            uint32 active = getActiveCount();
            return Capacity >= active ? ( Capacity - active ) : 0;
        }

        /** @brief 용량을 반환합니다. */
        constexpr uint32 capacity() const { return Capacity; }

    private:
        alignas( alignof( T ) ) uint8 _arrStorage[Capacity * sizeof( T )]; ///< 여러 스레드가 동시에 만지는 블록이라 레이스 탐지기가 붙은 sw::array 대신 C 배열(Core/Container/array.h 머리말)

    private:
        /**
         * @brief 다중 생산자, 다중 소비자 큐. acquire/release 를 스레드 안전하게 만든다.
         * @details 칸 수를 블록 수의 두 배로 둔다. 블록 수와 같으면 반납 자리가 몇 연산 전에 꺼낸 칸이라, 꺼낸 소비자가 순번을 공개하기 전에 선점되면
         *          반납이 "가득 찼다" 를 받아 잠들며 기다렸다(Windows 잠듦 단위가 수 ms 라 부하 걸린 기계에서 4000 번 반납이 30 초를 넘었다).
         *          두 배면 반납 자리는 `Capacity` 연산 전의 칸이다 — 소비자가 그만큼 멈춰 있어야만 기다림이 생긴다(아래 `release` 의 대기는 그 드문 경우만 받는다).
         */
        ConcurrentQueue<T*, Capacity * 2> _freeQueue;
        atomic<uint8>                     _arrSlotInUse[Capacity]{}; ///< 슬롯마다 "나가 있음" 표시. 이중 반납을 가려낸다(`release`).
        atomic<uint32>                    _activeCount{ 0 };
    };
} // namespace sw

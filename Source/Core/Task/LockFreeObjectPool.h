/**
 * @file LockFreeObjectPool.h
 * @brief 뮤텍스 없이 동작하는 고정 용량 객체 풀입니다.
 * @details 렌더 스레드와 워커 스레드가 객체를 자주 만들고 지울 때 생기는 병목을 줄이려고 만들었습니다.
 *
 * 빈 슬롯은 슬롯 번호를 잇는 lock-free 스택(Treiber 스택, 머리에 ABA 태그)으로 들고 있습니다.
 *   - acquire(): 여러 스레드가 동시에 불러도 됩니다
 *   - release(): 여러 스레드가 동시에 불러도 됩니다. 기다리지 않습니다(스택은 슬롯 수만큼의 자리를 늘 가진다)
 *
 * 소유권 모델:
 *   - acquire()    → T* 를 반환합니다(nullptr 이면 풀이 바닥났습니다)
 *   - release(T*&) → 소멸자를 부르고 풀에 돌려준 뒤, 포인터를 nullptr 로 만듭니다
 *     * 포인터를 참조로 받아 반납 직후 비우므로, 해제한 객체를 다시 쓰는 실수를 막습니다
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) LockFreeObjectPool — acquire(placement new) / release(~T 뒤 스택에 반납)
    //    바닥나면 acquire 는 nullptr
    // ------------------------------------------------------------------------------
    /**
     * @class LockFreeObjectPool
     * @brief MPMC lock-free 객체 풀입니다. 최대 Capacity 개의 객체를 스레드 안전하게 재사용합니다.
     * @details 빈 슬롯 목록을 유한 큐로 들면 꺼낸 소비자가 순번을 공개하기 전에 선점됐을 때 반납이 "가득 찼다" 를 받아, 기다리다 끝내 슬롯을 잃었다.
     *          슬롯 번호 스택은 칸이 슬롯마다 하나(`_arrNext`)라 반납이 실패할 수 없다. 꺼낸 번호를 다른 스레드가 반납해 같은 머리가 다시 보이는
     *          ABA 는 머리에 함께 싣는 태그(바꿀 때마다 1 씩 오른다)가 가른다.
     * @tparam T 풀링할 객체 타입
     * @tparam Capacity 풀에 미리 잡아 둘 최대 객체 수
     */
    template <typename T, uint32 Capacity = 512>
    class LockFreeObjectPool
    {
        static_assert( 0 < Capacity && Capacity < 0xFFFFFFFFu, "LockFreeObjectPool Capacity must fit a slot index below the empty marker" );

    public:
        /** @brief 저장 공간의 슬롯을 모두 빈 슬롯 스택에 넣습니다(0 번이 맨 위). */
        LockFreeObjectPool()
        {
            for ( uint32 slotIndex = 0; slotIndex < Capacity; ++slotIndex )
            {
                _arrNext[slotIndex].store( slotIndex + 1 < Capacity ? slotIndex + 1 : kEmptyIndex, std::memory_order_relaxed );
            }
            _freeHead.store( packHead( 0, 0 ), std::memory_order_release );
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
            const uint32 slotIndex = popFreeSlot();
            if ( slotIndex == kEmptyIndex )
                return nullptr;
            T* pPointer = reinterpret_cast<T*>( &_arrStorage[static_cast<size_t>( slotIndex ) * sizeof( T )] );
            _arrSlotInUse[slotIndex].store( 1, std::memory_order_release );
            sw_placement_new( pPointer ) T( std::forward<Args>( args )... );
            _activeCount.fetch_add( 1, std::memory_order_relaxed );
            return pPointer;
        }

        /**
         * @brief 이 풀의 저장 공간에서 나온 포인터인지 확인합니다(반납하기 전에 걸러 내는 용도).
         * @details 주소 범위와 슬롯 간격으로 판정합니다.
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
         */
        SW_INLINE void release( T*& pPointer )
        {
            if ( pPointer == nullptr )
                return;

            if ( isOwnerOf( pPointer ) == false )
            {
                SW_LOG_ASSERT( false, "LockFreeObjectPool::release: the pointer is not from this pool's storage." );
                pPointer = nullptr;
                return;
            }

            // 이중 반납은 슬롯의 "쓰는 중" 표시로 가려낸다. 소멸자를 부르기 전에 해야 한다. 같은 슬롯이 스택에 두 번 들어가면 두 `acquire` 가
            // 같은 메모리를 받아 서로의 객체를 덮어쓴다(`ParallelGroupPool` 이 이 풀을 쓴다).
            const uint32 slotIndex = getSlotIndex( pPointer );
            if ( _arrSlotInUse[slotIndex].exchange( 0, std::memory_order_acq_rel ) == 0 )
            {
                SW_LOG_ASSERT( false, "LockFreeObjectPool::release: slot %# was already released (double release).", slotIndex );
                pPointer = nullptr;
                return;
            }

            pPointer->~T();
            pushFreeSlot( slotIndex );
            _activeCount.fetch_sub( 1, std::memory_order_relaxed );
            pPointer = nullptr; // 호출한 쪽이 실수로 다시 쓰지 못하게 바로 무효화한다
        }

        /** @brief 이 풀의 블록 포인터가 몇 번째 슬롯인지입니다(`isOwnerOf` 를 먼저 거친 포인터만). */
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
        static constexpr uint32 kEmptyIndex = 0xFFFFFFFFu; ///< 스택 끝 표시

        /** @brief 머리 하나(위 32 비트 태그, 아래 32 비트 슬롯 번호)로 묶습니다. */
        static constexpr uint64 packHead( uint32 tag, uint32 slotIndex ) { return ( static_cast<uint64>( tag ) << 32 ) | slotIndex; }
        static constexpr uint32 getHeadTag( uint64 head ) { return static_cast<uint32>( head >> 32 ); }
        static constexpr uint32 getHeadIndex( uint64 head ) { return static_cast<uint32>( head ); }

        /** @brief 빈 슬롯 하나를 꺼냅니다. 없으면 `kEmptyIndex` 입니다. */
        uint32 popFreeSlot()
        {
            uint64 head = _freeHead.load( std::memory_order_acquire );
            while ( true )
            {
                const uint32 slotIndex = getHeadIndex( head );
                if ( slotIndex == kEmptyIndex )
                    return kEmptyIndex;
                // 다른 스레드가 이 슬롯을 먼저 꺼내 다시 넣었다면 `next` 가 낡았을 수 있지만, 그때는 태그가 바뀌어 아래 CAS 가 진다.
                const uint32 next = _arrNext[slotIndex].load( std::memory_order_relaxed );
                if ( _freeHead.compare_exchange_weak( head, packHead( getHeadTag( head ) + 1, next ), std::memory_order_acquire, std::memory_order_acquire ) )
                    return slotIndex;
            }
        }

        /** @brief 빈 슬롯 하나를 스택에 넣습니다. 늘 성공합니다. */
        void pushFreeSlot( uint32 slotIndex )
        {
            uint64 head = _freeHead.load( std::memory_order_relaxed );
            while ( true )
            {
                _arrNext[slotIndex].store( getHeadIndex( head ), std::memory_order_relaxed );
                if ( _freeHead.compare_exchange_weak( head, packHead( getHeadTag( head ) + 1, slotIndex ), std::memory_order_release, std::memory_order_relaxed ) )
                    return;
            }
        }

    private:
        alignas( alignof( T ) ) uint8 _arrStorage[Capacity * sizeof( T )]; ///< 여러 스레드가 동시에 만지는 블록이라 레이스 탐지기가 붙은 sw::array 대신 C 배열(Core/Container/array.h 머리말)
        atomic<uint64> _freeHead{ packHead( 0, kEmptyIndex ) };
        atomic<uint32> _arrNext[Capacity]{};      ///< 빈 슬롯 스택에서 이 슬롯 다음 번호
        atomic<uint8>  _arrSlotInUse[Capacity]{}; ///< 슬롯마다 "나가 있음" 표시. 이중 반납을 가려낸다(`release`).
        atomic<uint32> _activeCount{ 0 };
    };
} // namespace sw

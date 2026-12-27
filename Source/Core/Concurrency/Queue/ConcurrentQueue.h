/**
 * @file ConcurrentQueue.h
 * @brief 스레드 사이 큐 하나입니다(Vyukov 방식의 시퀀스 번호 링). 넣고 꺼내는 스레드 수(`QueueMode`, 언리얼 `EQueueMode`)와 가득 찼을 때(`QueueFullPolicy`)를 인자로 고릅니다.
 * @details - `QueueMode::MultiProducerMultiConsumer`(기본): 넣기 · 꺼내기가 위치를 비교 교환으로 잡는다.
 *            `QueueMode::SingleProducerSingleConsumer`: 넣는 스레드 하나 · 꺼내는 스레드 하나라 위치를 비교 교환 없이 저장한다(오디오 명령 큐). 여럿이 부르면 데이터 레이스다.
 *          - `QueueFullPolicy::Fail`(기본): 가득 차면 `enqueue` · `tryEnqueue` 가 false 다(그 처리는 호출하는 쪽의 책임). 뮤텍스를 쓰지 않는다.
 *            `QueueFullPolicy::Overflow`: 링이 차면 잠금 넘침 목록에 쌓고 `enqueue` 는 돌려주는 값이 없다(태스크 전역 큐 · 메인 스레드 큐).
 *            평소 경로는 링 그대로다. 넣기는 넘침 수(원자 하나)를 확인한 뒤 링 칸 하나를 잡고, 꺼내기는 링이 비었을 때만 넘침 수를 본다. 넘침이 남아 있는 동안은 새 항목도
 *            넘침에 쌓아 링이 먼저 비고 넘침이 그 뒤를 잇는다(늦게 넣은 것이 앞지르지 않게). 잠금 없는 블록 연결 큐(언리얼 Tasks · moodycamel)는 블록 회수를 새로 들여야 해서 쓰지 않는다.
 *          용량은 둘 중 하나로 정한다 — 컴파일 상수(`ConcurrentQueue<T, 1024>`, 버퍼가 객체 안)이거나, 상한이 설정으로 정해지는 자리는
 *          `ConcurrentQueue<T, kRuntimeQueueCapacity>` 를 만들 때 개수를 넘긴다(버퍼는 sw 할당자, 2 의 거듭제곱으로 올림). 알고리즘은 같다.
 *          주의(Vyukov 링의 성질): 꺼내는 쪽이 칸을 예약하고 시퀀스를 되돌리기 전에 선점되면, 그 칸을 다시 쓰려는 `enqueue` 는 남은 수가
 *          용량보다 적어도 false 이고, 앞 칸을 예약만 한 생산자가 있으면 `dequeue` 는 뒤 칸이 차 있어도 false 다 — 둘 다 잠깐이다.
 *          "가득 참이 생길 수 없는" 자리는 `size() < capacity()` 인 false 를 잠깐으로 보고 다시 시도한다(물리 백엔드의 잡 대기열).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

// `takeAll( vector<T>& )` 가 쓴다. 본문에 나오는 `sw::array` 는 주석 속 언급뿐이라 array.h 는 넣지 않는다.
// 주의: 토큰만 세고 include 를 지우면 이 헤더가 혼자서는 컴파일되지 않을 수 있다(단독 컴파일로 확인할 것).

namespace sw
{
    /** @brief `ConcurrentQueue` 의 용량 인자로 주면 용량을 만들 때 받습니다(`std::dynamic_extent` 와 같은 자리). */
    inline constexpr uint32 kRuntimeQueueCapacity = 0;

    /** @brief 큐에 넣고 꺼내는 스레드 수입니다. */
    enum class QueueMode : uint8
    {
        MultiProducerMultiConsumer,   ///< 어느 스레드에서나 넣고 꺼낸다
        SingleProducerSingleConsumer, ///< 넣는 스레드 하나 · 꺼내는 스레드 하나
    };

    /** @brief 링이 가득 찼을 때 넣기가 하는 일입니다. */
    enum class QueueFullPolicy : uint8
    {
        Fail,     ///< `enqueue` 가 false 를 돌려준다
        Overflow, ///< 잠금 넘침 목록에 쌓는다(넣기가 실패하지 않고 기다리지도 않는다)
    };

    struct ConcurrentQueueTestAccess;

    namespace internal
    {
        /**
         * @brief 슬롯 하나입니다. 시퀀스 번호로 소유권을 넘깁니다.
         * @details 칸마다 캐시 줄에 정렬하지 않는다 — 8 바이트 항목 하나가 64 바이트를 쓰면 4096 칸 링이 256 KB 라 꺼낼 때마다 새 줄을 읽는다(L2 를 밀어낸다). 다투는 것은 머리 ·
         *          꼬리 위치이고 그 둘만 떼어 놓는다(Vyukov 원본 · 언리얼 Tasks 의 전역 큐 · moodycamel 과 같은 배치).
         */
        template <typename T>
        struct Cell
        {
            atomic<uint32> _sequence{ 0 };
            T              _data{};
        };

        /** @brief 컴파일 상수 용량의 버퍼입니다(객체 안). */
        template <typename T, uint32 Capacity>
        class Storage
        {
        protected:
            Storage() = default;

            Cell<T>*                getCells() { return _arrBuffer; }
            static constexpr uint32 getMask() { return Capacity - 1; }

        private:
            // 여러 스레드가 이 버퍼를 일부러 동시에 만진다(슬롯마다 원자적 sequence 로 동기화한다).
            // 그래서 레이스 탐지기가 붙은 sw::array 대신 C 배열로 둔다. 이유는 Core/Container/array.h 머리말에 있다.
            Cell<T> _arrBuffer[Capacity]{};
        };

        /** @brief 만들 때 받은 용량의 버퍼입니다(sw 할당자, 2 의 거듭제곱으로 올림). 레이스 탐지기가 붙은 `vector` 를 쓰지 않는 까닭은 위와 같다. */
        template <typename T>
        class Storage<T, kRuntimeQueueCapacity>
        {
        public:
            Storage( const Storage& )            = delete;
            Storage& operator=( const Storage& ) = delete;

        protected:
            explicit Storage( uint32 requestedCapacity )
                : _pCells{ nullptr }
                , _mask{ 0 }
            {
                uint32 capacity = 2;
                while ( capacity < requestedCapacity && capacity < ( 1u << 31 ) )
                {
                    capacity <<= 1;
                }
                _pCells = Memory::createArray<Cell<T>>( capacity );
                _mask   = capacity - 1;
            }

            ~Storage() { Memory::destroyArray( _pCells, static_cast<size_t>( _mask ) + 1 ); }

            Cell<T>* getCells() { return _pCells; }
            uint32   getMask() const { return _mask; }

        private:
            Cell<T>* _pCells;
            uint32   _mask;
        };

        /** @brief `QueueFullPolicy::Fail` 의 넘침 자리입니다(비어 있다). */
        template <typename T, QueueFullPolicy TFull>
        class OverflowList
        {
        public:
            static constexpr uint32 getCount() { return 0; }
        };

        /** @brief 링이 찬 뒤의 드문 길입니다(잠금 + 목록). */
        template <typename T>
        class OverflowList<T, QueueFullPolicy::Overflow>
        {
        public:
            /** @brief 넘침 목록에 남은 수입니다. 0 이면 넣기 · 꺼내기가 잠금을 보지 않는다. */
            uint32 getCount() const { return _overflowCount.load( std::memory_order_acquire ); }

            template <typename TItem>
            void push( TItem&& item )
            {
                ScopedLock<mutex> lock{ _overflowMutex };
                _listOverflow.push_back( std::forward<TItem>( item ) );
                _overflowCount.store( static_cast<uint32>( _listOverflow.size() - _overflowHead ), std::memory_order_release );
            }

            bool tryPop( T& outItem )
            {
                if ( getCount() == 0 )
                    return false;
                ScopedLock<mutex> lock{ _overflowMutex };
                if ( _overflowHead == _listOverflow.size() )
                    return false;
                outItem = std::move( _listOverflow[_overflowHead] );
                ++_overflowHead;
                if ( _overflowHead == _listOverflow.size() )
                {
                    _listOverflow.clear(); // 저장소는 남겨 다음 넘침이 다시 할당하지 않게 한다
                    _overflowHead = 0;
                }
                else if ( _overflowHead >= kMinCompactCount && _overflowHead * 2 >= _listOverflow.size() )
                {
                    // 넣는 쪽이 계속 앞서면 목록이 끝내 비지 않아, 꺼낸 앞부분이 자리를 차지한 채 목록만 자란다. 꺼낸 몫이 절반을 넘으면 당긴다
                    // (옮기는 수가 꺼낸 수를 넘지 않아 꺼내기 하나의 비용은 그대로다).
                    _listOverflow.erase( _listOverflow.begin(), _listOverflow.begin() + static_cast<ptrdiff_t>( _overflowHead ) );
                    _overflowHead = 0;
                }
                _overflowCount.store( static_cast<uint32>( _listOverflow.size() - _overflowHead ), std::memory_order_release );
                return true;
            }

        private:
            friend struct ::sw::ConcurrentQueueTestAccess; ///< 테스트만 넘침 저장소의 길이를 본다

            static constexpr size_t kMinCompactCount = 64; ///< 꺼낸 몫이 이보다 적으면 당기지 않는다(짧은 목록은 곧 다 비워진다)

            atomic<uint32>          _overflowCount{ 0 };
            mutable mutex           _overflowMutex;
            vector<T> _listOverflow SW_GUARDED_BY( _overflowMutex );
            size_t _overflowHead    SW_GUARDED_BY( _overflowMutex ){ 0 }; ///< 넘침 목록에서 다음에 꺼낼 자리
        };
    } // namespace internal

    /** @brief `ConcurrentQueue` 의 기본 링 크기(칸 수)입니다. */
    inline constexpr uint32 kConcurrentQueueDefaultCapacity = 1024;
    /**
     * @brief 스레드 사이 큐입니다(시퀀스 번호 링).
     * @tparam T        요소 타입
     * @tparam Capacity 링 용량(2의 거듭제곱). `kRuntimeQueueCapacity` 면 만들 때 받는다
     * @tparam TMode   넣고 꺼내는 스레드 수
     * @tparam TFull    링이 찼을 때 넣기가 하는 일
     */
    template <typename T, uint32 Capacity = kConcurrentQueueDefaultCapacity, QueueMode TMode = QueueMode::MultiProducerMultiConsumer, QueueFullPolicy TFull = QueueFullPolicy::Fail>
    class ConcurrentQueue : private internal::Storage<T, Capacity>
    {
        static_assert( ( Capacity & ( Capacity - 1 ) ) == 0, "Capacity must be a power of 2!" );

        using Cell        = internal::Cell<T>;
        using StorageBase = internal::Storage<T, Capacity>;

        static constexpr bool kSingleProducerSingleConsumer = TMode == QueueMode::SingleProducerSingleConsumer;
        static constexpr bool kOverflow                     = TFull == QueueFullPolicy::Overflow;

    public:
        /** @brief `enqueue` 가 돌려주는 값입니다. 넘침 큐는 실패하지 않아 돌려주는 값이 없다. */
        using EnqueueResult = std::conditional_t<kOverflow, void, bool>;

        /** @brief 컴파일 상수 용량 — 슬롯마다 시퀀스를 자기 인덱스로 두고, 위치를 0 으로 맞춥니다. */
        template <uint32 kCapacity = Capacity, std::enable_if_t<kCapacity != kRuntimeQueueCapacity, int> = 0>
        ConcurrentQueue()
            : StorageBase{}
        {
            initializeSlots();
        }

        /** @brief 실행 때 용량 — @p capacity 이상인 2 의 거듭제곱(최소 2)으로 버퍼를 잡고, 슬롯 시퀀스와 위치를 맞춥니다. */
        template <uint32 kCapacity = Capacity, std::enable_if_t<kCapacity == kRuntimeQueueCapacity, int> = 0>
        explicit ConcurrentQueue( uint32 capacity )
            : StorageBase{ capacity }
        {
            initializeSlots();
        }

        /** @brief 버퍼를 그대로 버립니다(잠금 없음). */
        ~ConcurrentQueue() = default;

        /** @brief 복사해서 넣습니다. `Fail` 이면 가득 차 있을 때 false, `Overflow` 면 넘침 목록이 받습니다. */
        SW_INLINE EnqueueResult enqueue( const T& item ) { return enqueueItem( item ); }

        /**
         * @brief 이동해서 넣습니다. 돌려주는 값은 복사해서 넣기와 같습니다.
         * @details `Fail` 큐는 넣기가 실패할 수 있어, 옮길 값은 `tryEnqueue` 로 넘긴다(실패한 값을 부르는 쪽이 다시 쓴다). 복사가 곧 이동인 형식만 여기로 받는다.
         */
        SW_INLINE EnqueueResult enqueue( T&& item )
        {
            static_assert( kOverflow || std::is_trivially_copyable_v<T>, "A Fail queue can reject the item - pass it as an lvalue to tryEnqueue so a rejected item stays with the caller" );
            return enqueueItem( std::move( item ) );
        }

        /**
         * @brief 옮겨서 넣습니다(`Fail` 큐 전용). 넣으면 @p item 을 옮겨 가고 true, 가득 차 있으면 false 이고 @p item 은 그대로입니다.
         * @details 왼값 참조로 받아 "실패하면 옮기지 않는다" 를 형식이 진다. rvalue 로 받으면 그 약속이 주석에만 있어, 구현이 바뀌면 부르는 쪽이 빈 값을 다시 쓴다.
         */
        [[nodiscard]] SW_INLINE bool tryEnqueue( T& item )
        {
            static_assert( kOverflow == false, "An Overflow queue never rejects - use enqueue" );
            return enqueueToRing( std::move( item ) );
        }

        /** @brief 맨 앞 요소를 꺼냅니다(넘침 큐는 링이 비었을 때 넘침 목록). 비어 있으면 false 입니다. */
        SW_INLINE bool dequeue( T& outItem )
        {
            if ( dequeueFromRing( outItem ) )
                return true;
            if constexpr ( kOverflow )
                return _overflow.tryPop( outItem );
            else
                return false;
        }

        /** @brief 대기 중인 항목을 모두 꺼내 outList 뒤에 붙이고, 꺼낸 개수를 반환합니다. */
        uint32 takeAll( vector<T>& outList )
        {
            uint32 popCount = 0;
            T      item{};
            while ( dequeue( item ) )
            {
                outList.push_back( std::move( item ) );
                ++popCount;
            }
            return popCount;
        }

        /** @brief 대기 중인 항목을 최대 maxCount 개까지 꺼내 버퍼에 담고, 꺼낸 개수를 반환합니다. */
        uint32 takeAll( T* pOutBuffer, uint32 maxCount )
        {
            if ( pOutBuffer == nullptr || maxCount == 0 )
                return 0;

            uint32 popCount = 0;
            while ( popCount < maxCount )
            {
                if ( dequeue( pOutBuffer[popCount] ) == false )
                    break;
                ++popCount;
            }
            return popCount;
        }

        /** @brief 남은 요소를 모두 꺼내 버립니다. */
        void clear()
        {
            T dummy{};
            while ( dequeue( dummy ) ) {}
        }

        /**
         * @brief 현재 요소 수(넘침 목록 포함)의 근삿값을 반환합니다. 다른 스레드가 동시에 넣고 빼므로 정확하지 않습니다.
         * @details 두 위치를 따로 읽는다 — 순서가 바뀐 읽기(ARM)나 두 읽기 사이의 넣고 꺼내기로 꼬리가 머리보다 뒤처져 보일 수 있고, 그때는 0 이다(부호 없는 뺄셈이면 42억이 된다).
         */
        SW_INLINE uint32 size() const
        {
            const uint32 head  = _dequeuePosition.load( std::memory_order_relaxed );
            const uint32 tail  = _enqueuePosition.load( std::memory_order_relaxed );
            const int32  count = static_cast<int32>( tail - head );
            return ( count > 0 ? static_cast<uint32>( count ) : 0u ) + _overflow.getCount();
        }

        /** @brief 비어 있는지 반환합니다. */
        SW_INLINE bool empty() const { return size() == 0; }

        /** @brief 링 용량을 반환합니다(실행 때 용량이면 올린 값). 넘침 큐는 넘치면 넘침 목록이 받는다. */
        uint32 capacity() const { return this->getMask() + 1; }

    private:
        friend struct ConcurrentQueueTestAccess; ///< 테스트만 넘침 목록을 본다. 배포 공개 API 에 진단 조회를 두지 않는다

        template <typename TItem>
        SW_INLINE EnqueueResult enqueueItem( TItem&& item )
        {
            if constexpr ( kOverflow )
            {
                if ( _overflow.getCount() == 0 && enqueueToRing( item ) )
                    return;
                _overflow.push( std::forward<TItem>( item ) );
            }
            else
            {
                return enqueueToRing( std::forward<TItem>( item ) );
            }
        }

        /** @brief 링에 넣습니다. 가득 차 있으면 false 이고 @p item 은 그대로입니다. */
        template <typename TItem>
        SW_INLINE bool enqueueToRing( TItem&& item )
        {
            uint32 position{ 0 };
            Cell*  pCell = reserveEnqueueCell( position );
            if ( pCell == nullptr )
                return false;
            pCell->_data = std::forward<TItem>( item );
            pCell->_sequence.store( position + 1, std::memory_order_release );
            return true;
        }

        SW_INLINE bool dequeueFromRing( T& outItem )
        {
            Cell*  pCell{ nullptr };
            uint32 position = _dequeuePosition.load( std::memory_order_relaxed );

            for ( ;; )
            {
                pCell            = &this->getCells()[position & this->getMask()];
                uint32      seq  = pCell->_sequence.load( std::memory_order_acquire );
                const int32 diff = static_cast<int32>( seq - ( position + 1 ) );

                if ( diff == 0 )
                {
                    if constexpr ( kSingleProducerSingleConsumer )
                    {
                        _dequeuePosition.store( position + 1, std::memory_order_relaxed );
                        break;
                    }
                    else if ( _dequeuePosition.compare_exchange_weak( position, position + 1, std::memory_order_relaxed ) )
                    {
                        break;
                    }
                }
                else if ( diff < 0 )
                {
                    return false;
                }
                else
                {
                    position = _dequeuePosition.load( std::memory_order_relaxed );
                }
            }

            outItem = std::move( pCell->_data );
            pCell->_sequence.store( position + this->getMask() + 1, std::memory_order_release );
            return true;
        }

        /** @brief 슬롯마다 시퀀스를 자기 인덱스로 두고, 위치를 0 으로 맞춥니다. */
        void initializeSlots()
        {
            Cell*        pCells    = this->getCells();
            const uint32 cellCount = this->getMask() + 1;
            for ( uint32 slotIndex = 0; slotIndex < cellCount; ++slotIndex )
            {
                pCells[slotIndex]._sequence.store( slotIndex, std::memory_order_relaxed );
            }
            _enqueuePosition.store( 0, std::memory_order_relaxed );
            _dequeuePosition.store( 0, std::memory_order_relaxed );
        }

        /**
         * @brief 넣을 슬롯 하나를 CAS 로 예약합니다. 가득 차 있으면 nullptr 입니다.
         * @note 예약한 슬롯은 호출한 쪽이 값을 쓴 뒤 `_sequence` 를 `outPosition + 1` 로 release 저장해야 소비자에게 보입니다.
         */
        SW_INLINE Cell* reserveEnqueueCell( uint32& outPosition )
        {
            uint32 position = _enqueuePosition.load( std::memory_order_relaxed );
            for ( ;; )
            {
                Cell*        pCell = &this->getCells()[position & this->getMask()];
                const uint32 seq   = pCell->_sequence.load( std::memory_order_acquire );
                const int32  diff  = static_cast<int32>( seq - position );

                if ( diff == 0 )
                {
                    if constexpr ( kSingleProducerSingleConsumer )
                    {
                        _enqueuePosition.store( position + 1, std::memory_order_relaxed );
                        outPosition = position;
                        return pCell;
                    }
                    else if ( _enqueuePosition.compare_exchange_weak( position, position + 1, std::memory_order_relaxed ) )
                    {
                        outPosition = position;
                        return pCell;
                    }
                }
                else if ( diff < 0 )
                {
                    return nullptr;
                }
                else
                {
                    position = _enqueuePosition.load( std::memory_order_relaxed );
                }
            }
        }

    private:
        internal::OverflowList<T, TFull> _overflow; ///< 넘침 큐가 아니면 빈 형식이다
        alignas( constant::memory::kCacheLineBytes ) atomic<uint32> _enqueuePosition{ 0 };
        alignas( constant::memory::kCacheLineBytes ) atomic<uint32> _dequeuePosition{ 0 };
    };
} // namespace sw

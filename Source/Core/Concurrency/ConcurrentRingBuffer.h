/**
 * @file ConcurrentRingBuffer.h
 * @brief 잠금 없이 넣고 다른 스레드가 읽는, 오래된 값을 덮어쓰는 고정 용량 링 버퍼입니다(진단 기록: 프로파일러 타임라인 · 네트워크 흐름 · 크래시 빵부스러기).
 * @details 칸마다 순번 스탬프를 두는 seqlock 이다. 넣는 쪽은 스탬프를 0 으로 내리고 값을 쓴 뒤 스탬프를 "쓴 번호 + 1" 로 올린다. 읽는 쪽은 값을 읽기 전과 후의
 *          스탬프가 그 번호와 같을 때만 값을 받으므로, 쓰는 중이거나 읽는 동안 덮인 칸은 건너뛴다. 값은 64 비트 원자 낱말로 나눠 담아 덮이는 중에 읽어도 데이터 레이스가 아니다.
 *          한 스레드만 받는 링은 `RingBuffer`, 넣고 빼는 큐는 `ConcurrentQueue` 다. 언리얼 Trace 의 스레드 버퍼 · 리눅스 커널 seqlock 과 같은 꼴이다.
 *          넣는 중인 스레드가 용량보다 많으면 한 칸을 두 스레드가 함께 쓸 수 있다(진단 기록이라 받아들인다).
 */
#pragma once
#include "Core/Concurrency/atomic.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"

#include <cstring>
#include <type_traits>

namespace sw
{
    /** @brief 링에 넣는 스레드 수입니다. 하나면 넣을 칸을 원자 덧셈 없이 정합니다. */
    enum class RingWriters : uint8
    {
        Single,   ///< 넣는 스레드가 하나다(스레드마다 링 하나)
        Multiple, ///< 어느 스레드에서나 넣는다
    };

    /**
     * @class ConcurrentRingBuffer
     * @tparam T         값 형식(복사가 바이트 복사인 형식)
     * @tparam TCapacity 용량(2 의 거듭제곱)
     * @tparam TWriters  넣는 스레드 수
     */
    template <typename T, uint32 TCapacity, RingWriters TWriters>
    class ConcurrentRingBuffer
    {
        static_assert( TCapacity > 0 && ( TCapacity & ( TCapacity - 1 ) ) == 0, "ConcurrentRingBuffer capacity must be a power of 2" );
        static_assert( std::is_trivially_copyable<T>::value, "ConcurrentRingBuffer copies values as raw words" );
        static_assert( std::is_default_constructible<T>::value, "ConcurrentRingBuffer rebuilds a value into a default-constructed one" );

        static constexpr uint32 kWordCount = static_cast<uint32>( ( sizeof( T ) + sizeof( uint64 ) - 1 ) / sizeof( uint64 ) );
        static constexpr uint64 kMask      = TCapacity - 1;

    public:
        static constexpr uint32 kCapacity = TCapacity;

        /** @brief 새것으로 넣습니다. 가득 차 있으면 가장 오래된 값을 덮어씁니다. */
        void push( const T& value )
        {
            uint64 writeIndex = 0;
            if constexpr ( TWriters == RingWriters::Multiple )
                writeIndex = _writeCount.fetch_add( 1, std::memory_order_relaxed );
            else
                writeIndex = _writeCount.load( std::memory_order_relaxed );

            uint64 arrWord[kWordCount]{};
            std::memcpy( arrWord, &value, sizeof( T ) );
            Cell& cell = _arrCell[writeIndex & kMask];
            cell._sequence.store( 0, std::memory_order_relaxed );
            std::atomic_thread_fence( std::memory_order_release );
            for ( uint32 wordIndex = 0; wordIndex < kWordCount; ++wordIndex )
            {
                cell._arrWord[wordIndex].store( arrWord[wordIndex], std::memory_order_relaxed );
            }
            cell._sequence.store( writeIndex + 1, std::memory_order_release );

            if constexpr ( TWriters == RingWriters::Single )
                _writeCount.store( writeIndex + 1, std::memory_order_release );
        }

        /**
         * @brief 남은 값을 오래된 것부터 @p visitor( const T& ) 로 넘깁니다. 쓰는 중이거나 읽는 동안 덮인 칸은 건너뜁니다.
         * @details 할당하지 않는다(크래시 처리기가 부른다). 어느 스레드에서나 부른다.
         */
        template <typename TVisitor>
        void forEach( TVisitor&& visitor ) const
        {
            const uint64 written = _writeCount.load( std::memory_order_acquire );
            const uint64 first   = written > TCapacity ? written - TCapacity : 0;
            for ( uint64 readIndex = first; readIndex < written; ++readIndex )
            {
                const Cell&  cell           = _arrCell[readIndex & kMask];
                const uint64 sequenceBefore = cell._sequence.load( std::memory_order_acquire );
                if ( sequenceBefore != readIndex + 1 )
                    continue; // 아직 쓰는 중이거나 다음 바퀴가 덮었다
                uint64 arrWord[kWordCount];
                for ( uint32 wordIndex = 0; wordIndex < kWordCount; ++wordIndex )
                {
                    arrWord[wordIndex] = cell._arrWord[wordIndex].load( std::memory_order_relaxed );
                }
                std::atomic_thread_fence( std::memory_order_acquire );
                if ( cell._sequence.load( std::memory_order_relaxed ) != sequenceBefore )
                    continue;
                T value{};
                std::memcpy( &value, arrWord, sizeof( T ) );
                visitor( static_cast<const T&>( value ) );
            }
        }

        /** @brief 넣은 값을 모두 잊습니다. 넣는 중에 부르면 그 순간 쓰던 값 하나가 남을 수 있습니다. */
        void clear() { _writeCount.store( 0, std::memory_order_release ); }

    private:
        struct Cell
        {
            atomic<uint64> _sequence{ 0 }; ///< 쓴 번호 + 1, 쓰는 중이면 0
            atomic<uint64> _arrWord[kWordCount]{};
        };

        atomic<uint64> _writeCount{ 0 }; ///< 지금까지 넣은 수(넣을 차례의 번호)
        Cell           _arrCell[TCapacity]{};
    };
} // namespace sw

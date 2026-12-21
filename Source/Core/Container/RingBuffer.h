/**
 * @file RingBuffer.h
 * @brief 넣은 차례로 다루는 링 버퍼입니다. 스레드 모델(`RingThreading`)을 템플릿 인자로 고르고, 가득 찼을 때 하는 일은 스레드 모델이 정합니다.
 * @details 고정 용량은 2 의 거듭제곱이라 위치를 나머지 대신 마스크로 셉니다. 스레드 모델마다 넘침 정책이 하나뿐이다.
 *          - `SingleThread`(가장 오래된 값을 덮는다): 최근 N 개의 기록(프레임 시간, 지연 표본, 입력 기록, 서버 틱 · 상태 해시 이력). 첨자 · 순회 · `popFront` 가 있고,
 *            용량을 실행 중에 정하려면 `kRingDynamicCapacity` 를 준다.
 *          - `SingleProducerSingleConsumer`(빈 자리만큼만 넣는다 — 소비자가 가장 오래된 칸을 읽는 중일 수 있다): 생산자 하나가 묶음으로 넣고 소비자 하나가 묶음으로 꺼낸다(오디오 샘플, 언리얼 `Audio::TCircularAudioBuffer`).
 *            위치는 늘기만 하는 `uint32` 라 2^32 에서 넘쳐도 차(`write - read`)와 마스크가 맞다. 용량을 실행 중에 정하려면 `kRingDynamicCapacity` 를 준다.
 *          - `SeqlockSingleWriter` · `SeqlockMultipleWriters`(가장 오래된 값을 덮는다 — 쓰기는 읽기를 기다리지 않는다): 잠금 없이 넣고 다른 스레드가 읽는 진단 기록(프로파일러, 네트워크 흐름, 크래시 빵부스러기).
 *            칸마다 순번을 두는 seqlock(`SeqlockCell`)이다(언리얼 Trace 의 스레드 버퍼, 리눅스 커널 seqlock).
 *          정책마다 저장 꼴(평범한 배열, 캐시 라인을 뗀 원자 위치 둘, 칸마다 원자 낱말)이 달라 스레드 모델마다 부분 특수화로 둔다. 한 꼴로 합치면 단일 스레드 링도 원자 연산 값을 낸다.
 *          키(틱 · 시퀀스)로 칸을 찾는 링은 `KeyedRingBuffer`, 여러 스레드가 넣고 빼는 큐는 `ConcurrentQueue` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/SeqlockCell.h"
#include "Core/Concurrency/SpinLock.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/IndexIterator.h"
#include "Core/Container/array.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include <type_traits>

namespace sw
{
    /** @brief 링을 만지는 스레드 모델입니다. */
    enum class RingThreading : uint8
    {
        SingleThread,                 ///< 한 스레드만 만진다
        SingleProducerSingleConsumer, ///< 넣는 스레드 하나, 꺼내는 스레드 하나(위치는 원자 정수, 바깥 소비자에게 주소를 연다)
        SeqlockSingleWriter,          ///< 넣는 스레드 하나, 읽기는 어느 스레드에서나(넣을 칸을 원자 덧셈 없이 정한다)
        SeqlockMultipleWriters,       ///< 넣기와 읽기 모두 어느 스레드에서나
    };

    /** @brief 용량을 실행 중에 정하는 링의 용량 인자입니다(`std::dynamic_extent` 자리). */
    constexpr uint32 kRingDynamicCapacity = 0;

    /**
     * @class RingBuffer
     * @brief seqlock 진단 링입니다(`SeqlockSingleWriter` · `SeqlockMultipleWriters`). 다른 스레드 모델은 아래 부분 특수화입니다.
     * @details 칸마다 `SeqlockCell` 이고 칸 순번은 "쓴 번호 + 1" 이다. 읽는 쪽은 그 순번만 받으므로 쓰는 중이거나 읽는 동안 덮인 칸은 건너뛴다.
     *          seqlock 의 규약은 쓰기가 하나일 때만 성립한다. `SeqlockMultipleWriters` 는 리눅스 커널 `seqlock_t` 처럼 쓰기끼리 잠금으로 한 줄로 세우고
     *          (잠금 없이 칸을 다투면 한 바퀴 차이 나는 두 쓰기가 같은 칸에 섞여 쓴다), 읽기는 잠그지 않는다. 멈춘 스레드를 대신 보고하는 쪽은 `tryPushWithoutWaiting`.
     * @tparam T          값 형식(복사가 바이트 복사인 형식)
     * @tparam TCapacity  용량(2 의 거듭제곱)
     * @tparam TThreading 스레드 모델(넘침 정책도 이것이 정한다)
     */
    template <typename T, uint32 TCapacity, RingThreading TThreading = RingThreading::SingleThread>
    class RingBuffer
    {
        static_assert( TThreading == RingThreading::SeqlockSingleWriter || TThreading == RingThreading::SeqlockMultipleWriters, "the primary RingBuffer is the seqlock ring" );
        static_assert( TCapacity != kRingDynamicCapacity && ( TCapacity & ( TCapacity - 1 ) ) == 0, "a seqlock RingBuffer needs a fixed power-of-2 capacity" );
        static_assert( std::is_default_constructible<T>::value, "a seqlock RingBuffer rebuilds a value into a default-constructed one" );

        static constexpr uint64 kMask = TCapacity - 1;

    public:
        /** @brief 새것으로 넣습니다. 가득 차 있으면 가장 오래된 값을 덮어씁니다. `SeqlockMultipleWriters` 는 다른 쓰기가 끝나기를 잠깐 기다립니다. */
        void push( const T& value )
        {
            if constexpr ( TThreading == RingThreading::SeqlockMultipleWriters )
            {
                ScopedLock<SpinLock> lock{ _writerLock };
                pushAsSoleWriter( value );
            }
            else
            {
                pushAsSoleWriter( value );
            }
        }

        /**
         * @brief 다른 쓰기를 기다리지 않고 넣습니다. 다른 스레드가 쓰는 중이면 넣지 않고 false 입니다.
         * @details 멈춘 스레드를 대신해 보고하는 쪽(행 감시)이 쓴다 — 멈춘 스레드가 쓰기 잠금을 쥔 채 섰어도 보고가 막히지 않는다.
         */
        [[nodiscard]] bool tryPushWithoutWaiting( const T& value )
        {
            static_assert( TThreading == RingThreading::SeqlockMultipleWriters, "only a multiple-writer ring has other writers to wait for" );
            if ( _writerLock.try_lock() == false )
                return false;
            pushAsSoleWriter( value );
            _writerLock.unlock();
            return true;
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
                T value{};
                if ( _arrCell[readIndex & kMask].tryRead( value, readIndex + 1 ) ) // 아직 쓰는 중이거나 다음 바퀴가 덮은 칸은 건너뛴다
                    visitor( static_cast<const T&>( value ) );
            }
        }

        /** @brief 넣은 값을 모두 잊습니다. 넣는 중에 부르면 그 순간 쓰던 값 하나가 남을 수 있습니다. */
        void clear() { _writeCount.store( 0, std::memory_order_release ); }

        static constexpr uint32 capacity() { return TCapacity; }

    private:
        static constexpr SeqlockWriters kWriters = TThreading == RingThreading::SeqlockMultipleWriters ? SeqlockWriters::Multiple : SeqlockWriters::Single;

        /** @brief 쓰기가 하나뿐일 때의 넣기입니다. 칸 순번은 "쓴 번호 + 1" 이다. 여러 쓰기 링은 `_writerLock` 을 쥐고 부릅니다. */
        void pushAsSoleWriter( const T& value )
        {
            const uint64 writeIndex = _writeCount.load( std::memory_order_relaxed );
            if constexpr ( kWriters == SeqlockWriters::Multiple )
                _arrCell[writeIndex & kMask].writeSerialized( value, writeIndex + 1 );
            else
                _arrCell[writeIndex & kMask].write( value, writeIndex + 1 ); // 칸이 단일 쓰기 약속을 검사한다
            _writeCount.store( writeIndex + 1, std::memory_order_release );
        }

    private:
        atomic<uint64>           _writeCount{ 0 }; ///< 지금까지 넣은 수(넣을 차례의 번호)
        SpinLock                 _writerLock;      ///< 여러 쓰기를 한 줄로 세운다(리눅스 커널 seqlock_t 의 쓰기 잠금). 읽기는 잡지 않는다
        SeqlockCell<T, kWriters> _arrCell[TCapacity]{};
    };

    /**
     * @brief 한 스레드만 만지는 링입니다. 가득 차면 가장 오래된 값을 덮어쓰고, 오래된 것부터 새것 순서로 순회합니다.
     * @details 고정 용량(2 의 거듭제곱, 배열)과 실행 중 용량(`kRingDynamicCapacity`, `initialize` 가 정한다 — 설정 값 · 명령줄로 정하는 기록)이 같은 꼴이다.
     *          실행 중 용량은 2 의 거듭제곱이 아니어도 되고 0 이면 넣어도 남지 않는다(꺼짐).
     * @tparam T 요소 타입(기본 생성 가능)
     */
    template <typename T, uint32 TCapacity>
    class RingBuffer<T, TCapacity, RingThreading::SingleThread>
    {
        static constexpr bool kFixed = TCapacity != kRingDynamicCapacity;
        static_assert( ( TCapacity & ( TCapacity - 1 ) ) == 0, "a fixed single-thread RingBuffer needs a power-of-2 capacity" );
        using Storage = std::conditional_t<kFixed, array<T, TCapacity>, vector<T>>;

        template <typename, typename>
        friend class internal::IndexIterator;

    public:
        using value_type = T;
        /** @brief 오래된 것부터 새것 순서로 도는 반복자입니다. */
        using iterator       = internal::IndexIterator<RingBuffer, T>;
        using const_iterator = internal::IndexIterator<const RingBuffer, const T>;

        RingBuffer()
            : _arrItem{}
            , _head{ 0 }
            , _count{ 0 }
        {
        }

        /** @brief (실행 중 용량) 용량을 @p capacity 개로 정하고 비웁니다. 0 이면 꺼진 링이다. */
        void initialize( uint32 capacity )
        {
            static_assert( kFixed == false, "a fixed-capacity RingBuffer is sized by its type" );
            _arrItem.assign( capacity, T{} );
            _capacity = capacity;
            clear();
        }

        /** @brief 새것으로 넣습니다. 가득 차 있으면 가장 오래된 값을 덮어씁니다. 꺼진 링(실행 중 용량 0)은 넣지 않습니다. */
        void push( const T& item )
        {
            const uint32 capacity = getCapacity();
            if ( capacity == 0 )
                return;
            if ( _count == capacity ) // 가득 찬 지연선: 가장 오래된 칸을 덮고 시작을 민다
            {
                _arrItem.data()[_head] = item;
                _head                  = wrap( _head + 1 );
                return;
            }
            _arrItem.data()[allocateSlot()] = item;
        }
        void push( T&& item )
        {
            if ( getCapacity() > 0 )
                _arrItem[allocateSlot()] = std::move( item );
        }

        /** @brief 가장 오래된 값을 뺍니다. 비어 있으면 부르지 않습니다. */
        void popFront()
        {
            SW_CHECK_INDEX( 0, _count );
            // 검사는 배포에서 사라진다. 빈 링에서 `--_count` 가 감기면 size() 가 UINT32_MAX 가 된다(vector::pop_back 과 같은 가드).
            if ( _count == 0 )
                return;
            _head = wrap( _head + 1 );
            --_count;
        }

        /** @brief 넣은 값을 모두 잊습니다. 슬롯의 값은 다음 `push` 가 덮어씁니다. */
        void clear()
        {
            _head  = 0;
            _count = 0;
        }

        /**
         * @brief 용량 전체를 @p value 로 채워 가득 찬 링으로 만듭니다(지연선의 첫 상태: 읽으면 @p value, 넣으면 가장 오래된 값을 밀어낸다).
         * @details `clear` 는 슬롯 값을 지우지 않으므로 지연선을 처음 값으로 되돌리는 길은 이것이다.
         */
        void fill( const T& value )
        {
            for ( uint32 slot = 0; slot < getCapacity(); ++slot )
            {
                _arrItem[slot] = value;
            }
            _head  = 0;
            _count = getCapacity();
        }

        /**
         * @brief 들어 있는 값의 수를 @p count 로 맞춥니다(`vector::resize` 처럼). 줄이면 가장 새 값부터 버리고, 늘리면 새 자리에 `T{}` 를 넣습니다.
         * @details 반사 · 레이아웃 직렬화기가 읽은 개수만큼 자리를 만들 때 쓴다. @p count 는 용량을 넘지 않는다.
         */
        void resize( uint32 count )
        {
            SW_CHECK_INDEX_OR_END( count, getCapacity() );
            while ( _count < count )
            {
                _arrItem[wrap( _head + _count )] = T{};
                ++_count;
            }
            _count = count;
        }

        /** @brief @p index 번째 값입니다. 0 이 가장 오래된 값, `size() - 1` 이 가장 새 값입니다. */
        T& operator[]( uint32 index )
        {
            SW_CHECK_INDEX( index, _count );
            return _arrItem.data()[wrap( _head + index )]; // 슬롯은 위 검사와 `wrap` 이 이미 지켰다 — 컨테이너의 두 번째 검사 · 레이스 탐지를 거치지 않는다
        }
        const T& operator[]( uint32 index ) const
        {
            SW_CHECK_INDEX( index, _count );
            return _arrItem.data()[wrap( _head + index )];
        }
        /** @brief 가장 오래된 값입니다(슬롯 `_head` 를 바로 읽는다 — 샘플마다 도는 오디오 지연선의 핫 패스라 `operator[]` 의 범위 검사 · 접기를 거치지 않는다). */
        T& front()
        {
            SW_ASSERT( _count > 0 );
            return _arrItem.data()[_head];
        }
        const T& front() const
        {
            SW_ASSERT( _count > 0 );
            return _arrItem.data()[_head];
        }
        T&       back() { return ( *this )[_count - 1]; }
        const T& back() const { return ( *this )[_count - 1]; }

        uint32 size() const { return _count; }
        bool   empty() const { return _count == 0; }
        bool   full() const { return _count == getCapacity(); }
        /** @brief 고정 용량입니다(형식이 정한다). 실행 중 용량은 `getCapacity` 다. */
        static constexpr uint32 capacity()
        {
            static_assert( kFixed, "a dynamic-capacity RingBuffer reports its capacity with getCapacity()" );
            return TCapacity;
        }
        /** @brief 지금 용량입니다(고정 용량이면 형식의 값, 고정 용량의 나머지는 컴파일러가 마스크로 바꾼다). */
        uint32 getCapacity() const
        {
            if constexpr ( kFixed )
                return TCapacity;
            else
                return _capacity; // 컨테이너의 `size()` 는 레이스 탐지를 거쳐 샘플마다 부르면 비싸다
        }

        iterator       begin() { return { this, 0 }; }
        iterator       end() { return { this, _count }; }
        const_iterator begin() const { return { this, 0 }; }
        const_iterator end() const { return { this, _count }; }

    private:
        /** @brief 반복자(`internal::IndexIterator`)가 역참조하는 칸입니다. 0 이 가장 오래된 값입니다. */
        T*       getIteratorSlot( size_t index ) { return &( *this )[static_cast<uint32>( index )]; }
        const T* getIteratorSlot( size_t index ) const { return &( *this )[static_cast<uint32>( index )]; }

        /**
         * @brief 슬롯 번호를 [0, 용량) 으로 접습니다. 고정 용량은 마스크, 실행 중 용량은 비교와 뺄셈입니다(나눗셈이 없다 — 용량이 2 의 거듭제곱이 아니어도 된다).
         * @details 넣는 값은 늘 `< 2 * 용량` 이다(시작 `< 용량` 에 `<= 용량` 을 더한다).
         */
        uint32 wrap( uint32 index ) const
        {
            if constexpr ( kFixed )
                return index & ( TCapacity - 1 );
            else
                return index >= getCapacity() ? index - getCapacity() : index;
        }

        /** @brief 새 값이 들어갈 슬롯을 돌려줍니다. 가득 차 있으면 가장 오래된 슬롯이며 시작을 한 칸 민다. */
        uint32 allocateSlot()
        {
            if ( _count == getCapacity() )
            {
                const uint32 slot = _head;
                _head             = wrap( _head + 1 );
                return slot;
            }
            const uint32 slot = wrap( _head + _count );
            ++_count;
            return slot;
        }

    private:
        Storage _arrItem;
        uint32  _head;                  ///< 가장 오래된 값의 슬롯
        uint32  _count;                 ///< 들어 있는 값의 수
        uint32  _capacity{ TCapacity }; ///< 용량(실행 중 용량은 `initialize` 가 정한다)
    };

    /**
     * @brief 단일 생산자 · 단일 소비자 링입니다. `push` 는 생산자 스레드 하나, `pop` 은 소비자 스레드 하나에서만 부릅니다.
     * @details 웹 오디오 백엔드는 소비자가 C++ 가 아니라 AudioWorklet 의 JS 다(`Engine/Audio/Web/WebAudioBackend.js`). 그쪽이 같은 규칙으로 읽도록
     *          위치와 값의 주소를 내준다(`getReadIndexAddress` …). 위치 규칙을 바꾸면 그 JS 도 함께 바꾼다.
     *          원소 하나씩 옮기고 용량이 컴파일 때 정해지는 `ConcurrentQueue` 와 달리 값을 묶음으로 옮기고, 용량을 실행 중에 정할 수 있고, 바깥 소비자에게 배열을 연다.
     * @tparam T         값 형식(기본 생성 가능)
     * @tparam TCapacity 용량(2 의 거듭제곱), `kRingDynamicCapacity` 면 생성자가 받는다
     */
    template <typename T, uint32 TCapacity>
    class RingBuffer<T, TCapacity, RingThreading::SingleProducerSingleConsumer>
    {
        static_assert( ( TCapacity & ( TCapacity - 1 ) ) == 0, "an SPSC RingBuffer capacity must be a power of 2 (or kRingDynamicCapacity)" );
        // 바깥 소비자(JS `Atomics` 의 Int32Array)가 위치를 4 바이트 정수로 읽는다.
        static_assert( sizeof( atomic<uint32> ) == sizeof( uint32 ), "the outside consumer reads the indices as plain 32-bit words" );
        /** @brief 두 위치를 떼어 놓는 간격(바이트)으로, x64 · ARM64 · Wasm 엔진이 도는 CPU 의 캐시 라인입니다. */
        static constexpr size_t kIndexAlignment = 64;

    public:
        /** @brief 고정 용량 링을 만듭니다. */
        RingBuffer()
            : RingBuffer( TCapacity, 0 )
        {
            static_assert( TCapacity != kRingDynamicCapacity, "a dynamic-capacity RingBuffer takes its capacity in the constructor" );
        }
        /** @brief 값 @p capacity 개 이상을 담는 링을 만듭니다. 용량은 2 의 거듭제곱으로 올립니다(0 이나 2^31 초과는 오류로 멈춘다). */
        explicit RingBuffer( uint32 capacity )
            : RingBuffer( roundUpCapacity( capacity ), 0 )
        {
            static_assert( TCapacity == kRingDynamicCapacity, "a fixed-capacity RingBuffer takes no capacity argument" );
        }
        ~RingBuffer() = default;

        RingBuffer( const RingBuffer& )            = delete;
        RingBuffer& operator=( const RingBuffer& ) = delete;
        RingBuffer( RingBuffer&& )                 = delete;
        RingBuffer& operator=( RingBuffer&& )      = delete;

        /** @brief (생산자) 값을 넣습니다. 빈 자리만큼만 넣고 넣은 개수를 돌려줍니다(가득 차면 0). */
        uint32 push( vector_reference<const T> listValue )
        {
            const uint32 writeIndex = _writeIndex.load( std::memory_order_relaxed ); // 이 위치는 생산자만 바꾼다
            const uint32 readIndex  = _readIndex.load( std::memory_order_acquire );  // 소비자가 다 읽은 칸만 덮는다
            const uint32 freeCount  = _capacity - ( writeIndex - readIndex );
            const uint32 pushCount  = static_cast<uint32>( listValue.size() ) < freeCount ? static_cast<uint32>( listValue.size() ) : freeCount;
            for ( uint32 offset = 0; offset < pushCount; ++offset )
            {
                _arrValue[( writeIndex + offset ) & _mask] = listValue[offset];
            }
            _writeIndex.store( writeIndex + pushCount, std::memory_order_release ); // 값을 다 쓴 뒤 보인다
            return pushCount;
        }

        /** @brief (소비자) 값을 꺼냅니다. 있는 만큼만 꺼내고 꺼낸 개수를 돌려줍니다(비면 0). */
        uint32 pop( vector_reference<T> outListValue )
        {
            const uint32 readIndex  = _readIndex.load( std::memory_order_relaxed );  // 이 위치는 소비자만 바꾼다
            const uint32 writeIndex = _writeIndex.load( std::memory_order_acquire ); // 생산자가 다 쓴 칸만 읽는다
            const uint32 available  = writeIndex - readIndex;
            const uint32 popCount   = static_cast<uint32>( outListValue.size() ) < available ? static_cast<uint32>( outListValue.size() ) : available;
            for ( uint32 offset = 0; offset < popCount; ++offset )
            {
                outListValue[offset] = _arrValue[( readIndex + offset ) & _mask];
            }
            _readIndex.store( readIndex + popCount, std::memory_order_release ); // 읽은 칸을 생산자에게 돌려준다
            return popCount;
        }

        /** @brief 꺼낼 수 있는 값의 수입니다(언리얼 `Num`). 다른 쪽 스레드가 움직이는 중이면 그 순간의 값입니다. */
        uint32 size() const
        {
            const uint32 readIndex  = _readIndex.load( std::memory_order_acquire );
            const uint32 writeIndex = _writeIndex.load( std::memory_order_acquire );
            return writeIndex - readIndex;
        }
        bool empty() const { return size() == 0; }
        /** @brief 용량(2 의 거듭제곱)입니다. 넣을 수 있는 수는 `capacity() - size()` 입니다. */
        uint32 capacity() const { return _capacity; }

        /** @brief (바깥 소비자) 읽기 위치의 주소입니다. 소비자가 꺼낸 뒤 늘리고, 생산자는 여기서 자리가 나기를 기다린다(`memory.atomic.wait32`). */
        uint32* getReadIndexAddress() { return reinterpret_cast<uint32*>( &_readIndex ); }
        /** @brief (바깥 소비자) 쓰기 위치의 주소입니다. 생산자가 값을 쓴 뒤 늘린다. */
        uint32* getWriteIndexAddress() { return reinterpret_cast<uint32*>( &_writeIndex ); }
        /** @brief (바깥 소비자) 값 배열의 첫 원소입니다(길이 `capacity`). */
        T* data() { return _arrValue.get(); }

    private:
        /** @brief 2 의 거듭제곱이 된 @p capacity 로 만듭니다. 둘째 인자는 공용 생성자와 가르는 표지입니다. */
        RingBuffer( uint32 capacity, int32 )
            : _arrValue{ make_unique<T[]>( capacity ) }
            , _capacity{ capacity }
            , _mask{ capacity - 1 }
            , _readIndex{ 0 }
            , _writeIndex{ 0 }
        {
        }

        /** @brief @p capacity 이상인 가장 작은 2 의 거듭제곱입니다. 0 이거나 2^31 을 넘으면 프로그램 결함이다. */
        static uint32 roundUpCapacity( uint32 capacity )
        {
            constexpr uint32 kMaxCapacity = 1u << 31;
            if ( capacity == 0 || capacity > kMaxCapacity )
                SW_LOW_LEVEL_FATAL( "RingBuffer capacity %u is outside [1, 2^31]", capacity );
            return MathUtil::roundUpToPowerOfTwo( capacity );
        }

    private:
        unique_ptr<T[]> _arrValue; ///< 값 배열입니다(`_capacity` 개). 생산자와 소비자가 서로 다른 칸을 동시에 만지므로 레이스 탐지 컨테이너를 쓰지 않는다.
        uint32          _capacity; ///< 용량(2 의 거듭제곱)입니다.
        uint32          _mask;     ///< `_capacity - 1` 입니다.
        // 생산자와 소비자가 서로의 캐시 라인을 무효화하지 않도록 떨어뜨린다(`ConcurrentQueue` 와 같다).
        alignas( kIndexAlignment ) atomic<uint32> _readIndex;  ///< 소비자가 다음에 읽을 위치입니다.
        alignas( kIndexAlignment ) atomic<uint32> _writeIndex; ///< 생산자가 다음에 쓸 위치입니다.
    };
} // namespace sw

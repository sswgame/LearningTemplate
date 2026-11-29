/**
 * @file IDAllocator.h
 * @brief id · 인덱스를 내주는 할당기 한 벌입니다. 재사용 여부는 정책 인자(`IDPolicy`)로 고릅니다.
 * @details 두 정책:
 *          - `IDPolicy::Monotonic`(기본): 한 번 내준 id 를 다시 쓰지 않습니다. 0 은 늘 무효이고 1 부터 1 씩 늘며, 감기면 단언합니다.
 *            요청 · 타이머 · 구독처럼 끝난 뒤에도 옛 id 가 다른 대상을 가리키면 안 되는 곳이 씁니다. 손으로 `_nextID++` 를 쓰면
 *            0 에서 시작하는 실수(무효 값을 내줌)와 감김(옛 id 와 겹침)을 매번 따로 막아야 합니다.
 *            @p TID 는 부호 없는 정수나 그것을 바탕으로 한 `enum class`(`enum class RequestID : uint32`)이고, `enum class` 면 다른 종류의 id 와 섞어 넘길 수 없습니다.
 *          - `IDPolicy::AtomicMonotonic`: Monotonic 과 계약이 같고 여러 스레드가 잠금 없이 동시에 받습니다(`fetch_add` 하나, relaxed).
 *            델리게이트 핸들 · 로그 순번 · 크래시 처리기 구독처럼 문맥 없이 어디서나 불리는 번호 공간이 씁니다. 번호는 겹치지 않기만 하고
 *            다른 메모리를 동기화하지 않습니다(번호를 실어 나르는 쪽이 따로 동기화한다). 칸은 lock-free 여야 합니다(시그널 처리기에서 읽힌다).
 *          - `IDPolicy::Reuse`: 반납된 인덱스를 마지막에 반납된 것부터(LIFO) 다시 내주고, 없으면 등록 컨테이너 크기를 새 인덱스로 씁니다. 0 도 유효합니다.
 *            RHI bindless 인덱스(셰이더에 그대로 넘기는 uint32), 씬 · 공간 자료구조의 노드 슬롯, 게임 키트의 유닛 슬롯, `SlotHandleTable` 의 빈 칸이 씁니다.
 *            등록 컨테이너(인덱스가 가리키는 값의 배열)는 부르는 쪽이 소유하고 `allocate` · `release` 에 참조로 넘깁니다.
 *
 *          다시 쓰되 옛 핸들을 가려야 하면 `SlotHandleTable`(Reuse + 세대)을 씁니다. 언리얼 `TSparseArray` 의 빈 칸 목록 · `FRHIDescriptorAllocator` 자리입니다.
 *          AtomicMonotonic 밖에는 잠금이 없습니다. 스레드 안전은 부르는 쪽 책임입니다.
 */
#pragma once
#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief `IDAllocator` 의 재사용 정책입니다. */
    enum class IDPolicy : uint8
    {
        Monotonic,       ///< 다시 쓰지 않는다. 1 부터 늘고 0 은 무효
        AtomicMonotonic, ///< Monotonic 과 같고 여러 스레드가 잠금 없이 받는다
        Reuse,           ///< 반납된 인덱스를 LIFO 로 다시 쓴다. 0 부터
    };

    /**
     * @class IDAllocator
     * @brief Monotonic · AtomicMonotonic 판입니다(Reuse 는 아래 특수화). 두 판은 칸 형식만 다르고 계약 · 값 줄이 같습니다.
     * @tparam TID     부호 없는 정수 형식이나 그것을 바탕으로 한 열거형(Reuse 는 부호 없는 정수만)
     * @tparam kPolicy 재사용 정책
     */
    template <typename TID, IDPolicy kPolicy = IDPolicy::Monotonic>
    class IDAllocator
    {
        using ValueType = typename std::conditional_t<std::is_enum_v<TID>, std::underlying_type<TID>, std::enable_if<true, TID>>::type;
        static_assert( std::is_integral_v<ValueType> && std::is_unsigned_v<ValueType>, "IDAllocator needs an unsigned integer id or an enum based on one" );

        static constexpr bool kAtomic = kPolicy == IDPolicy::AtomicMonotonic;
        // 크래시 처리기 · 할당 훅이 문맥 없이 부르므로 잠금으로 흉내 내는 원자(lock 이 든 libatomic)는 받지 않는다.
        static_assert( kAtomic == false || std::atomic<ValueType>::is_always_lock_free, "IDAllocator<..., AtomicMonotonic> needs a lock-free atomic" );
        using StorageType = std::conditional_t<kAtomic, atomic<ValueType>, ValueType>;

    public:
        /** @brief 무효 id(0)입니다. */
        static constexpr TID kInvalid = static_cast<TID>( 0 );

        /** @brief 첫 값 1 로 둡니다. constexpr 이라 이름공간 범위 칸이 상수 초기화된다(로그 · 할당 훅이 정적 초기화 전에도 부른다). */
        constexpr IDAllocator()
            : _next{ 1 }
        {
        }

        /** @brief 새 id 를 내줍니다. 0 이 아니고 이 할당기에서 처음 나온 값입니다. 값이 끝까지 차 감기면 단언합니다(옛 id 와 겹친다). */
        [[nodiscard]] TID allocate()
        {
            ValueType value{ 0 };
            if constexpr ( kAtomic )
                value = _next.fetch_add( 1, std::memory_order_relaxed );
            else
                value = _next++;
            SW_ASSERT( value != 0 );
            return static_cast<TID>( value );
        }

        /** @brief 다음에 내줄 값입니다(내지 않는다). 저장 · 핫 리로드가 그대로 적었다가 `restore` 로 되돌리고, "이 값 이상은 읽은 뒤에 나왔다" 를 가르는 쪽이 읽습니다. */
        ValueType getNextValue() const
        {
            if constexpr ( kAtomic )
                return _next.load( std::memory_order_relaxed );
            else
                return _next;
        }

        /** @brief 저장해 둔 `getNextValue` 로 되돌립니다. 0 은 받지 않습니다(무효 id 를 내주게 된다). */
        void restore( ValueType nextValue )
        {
            SW_ASSERT( nextValue != 0 );
            if constexpr ( kAtomic )
                _next.store( nextValue, std::memory_order_relaxed );
            else
                _next = nextValue;
        }

        /** @brief 정해 둔 id @p id(세이브 · 복사본)를 쓴다고 알립니다. 다음 값을 그 뒤로 밉니다(이미 뒤면 그대로). 끝 값이면 감기므로 단언합니다. */
        void reserve( TID id )
        {
            const ValueType after = static_cast<ValueType>( static_cast<ValueType>( id ) + 1 );
            SW_ASSERT( after != 0 );
            if constexpr ( kAtomic )
                _next.fetch_max( after, std::memory_order_relaxed );
            else if ( _next < after )
                _next = after;
        }

        /**
         * @brief 상태 코덱입니다. 다음에 내줄 값 하나를 놓고, 읽으면 그 값으로 되돌려 저장 전에 낸 id 를 다시 내주지 않는다. 0 은 거절한다.
         * @details Core 는 StateIO 아래 층이라 형식 인자로 받는다(`StateIO::findStateValue` 가 `serializeState` 로 찾는다). 언리얼 `TStructOpsTypeTraits::WithSerializer` 자리다.
         */
        template <typename TStateIO>
        void serializeState( TStateIO& io )
        {
            ValueType nextValue = getNextValue();
            io.value( nextValue );
            if ( io.isReading() && io.check( nextValue != 0 ) )
                restore( nextValue );
        }

    private:
        StorageType _next;
    };

    template <typename TID>
    class IDAllocator<TID, IDPolicy::Reuse>
    {
        static_assert( std::is_integral_v<TID> && std::is_unsigned_v<TID>, "IDAllocator<..., Reuse> needs an unsigned integer index" );

    public:
        IDAllocator()
            : _listIndex{}
        {
        }

        /**
         * @brief 빈 슬롯이 있으면 마지막에 반납된 것을 꺼냅니다.
         * @return 꺼냈으면 true. 비어 있으면 false 이고 outIndex 는 그대로입니다.
         * @details 새 인덱스를 등록 컨테이너 크기가 아닌 다른 것(카운터 · 용량 검사)으로 정하는 쪽이 씁니다.
         */
        [[nodiscard]] bool tryPop( TID& outIndex )
        {
            if ( _listIndex.empty() )
                return false;
            outIndex = _listIndex.back();
            _listIndex.pop_back();
            return true;
        }

        /**
         * @brief 빈 슬롯을 재사용하거나 새 인덱스(등록 컨테이너의 크기)를 계산만 합니다. 저장은 부르는 쪽이 합니다.
         * @details 등록 값을 만들기 전에 인덱스부터 알아야 하는 경우(인덱스 범위 검사 뒤 분기, 병렬 컨테이너 여럿에 나눠 쓰기)에
         *          `allocate` 대신 이것을 씁니다. 등록 컨테이너는 `size()` 만 읽으므로 vector 가 아니어도 됩니다.
         */
        template <typename TContainer>
        [[nodiscard]] TID reserve( const TContainer& listRegistered )
        {
            TID index{ 0 };
            if ( tryPop( index ) )
                return index;
            return static_cast<TID>( listRegistered.size() );
        }

        /** @brief 빈 슬롯을 재사용하거나 새로 늘려서 value 를 저장하고 인덱스를 반환합니다. */
        template <typename T>
        TID allocate( vector<T>& listRegistered, T value )
        {
            const TID index = reserve( listRegistered );
            if ( index >= listRegistered.size() )
                listRegistered.resize( index + 1 );
            listRegistered[index] = std::move( value );
            return index;
        }

        /**
         * @brief 범위 안이면 이전 값을 반환하고 슬롯을 clearValue 로 비운 뒤 빈 슬롯으로 돌려받습니다.
         * @return 비우기 전의 값. 범위 밖이거나 이미 비어 있으면 clearValue.
         * @details 이미 빈 슬롯을 다시 반납하면 스택에 같은 인덱스가 두 번 들어가고, 다음 두 번의 할당이 그 인덱스를 서로 다른 대상에
         *          발급합니다. 그래서 거절하고, Debug 에서는 단언으로 알립니다(Container 는 Log 아래 층이라 로그를 쓰지 않습니다).
         * @note `T` 는 `clearValue` 와 `==` 로 비교할 수 있어야 합니다. "비었다" 를 알아야 하기 때문입니다.
         */
        template <typename T>
        T release( vector<T>& listRegistered, TID index, T clearValue = T{} )
        {
            if ( index >= listRegistered.size() )
                return clearValue;

            if ( listRegistered[index] == clearValue )
            {
                SW_ASSERT( false && "IDAllocator<Reuse>::release: the slot is already free; ignoring the duplicate release" );
                return clearValue;
            }

            T old                 = std::move( listRegistered[index] );
            listRegistered[index] = clearValue;
            _listIndex.push_back( index );
            return old;
        }

        /**
         * @brief 슬롯 하나를 빈 슬롯으로 돌려받습니다.
         * @details "이미 비었는가" 를 등록 값으로 물을 수 없는 표(세대 · 점유 비트를 슬롯에 따로 드는 표, 등록 값이 여럿으로 갈린 표)가
         *          점유를 푼 바로 그 자리에서 부릅니다. 이중 반납은 그 표의 세대 · 점유 검사가 막습니다. 등록 값으로 물을 수 있으면 `release` 를 씁니다.
         */
        void push( TID index ) { _listIndex.push_back( index ); }

        size_t size() const { return _listIndex.size(); }
        bool   empty() const { return _listIndex.empty(); }
        /** @brief 빈 슬롯을 모두 잊습니다(등록 컨테이너를 함께 비우는 쪽이 부릅니다). */
        void clear() { _listIndex.clear(); }

        /** @brief 빈 슬롯 스택(아래가 먼저 반납된 것)입니다. 저장 · 검사가 읽습니다. */
        const vector<TID>& getIndices() const { return _listIndex; }
        /** @brief 저장본에서 읽은 스택으로 바꿉니다. 등록 컨테이너와 맞는지(범위 · 중복 · 빈 칸)는 부르는 쪽이 먼저 확인합니다. */
        void restore( vector<TID>&& listIndex ) { _listIndex = std::move( listIndex ); }

    private:
        vector<TID> _listIndex; ///< 빈 슬롯 인덱스. 끝이 다음에 나갈 것이다(LIFO)
    };
} // namespace sw

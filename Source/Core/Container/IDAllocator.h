/**
 * @file IDAllocator.h
 * @brief id · 인덱스를 내주는 할당기 한 벌입니다. 재사용 여부는 정책 인자(`IDPolicy`)로 고릅니다.
 * @details 두 정책:
 *          - `IDPolicy::Monotonic`(기본): 한 번 내준 id 를 다시 쓰지 않습니다. 0 은 늘 무효이고 1 부터 1 씩 늘며, 감기면 단언합니다.
 *            요청 · 타이머 · 구독처럼 끝난 뒤에도 옛 id 가 다른 대상을 가리키면 안 되는 곳이 씁니다. 손으로 `_nextID++` 를 쓰면
 *            0 에서 시작하는 실수(무효 값을 내줌)와 감김(옛 id 와 겹침)을 매번 따로 막아야 합니다.
 *            @p TID 는 부호 없는 정수나 그것을 바탕으로 한 `enum class`(`enum class RequestID : uint32`)이고, `enum class` 면 다른 종류의 id 와 섞어 넘길 수 없습니다.
 *          - `IDPolicy::Reuse`: 반납된 인덱스를 마지막에 반납된 것부터(LIFO) 다시 내주고, 없으면 등록 컨테이너 크기를 새 인덱스로 씁니다. 0 도 유효합니다.
 *            RHI bindless 인덱스(셰이더에 그대로 넘기는 uint32), 씬 · 공간 자료구조의 노드 슬롯, 게임 키트의 유닛 슬롯, `SlotHandleTable` 의 빈 칸이 씁니다.
 *            등록 컨테이너(인덱스가 가리키는 값의 배열)는 부르는 쪽이 소유하고 `allocate` · `release` 에 참조로 넘깁니다.
 *
 *          다시 쓰되 옛 핸들을 가려야 하면 `SlotHandleTable`(Reuse + 세대)을 씁니다. 언리얼 `TSparseArray` 의 빈 칸 목록 · `FRHIDescriptorAllocator` 자리입니다.
 *          잠금은 없습니다. 스레드 안전은 부르는 쪽 책임입니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief `IDAllocator` 의 재사용 정책입니다. */
    enum class IDPolicy : uint8
    {
        Monotonic, ///< 다시 쓰지 않는다. 1 부터 늘고 0 은 무효
        Reuse,     ///< 반납된 인덱스를 LIFO 로 다시 쓴다. 0 부터
    };

    /**
     * @class IDAllocator
     * @tparam TID     부호 없는 정수 형식이나 그것을 바탕으로 한 열거형(Reuse 는 부호 없는 정수만)
     * @tparam kPolicy 재사용 정책
     */
    template <typename TID, IDPolicy kPolicy = IDPolicy::Monotonic>
    class IDAllocator;

    template <typename TID>
    class IDAllocator<TID, IDPolicy::Monotonic>
    {
        using ValueType = typename std::conditional_t<std::is_enum_v<TID>, std::underlying_type<TID>, std::enable_if<true, TID>>::type;
        static_assert( std::is_integral_v<ValueType> && std::is_unsigned_v<ValueType>, "IDAllocator needs an unsigned integer id or an enum based on one" );

    public:
        /** @brief 무효 id(0)입니다. */
        static constexpr TID kInvalid = static_cast<TID>( 0 );

        IDAllocator()
            : _next{ 1 }
        {
        }

        /** @brief 새 id 를 내줍니다. 0 이 아니고 이 할당기에서 처음 나온 값입니다. 값이 끝까지 차 감기면 단언합니다(옛 id 와 겹친다). */
        [[nodiscard]] TID allocate()
        {
            SW_ASSERT( _next != 0 );
            const ValueType value = _next;
            ++_next;
            return static_cast<TID>( value );
        }

        /** @brief 다음에 내줄 값입니다. 저장 · 핫 리로드가 그대로 적었다가 `restore` 로 되돌립니다. */
        ValueType getNextValue() const { return _next; }
        /** @brief 저장해 둔 `getNextValue` 로 되돌립니다. 0 은 받지 않습니다(무효 id 를 내주게 된다). */
        void restore( ValueType nextValue )
        {
            SW_ASSERT( nextValue != 0 );
            _next = nextValue;
        }

    private:
        ValueType _next;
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

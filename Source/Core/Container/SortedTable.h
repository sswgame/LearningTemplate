/**
 * @file SortedTable.h
 * @brief 값이 드문 정수 키(키 번호 · 스캔 코드 · 프로토콜 번호)에서 값을 찾는 constexpr 정렬 표(`SortedTable`)와 그 만들기(`makeSortedTable`)입니다.
 * @details 열거자가 키인 표는 `makeKeyedEnumTable`(EnumArray.h)이 배열 색인으로 찾는다. 키가 열거자가 아니고 빈틈이 많으면 배열 색인을 못 해
 *          switch 를 썼는데, case 하나에서 return 이 빠지면 다음 값이 나가고 같은 키 두 줄도 컴파일됐다. 여기서는 줄을 아무 차례로 적고,
 *          `makeSortedTable` 이 상수 평가에서 키 순으로 정렬한 뒤 같은 키가 둘이면 컴파일을 멈춘다. 찾기는 이진 탐색이다.
 *          형식으로 남기는 까닭: C++17 의 constexpr 함수는 C 배열을 돌려주지 못하고 `sw::array` 는 검사 구성에서 레이스 검사 칸을 들어 리터럴 형식이 아니다.
 *          맨 배열 + 줄마다 `static_assert` 로 바꾸면 줄을 손으로 정렬해야 하고, 단언을 빠뜨린 표가 정렬 안 된 채 이진 탐색된다(2026-11-28 검토).
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include <cstdlib>

namespace sw
{
    /** @brief `makeSortedTable` 의 줄 하나입니다. */
    template <typename K, typename V>
    struct SortedTableRow
    {
        K _key;
        V _value;
    };

    namespace SortedTableInternal
    {
        /** @brief constexpr 가 아니라서 상수 평가 중에 닿으면 "non-constexpr 함수 호출" 컴파일 오류가 된다. 런타임에 닿으면 멈춘다. */
        [[noreturn]] inline void reportDuplicateKey() noexcept
        {
            std::abort();
        }
    } // namespace SortedTableInternal

    /**
     * @class SortedTable
     * @brief 키 오름차순으로 정렬된 @p N 줄의 표입니다. 키가 겹치지 않는다. 만드는 길은 `makeSortedTable` 하나다.
     */
    template <typename K, typename V, size_t N>
    class SortedTable
    {
    public:
        using Row = SortedTableRow<K, V>;

        /** @brief @p key 의 값입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] constexpr const V* find( const K& key ) const noexcept
        {
            size_t first = 0;
            size_t last  = N;
            while ( first < last )
            {
                const size_t middle = first + ( last - first ) / 2;
                if ( _arrRow[middle]._key < key )
                    first = middle + 1;
                else
                    last = middle;
            }
            return ( first < N && !( key < _arrRow[first]._key ) ) ? &_arrRow[first]._value : nullptr;
        }

        [[nodiscard]] static constexpr size_t size() noexcept { return N; }
        [[nodiscard]] constexpr const Row*    begin() const noexcept { return _arrRow; }
        [[nodiscard]] constexpr const Row*    end() const noexcept { return _arrRow + N; }

    private:
        constexpr SortedTable() = default;

        template <typename K2, typename V2, size_t N2>
        friend constexpr SortedTable<K2, V2, N2> makeSortedTable( const SortedTableRow<K2, V2> ( &arrRow )[N2] );

    private:
        Row _arrRow[N]{};
    };

    /**
     * @brief 줄 목록을 키 순으로 정렬한 표를 만듭니다. 같은 키가 둘이면 컴파일 오류다(표는 constexpr 변수로 둔다).
     * @details `static constexpr auto kArrKey = makeSortedTable<uint32, Key>( { { 0x1C, Key::NumpadEnter }, … } );` — 줄 차례는 읽기 좋은 대로 둔다.
     */
    template <typename K, typename V, size_t N>
    constexpr SortedTable<K, V, N> makeSortedTable( const SortedTableRow<K, V> ( &arrRow )[N] )
    {
        SortedTable<K, V, N> table;
        for ( size_t index = 0; index < N; ++index )
        {
            SortedTableRow<K, V> row  = arrRow[index];
            size_t               slot = index;
            while ( slot > 0 && row._key < table._arrRow[slot - 1]._key )
            {
                table._arrRow[slot] = table._arrRow[slot - 1];
                --slot;
            }
            table._arrRow[slot] = row;
        }
        for ( size_t index = 1; index < N; ++index )
        {
            if ( !( table._arrRow[index - 1]._key < table._arrRow[index]._key ) )
                SortedTableInternal::reportDuplicateKey();
        }
        return table;
    }
} // namespace sw

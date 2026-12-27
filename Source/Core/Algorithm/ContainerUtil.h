/**
 * @file ContainerUtil.h
 * @brief 키로 찾는 컨테이너(`unordered_map` · `unordered_set` · `map` · `set`)에 쓰는, C++17 표준 멤버에 없는 조회입니다. 전부 static 템플릿입니다.
 * @details `SW_ENABLE_STL_CONTAINER` 에서는 컨테이너가 std 형식 그 자체라 C++20 멤버(`contains`, 해시 컨테이너의 이종 키 `find` · `count`)가 없다.
 *          그런 연산을 멤버로 두면 기본 구성에서만 컴파일되므로 여기 자유 함수로 둔다(vector 의 `VectorUtil::resizeForOverwrite` 와 같은 자리).
 *          기본 구성은 자체 구현의 이종 키 조회를 불러 키를 만들지 않는다. std 구성은 컨테이너가 이종 키를 받으면(`std::map` + `std::less<>`) 그대로 넘기고,
 *          못 받으면(C++17 해시 컨테이너) 키를 한 번 만들어 찾고, 키로 만들 수 없는 조회 형식이면 `key_eq` 로 차례로 훑는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"

namespace sw
{
    /**
     * @struct ContainerUtil
     * @brief 키로 찾는 컨테이너의 `contains` · 이종 키 `find` 를 두 구성에서 같은 철자로 부르는 도우미입니다.
     */
    struct SW_API ContainerUtil
    {
    private:
        template <typename TContainer, typename K, typename = void>
        struct HasFind : std::false_type
        {
        };
        template <typename TContainer, typename K>
        struct HasFind<TContainer, K, std::void_t<decltype( std::declval<TContainer&>().find( std::declval<const K&>() ) )>> : std::true_type
        {
        };

        template <typename T, typename = void>
        struct IsPair : std::false_type
        {
        };
        template <typename T>
        struct IsPair<T, std::void_t<decltype( std::declval<const T&>().first ), decltype( std::declval<const T&>().second )>> : std::true_type
        {
        };

        /** @brief 원소의 키입니다(맵은 쌍의 `first`, 집합은 원소 자신). */
        template <typename TValue>
        static const auto& getKey( const TValue& value )
        {
            if constexpr ( IsPair<TValue>::value )
                return value.first;
            else
                return value;
        }

    public:
        /**
         * @brief @p key 와 같은 원소를 찾습니다. 없으면 `end()` 입니다. @p key 는 키 형식이 아니어도 됩니다(`unordered_map<string, T>` 를 `string_view` 로).
         * @details 기본 구성의 해시 컨테이너는 이종 키 조회를 이 함수로만 연다(멤버 `find` 는 키로 바뀌는 인자만 받는다).
         */
        template <typename TContainer, typename K>
        [[nodiscard]] static auto find( TContainer& container, const K& key ) -> decltype( container.begin() )
        {
            if constexpr ( HasFind<TContainer, K>::value )
            {
                return container.find( key );
            }
#if defined( SW_ENABLE_STL_CONTAINER )
            else if constexpr ( std::is_constructible_v<typename TContainer::key_type, const K&> )
            {
                return container.find( typename TContainer::key_type( key ) );
            }
            else
            {
                // C++17 표준 해시 컨테이너는 키 형식으로 바꿀 수 없는 조회를 지원하지 않아 key_eq로 선형 탐색한다. C++20의 이종 조회를 쓰면 멤버 find로 바꿀 수 있다.
                auto it = container.begin();
                for ( ; it != container.end(); ++it )
                {
                    if ( container.key_eq()( getKey( *it ), key ) )
                        break;
                }
                return it;
            }
#else
            else
            {
                return container.findTransparent( key );
            }
#endif
        }

        /** @brief @p key 와 같은 원소가 있으면 true 입니다(C++20 `contains`, 언리얼 `TMap::Contains`). */
        template <typename TContainer, typename K>
        [[nodiscard]] static bool contains( const TContainer& container, const K& key )
        {
            return find( container, key ) != container.end();
        }

        /**
         * @brief @p predicate 가 true 인 원소가 있으면 true 입니다(언리얼 `TArray::ContainsByPredicate` · C++ `std::any_of`). 순차 컨테이너와 맵 · 집합이 함께 쓴다.
         * @details 맵의 원소는 키 · 값 쌍이다. 배열 · `vector` 도 이 함수를 쓴다.
         */
        template <typename TContainer, typename TPredicate>
        [[nodiscard]] static bool containsIf( const TContainer& container, TPredicate predicate )
        {
            for ( const auto& element : container )
            {
                if ( predicate( element ) )
                    return true;
            }
            return false;
        }

        /** @brief @p predicate 가 true 인 원소 수입니다(언리얼 `Algo::CountIf`). 맵의 원소는 키 · 값 쌍이다. 멤버 키 하나로 세면 `VectorUtil::countBy`. */
        template <typename TContainer, typename TPredicate>
        [[nodiscard]] static int32 countIf( const TContainer& container, TPredicate predicate )
        {
            int32 count = 0;
            for ( const auto& element : container )
            {
                count += predicate( element ) ? 1 : 0;
            }
            return count;
        }

        /**
         * @brief @p predicate 가 true 인 원소를 맵 · 집합에서 지우고 지운 수를 돌려줍니다(C++20 `std::erase_if`). 순차 컨테이너는 `VectorUtil::removeIf`.
         * @details 맵의 원소는 키 · 값 쌍이다. 조건은 그 원소만 보고 정한다.
         */
        template <typename TContainer, typename TPredicate>
        static size_t removeIf( TContainer& container, TPredicate predicate )
        {
            const size_t countBefore = container.size();
            for ( auto it = container.begin(); it != container.end(); )
            {
                if ( predicate( *it ) )
                    it = container.erase( it );
                else
                    ++it;
            }
            return countBefore - container.size();
        }

#if !defined( SW_ENABLE_STL_CONTAINER )
        /** @brief 자체 해시 컨테이너의 남는 용량을 놓습니다. std 해시 컨테이너에는 없는 연산입니다. */
        template <typename TContainer>
        static void shrinkToFit( TContainer& container )
        {
            container.shrink_to_fit();
        }
#endif
    };
} // namespace sw

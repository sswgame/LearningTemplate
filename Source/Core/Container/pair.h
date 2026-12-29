/**
 * @file pair.h
 * @brief 값 쌍 sw::pair 입니다(std::pair 와 인터페이스 호환). 빈 형식(해시 · 비교 함수 객체)은 0 바이트로 담습니다.
 *
 * - sw::pair: 늘 데이터 멤버 `first` · `second` 를 둡니다. 원소가 비어 있어도 접근 방식이 같아 제네릭 코드와 구조적 바인딩이 원소 형식에 흔들리지 않습니다.
 *   빈 원소가 있으면 두 칸에 `SW_NO_UNIQUE_ADDRESS` 를 붙여 겹칩니다(상속 압축(EBO)은 기반이 둘이 됩니다). 같은 빈 형식 둘은 주소가 달라야 해 크기가 2 입니다.
 *   빈 원소가 없으면 속성을 붙이지 않습니다. Itanium ABI(Linux · Android · 웹)는 속성이 붙은 칸의 꼬리 패딩에 다음 칸을 넣어 배치가 std::pair 와 갈립니다.
 *   두 칸은 `internal::PairStorage` 가 듭니다 — 속성은 형식에 따라 켜고 끌 수 없어 특수화로 가릅니다.
 * - 구성: `SW_ENABLE_STL_CONTAINER` 를 켜면 `sw::pair` 가 std::pair 의 형식 별칭입니다(빈 형식 압축만 빠집니다).
 * - sw::make_pair: 인자 타입을 decay 해서 알맞은 sw::pair 를 만드는 팩토리 함수입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/is_bitwise_relocatable.h"

#include <tuple>
#include <type_traits>
#include <utility>

namespace sw
{
#if defined( SW_ENABLE_STL_CONTAINER )
    template <typename T1, typename T2>
    using pair = std::pair<T1, T2>;

    using std::make_pair;
#else
    namespace internal
    {
        /** @brief `pair` 의 두 칸입니다. 빈 원소가 없는 판은 여느 멤버입니다(파일 머리말). */
        template <typename T1, typename T2, bool kHasEmpty = std::is_empty_v<T1> || std::is_empty_v<T2>>
        struct PairStorage
        {
            T1 first;
            T2 second;

            constexpr PairStorage()
                : first{}
                , second{} {}

            // 값을 받는 두 생성자는 괄호 초기화다(std::pair 와 같다). 중괄호면 `map<uint32, V>{ { 0x1C, … } }` 의 int 상수가 좁힘 오류로 멈추고,
            // `map<K, vector<int>>::try_emplace( k, 5 )` 가 `vector<int>{ 5 }` 가 된다.
            template <typename U1, typename U2>
            constexpr PairStorage( std::in_place_t, U1&& a, U2&& b )
                : first( std::forward<U1>( a ) )
                , second( std::forward<U2>( b ) ) {}

            template <typename... Args1, typename... Args2, size_t... Index1, size_t... Index2>
            constexpr PairStorage( std::tuple<Args1...>& firstArgs, std::tuple<Args2...>& secondArgs,
                                   std::index_sequence<Index1...>, std::index_sequence<Index2...> )
                : first( std::forward<Args1>( std::get<Index1>( firstArgs ) )... )
                , second( std::forward<Args2>( std::get<Index2>( secondArgs ) )... ) {}
        };

        /** @brief 빈 원소가 있는 판입니다. 생성자는 위와 같고 두 칸이 겹칠 수 있습니다. */
        template <typename T1, typename T2>
        struct PairStorage<T1, T2, true>
        {
            SW_NO_UNIQUE_ADDRESS T1 first;
            SW_NO_UNIQUE_ADDRESS T2 second;

            constexpr PairStorage()
                : first{}
                , second{} {}

            template <typename U1, typename U2>
            constexpr PairStorage( std::in_place_t, U1&& a, U2&& b )
                : first( std::forward<U1>( a ) )
                , second( std::forward<U2>( b ) ) {}

            template <typename... Args1, typename... Args2, size_t... Index1, size_t... Index2>
            constexpr PairStorage( std::tuple<Args1...>& firstArgs, std::tuple<Args2...>& secondArgs,
                                   std::index_sequence<Index1...>, std::index_sequence<Index2...> )
                : first( std::forward<Args1>( std::get<Index1>( firstArgs ) )... )
                , second( std::forward<Args2>( std::get<Index2>( secondArgs ) )... ) {}
        };
    } // namespace internal

    // ------------------------------------------------------------------------------
    // 1) pair. first, second 를 늘 데이터 멤버로 둔다(std::pair 와 같다)
    // ------------------------------------------------------------------------------
    template <typename T1, typename T2>
    struct pair : internal::PairStorage<T1, T2>
    {
    private:
        using Storage = internal::PairStorage<T1, T2>;

    public:
        using first_type  = T1;
        using second_type = T2;

        using Storage::first;
        using Storage::second;

        // 조건 is_constructible 은 칸의 괄호 초기화(PairStorage)와 맞물린다.
        template <typename U1, typename U2,
                  std::enable_if_t<std::is_constructible_v<T1, U1&&> && std::is_constructible_v<T2, U2&&>, int32> = 0>
        constexpr pair( U1&& a, U2&& b )
            : Storage( std::in_place, std::forward<U1>( a ), std::forward<U2>( b ) ) {}

        template <typename U1, typename U2,
                  std::enable_if_t<std::is_constructible_v<T1, const U1&> && std::is_constructible_v<T2, const U2&>, int32> = 0>
        constexpr pair( const pair<U1, U2>& other ) // NOLINT(misc-explicit-constructor): std::pair 의 변환 생성자
            : Storage( std::in_place, other.first, other.second )
        {
        }

        template <typename U1, typename U2,
                  std::enable_if_t<std::is_constructible_v<T1, U1&&> && std::is_constructible_v<T2, U2&&>, int32> = 0>
        constexpr pair( pair<U1, U2>&& other ) noexcept( std::is_nothrow_constructible_v<T1, U1&&> && std::is_nothrow_constructible_v<T2, U2&&> ) // NOLINT(misc-explicit-constructor, cppcoreguidelines-rvalue-reference-param-not-moved): std::pair 의 변환 생성자. 칸마다 forward 한다(참조 칸은 옮기지 않는다)
            : Storage( std::in_place, std::forward<U1>( other.first ), std::forward<U2>( other.second ) )
        {
        }

        template <typename U1, typename U2,
                  std::enable_if_t<std::is_constructible_v<T1, const U1&> && std::is_constructible_v<T2, const U2&>, int32> = 0>
        constexpr pair( const std::pair<U1, U2>& other ) // NOLINT(misc-explicit-constructor): std::pair 를 그대로 받는다(std 구성의 맵 원소)
            : Storage( std::in_place, other.first, other.second )
        {
        }

        template <typename U1, typename U2,
                  std::enable_if_t<std::is_constructible_v<T1, U1&&> && std::is_constructible_v<T2, U2&&>, int32> = 0>
        constexpr pair( std::pair<U1, U2>&& other ) noexcept( std::is_nothrow_constructible_v<T1, U1&&> && std::is_nothrow_constructible_v<T2, U2&&> ) // NOLINT(misc-explicit-constructor, cppcoreguidelines-rvalue-reference-param-not-moved): std::pair 를 그대로 받는다. 칸마다 forward 한다(참조 칸은 옮기지 않는다)
            : Storage( std::in_place, std::forward<U1>( other.first ), std::forward<U2>( other.second ) )
        {
        }

        constexpr pair()
            : Storage() {}

        constexpr pair( const T1& a, const T2& b ) // NOLINT(modernize-pass-by-value): std::pair 의 서명이다
            : Storage( std::in_place, a, b )
        {
        }

        template <typename... Args1, typename... Args2>
        constexpr pair( std::piecewise_construct_t, std::tuple<Args1...> firstArgs, std::tuple<Args2...> secondArgs )
            : Storage( firstArgs, secondArgs, std::index_sequence_for<Args1...>{}, std::index_sequence_for<Args2...>{} ) {}

        constexpr pair( const pair& )                = default;
        constexpr pair( pair&& ) noexcept            = default;
        constexpr pair& operator=( const pair& )     = default;
        constexpr pair& operator=( pair&& ) noexcept = default;

        template <typename U1, typename U2>
        constexpr pair& operator=( const pair<U1, U2>& other )
        {
            first  = other.first;
            second = other.second;
            return *this;
        }

        template <typename U1, typename U2>
        constexpr pair& operator=( pair<U1, U2>&& other ) // NOLINT(cppcoreguidelines-rvalue-reference-param-not-moved): 칸마다 forward 한다(참조 칸은 옮기지 않는다)
        {
            first  = std::forward<U1>( other.first );
            second = std::forward<U2>( other.second );
            return *this;
        }

        template <typename U1, typename U2>
        constexpr pair& operator=( const std::pair<U1, U2>& other )
        {
            first  = other.first;
            second = other.second;
            return *this;
        }

        template <typename U1, typename U2>
        constexpr pair& operator=( std::pair<U1, U2>&& other ) // NOLINT(cppcoreguidelines-rvalue-reference-param-not-moved): 칸마다 forward 한다(참조 칸은 옮기지 않는다)
        {
            first  = std::forward<U1>( other.first );
            second = std::forward<U2>( other.second );
            return *this;
        }

        constexpr void swap( pair& other ) noexcept( std::is_nothrow_swappable_v<T1> && std::is_nothrow_swappable_v<T2> )
        {
            using std::swap;
            swap( first, other.first );
            swap( second, other.second );
        }

        /** @brief std::pair 로 바뀝니다. 원소 형식이 달라도 된다 — std 구성의 std::map 원소(`std::pair<const K, V>`)를 이 쌍에서 바로 만든다. */
        template <typename U1, typename U2,
                  std::enable_if_t<std::is_constructible_v<U1, const T1&> && std::is_constructible_v<U2, const T2&>, int32> = 0>
        constexpr operator std::pair<U1, U2>() const // NOLINT(misc-explicit-constructor): std 구성의 맵 원소를 이 쌍에서 바로 만든다(위 주석)
        {
            return std::pair<U1, U2>( first, second );
        }
    };

    template <typename T1, typename T2>
    constexpr pair<std::decay_t<T1>, std::decay_t<T2>> make_pair( T1&& a, T2&& b )
    {
        return pair<std::decay_t<T1>, std::decay_t<T2>>( std::forward<T1>( a ), std::forward<T2>( b ) );
    }

    template <typename T1, typename T2>
    constexpr bool operator==( const pair<T1, T2>& lhs, const pair<T1, T2>& rhs )
    {
        return lhs.first == rhs.first && lhs.second == rhs.second;
    }

    template <typename T1, typename T2>
    constexpr bool operator!=( const pair<T1, T2>& lhs, const pair<T1, T2>& rhs )
    {
        return ( lhs == rhs ) == false;
    }

    template <typename T1, typename T2>
    constexpr bool operator<( const pair<T1, T2>& lhs, const pair<T1, T2>& rhs )
    {
        if ( lhs.first < rhs.first )
            return true;
        if ( rhs.first < lhs.first )
            return false;
        return lhs.second < rhs.second;
    }

    template <typename T1, typename T2>
    constexpr bool operator<=( const pair<T1, T2>& lhs, const pair<T1, T2>& rhs )
    {
        return ( rhs < lhs ) == false;
    }

    template <typename T1, typename T2>
    constexpr bool operator>( const pair<T1, T2>& lhs, const pair<T1, T2>& rhs )
    {
        return rhs < lhs;
    }

    template <typename T1, typename T2>
    constexpr bool operator>=( const pair<T1, T2>& lhs, const pair<T1, T2>& rhs )
    {
        return ( lhs < rhs ) == false;
    }

    // NOLINTBEGIN(readability-redundant-parentheses): 오탐 — `decltype( auto )` 는 괄호가 있어야 칸의 참조를 돌려준다. 빼면 값을 복사한다
    template <size_t Index, typename T1, typename T2>
    constexpr decltype( auto ) get( pair<T1, T2>& p ) noexcept
    {
        if constexpr ( Index == 0 )
            return ( p.first );
        else
            return ( p.second );
    }

    template <size_t Index, typename T1, typename T2>
    constexpr decltype( auto ) get( const pair<T1, T2>& p ) noexcept
    {
        if constexpr ( Index == 0 )
            return ( p.first );
        else
            return ( p.second );
    }
    // NOLINTEND(readability-redundant-parentheses)

    template <size_t Index, typename T1, typename T2>
    constexpr decltype( auto ) get( pair<T1, T2>&& p ) noexcept
    {
        if constexpr ( Index == 0 )
            return std::move( p.first );
        else
            return std::move( p.second );
    }
#endif

    template <typename T1, typename T2>
    struct is_bitwise_relocatable<pair<T1, T2>> : std::bool_constant<is_bitwise_relocatable_v<T1> && is_bitwise_relocatable_v<T2>>
    {
    };
} // namespace sw

#if !defined( SW_ENABLE_STL_CONTAINER )
// 구조적 바인딩 · tuple 인터페이스
namespace std
{
    template <typename T1, typename T2>
    struct tuple_size<sw::pair<T1, T2>> : std::integral_constant<size_t, 2>
    {
    };

    template <typename T1, typename T2>
    struct tuple_element<0, sw::pair<T1, T2>>
    {
        using type = T1;
    };

    template <typename T1, typename T2>
    struct tuple_element<1, sw::pair<T1, T2>>
    {
        using type = T2;
    };
} // namespace std
#endif

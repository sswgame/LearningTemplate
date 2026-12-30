/**
 * @file EnumArray.h
 * @brief 열거자로 색인하는 고정 배열(`EnumArray<E, T>`)과, 줄마다 열거자를 적어 줄 수 · 순서가 틀리면 컴파일이 멈추는 표 만들기(`EnumArray::makeKeyed`)입니다. 열거자마다의 특수화에서 표를 모으는 길은 `EnumArray::makeEach` 다.
 * @details 손 배열 `T arr[static_cast<size_t>( E::Count )]` 은 정수로 색인해 다른 열거형의 값으로도 읽히고, 초기화 목록이 모자라면 남은 칸이 조용히 0 이 된다
 *          (`static_assert( SW_COUNT_OF( arr ) == … )` 는 크기를 적지 않은 배열에만 듣는다). 여기서는 색인 형식이 열거형 하나로 고정되고,
 *          `EnumArray::makeKeyed` 는 줄이 열거자마다 하나씩 열거자 순서로 있을 때만 컴파일된다. magic_enum `containers::array` · 언리얼 `TEnumArray` 와 같은 모양이다.
 *          열거자 수는 끝 열거자 `Count` 에서 읽는다(리플렉션도 같은 끝 열거자를 센티널로 본다). `Count` 가 없는 열거형은 `kEnumCount<E>` 를 특수화한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include <type_traits>
#include <utility>

namespace sw
{
    /** @brief 열거형 @p E 의 열거자 수입니다. 끝 열거자 `Count` 에서 읽고, 없으면 컴파일이 멈춘다 — 그런 열거는 특수화로 값을 준다. */
    template <typename E>
    inline constexpr size_t kEnumCount = static_cast<size_t>( E::Count );

    /**
     * @class EnumRange
     * @brief 열거자를 `0` 부터 끝 표식 앞까지 차례로 도는 범위입니다(언리얼 `TEnumRange`, magic_enum `enum_values`). `for ( const E key : EnumRange<E>{} )`.
     * @details 정수 첨자를 돌며 `static_cast<E>( index )` 를 적지 않는다. 열거자는 `0..kEnumCount<E>-1` 로 빈틈없어야 한다(`EnumArray` 와 같은 전제).
     */
    template <typename E>
    class EnumRange
    {
        static_assert( std::is_enum_v<E>, "EnumRange needs an enum type" );

    public:
        class Iterator
        {
        public:
            constexpr explicit Iterator( size_t index ) noexcept
                : _index{ index }
            {
            }

            [[nodiscard]] constexpr E operator*() const noexcept { return static_cast<E>( _index ); }
            constexpr Iterator&       operator++() noexcept
            {
                ++_index;
                return *this;
            }
            [[nodiscard]] constexpr bool operator!=( const Iterator& other ) const noexcept { return _index != other._index; }

        private:
            size_t _index;
        };

        [[nodiscard]] constexpr Iterator begin() const noexcept { return Iterator{ 0 }; }
        [[nodiscard]] constexpr Iterator end() const noexcept { return Iterator{ kEnumCount<E> }; }

        /** @brief @p current 다음 열거자입니다. 끝 다음은 처음이다(키 하나로 돌려 고르는 도구 · 능력 · 화면). */
        [[nodiscard]] static constexpr E getNextWrapped( E current ) noexcept { return static_cast<E>( ( static_cast<size_t>( current ) + 1 ) % kEnumCount<E> ); }

        /** @brief 열거자를 차례로 돌며 @p isMatch( 열거자 ) 가 처음 참인 열거자를 @p outKey 에 담습니다. 없으면 false 이고 @p outKey 는 그대로입니다(이름 표에서 열거자를 거꾸로 찾는 손 반복을 대신한다). */
        template <typename TPredicate>
        [[nodiscard]] static constexpr bool tryGetEnumIf( TPredicate isMatch, E& outKey )
        {
            for ( const E key : EnumRange{} )
            {
                if ( isMatch( key ) )
                {
                    outKey = key;
                    return true;
                }
            }
            return false;
        }

        /**
         * @brief 행마다 열거자 칸 @p pKey 를 든 표 @p arrRow 가 열거자 순서인지 봅니다. 첫 행은 @p firstIndex 번째 열거자다(앞 열거자 `None` 을 빼고 시작하는 표).
         * @details 행 형식이 밖에 드러난 구조(칸으로 열거자를 다시 읽는다)라 `EnumArray::makeKeyed` 로 바꿀 수 없는 표가 `static_assert` 로 쓴다. 줄 수는 부르는 쪽이 따로 본다.
         */
        template <typename TRow, size_t N>
        static constexpr bool isEnumKeyedTableOrdered( const TRow ( &arrRow )[N], E TRow::* pKey, size_t firstIndex = 0 ) noexcept
        {
            for ( size_t index = 0; index < N; ++index )
            {
                if ( static_cast<size_t>( arrRow[index].*pKey ) != firstIndex + index )
                    return false;
            }
            return true;
        }
    };

    /**
     * @class EnumArray
     * @brief 열거자 @p E 로 색인하는 `T` 의 고정 배열입니다. 크기는 `kEnumCount<E>` 이고 원소는 값 초기화된다.
     * @details 집합체가 아니다 — 원소를 채우는 길은 `EnumArray::makeKeyed` 와 `EnumArray::makeEach` 뿐이라, 모자란 목록이 남은 칸을 0 으로 채우는 일이 없다.
     */
    template <typename E, typename T>
    class EnumArray
    {
        static_assert( std::is_enum_v<E>, "EnumArray is indexed by an enum type" );

    public:
        using value_type     = T;
        using key_type       = E; ///< 리플렉션은 열거자 → 값 맵으로 본다(`EnumArrayWrapper`)
        using mapped_type    = T;
        using iterator       = T*;
        using const_iterator = const T*;

        static constexpr size_t kSize = kEnumCount<E>;
        static_assert( kSize > 0, "EnumArray needs at least one enumerator" );

        /** @brief `makeKeyed` 의 줄 하나입니다. 열거자를 줄마다 적어, 줄 순서가 열거자 순서와 어긋나면 표가 컴파일되지 않는다. */
        struct Row
        {
            E _key;
            T _value;
        };

        constexpr EnumArray() = default;

        /**
         * @brief 줄마다 열거자를 적은 목록으로 표를 만듭니다. 줄 수가 열거자 수와 다르거나 줄의 열거자가 그 자리와 다르면 컴파일 오류다.
         * @details `static constexpr auto kArrBlend = EnumArray<BlendFactor, D3D11_BLEND>::makeKeyed( { { BlendFactor::Zero, D3D11_BLEND_ZERO }, … } );`
         *          열거자마다 값을 고르는 switch 를 대신한다. switch 는 case 를 빠뜨리거나 break 를 잊어도 컴파일되고,
         *          열거자 없이 값만 나열한 표는 중간에 열거자를 끼우고 줄을 끝에 더해도 줄 수가 맞아 컴파일된다. 표는 constexpr 변수로 둔다(순서 검사가 상수 평가에서 돈다).
         */
        template <size_t N>
        [[nodiscard]] static constexpr EnumArray makeKeyed( const Row ( &arrRow )[N] )
        {
            static_assert( N == kSize, "EnumArray::makeKeyed needs exactly one row per enumerator" );
            for ( size_t index = 0; index < N; ++index )
            {
                if ( static_cast<size_t>( arrRow[index]._key ) != index )
                    reportKeyOutOfOrder();
            }
            return EnumArray( CopyTag{}, arrRow, std::make_index_sequence<N>{} );
        }

        /**
         * @brief 열거자마다 @p makeRow( `std::integral_constant<E, 열거자>` ) 가 낸 값으로 표를 만듭니다. 줄 목록을 적지 않는다.
         * @details 열거자마다의 구현이 이미 템플릿 특수화로 있을 때 쓴다. 표는 그 특수화에서 모인다(빠진 특수화는 컴파일 오류다).
         *          `static constexpr auto kArrOps = EnumArray<Shape, ShapeOps>::makeEach( []( auto key ) { return ShapeOps{ &ShapeOf<decltype( key )::value>::draw }; } );`
         */
        template <typename TMakeRow>
        [[nodiscard]] static constexpr EnumArray makeEach( TMakeRow makeRow )
        {
            return EnumArray( EachTag{}, makeRow, std::make_index_sequence<kSize>{} );
        }

        [[nodiscard]] constexpr T& operator[]( E key ) noexcept
        {
            SW_CHECK_INDEX( key, kSize ); // `Count` 같은 끝 표식 · 정수에서 바꾼 값이 칸을 넘는다
            return _arrValue[static_cast<size_t>( key )];
        }
        [[nodiscard]] constexpr const T& operator[]( E key ) const noexcept
        {
            SW_CHECK_INDEX( key, kSize );
            return _arrValue[static_cast<size_t>( key )];
        }

        [[nodiscard]] static constexpr size_t size() noexcept { return kSize; }
        [[nodiscard]] constexpr T*            data() noexcept { return _arrValue; }
        [[nodiscard]] constexpr const T*      data() const noexcept { return _arrValue; }

        [[nodiscard]] constexpr iterator       begin() noexcept { return _arrValue; }
        [[nodiscard]] constexpr iterator       end() noexcept { return _arrValue + kSize; }
        [[nodiscard]] constexpr const_iterator begin() const noexcept { return _arrValue; }
        [[nodiscard]] constexpr const_iterator end() const noexcept { return _arrValue + kSize; }

        /** @brief 모든 원소를 @p value 로 덮습니다. */
        constexpr void fill( const T& value )
        {
            for ( T& element : _arrValue )
            {
                element = value;
            }
        }

        /** @brief 칸마다 같으면 true 입니다(지난 값과 견주는 캐시 — 칸 수를 글자로 적은 비교 반복을 두지 않는다). */
        [[nodiscard]] constexpr bool operator==( const EnumArray& other ) const
        {
            for ( size_t index = 0; index < kSize; ++index )
            {
                if ( ( _arrValue[index] == other._arrValue[index] ) == false )
                    return false;
            }
            return true;
        }
        [[nodiscard]] constexpr bool operator!=( const EnumArray& other ) const { return ( *this == other ) == false; }

    private:
        /** @brief 줄 배열을 베껴 채우는 생성자 표식입니다. */
        struct CopyTag
        {
        };

        template <size_t... Index>
        constexpr EnumArray( CopyTag, const Row* pRow, std::index_sequence<Index...> )
            : _arrValue{ pRow[Index]._value... }
        {
        }

        /** @brief 열거자마다 값을 만들어 채우는 생성자 표식입니다. */
        struct EachTag
        {
        };

        template <typename TMakeRow, size_t... Index>
        constexpr EnumArray( EachTag, const TMakeRow& makeRow, std::index_sequence<Index...> )
            : _arrValue{ makeRow( std::integral_constant<E, static_cast<E>( Index )>{} )... }
        {
        }

        /** @brief constexpr 가 아니라서 상수 평가 중에 닿으면 "non-constexpr 함수 호출" 컴파일 오류가 된다. 런타임에 닿으면 멈춘다. */
        [[noreturn]] static void reportKeyOutOfOrder() noexcept
        {
            SW_LOW_LEVEL_FATAL( "EnumArray::makeKeyed: a row's enumerator is not at its position" );
        }

    private:
        T _arrValue[kSize]{};
    };

    /**
     * @struct EnumeratorName
     * @brief 열거자 @p kEnumerator 의 이름을 함수 시그니처에서 상수 평가로 자른 글입니다. 이름 표 `kArrEnumeratorName` 이 모읍니다.
     * @details 시그니처는 `ReflectTypeName` 과 같은 `__PRETTY_FUNCTION__` 하나다(`… [E = sw::Foo, kEnumerator = sw::Foo::Bar]`).
     */
    template <typename E, E kEnumerator>
    struct EnumeratorName
    {
        static constexpr size_t kCapacity = 64;

        utf8 _text[kCapacity]{};

        static constexpr EnumeratorName make()
        {
            const utf8* pSignature = __PRETTY_FUNCTION__;
            size_t      end        = 0;
            while ( pSignature[end] != '\0' )
            {
                ++end;
            }
            --end; // 시그니처 끝의 `]`
            size_t begin = end;
            while ( pSignature[begin - 1] != ':' )
            {
                --begin;
                if ( pSignature[begin] == ')' ) // 이름 없는 값은 `(sw::Foo)3` 으로 적힌다
                    reportMissingName();
            }
            EnumeratorName name{};
            for ( size_t index = begin; index < end; ++index )
            {
                name._text[index - begin] = pSignature[index]; // 칸을 넘는 이름은 상수 평가가 멈춘다
            }
            return name;
        }

    private:
        /** @brief constexpr 가 아니라서 상수 평가 중에 닿으면 컴파일 오류가 된다. */
        static void reportMissingName() noexcept {}
    };

    template <typename E, E kEnumerator>
    // NOLINTNEXTLINE(google-readability-casting): 오탐 — 변수 템플릿 인스턴스에서 열거 형식 인자가 `(E)n` 으로 펼쳐진 것을 C 캐스트로 본다
    inline constexpr EnumeratorName<E, kEnumerator> kEnumeratorName = EnumeratorName<E, kEnumerator>::make();

    /**
     * @brief 열거형 @p E 의 열거자 이름 표입니다. 리플렉션이 없는 곳(Core · 엔진 없이 도는 보고 프로세스)이 쓴다. 그 밖은 `EnumNameCache::getEnumName` 이다.
     * @details 손 이름 표(`EnumArray::makeKeyed`)를 대신한다 — 열거자를 더하면 이름이 따라온다.
     */
    template <typename E>
    inline constexpr EnumArray<E, const utf8*> kArrEnumeratorName = EnumArray<E, const utf8*>::makeEach( []( auto key )
    { return kEnumeratorName<E, decltype( key )::value>._text; } );
} // namespace sw

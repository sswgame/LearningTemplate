/**
 * @file array.h
 * @brief 고정 길이 배열 sw::array 입니다(std::array 와 인터페이스 호환). 디버그 빌드에서는 RaceDetectContext 로 동시 접근을 잡아냅니다.
 * @details 기본은 C 배열을 든 이 클래스이고, `SW_ENABLE_STL_CONTAINER` 를 켜면 `sw::array` 가 std::array 의 형식 별칭이다(vector.h 머리말과 같은 까닭).
 *          레이스 검사 · 범위 단언 · 맨 포인터 반복자는 자체 구현에만 있다. 두 구성에 공통인 철자는 std::array 의 것이라 괄호 생성(`array<T, 3>( a, b, c )`)은 쓰지 않고
 *          중괄호(`array<T, 3>{ a, b, c }`)로 만든다(std::array 는 집합체라 C++17 에서 괄호로 만들 수 없다).
 *
 * [쓰면 안 되는 곳: 여러 스레드가 일부러 동시에 만지는 버퍼]
 * 이 래퍼의 탐지기는 한 번에 한 스레드만 만지는 컨테이너를 전제로 합니다. lock-free 자료구조처럼 여러 스레드가 같은
 * 버퍼를 동시에 만지도록 설계된 곳에 쓰면 그 접근이 레이스로 보고되고, 보고는 Fatal 이라 프로세스가 죽습니다.
 * 그런 곳에는 C 배열(`T _arr[N]`)을 씁니다. `ConcurrentQueue` · `RenderThread` 의 링 버퍼가 C 배열인
 * 이유입니다. 레이스 칸이 크기를 바꾸면 안 되는 저장소(`Delegate` 의 람다 자리)도 같습니다.
 *
 * 드물게 터진다는 점이 오히려 더 나쁩니다. 가드가 걸리는 구간은 `operator[]` · `at()` 호출 그 자체뿐이고(참조를 반환한
 * 뒤의 원소 접근은 가드 밖입니다), 두 스레드가 정확히 그 몇 개의 명령 안에서 겹쳐야 보고됩니다. `ConcurrentQueue` 의 버퍼를
 * `sw::array` 로 바꾸고 10만 건 MPMC 스트레스를 8번 돌려도 한 번도 보고되지 않습니다. 안전하다는 뜻이 아니라,
 * 언젠가 다른 사람의 기계에서 한 번 죽는다는 뜻입니다. "테스트가 초록이니 괜찮다" 로 판단하지 마십시오.
 *
 * @note 같은 스레드가 겹쳐 들어가는 경우(가드를 잡은 채 가드 메서드를 부르는 경우)는 탐지기가 주인 스레드를 기억하므로
 *       보고되지 않습니다. 여기서 말하는 것은 정말로 여러 스레드가 동시에 들어오는 경우입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/RaceDetectContext.h"

namespace sw
{
#if defined( SW_ENABLE_STL_CONTAINER )
    /** @brief std::array 그 자체입니다(파일 머리말). */
    template <typename T, size_t N>
    using array = std::array<T, N>;
#else
    /** @brief 고정 길이 배열에 디버그 레이스 탐지를 더한 것입니다. API 는 STL 과 같습니다. */
    template <typename T, size_t N>
    class array
    {
        SW_RACE_CTX_MEMBER

    public:
        using value_type             = T;
        using size_type              = size_t;
        using difference_type        = ptrdiff_t;
        using reference              = value_type&;
        using const_reference        = const value_type&;
        using pointer                = value_type*;
        using const_pointer          = const value_type*;
        using iterator               = value_type*;
        using const_iterator         = const value_type*;
        using reverse_iterator       = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;

        // ------------------------------------------------------------------------------
        // 1) 생성 · 대입
        // ------------------------------------------------------------------------------
        constexpr array() = default;

        template <typename... Args, typename = std::enable_if_t<( sizeof...( Args ) > 0 && sizeof...( Args ) <= N && ( std::is_convertible_v<Args, T> && ... ) )>>
        constexpr array( Args&&... args ) // NOLINT(misc-explicit-constructor): std::array 의 집합체 초기화 `= { a }` 자리다
            : _arrElement{ static_cast<T>( std::forward<Args>( args ) )... }
        {
        }

        /**
         * @brief 중괄호 목록(`array<float3, 2>{ { 1, 2, 3 }, { 4, 5, 6 } }` 처럼 원소마다 중괄호를 쓴 꼴)으로 만듭니다. 모자란 칸은 값 초기화(0)입니다.
         * @details 항목이 N 을 넘으면 어느 구성에서나 멈춘다. std::array(집합체)에서는 컴파일 오류인 꼴이고, 넘친 항목을 버리면 표가 조용히 잘린다.
         *          목록 길이는 C++17 에서 상수식이 아니라 실행 때 막는다.
         */
        array( std::initializer_list<T> list )
        {
            if ( list.size() > N )
                SW_LOW_LEVEL_FATAL( "sw::array of %zu elements got %zu initializers", static_cast<size_t>( N ), list.size() );
            size_t index{ 0 };
            for ( const T& item : list )
            {
                if ( index < N )
                    _arrElement[index++] = item;
            }
        }

        constexpr array( const array& other )                = default;
        constexpr array& operator=( const array& other )     = default;
        constexpr array( array&& other ) noexcept            = default;
        constexpr array& operator=( array&& other ) noexcept = default;

        // ------------------------------------------------------------------------------
        // 2) 원소 접근
        // ------------------------------------------------------------------------------
        [[nodiscard]] reference at( size_type position )
        {
            SW_SCOPED_RACE( Read, *this ); // 원소 접근은 읽기 가드다(`vector::at` 의 주석)
            if ( position >= N )
                throw std::out_of_range( "array::at: index out of range" );
            return _arrElement[position];
        }

        [[nodiscard]] const_reference at( size_type position ) const
        {
            SW_SCOPED_RACE( Read, *this );
            if ( position >= N )
                throw std::out_of_range( "array::at: index out of range" );
            return _arrElement[position];
        }

        [[nodiscard]] constexpr reference operator[]( size_type position ) noexcept
        {
            SW_CHECK_INDEX( position, N );
            return _arrElement[position];
        }

        [[nodiscard]] constexpr const_reference operator[]( size_type position ) const noexcept
        {
            SW_CHECK_INDEX( position, N );
            return _arrElement[position];
        }

        [[nodiscard]] constexpr reference front() noexcept
        {
            SW_CHECK_INDEX( 0, N );
            return _arrElement[0];
        }

        [[nodiscard]] constexpr const_reference front() const noexcept
        {
            SW_CHECK_INDEX( 0, N );
            return _arrElement[0];
        }

        [[nodiscard]] constexpr reference back() noexcept
        {
            SW_CHECK_INDEX( 0, N );
            return _arrElement[N > 0 ? N - 1 : 0];
        }

        [[nodiscard]] constexpr const_reference back() const noexcept
        {
            SW_CHECK_INDEX( 0, N );
            return _arrElement[N > 0 ? N - 1 : 0];
        }

        [[nodiscard]] constexpr pointer data() noexcept
        {
            return std::data( _arrElement );
        }

        [[nodiscard]] constexpr const_pointer data() const noexcept
        {
            return std::data( _arrElement );
        }

        // ------------------------------------------------------------------------------
        // 3) 반복자
        // ------------------------------------------------------------------------------
        [[nodiscard]] constexpr iterator begin() noexcept
        {
            return std::data( _arrElement );
        }

        [[nodiscard]] constexpr const_iterator begin() const noexcept
        {
            return std::data( _arrElement );
        }

        [[nodiscard]] constexpr const_iterator cbegin() const noexcept
        {
            return std::data( _arrElement );
        }

        [[nodiscard]] constexpr iterator end() noexcept
        {
            return std::data( _arrElement ) + N;
        }

        [[nodiscard]] constexpr const_iterator end() const noexcept
        {
            return std::data( _arrElement ) + N;
        }

        [[nodiscard]] constexpr const_iterator cend() const noexcept
        {
            return std::data( _arrElement ) + N;
        }

        [[nodiscard]] reverse_iterator rbegin() noexcept { return reverse_iterator( end() ); }

        [[nodiscard]] const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator( end() ); }

        [[nodiscard]] const_reverse_iterator crbegin() const noexcept { return const_reverse_iterator( cend() ); }

        [[nodiscard]] reverse_iterator rend() noexcept { return reverse_iterator( begin() ); }

        [[nodiscard]] const_reverse_iterator rend() const noexcept { return const_reverse_iterator( begin() ); }

        [[nodiscard]] const_reverse_iterator crend() const noexcept { return const_reverse_iterator( cbegin() ); }

        // ------------------------------------------------------------------------------
        // 4) 용량
        // ------------------------------------------------------------------------------
        [[nodiscard]] constexpr bool empty() const noexcept { return N == 0; }

        [[nodiscard]] constexpr size_type size() const noexcept { return N; }

        [[nodiscard]] constexpr size_type max_size() const noexcept { return N; }

        // ------------------------------------------------------------------------------
        // 5) 연산
        // ------------------------------------------------------------------------------
        void fill( const T& value )
        {
            SW_SCOPED_RACE( Write, *this );
            for ( size_type index = 0; index < N; ++index )
            {
                _arrElement[index] = value;
            }
        }

        void swap( array& other ) noexcept( std::is_nothrow_swappable_v<T> )
        {
            SW_SCOPED_RACE( Write, *this );
            SW_SCOPED_RACE( Write, other );
            for ( size_type index = 0; index < N; ++index )
            {
                using std::swap;
                swap( _arrElement[index], other._arrElement[index] );
            }
        }

    private:
        static constexpr size_t kStorageCount = N > 0 ? N : 1;
        T                       _arrElement[kStorageCount]{};
    };

    // ------------------------------------------------------------------------------
    // 6) 비교 연산자
    // ------------------------------------------------------------------------------
    template <typename T, size_t N>
    [[nodiscard]] bool operator==( const array<T, N>& lhs, const array<T, N>& rhs )
    {
        for ( size_t elementIndex = 0; elementIndex < N; ++elementIndex )
        {
            if ( ( lhs[elementIndex] == rhs[elementIndex] ) == false )
                return false;
        }
        return true;
    }

    template <typename T, size_t N>
    [[nodiscard]] bool operator!=( const array<T, N>& lhs, const array<T, N>& rhs )
    {
        return ( lhs == rhs ) == false;
    }

    template <typename T, size_t N>
    [[nodiscard]] bool operator<( const array<T, N>& lhs, const array<T, N>& rhs )
    {
        for ( size_t elementIndex = 0; elementIndex < N; ++elementIndex )
        {
            if ( lhs[elementIndex] < rhs[elementIndex] )
                return true;
            if ( rhs[elementIndex] < lhs[elementIndex] )
                return false;
        }
        return false;
    }

    template <typename T, size_t N>
    [[nodiscard]] bool operator<=( const array<T, N>& lhs, const array<T, N>& rhs )
    {
        return ( rhs < lhs ) == false;
    }

    template <typename T, size_t N>
    [[nodiscard]] bool operator>( const array<T, N>& lhs, const array<T, N>& rhs )
    {
        return rhs < lhs;
    }

    template <typename T, size_t N>
    [[nodiscard]] bool operator>=( const array<T, N>& lhs, const array<T, N>& rhs )
    {
        return ( lhs < rhs ) == false;
    }

    template <size_t I, typename T, size_t N>
    [[nodiscard]] T& get( array<T, N>& a ) noexcept
    {
        static_assert( I < N, "array index out of bounds" );
        return a[I];
    }

    template <size_t I, typename T, size_t N>
    [[nodiscard]] const T& get( const array<T, N>& a ) noexcept
    {
        static_assert( I < N, "array index out of bounds" );
        return a[I];
    }

    template <size_t I, typename T, size_t N>
    [[nodiscard]] T&& get( array<T, N>&& a ) noexcept
    {
        static_assert( I < N, "array index out of bounds" );
        return std::move( a[I] );
    }

    template <size_t I, typename T, size_t N>
    [[nodiscard]] const T&& get( const array<T, N>&& a ) noexcept
    {
        static_assert( I < N, "array index out of bounds" );
        return std::move( a[I] );
    }

#endif
} // namespace sw

// ------------------------------------------------------------------------------
// 구조적 바인딩용 std::tuple_size · std::tuple_element 특수화
// ------------------------------------------------------------------------------
#if !defined( SW_ENABLE_STL_CONTAINER )
namespace std
{
    template <typename T, size_t N>
    struct tuple_size<sw::array<T, N>> : std::integral_constant<size_t, N>
    {
    };

    template <size_t I, typename T, size_t N>
    struct tuple_element<I, sw::array<T, N>>
    {
        using type = T;
    };
} // namespace std
#endif

#include "pch.h"

#include "Core/Container/array.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSpan )

namespace
{
    int32 computeSum( sw::vector_reference<const int32> valueList )
    {
        int32 total = 0;
        for ( const int32 value : valueList )
        {
            total += value;
        }
        return total;
    }

    void fillWith( sw::vector_reference<int32> valueList, int32 value )
    {
        for ( int32& element : valueList )
        {
            element = value;
        }
    }

    struct SpanBase
    {
        int32 _value{ 0 };
    };

    struct SpanDerived : SpanBase
    {
        int32 _extra{ 0 };
    };

    // 막아야 하는 변환 — 컴파일 타임에 본다.
    static_assert( std::is_constructible_v<sw::span<const int32>, sw::vector<int32>&> );
    static_assert( std::is_constructible_v<sw::span<const int32>, const sw::vector<int32>&> );
    static_assert( std::is_constructible_v<sw::span<const int32>, sw::vector<int32>&&> ); // 임시는 const 뷰로만(인자 전달용)
    static_assert( std::is_constructible_v<sw::span<int32>, sw::small_vector<int32, 4>&> );
    static_assert( std::is_constructible_v<sw::span<const int32>, sw::span<int32>> );
    static_assert( std::is_constructible_v<sw::span<int32>, const sw::vector<int32>&> == false, "const 컨테이너로 쓰기 뷰를 만들면 안 된다" );
    static_assert( std::is_constructible_v<sw::span<int32>, sw::vector<int32>&&> == false, "임시 컨테이너로 쓰기 뷰를 만들면 안 된다" );
    static_assert( std::is_constructible_v<sw::span<int32>, sw::span<const int32>> == false, "const 뷰를 쓰기 뷰로 바꾸면 안 된다" );
    static_assert( std::is_constructible_v<sw::span<SpanBase>, sw::vector<SpanDerived>&> == false, "크기가 다른 원소로 걸으면 안 된다" );
    static_assert( std::is_trivially_copyable_v<sw::span<int32>> );
    static_assert( std::is_same_v<sw::vector_reference<const int32>, sw::span<const int32>>, "vector_reference 는 span 의 별칭이다" );
} // namespace

/**
 * @brief [SpanTest] vector_reference<const T> 인자 하나가 vector · small_vector · array · 표준 컨테이너 · C 배열 · 포인터 + 개수를 모두 받는다
 * @details `const vector<T>&` 로 받으면 `small_vector` 는 할당자가 달라 넘길 수 없다. 이것이 span 을 둔 이유다.
 */
SW_TEST_CASE( SpanTest, AcceptsEveryContiguousContainer )
{
    sw::vector<int32>          valueList{ 1, 2, 3 };
    sw::small_vector<int32, 4> smallList;
    smallList.push_back( 10 );
    smallList.push_back( 20 );
    const sw::array<int32, 3> valueArray{ 100, 200, 300 };
    std::vector<int32>        stdList{ 5, 6 };
    std::array<int32, 2>      stdArray{ 7, 8 };
    const int32               rawArray[3] = { 1000, 2000, 3000 };

    SW_EXPECT_EQUAL( 6, computeSum( valueList ) );
    SW_EXPECT_EQUAL( 30, computeSum( smallList ) );
    SW_EXPECT_EQUAL( 600, computeSum( valueArray ) );
    SW_EXPECT_EQUAL( 11, computeSum( stdList ) );
    SW_EXPECT_EQUAL( 15, computeSum( stdArray ) );
    SW_EXPECT_EQUAL( 6000, computeSum( rawArray ) );
    SW_EXPECT_EQUAL( 5, computeSum( { valueList.data() + 1, 2 } ) ); // 포인터 + 개수
    SW_EXPECT_EQUAL( 9, computeSum( sw::vector<int32>{ 4, 5 } ) );   // 임시 컨테이너(인자 전달)
    SW_EXPECT_EQUAL( 0, computeSum( {} ) );                          // 빈 뷰

    // 원소 타입을 적지 않아도 컨테이너에서 가져온다.
    sw::span deduced = smallList;
    SW_EXPECT_EQUAL( size_t( 2 ), deduced.size() );
    SW_EXPECT_EQUAL( smallList.data(), deduced.data() );
}

/**
 * @brief [SpanTest] vector_reference<T> 는 원소를 고쳐 쓰고, vector_reference<const T> 로 바뀐다 — 원소를 복사하지 않고 가리킨다
 */
SW_TEST_CASE( SpanTest, MutableSpanWritesThroughAndConvertsToConst )
{
    sw::small_vector<int32, 4> smallList;
    smallList.push_back( 1 );
    smallList.push_back( 2 );
    sw::array<int32, 3> valueArray{ 0, 0, 0 };

    fillWith( smallList, 7 );
    fillWith( valueArray, 3 );
    SW_EXPECT_EQUAL( 7, smallList[0] );
    SW_EXPECT_EQUAL( 7, smallList[1] );
    SW_EXPECT_EQUAL( 3, valueArray[2] );

    const sw::vector_reference<int32>       writable = valueArray;
    const sw::vector_reference<const int32> readOnly = writable;
    writable[1]                                      = 42;
    SW_EXPECT_EQUAL( 42, readOnly[1] );
    SW_EXPECT_EQUAL( valueArray.data(), readOnly.data() );
}

/**
 * @brief [SpanTest] 부분 뷰(first · last · subspan)와 앞 · 뒤 · 역순 · 바이트 크기
 */
SW_TEST_CASE( SpanTest, SubViewsAndAccessors )
{
    const sw::vector<int32>                 valueList{ 1, 2, 3, 4, 5 };
    const sw::vector_reference<const int32> whole = valueList;

    SW_EXPECT_EQUAL( size_t( 5 ), whole.size() );
    SW_EXPECT_EQUAL( size_t( 5 * sizeof( int32 ) ), whole.size_bytes() );
    SW_EXPECT_FALSE( whole.empty() );
    SW_EXPECT_EQUAL( 1, whole.front() );
    SW_EXPECT_EQUAL( 5, whole.back() );

    SW_EXPECT_EQUAL( 3, computeSum( whole.first( 2 ) ) );
    SW_EXPECT_EQUAL( 9, computeSum( whole.last( 2 ) ) );
    SW_EXPECT_EQUAL( 9, computeSum( whole.subspan( 1, 3 ) ) );
    SW_EXPECT_EQUAL( 12, computeSum( whole.subspan( 2 ) ) ); // 끝까지
    SW_EXPECT_TRUE( whole.subspan( 5 ).empty() );

    SW_EXPECT_EQUAL( 5, *whole.rbegin() );
    SW_EXPECT_EQUAL( 1, *( whole.rend() - 1 ) );
}

SW_TEST_FILE_END()

#include "pch.h"

#include "Core/Container/EnumArray.h"

#include "Framework/TestCaseRegistration.h"

// 특수화는 `sw` 를 감싸는 이름공간에서만 할 수 있어 형식과 함께 감싸개 밖에 둔다.
enum class EnumArrayNoCount : uint8
{
    First,
    Second,
};

template <>
inline constexpr size_t sw::kEnumCount<EnumArrayNoCount> = 2;

SW_TEST_FILE_BEGIN( TestEnumArray )

namespace
{
    enum class EnumArrayColor : uint8
    {
        Red,
        Green,
        Blue,
        Count
    };

    constexpr auto kArrColorName = sw::EnumArray<EnumArrayColor, const utf8*>::makeKeyed( {
        {  EnumArrayColor::Red,   "Red"},
        {EnumArrayColor::Green, "Green"},
        { EnumArrayColor::Blue,  "Blue"},
    } );

    struct EnumArrayColorRow
    {
        const utf8* _pName;
        uint32      _rgb;
    };
    constexpr auto kArrColorRow = sw::EnumArray<EnumArrayColor, EnumArrayColorRow>::makeKeyed( {
        {  EnumArrayColor::Red,   { "Red", 0xFF0000u }},
        {EnumArrayColor::Green, { "Green", 0x00FF00u }},
        { EnumArrayColor::Blue,  { "Blue", 0x0000FFu }},
    } );
    static_assert( kArrColorRow[EnumArrayColor::Green]._rgb == 0x00FF00u, "중괄호 목록 표도 열거자로 읽는다" );

    constexpr auto kArrColorKeyed = sw::EnumArray<EnumArrayColor, uint32>::makeKeyed( {
        {  EnumArrayColor::Red, 0xFF0000u},
        {EnumArrayColor::Green, 0x00FF00u},
        { EnumArrayColor::Blue, 0x0000FFu},
    } );
    static_assert( kArrColorKeyed[EnumArrayColor::Blue] == 0x0000FFu, "열거자를 적은 표도 열거자로 읽는다" );

    static_assert( sw::kEnumCount<EnumArrayColor> == 3, "끝 열거자 Count 가 열거자 수다" );
    static_assert( sw::kEnumCount<EnumArrayNoCount> == 2, "Count 가 없으면 특수화가 준다" );
    static_assert( sw::EnumArray<EnumArrayColor, int32>::size() == 3 );
    static_assert( std::is_aggregate_v<sw::EnumArray<EnumArrayColor, int32>> == false, "모자란 중괄호 목록으로 채울 수 없어야 한다" );
    static_assert( std::is_constructible_v<sw::EnumArray<EnumArrayColor, int32>, int32, int32> == false, "나열 채우기는 EnumArray::makeKeyed 로만" );
    static_assert( kArrColorName[EnumArrayColor::Blue][0] == 'B', "constexpr 표를 열거자로 읽는다" );
    static_assert( sw::kArrEnumeratorName<EnumArrayColor>[EnumArrayColor::Green][0] == 'G', "열거자 이름을 상수 평가로 자른다" );
} // namespace

/**
 * @brief [EnumArrayTest] 열거자로 색인하고, 기본값은 값 초기화이며, 범위 for 가 열거자 순서로 돈다
 */
SW_TEST_CASE( EnumArrayTest, IndexesByEnumerator )
{
    sw::EnumArray<EnumArrayColor, int32> arrCount;
    for ( const int32 value : arrCount )
    {
        SW_EXPECT_EQUAL( 0, value );
    }
    arrCount[EnumArrayColor::Green] = 7;
    SW_EXPECT_EQUAL( 7, arrCount.data()[1] );

    arrCount.fill( 3 );
    int32 total{ 0 };
    for ( const int32 value : arrCount )
    {
        total += value;
    }
    SW_EXPECT_EQUAL( 9, total );

    sw::EnumArray<EnumArrayNoCount, float32> arrNoCount;
    arrNoCount[EnumArrayNoCount::Second] = 1.5f;
    SW_EXPECT_EQUAL( size_t( 2 ), arrNoCount.size() );
    SW_EXPECT_EQUAL( 1.5f, arrNoCount[EnumArrayNoCount::Second] );
}

/**
 * @brief [EnumArrayTest] EnumRange 는 열거자를 0 부터 Count 앞까지 차례로 돈다
 */
SW_TEST_CASE( EnumArrayTest, EnumRangeVisitsEveryEnumerator )
{
    sw::EnumArray<EnumArrayColor, int32> arrOrder;
    int32                                order{ 0 };
    for ( const EnumArrayColor color : sw::EnumRange<EnumArrayColor>{} )
    {
        arrOrder[color] = ++order;
    }
    SW_EXPECT_EQUAL( 3, order );
    SW_EXPECT_EQUAL( 1, arrOrder[EnumArrayColor::Red] );
    SW_EXPECT_EQUAL( 3, arrOrder[EnumArrayColor::Blue] );
}

/**
 * @brief [EnumArrayTest] EnumArray::makeKeyed 의 줄이 열거자 자리에 들어간다
 */
SW_TEST_CASE( EnumArrayTest, MakeEnumTableKeepsOrder )
{
    SW_EXPECT_TRUE( sw::string_view( kArrColorName[EnumArrayColor::Red] ) == "Red" );
    SW_EXPECT_TRUE( sw::string_view( kArrColorName[EnumArrayColor::Green] ) == "Green" );
    SW_EXPECT_TRUE( sw::string_view( kArrColorName[EnumArrayColor::Blue] ) == "Blue" );
}

/**
 * @brief [EnumArrayTest] 이름 표는 열거자 이름에서 모인다(손 표와 같다)
 */
SW_TEST_CASE( EnumArrayTest, EnumeratorNamesFollowTheEnum )
{
    for ( const EnumArrayColor color : sw::EnumRange<EnumArrayColor>{} )
    {
        SW_EXPECT_TRUE( sw::string_view( sw::kArrEnumeratorName<EnumArrayColor>[color] ) == kArrColorName[color] );
    }
    SW_EXPECT_TRUE( sw::string_view( sw::kArrEnumeratorName<EnumArrayNoCount>[EnumArrayNoCount::Second] ) == "Second" );
}

SW_TEST_FILE_END()

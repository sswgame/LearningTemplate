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
struct sw::EnumCount<EnumArrayNoCount>
{
    static constexpr size_t kValue = 2;
};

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

    constexpr auto kColorNames = sw::EnumArray<EnumArrayColor, const utf8*>::makeKeyed( {
        {  EnumArrayColor::Red,   "Red"},
        {EnumArrayColor::Green, "Green"},
        { EnumArrayColor::Blue,  "Blue"},
    } );

    struct EnumArrayColorRow
    {
        const utf8* _pName;
        uint32      _rgb;
    };
    constexpr auto kColorRows = sw::EnumArray<EnumArrayColor, EnumArrayColorRow>::makeKeyed( {
        {  EnumArrayColor::Red,   { "Red", 0xFF0000u }},
        {EnumArrayColor::Green, { "Green", 0x00FF00u }},
        { EnumArrayColor::Blue,  { "Blue", 0x0000FFu }},
    } );
    static_assert( kColorRows[EnumArrayColor::Green]._rgb == 0x00FF00u, "중괄호 목록 표도 열거자로 읽는다" );

    constexpr auto kColorKeyedArray = sw::EnumArray<EnumArrayColor, uint32>::makeKeyed( {
        {  EnumArrayColor::Red, 0xFF0000u},
        {EnumArrayColor::Green, 0x00FF00u},
        { EnumArrayColor::Blue, 0x0000FFu},
    } );
    static_assert( kColorKeyedArray[EnumArrayColor::Blue] == 0x0000FFu, "열거자를 적은 표도 열거자로 읽는다" );

    static_assert( sw::kEnumCount<EnumArrayColor> == 3, "끝 열거자 Count 가 열거자 수다" );
    static_assert( sw::kEnumCount<EnumArrayNoCount> == 2, "Count 가 없으면 특수화가 준다" );
    static_assert( sw::EnumArray<EnumArrayColor, int32>::size() == 3 );
    static_assert( std::is_aggregate_v<sw::EnumArray<EnumArrayColor, int32>> == false, "모자란 중괄호 목록으로 채울 수 없어야 한다" );
    static_assert( std::is_constructible_v<sw::EnumArray<EnumArrayColor, int32>, int32, int32> == false, "나열 채우기는 EnumArray::makeKeyed 로만" );
    static_assert( kColorNames[EnumArrayColor::Blue][0] == 'B', "constexpr 표를 열거자로 읽는다" );
} // namespace

/**
 * @brief [EnumArrayTest] 열거자로 색인하고, 기본값은 값 초기화이며, 범위 for 가 열거자 순서로 돈다
 */
SW_TEST_CASE( EnumArrayTest, IndexesByEnumerator )
{
    sw::EnumArray<EnumArrayColor, int32> counts;
    for ( const int32 value : counts )
    {
        SW_EXPECT_EQUAL( 0, value );
    }
    counts[EnumArrayColor::Green] = 7;
    SW_EXPECT_EQUAL( 7, counts.data()[1] );

    counts.fill( 3 );
    int32 total{ 0 };
    for ( const int32 value : counts )
    {
        total += value;
    }
    SW_EXPECT_EQUAL( 9, total );

    sw::EnumArray<EnumArrayNoCount, float32> noCounts;
    noCounts[EnumArrayNoCount::Second] = 1.5f;
    SW_EXPECT_EQUAL( size_t( 2 ), noCounts.size() );
    SW_EXPECT_EQUAL( 1.5f, noCounts[EnumArrayNoCount::Second] );
}

/**
 * @brief [EnumArrayTest] EnumRange 는 열거자를 0 부터 Count 앞까지 차례로 돈다
 */
SW_TEST_CASE( EnumArrayTest, EnumRangeVisitsEveryEnumerator )
{
    sw::EnumArray<EnumArrayColor, int32> orders;
    int32                                order{ 0 };
    for ( const EnumArrayColor color : sw::EnumRange<EnumArrayColor>{} )
    {
        orders[color] = ++order;
    }
    SW_EXPECT_EQUAL( 3, order );
    SW_EXPECT_EQUAL( 1, orders[EnumArrayColor::Red] );
    SW_EXPECT_EQUAL( 3, orders[EnumArrayColor::Blue] );
}

/**
 * @brief [EnumArrayTest] EnumArray::makeKeyed 의 줄이 열거자 자리에 들어간다
 */
SW_TEST_CASE( EnumArrayTest, MakeEnumTableKeepsOrder )
{
    SW_EXPECT_TRUE( sw::string_view( kColorNames[EnumArrayColor::Red] ) == "Red" );
    SW_EXPECT_TRUE( sw::string_view( kColorNames[EnumArrayColor::Green] ) == "Green" );
    SW_EXPECT_TRUE( sw::string_view( kColorNames[EnumArrayColor::Blue] ) == "Blue" );
}

SW_TEST_FILE_END()

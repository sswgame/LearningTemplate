// StringUtil 의 나누기 도우미 — forEachLine 의 CRLF · 빈 줄 · 끝 줄바꿈, forEachToken 의 빈 토큰, 둘 다 false 에서 멈추는지, parseFloatList 가 숫자 아닌 토큰과 개수 상한에서 멈추는지.
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStringUtilSplit )

using namespace sw;

SW_TEST_CASE( StringUtilSplitTest, ForEachLineStripsCarriageReturnAndKeepsEmptyLines )
{
    vector<string> listLine;
    StringUtil::forEachLine( "a\r\n\nb\n", [&]( string_view line )
    { listLine.push_back( string( line ) ); } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listLine.size() );
    SW_EXPECT_TRUE( listLine[0] == "a" );
    SW_EXPECT_TRUE( listLine[1].empty() );
    SW_EXPECT_TRUE( listLine[2] == "b" );

    uint32 count = 0;
    StringUtil::forEachLine( "", [&]( string_view )
    { ++count; } );
    SW_EXPECT_EQUAL( 0u, count );
}

SW_TEST_CASE( StringUtilSplitTest, ForEachLineStopsWhenCallbackReturnsFalse )
{
    uint32 count = 0;
    StringUtil::forEachLine( "x\ny\nz", [&]( string_view line )
    {
        ++count;
        return line != "y";
    } );
    SW_EXPECT_EQUAL( 2u, count );
}

SW_TEST_CASE( StringUtilSplitTest, TakeLineAdvancesCursorAndReadsLastLineWithoutNewline )
{
    constexpr string_view kText = "head\r\nbody\nlast";
    size_t                cursor = 0;
    string_view           line;
    SW_REQUIRE_TRUE( StringUtil::takeLine( kText, cursor, line ) );
    SW_EXPECT_TRUE( line == "head" );
    SW_REQUIRE_TRUE( StringUtil::takeLine( kText, cursor, line ) );
    SW_EXPECT_TRUE( line == "body" );
    SW_REQUIRE_TRUE( StringUtil::takeLine( kText, cursor, line ) );
    SW_EXPECT_TRUE( line == "last" );
    SW_EXPECT_FALSE( StringUtil::takeLine( kText, cursor, line ) );

    cursor = 0;
    SW_REQUIRE_TRUE( StringUtil::takeLine( "only\n", cursor, line ) );
    SW_EXPECT_FALSE( StringUtil::takeLine( "only\n", cursor, line ) ); // 끝 줄바꿈 뒤에 빈 줄을 더 만들지 않는다
}

SW_TEST_CASE( StringUtilSplitTest, TrimQuotesRemovesOnlyAMatchingPair )
{
    SW_EXPECT_TRUE( StringUtil::trimQuotes( "\"BC1\"" ) == "BC1" );
    SW_EXPECT_TRUE( StringUtil::trimQuotes( "\"\"" ).empty() );
    SW_EXPECT_TRUE( StringUtil::trimQuotes( "\"open" ) == "\"open" );
    SW_EXPECT_TRUE( StringUtil::trimQuotes( "\"" ) == "\"" );
    SW_EXPECT_TRUE( StringUtil::trimQuotes( " \"x\" " ) == " \"x\" " ); // 공백은 값이다
}

SW_TEST_CASE( StringUtilSplitTest, TrimCharsRemovesOnlyGivenCharacters )
{
    SW_EXPECT_TRUE( StringUtil::trim( " \tchunked\t ", " \t" ) == "chunked" );
    SW_EXPECT_TRUE( StringUtil::trim( "\vchunked", " \t" ) == "\vchunked" );
    SW_EXPECT_TRUE( StringUtil::trim( " \t ", " \t" ).empty() );
}

SW_TEST_CASE( StringUtilSplitTest, ForEachTokenSkipsEmptyTokensAndStops )
{
    vector<string> listToken;
    StringUtil::forEachToken( ",,Spring, Fall;;Winter ", ",; ", [&]( string_view token )
    { listToken.push_back( string( token ) ); } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listToken.size() );
    SW_EXPECT_TRUE( listToken[0] == "Spring" );
    SW_EXPECT_TRUE( listToken[1] == "Fall" );
    SW_EXPECT_TRUE( listToken[2] == "Winter" );

    uint32 count = 0;
    StringUtil::forEachToken( "a b c", " ", [&]( string_view token )
    {
        ++count;
        return token != "b";
    } );
    SW_EXPECT_EQUAL( 2u, count );
}

SW_TEST_CASE( StringUtilSplitTest, TakeTokenKeepsTrailingEmptyTokenAndHonorsQuotes )
{
    size_t      cursor = 0;
    string_view token;
    SW_REQUIRE_TRUE( StringUtil::takeToken( "a,", cursor, ",", {}, token ) );
    SW_EXPECT_TRUE( token == "a" );
    SW_REQUIRE_TRUE( StringUtil::takeToken( "a,", cursor, ",", {}, token ) );
    SW_EXPECT_TRUE( token.empty() ); // 구분자 뒤의 빈 토큰도 토큰이다(`split` 과 같다)
    SW_EXPECT_FALSE( StringUtil::takeToken( "a,", cursor, ",", {}, token ) );

    vector<string> listToken;
    StringUtil::forEachToken( R"( x , "y, z" ,, )", ",", { ._bTrim = true, ._bDropEmpty = true, ._quote = '"' }, [&]( string_view value )
    { listToken.push_back( string( value ) ); } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listToken.size() );
    SW_EXPECT_TRUE( listToken[0] == "x" );
    SW_EXPECT_TRUE( listToken[1] == "\"y, z\"" );
}

SW_TEST_CASE( StringUtilSplitTest, SplitOnceKeepsBothSidesAsIsAndJoinSeparatesOnlyBetween )
{
    string_view left;
    string_view right;
    SW_REQUIRE_TRUE( StringUtil::trySplitOnce( " a :b:c", ':', left, right ) );
    SW_EXPECT_TRUE( left == " a " && right == "b:c" ); // 공백은 자르지 않고 첫 구분자에서만 나눈다
    SW_EXPECT_FALSE( StringUtil::trySplitOnce( "abc", ':', left, right ) );
    SW_EXPECT_TRUE( left == " a " ); // 실패하면 출력은 그대로다

    const vector<string> listName{ "x", "y", "z" };
    SW_EXPECT_TRUE( StringUtil::join( listName, ", " ) == "x, y, z" );
    SW_EXPECT_TRUE( StringUtil::join( vector<string>{}, ", " ).empty() );
}

SW_TEST_CASE( StringUtilSplitTest, ParseExactFloatsRequiresExactCountOfNumbers )
{
    float32 arrValue[3]{ 9.0f, 9.0f, 9.0f };
    SW_EXPECT_TRUE( StringUtil::parseExactFloats( "(1, 0.5 -2)", " ,()", arrValue, 3 ) );
    SW_EXPECT_NEAR( 1.0f, arrValue[0], 1e-6f );
    SW_EXPECT_NEAR( 0.5f, arrValue[1], 1e-6f );
    SW_EXPECT_NEAR( -2.0f, arrValue[2], 1e-6f );

    // 실패하면 출력은 그대로다: 남는 토큰(숫자든 아니든) · 모자란 토큰 · 숫자 아닌 토큰 · 빈 글.
    SW_EXPECT_FALSE( StringUtil::parseExactFloats( "4 5 6 7", " ", arrValue, 3 ) );
    SW_EXPECT_FALSE( StringUtil::parseExactFloats( "4 5 6 x", " ", arrValue, 3 ) );
    SW_EXPECT_FALSE( StringUtil::parseExactFloats( "4 5", " ", arrValue, 3 ) );
    SW_EXPECT_FALSE( StringUtil::parseExactFloats( "8 x 9", " ", arrValue, 3 ) );
    SW_EXPECT_FALSE( StringUtil::parseExactFloats( "", " ", arrValue, 3 ) );
    SW_EXPECT_NEAR( 1.0f, arrValue[0], 1e-6f );
    SW_EXPECT_NEAR( -2.0f, arrValue[2], 1e-6f );
}

SW_TEST_FILE_END()

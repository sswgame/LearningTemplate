// StringUtil::split — 글을 나누는 정본: 빈 토큰 유지(기본) · 자르기 · 빈 토큰 버리기 · 여러 구분자 · 빈 글 · 따옴표 · 괄호, 그 위의 splitQuotedTokens.
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStringSplit )

using namespace sw;

SW_TEST_CASE( StringSplitTest, KeepsEmptyTokensByDefault )
{
    const vector<string_view> tokens = StringUtil::split( "a,,b,", "," );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), tokens.size() );
    SW_EXPECT_TRUE( tokens[0] == "a" );
    SW_EXPECT_TRUE( tokens[1].empty() );
    SW_EXPECT_TRUE( tokens[2] == "b" );
    SW_EXPECT_TRUE( tokens[3].empty() );

    const vector<string_view> emptyList = StringUtil::split( "", "," );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), emptyList.size() );
    SW_EXPECT_TRUE( emptyList[0].empty() );
}

SW_TEST_CASE( StringSplitTest, TrimsAndDropsEmptyTokensOnRequest )
{
    const vector<string_view> tokens = StringUtil::split( " a.scenario.xml , b ,, \t,", ",", { ._bTrim = true, ._bDropEmpty = true } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), tokens.size() );
    SW_EXPECT_TRUE( tokens[0] == "a.scenario.xml" );
    SW_EXPECT_TRUE( tokens[1] == "b" );
    SW_EXPECT_TRUE( StringUtil::split( " , ,", ",", { ._bTrim = true, ._bDropEmpty = true } ).empty() );
}

SW_TEST_CASE( StringSplitTest, SplitToStringsCopiesTheSameTokensAsSplit )
{
    // 원본이 사라진 뒤에도 쓰는 목록이라 토큰이 `string` 으로 복사된다. 규칙은 `split` 과 같다.
    vector<string> copies;
    {
        const string source = " a , b ,, c ";
        copies            = StringUtil::splitToStrings( source, ",", StringUtil::kSplitTrimDropEmpty );
    }
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), copies.size() );
    SW_EXPECT_EQUAL( string( "a" ), copies[0] );
    SW_EXPECT_EQUAL( string( "b" ), copies[1] );
    SW_EXPECT_EQUAL( string( "c" ), copies[2] );
    SW_EXPECT_EQUAL( static_cast<size_t>( 4 ), StringUtil::splitToStrings( "a,,b,", "," ).size() );
}

SW_TEST_CASE( StringSplitTest, SplitsOnAnyOfSeveralSeparators )
{
    const vector<string_view> tokens = StringUtil::split( "1 2,3\t4", " ,\t" );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), tokens.size() );
    SW_EXPECT_TRUE( tokens[3] == "4" );
}

SW_TEST_CASE( StringSplitTest, KeepsSeparatorsInsideQuotes )
{
    // 따옴표는 토큰에 남는다. 이스케이프를 켜면 `\"` 가 따옴표를 닫지 않는다(어노테이션 인자).
    const vector<string_view> tokens = StringUtil::split( R"(a, "x, y" , "p\", q")", ",", { ._bTrim = true, ._quote = '"', ._bQuoteEscape = true } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), tokens.size() );
    SW_EXPECT_TRUE( tokens[0] == "a" );
    SW_EXPECT_TRUE( tokens[1] == R"("x, y")" );
    SW_EXPECT_TRUE( tokens[2] == R"("p\", q")" );

    // 이스케이프가 없으면 `\` 는 글자 그대로다(명령 줄의 Windows 경로 `"C:\dir\"`).
    const vector<string_view> paths = StringUtil::split( R"("C:\dir\" next)", " ", { ._quote = '"' } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), paths.size() );
    SW_EXPECT_TRUE( paths[1] == "next" );
}

SW_TEST_CASE( StringSplitTest, KeepsSeparatorsInsideBrackets )
{
    const vector<string_view> tokens = StringUtil::split( "map<K, V>, f32(_x,_y),int", ",", { ._bTrim = true, ._bDropEmpty = true, ._bracketPairs = "<>()" } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), tokens.size() );
    SW_EXPECT_TRUE( tokens[0] == "map<K, V>" );
    SW_EXPECT_TRUE( tokens[1] == "f32(_x,_y)" );
    SW_EXPECT_TRUE( tokens[2] == "int" );
}

SW_TEST_CASE( StringSplitTest, QuotedTokensDropTheQuoteCharacters )
{
    const vector<string> words = StringUtil::splitQuotedTokens( "run  -a=\"x y\" \"\" b\"c d\"e" );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), words.size() );
    SW_EXPECT_EQUAL( string( "run" ), words[0] );
    SW_EXPECT_EQUAL( string( "-a=x y" ), words[1] );
    SW_EXPECT_TRUE( words[2].empty() ); // `""` 는 빈 낱말 하나다
    SW_EXPECT_EQUAL( string( "bc de" ), words[3] );
}

SW_TEST_FILE_END()

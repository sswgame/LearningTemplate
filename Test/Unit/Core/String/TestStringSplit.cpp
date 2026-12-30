// StringUtil::split — 글을 나누는 정본: 빈 토큰 유지(기본) · 자르기 · 빈 토큰 버리기 · 여러 구분자 · 빈 글 · 따옴표 · 괄호, 그 위의 splitQuotedTokens.
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStringSplit )

using namespace sw;

SW_TEST_CASE( StringSplitTest, KeepsEmptyTokensByDefault )
{
    const vector<string_view> listToken = StringUtil::split( "a,,b,", "," );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), listToken.size() );
    SW_EXPECT_TRUE( listToken[0] == "a" );
    SW_EXPECT_TRUE( listToken[1].empty() );
    SW_EXPECT_TRUE( listToken[2] == "b" );
    SW_EXPECT_TRUE( listToken[3].empty() );

    const vector<string_view> listEmpty = StringUtil::split( "", "," );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listEmpty.size() );
    SW_EXPECT_TRUE( listEmpty[0].empty() );
}

SW_TEST_CASE( StringSplitTest, TrimsAndDropsEmptyTokensOnRequest )
{
    const vector<string_view> listToken = StringUtil::split( " a.scenario.xml , b ,, \t,", ",", { ._bTrim = true, ._bDropEmpty = true } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listToken.size() );
    SW_EXPECT_TRUE( listToken[0] == "a.scenario.xml" );
    SW_EXPECT_TRUE( listToken[1] == "b" );
    SW_EXPECT_TRUE( StringUtil::split( " , ,", ",", { ._bTrim = true, ._bDropEmpty = true } ).empty() );
}

SW_TEST_CASE( StringSplitTest, SplitToStringsCopiesTheSameTokensAsSplit )
{
    // 원본이 사라진 뒤에도 쓰는 목록이라 토큰이 `string` 으로 복사된다. 규칙은 `split` 과 같다.
    vector<string> listCopy;
    {
        const string source = " a , b ,, c ";
        listCopy            = StringUtil::splitToStrings( source, ",", StringUtil::kSplitTrimDropEmpty );
    }
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listCopy.size() );
    SW_EXPECT_EQUAL( string( "a" ), listCopy[0] );
    SW_EXPECT_EQUAL( string( "b" ), listCopy[1] );
    SW_EXPECT_EQUAL( string( "c" ), listCopy[2] );
    SW_EXPECT_EQUAL( static_cast<size_t>( 4 ), StringUtil::splitToStrings( "a,,b,", "," ).size() );
}

SW_TEST_CASE( StringSplitTest, SplitsOnAnyOfSeveralSeparators )
{
    const vector<string_view> listToken = StringUtil::split( "1 2,3\t4", " ,\t" );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), listToken.size() );
    SW_EXPECT_TRUE( listToken[3] == "4" );
}

SW_TEST_CASE( StringSplitTest, KeepsSeparatorsInsideQuotes )
{
    // 따옴표는 토큰에 남는다. 이스케이프를 켜면 `\"` 가 따옴표를 닫지 않는다(어노테이션 인자).
    const vector<string_view> listToken = StringUtil::split( R"(a, "x, y" , "p\", q")", ",", { ._bTrim = true, ._quote = '"', ._bQuoteEscape = true } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listToken.size() );
    SW_EXPECT_TRUE( listToken[0] == "a" );
    SW_EXPECT_TRUE( listToken[1] == R"("x, y")" );
    SW_EXPECT_TRUE( listToken[2] == R"("p\", q")" );

    // 이스케이프가 없으면 `\` 는 글자 그대로다(명령 줄의 Windows 경로 `"C:\dir\"`).
    const vector<string_view> listPath = StringUtil::split( R"("C:\dir\" next)", " ", { ._quote = '"' } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listPath.size() );
    SW_EXPECT_TRUE( listPath[1] == "next" );
}

SW_TEST_CASE( StringSplitTest, KeepsSeparatorsInsideBrackets )
{
    const vector<string_view> listToken = StringUtil::split( "map<K, V>, f32(_x,_y),int", ",", { ._bTrim = true, ._bDropEmpty = true, ._bracketPairs = "<>()" } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listToken.size() );
    SW_EXPECT_TRUE( listToken[0] == "map<K, V>" );
    SW_EXPECT_TRUE( listToken[1] == "f32(_x,_y)" );
    SW_EXPECT_TRUE( listToken[2] == "int" );
}

SW_TEST_CASE( StringSplitTest, QuotedTokensDropTheQuoteCharacters )
{
    const vector<string> listWord = StringUtil::splitQuotedTokens( "run  -a=\"x y\" \"\" b\"c d\"e" );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), listWord.size() );
    SW_EXPECT_EQUAL( string( "run" ), listWord[0] );
    SW_EXPECT_EQUAL( string( "-a=x y" ), listWord[1] );
    SW_EXPECT_TRUE( listWord[2].empty() ); // `""` 는 빈 낱말 하나다
    SW_EXPECT_EQUAL( string( "bc de" ), listWord[3] );
}

SW_TEST_CASE( StringSplitTest, JoinedQuotedTokensSplitBackToTheSameTokens )
{
    // 틀리면: 공백으로만 이으면 이름에 공백이 든 오브젝트(`object.dump "Main Camera"`)가 원격에서 두 낱말이 된다.
    const vector<string> listWord{ "object.dump", "Main Camera", "", "a\tb" };
    const string         line = StringUtil::joinQuotedTokens( listWord );
    SW_EXPECT_EQUAL( string( "object.dump \"Main Camera\" \"\" \"a\tb\"" ), line );
    SW_EXPECT_TRUE( StringUtil::splitQuotedTokens( line ) == listWord );
}

SW_TEST_FILE_END()

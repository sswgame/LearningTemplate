// PercentUtil: 신뢰 경계(쿼리 · 폼 · 로그 줄)의 퍼센트 인코딩. 쓰기는 대문자 `%XX`, 읽기는 대소문자 무관, 끊긴 `%` · 16진 밖 글자 거절.
#include "pch.h"

#include "Core/Encoding/PercentUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Core/Container/SecretBuffer.h"

SW_TEST_FILE_BEGIN( TestPercentUtil )

using namespace sw;

SW_TEST_CASE( PercentUtilTest, EncodesOutsideKeptSetInUpperCase )
{
    SW_EXPECT_EQUAL( string( "a%20b%2Fc-._~" ), PercentUtil::encode( "a b/c-._~" ) );
    SW_EXPECT_EQUAL( string( "maps/a%20b%26c%25" ), PercentUtil::encode( "maps/a b&c%", &PercentUtil::isUnreservedOrSlash ) );
    SW_EXPECT_EQUAL( string( "%C3%A9%00" ), PercentUtil::encode( string_view( "\xC3\xA9\0", 3 ) ) ); // UTF-8 · NUL 은 바이트마다

    string text( "q=" );
    PercentUtil::appendEncoded( text, "x y", []( utf8 ch )
    { return ch != ' '; } );
    SW_EXPECT_EQUAL( string( "q=x%20y" ), text );

    SecretBuffer bytes;
    PercentUtil::appendEncoded( bytes, "k=v" );
    SW_EXPECT_EQUAL( string_view( "k%3Dv" ), bytes.view() );
}

SW_TEST_CASE( PercentUtilTest, DecodesAnyCaseAndPlusOnlyForForms )
{
    string decoded;
    SW_REQUIRE_TRUE( PercentUtil::decode( "a%20b+c%2f%2F", decoded ) );
    SW_EXPECT_EQUAL( string( "a b+c//" ), decoded );
    SW_REQUIRE_TRUE( PercentUtil::decode( "a%20b+c", decoded, PercentUtil::Plus::Space ) );
    SW_EXPECT_EQUAL( string( "a b c" ), decoded );
    SW_REQUIRE_TRUE( PercentUtil::decode( PercentUtil::encode( "%,: \x7F" ), decoded ) );
    SW_EXPECT_EQUAL( string( "%,: \x7F" ), decoded );
}

SW_TEST_CASE( PercentUtilTest, RejectsTruncatedOrNonHexEscapes )
{
    string decoded( "stale" );
    SW_EXPECT_FALSE( PercentUtil::decode( "bad%", decoded ) );
    SW_EXPECT_TRUE( decoded.empty() ); // 실패하면 반쯤 푼 글을 남기지 않는다
    SW_EXPECT_FALSE( PercentUtil::decode( "bad%2", decoded ) );
    SW_EXPECT_FALSE( PercentUtil::decode( "bad%zz", decoded ) );
    SW_EXPECT_FALSE( PercentUtil::decode( "bad%g1", decoded ) );
    SW_EXPECT_FALSE( PercentUtil::decode( "%+1", decoded, PercentUtil::Plus::Space ) );
    SW_EXPECT_TRUE( decoded.empty() );
}

SW_TEST_FILE_END()

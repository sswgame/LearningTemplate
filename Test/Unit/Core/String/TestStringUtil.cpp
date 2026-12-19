#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStringUtil )

using namespace sw;

SW_TEST_CASE( StringUtilTest, MatchesWildcardStarAndQuestionMark )
{
    SW_EXPECT_TRUE( StringUtil::matchesWildcard( "*", "" ) );
    SW_EXPECT_TRUE( StringUtil::matchesWildcard( "Core*", "CoreTest" ) );
    SW_EXPECT_TRUE( StringUtil::matchesWildcard( "a?c", "abc" ) );
    SW_EXPECT_FALSE( StringUtil::matchesWildcard( "a?c", "ac" ) );
    SW_EXPECT_FALSE( StringUtil::matchesWildcard( "Core*", "EngineTest" ) );
    // 글에 `*` 가 들어 있어도 패턴의 `*` 는 와일드카드다(글자 비교가 먼저면 `*` 를 글자로 먹고 뒤를 못 맞춘다)
    SW_EXPECT_TRUE( StringUtil::matchesWildcard( "*.png", "*a.png" ) );
    SW_EXPECT_TRUE( StringUtil::matchesWildcard( "a*", "a*b" ) );
    SW_EXPECT_FALSE( StringUtil::matchesWildcard( "*.png", "*a.jpg" ) );
}

/** @brief [StringUtilTest] 경로 패턴 목록은 하나라도 맞으면 맞고, 빈 목록은 아무것에도 맞지 않는다(팩 쿠커 제외 · 임포트 규칙이 함께 쓴다) */
SW_TEST_CASE( StringUtilTest, MatchesAnyPathPatternNeedsOneMatch )
{
    const vector<string> listPattern{ "*.png", "maps/**/*.scene.xml" };
    SW_EXPECT_TRUE( StringUtil::matchesAnyPathPattern( listPattern, "ui/icon.png" ) );
    SW_EXPECT_TRUE( StringUtil::matchesAnyPathPattern( listPattern, "maps/a/b/x.scene.xml" ) );
    SW_EXPECT_FALSE( StringUtil::matchesAnyPathPattern( listPattern, "ui/icon.jpg" ) );
    SW_EXPECT_FALSE( StringUtil::matchesAnyPathPattern( {}, "ui/icon.png" ) );
}

/** @brief [StringUtilTest] 유니코드 표기 `U+XXXX` 는 대문자 16진 4 ~ 6 자리만 받고, 범위 밖 · 서로게이트는 거절하며 실패하면 값을 그대로 둔다 */
SW_TEST_CASE( StringUtilTest, CodepointNotationParsesUPlusHex )
{
    uint32 codepoint = 7;
    SW_EXPECT_TRUE( StringUtil::tryParseCodepointNotation( "U+E003", codepoint ) && codepoint == 0xE003u );
    SW_EXPECT_TRUE( StringUtil::tryParseCodepointNotation( "U+1F600", codepoint ) && codepoint == 0x1F600u );
    SW_EXPECT_TRUE( StringUtil::tryParseCodepointNotation( "U+10FFFF", codepoint ) && codepoint == 0x10FFFFu );
    codepoint = 7;
    for ( const utf8* pBad : { "E003", "U+e003", "U+12", "U+1234567", "U+110000", "U+D800", "u+E003", "U+E00G", "" } )
    {
        SW_EXPECT_FALSE_MSG( StringUtil::tryParseCodepointNotation( pBad, codepoint ), pBad );
    }
    SW_EXPECT_EQUAL( uint32( 7 ), codepoint );
}

SW_TEST_CASE( StringUtilTest, StartsWithHonoursIgnoreCase )
{
    SW_EXPECT_TRUE( StringUtil::startsWith( "--filter=x", "--filter=" ) );
    SW_EXPECT_FALSE( StringUtil::startsWith( "Engine", "engine" ) );
    SW_EXPECT_TRUE( StringUtil::startsWith( "Engine", "engine", TextCase::IgnoreCase ) );
}

SW_TEST_CASE( StringUtilTest, TrimRemovesSurroundingWhitespaceOnly )
{
    SW_EXPECT_EQUAL( string_view( "a b" ), StringUtil::trim( "  a b \t\n" ) );
    SW_EXPECT_EQUAL( string_view( "" ), StringUtil::trim( "   " ) );
    SW_EXPECT_EQUAL( string_view( "a" ), StringUtil::trim( "\f\va\v\f" ) ); // 다듬기는 `CharUtil::isWhiteSpace`(여섯 글자)다
    static_assert( CharUtil::isWhiteSpace( '\f' ) && CharUtil::isSpace( '\f' ) == false, "isSpace 는 JSON · XML 의 네 글자, isWhiteSpace 는 \\f · \\v 를 더한다" );
}

SW_TEST_CASE( StringUtilTest, WipeSecretOverwritesTheBytes )
{
    string       secret = "a longer secret than the small buffer holds";
    const utf8*  pData  = secret.data();
    const size_t size   = secret.size();
    StringUtil::wipeSecret( secret );
    SW_EXPECT_TRUE( secret.empty() );
    for ( size_t index = 0; index < size; ++index )
    {
        SW_EXPECT_EQUAL( 0, static_cast<int32>( pData[index] ) );
    }
}

/** @brief [StringUtilTest] 바이트 글은 1 KiB 아래를 B 로, 그 위를 1024 배 단위의 소수 둘째 자리로 쓴다(메모리 · 프로파일러 창이 같은 글을 보인다) */
SW_TEST_CASE( StringUtilTest, FormatByteSizePicksTheUnit )
{
    SW_EXPECT_EQUAL( string_view( "1023 B" ), string_view( StringUtil::formatByteSize( 1023 ) ) );
    SW_EXPECT_EQUAL( string_view( "1.50 KB" ), string_view( StringUtil::formatByteSize( 1536 ) ) );
    SW_EXPECT_EQUAL( string_view( "2.00 MB" ), string_view( StringUtil::formatByteSize( uint64{ 2 } * 1024 * 1024 ) ) );
    SW_EXPECT_EQUAL( string_view( "3.00 GB" ), string_view( StringUtil::formatByteSize( uint64{ 3 } * 1024 * 1024 * 1024 ) ) );
}

SW_TEST_CASE( StringUtilTest, CountsCodepointsAndTheirByteOffset )
{
    const string_view text = "a\xED\x95\x9C\xF0\x9F\x98\x80"; // a, 한, 이모지(1 · 3 · 4 바이트)
    SW_EXPECT_EQUAL( 3u, StringUtil::countCodepoints( text ) );
    SW_EXPECT_EQUAL( 0u, StringUtil::countCodepoints( string_view{} ) );
    SW_EXPECT_EQUAL( size_t{ 4 }, StringUtil::getCodepointByteOffset( text, 2 ) );
    SW_EXPECT_EQUAL( text.size(), StringUtil::getCodepointByteOffset( text, 9 ) );
}

SW_TEST_FILE_END()

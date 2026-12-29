// MarkupToken — BBCode 꼴 표기 토큰(여는 · 닫는 태그 · [[ · 글), 태그 모양이 아닌 [ 는 글, 태그 열 비교.
#include "pch.h"

#include "Core/String/MarkupToken.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct MarkupTokenTestAccess @brief `MarkupToken` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MarkupTokenTestAccess
    {
        static void collectTagSequence( string_view markup, vector<string>& outTags ) { MarkupToken::collectTagSequence( markup, outTags ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestMarkupToken )

using namespace sw;

/** @brief [MarkupTokenTest] 토큰 — 글 · 여는 태그(값) · 닫는 태그 · [[ 를 차례로 읽고, 모양이 아닌 [ 는 글에 넣는다 */
SW_TEST_CASE( MarkupTokenTest, ReadsTokensInOrder )
{
    const string_view   markup = "a[color=#ff0000]b[/color][[c [1] [";
    vector<MarkupToken> tokens;
    size_t              offset = 0;
    MarkupToken         token{};
    while ( MarkupToken::read( markup, offset, token ) )
    {
        tokens.push_back( token );
    }
    SW_REQUIRE_EQUAL( 6u, static_cast<uint32>( tokens.size() ) );
    SW_EXPECT_TRUE( tokens[0]._type == MarkupTokenType::Text && tokens[0]._text == "a" );
    SW_EXPECT_TRUE( tokens[1]._type == MarkupTokenType::OpenTag && tokens[1]._name == "color" && tokens[1]._value == "#ff0000" );
    SW_EXPECT_TRUE( tokens[2]._type == MarkupTokenType::Text && tokens[2]._text == "b" );
    SW_EXPECT_TRUE( tokens[3]._type == MarkupTokenType::CloseTag && tokens[3]._name == "color" );
    SW_EXPECT_TRUE( tokens[4]._type == MarkupTokenType::EscapedBracket );
    SW_EXPECT_TRUE( tokens[5]._type == MarkupTokenType::Text && tokens[5]._text == "c [1] [" );
    SW_EXPECT_EQUAL( markup.size(), offset );
}

/** @brief [MarkupTokenTest] 태그 열은 이름 · 순서만 본다(값은 뺀다) — 번역 검사의 근거 */
SW_TEST_CASE( MarkupTokenTest, ComparesTagSequences )
{
    vector<string> tags;
    MarkupTokenTestAccess::collectTagSequence( "[b]x[/b][color=red]y[/color]", tags );
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( tags.size() ) );
    SW_EXPECT_EQUAL( string( "b" ), tags[0] );
    SW_EXPECT_EQUAL( string( "/b" ), tags[1] );
    SW_EXPECT_EQUAL( string( "color" ), tags[2] );
    SW_EXPECT_TRUE( MarkupToken::hasSameTags( "[b]Start[/b]", "[b]시작[/b]" ) );
    SW_EXPECT_TRUE( MarkupToken::hasSameTags( "[color=red]a[/color]", "[color=blue]b[/color]" ) );
    SW_EXPECT_FALSE( MarkupToken::hasSameTags( "[b]Start[/b]", "시작" ) );
    SW_EXPECT_FALSE( MarkupToken::hasSameTags( "[b][i]a[/i][/b]", "[i][b]a[/b][/i]" ) );
}

SW_TEST_FILE_END()

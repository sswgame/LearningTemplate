// TextCursor — 손 텍스트 파서의 커서: 보기 · 먹기 · 낱말 경계 · 이름과 수 읽기 · 실패하면 그 자리 · 오류의 줄과 열.
#include "pch.h"

#include "Core/String/TextCursor.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct TextCursorTestAccess @brief `TextCursor` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TextCursorTestAccess
    {
        static void getLineAndColumn( const TextCursor& self, uint32& outLine, uint32& outColumn ) { self.getLineAndColumn( outLine, outColumn ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestTextCursor )

using namespace sw;

/** @brief [TextCursorTest] 공백을 건너뛰고 기호 · 낱말 · 식별자를 차례로 먹는다. 낱말 뒤에 글자가 붙으면 맞지 않는다 */
SW_TEST_CASE( TextCursorTest, ConsumesTokensInOrder )
{
    TextCursor cursor{ " \t\r\nand android_1 >= x" };
    cursor.skipSpace();
    SW_EXPECT_EQUAL( 'a', cursor.peek() );
    SW_EXPECT_TRUE( cursor.consumeWord( "and" ) );
    cursor.skipSpace();
    SW_EXPECT_FALSE( cursor.consumeWord( "and" ) ); // android_1 앞
    SW_EXPECT_EQUAL( string_view( "android_1" ), cursor.readIdentifier() );
    cursor.skipSpace();
    SW_EXPECT_TRUE( cursor.readIdentifier().empty() ); // `>` 는 식별자가 아니고 옮기지 않는다
    SW_EXPECT_FALSE( cursor.consume( ">>" ) );
    SW_EXPECT_TRUE( cursor.consume( ">=" ) );
    cursor.skipSpace();
    SW_EXPECT_TRUE( cursor.consume( 'x' ) );
    SW_EXPECT_TRUE( cursor.isAtEnd() );
    SW_EXPECT_EQUAL( '\0', cursor.peek() );
    cursor.advance( 5 ); // 끝에서 멈춘다
    SW_EXPECT_EQUAL( cursor.getText().size(), cursor.getPosition() );
}

/** @brief [TextCursorTest] 수는 부호 없는 십진이고 점은 뒤에 숫자가 있을 때만 든다(`0..5` 는 범위). 숫자가 없으면 false 이고 위치는 그대로다 */
SW_TEST_CASE( TextCursorTest, ReadsDecimalNumbers )
{
    float64    value = 0.0;
    TextCursor range{ "0..5" };
    SW_REQUIRE_TRUE( range.readNumber( value ) );
    SW_EXPECT_EQUAL( 0.0, value );
    SW_EXPECT_TRUE( range.consume( ".." ) );
    SW_REQUIRE_TRUE( range.readNumber( value ) );
    SW_EXPECT_EQUAL( 5.0, value );

    TextCursor fraction{ "12.25x" };
    SW_REQUIRE_TRUE( fraction.readNumber( value ) );
    SW_EXPECT_EQUAL( 12.25, value );
    SW_EXPECT_EQUAL( 'x', fraction.peek() );

    TextCursor trailingDot{ "3." };
    SW_REQUIRE_TRUE( trailingDot.readNumber( value ) );
    SW_EXPECT_EQUAL( '.', trailingDot.peek() );

    for ( const utf8* pBad : { "", ".5", "-1", "x1" } )
    {
        TextCursor bad{ pBad };
        SW_EXPECT_FALSE( bad.readNumber( value ) );
        SW_EXPECT_EQUAL( size_t{ 0 }, bad.getPosition() );
    }
}

/** @brief [TextCursorTest] 오류는 지금 위치의 줄과 열(1 부터, 열은 UTF-8 글자 수)을 단다 */
SW_TEST_CASE( TextCursorTest, ReportsLineAndColumn )
{
    TextCursor cursor{ "ab\n가c" };
    cursor.setPosition( cursor.getText().find( 'c' ) );
    uint32 line   = 0;
    uint32 column = 0;
    TextCursorTestAccess::getLineAndColumn( cursor, line, column );
    SW_EXPECT_EQUAL( 2u, line );
    SW_EXPECT_EQUAL( 2u, column );

    const Error error = cursor.makeError( "unexpected letter" );
    SW_EXPECT_TRUE( error.type() == Error::Type::InvalidArgument );
    SW_EXPECT_EQUAL( string_view( "line 2, column 2" ), error.detail() );
    SW_EXPECT_EQUAL( string( "bad (line 2, column 2)" ), cursor.formatError( "bad" ) );

    cursor.setPosition( 1000 ); // 글 밖은 끝
    SW_EXPECT_TRUE( cursor.isAtEnd() );
}

SW_TEST_FILE_END()

// JSONWriter — 이스케이프 · 잘못된 UTF-8 · 중첩 · 빈 컨테이너 · 들여쓰기 · 수 표기 · 고정 버퍼 · 순서 위반 · 완성된 글만 꺼내기(nogpu).
#include "pch.h"

#include "Core/Serialization/JSONWriter.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestJSONWriter )

namespace
{
    /** @brief 문자열 값 하나만 쓴 결과입니다(따옴표 포함). */
    sw::string writeStringValue( sw::string_view text )
    {
        sw::string     json;
        sw::JSONWriter writer{ json };
        writer.valueString( text );
        SW_EXPECT_TRUE( writer.isComplete() );
        return json;
    }
} // namespace

/**
 * @brief [JSONWriterTest] 따옴표 · 역슬래시 · 제어 문자는 이스케이프하고 UTF-8 은 그대로 두며, 규칙은 `StringUtil::escapeJSON` 하나다
 */
SW_TEST_CASE( JSONWriterTest, EscapesQuotesBackslashesAndControlCharacters )
{
    SW_EXPECT_EQUAL( sw::string( R"("say \"hi\" \\ c:\\path")" ), writeStringValue( "say \"hi\" \\ c:\\path" ) );
    SW_EXPECT_EQUAL( sw::string( R"("\b\f\n\r\t")" ), writeStringValue( "\b\f\n\r\t" ) );
    SW_EXPECT_EQUAL( sw::string( R"("\u0000\u0001\u001f")" ), writeStringValue( sw::string_view{ "\x00\x01\x1F", 3 } ) );
    SW_EXPECT_EQUAL( sw::string( "\"/\x7F\"" ), writeStringValue( "/\x7F" ) );                                                                   // 슬래시와 DEL 은 그대로
    SW_EXPECT_EQUAL( sw::string( "\"\xEA\xB0\x80 \xC2\xB7 \xF0\x9F\x98\x80\"" ), writeStringValue( "\xEA\xB0\x80 \xC2\xB7 \xF0\x9F\x98\x80" ) ); // 가 · 😀

    const sw::string mixed = "a\"b\\c\nd\x01"
                             "\xEA\xB0\x80";
    SW_EXPECT_EQUAL( sw::string( R"("a\"b\\c\nd\u0001)"
                                 "\xEA\xB0\x80\"" ),
                     writeStringValue( mixed ) );

    // 키도 같은 규칙으로 이스케이프한다.
    sw::string     json;
    sw::JSONWriter writer{ json };
    writer.beginObject();
    writer.key( "k\"ey" );
    writer.valueInt( 1 );
    writer.endObject();
    SW_EXPECT_EQUAL( sw::string( R"({"k\"ey":1})" ), json );
}

/**
 * @brief [JSONWriterTest] 잘못된 UTF-8 바이트는 U+FFFD 로 바꿔 출력이 늘 올바른 JSON 이다
 */
SW_TEST_CASE( JSONWriterTest, ReplacesInvalidUTF8 )
{
    SW_EXPECT_EQUAL( sw::string( R"("a\ufffdb")" ), writeStringValue( "a\xFF"
                                                                      "b" ) );
    SW_EXPECT_EQUAL( sw::string( R"("\ufffd")" ), writeStringValue( "\xEA\xB0" ) ); // 끝에서 잘린 글자

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( writeStringValue( "x\xC0\xAFy" ) ) ); // 지나치게 긴 표기
    SW_EXPECT_TRUE( document.getRoot().isString() );
}

/**
 * @brief [JSONWriterTest] 객체 · 배열을 중첩하면 쉼표와 콜론을 쓰기기가 놓고, 다시 읽으면 같은 값이다
 */
SW_TEST_CASE( JSONWriterTest, NestsObjectsAndArrays )
{
    sw::string     json;
    sw::JSONWriter writer{ json };
    writer.beginObject();
    writer.key( "name" );
    writer.valueString( "n" );
    writer.key( "list" );
    writer.beginArray();
    writer.valueInt( -3 );
    writer.valueUint( 18446744073709551615ull );
    writer.valueBool( false );
    writer.valueNull();
    writer.beginObject();
    writer.key( "deep" );
    writer.beginArray();
    writer.valueString( "x" );
    writer.endArray();
    writer.endObject();
    writer.endArray();
    writer.key( "ok" );
    writer.valueBool( true );
    writer.endObject();
    SW_EXPECT_TRUE( writer.isComplete() );
    SW_EXPECT_EQUAL( sw::string( R"({"name":"n","list":[-3,18446744073709551615,false,null,{"deep":["x"]}],"ok":true})" ), json );
    SW_EXPECT_EQUAL( json.size(), writer.getWrittenSize() );

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( json ) );
    SW_EXPECT_EQUAL( sw::string( "x" ), document.getRoot().get( "list" ).at( 4 ).get( "deep" ).at( 0 ).asString() );
}

/**
 * @brief [JSONWriterTest] 읽은 JSON 값(`valueJSON`)도 다른 값과 같은 자리 규칙을 따른다 — 쉼표를 쓰기기가 놓고 다시 읽힌다
 */
SW_TEST_CASE( JSONWriterTest, ParsedValuesTakeTheirPlaceInTheStream )
{
    sw::JSONDocument source;
    SW_REQUIRE_TRUE( source.parse( R"({"list":[1,2],"text":"x,y"})" ) );
    sw::string     json;
    sw::JSONWriter writer{ json };
    writer.beginArray();
    writer.valueJSON( source.getRoot().get( "list" ) );
    writer.valueJSON( source.getRoot().get( "text" ) );
    writer.valueInt( 3 );
    writer.endArray();
    SW_EXPECT_TRUE( writer.isComplete() );
    SW_EXPECT_EQUAL( sw::string( R"([[1,2],"x,y",3])" ), json );

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( json ) );
    SW_EXPECT_EQUAL( sw::string( "x,y" ), document.getRoot().at( 1 ).asString() );
}

/**
 * @brief [JSONWriterTest] 빈 객체 · 배열은 한 줄이든 들여쓰기든 `{}` · `[]` 이고, 들여쓰기는 `JSONDocument::dump( 2 )` 와 같은 모양이다
 */
SW_TEST_CASE( JSONWriterTest, EmptyContainersAndIndentation )
{
    {
        sw::string     json;
        sw::JSONWriter writer{ json };
        writer.beginArray();
        writer.beginObject();
        writer.endObject();
        writer.beginArray();
        writer.endArray();
        writer.endArray();
        SW_EXPECT_TRUE( writer.isComplete() );
        SW_EXPECT_EQUAL( sw::string( "[{},[]]" ), json );
    }

    sw::string     json;
    sw::JSONWriter writer{ json, 2 };
    writer.beginObject();
    writer.key( "a" );
    writer.valueInt( 1 );
    writer.key( "empty" );
    writer.beginArray();
    writer.endArray();
    writer.key( "list" );
    writer.beginArray();
    writer.valueString( "x" );
    writer.beginObject();
    writer.endObject();
    writer.endArray();
    writer.endObject();
    SW_EXPECT_TRUE( writer.isComplete() );
    SW_EXPECT_EQUAL( sw::string( "{\n  \"a\": 1,\n  \"empty\": [],\n  \"list\": [\n    \"x\",\n    {}\n  ]\n}" ), json );

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( json ) );
    const sw::expected<sw::string> dumped = document.dump( 2 );
    SW_REQUIRE_TRUE( dumped.has_value() );
    SW_EXPECT_EQUAL( *dumped, json );
}

/**
 * @brief [JSONWriterTest] 고정 소수는 자리를 채우고, 실수는 다시 읽어도 같으며, NaN · 무한대는 null 을 쓰고 실패로 남는다
 */
SW_TEST_CASE( JSONWriterTest, NumberRules )
{
    sw::string     json;
    sw::JSONWriter writer{ json };
    writer.beginArray();
    writer.valueFixedPoint( 1500, 3 );
    writer.valueFixedPoint( 1, 3 );
    writer.valueFixedPoint( 42, 0 );
    writer.valueFloat( 0.1 );
    writer.valueFloat( 2.0 );
    writer.endArray();
    SW_EXPECT_TRUE( writer.isComplete() );
    SW_EXPECT_EQUAL( sw::string( "[1.500,0.001,42,0.1,2.0]" ), json );

    sw::string     nanJSON;
    sw::JSONWriter nanWriter{ nanJSON };
    nanWriter.beginArray();
    nanWriter.valueFloat( std::numeric_limits<float64>::quiet_NaN() );
    nanWriter.valueFloat( std::numeric_limits<float64>::infinity() );
    nanWriter.endArray();
    SW_EXPECT_EQUAL( sw::string( "[null,null]" ), nanJSON );
    SW_EXPECT_FALSE( nanWriter.isComplete() );
}

/**
 * @brief [JSONWriterTest] 고정 버퍼는 넘치면 자르고 0 으로 끝내며 실패로 남는다. 넉넉하면 문자열 버퍼와 같은 바이트다
 */
SW_TEST_CASE( JSONWriterTest, FixedBufferTruncatesAndTerminates )
{
    utf8           largeArray[64]{};
    sw::JSONWriter large{ largeArray, 64 };
    large.beginObject();
    large.key( "k" );
    large.valueString( "v\n" );
    large.endObject();
    SW_EXPECT_TRUE( large.isComplete() );
    SW_EXPECT_EQUAL( sw::string( R"({"k":"v\n"})" ), sw::string( largeArray ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 11 ), large.getWrittenSize() );

    utf8           smallArray[8]{};
    sw::JSONWriter small{ smallArray, 8 };
    small.beginObject();
    small.key( "key" );
    small.valueString( "long value" );
    small.endObject();
    SW_EXPECT_FALSE( small.isComplete() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 7 ), small.getWrittenSize() );
    SW_EXPECT_EQUAL( '\0', smallArray[7] );
}

/**
 * @brief [JSONWriterTest] 순서 위반(배열 안의 키, 키 없는 객체 값, 짝이 안 맞는 닫기, 두 번째 루트)은 단언이고 완성되지 않는다
 */
SW_TEST_CASE( JSONWriterTest, MisuseIsReported )
{
    sw::test::ScopedAssertCapture assertCapture;
    sw::string                    json;
    sw::JSONWriter                writer{ json };
    writer.beginArray();
    writer.key( "no" );
    writer.endObject();
    writer.endArray();
    writer.valueInt( 1 );
    SW_EXPECT_FALSE( writer.isComplete() );
    if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 3u, assertCapture.getCount() );

    sw::string     objectJSON;
    sw::JSONWriter objectWriter{ objectJSON };
    objectWriter.beginObject();
    objectWriter.valueInt( 1 );
    objectWriter.endObject();
    SW_EXPECT_FALSE( objectWriter.isComplete() );
}

/**
 * @brief [JSONWriterTest] 버퍼를 가진 쓰기기만 `JSONText` 를 꺼내고, 완성되지 않았으면 꺼내지 않는다
 */
SW_TEST_CASE( JSONWriterTest, FinishHandsOutOnlyCompleteText )
{
    sw::JSONWriter writer;
    writer.beginObject();
    writer.key( "sub" );
    writer.valueString( "a\",\"admin\":true" );
    writer.endObject();
    const sw::optional<sw::JSONText> text = writer.finish();
    SW_REQUIRE_TRUE( text.has_value() );
    SW_EXPECT_EQUAL( sw::string( R"({"sub":"a\",\"admin\":true"})" ), sw::string( text->view() ) );

    sw::JSONWriter open;
    open.beginArray();
    SW_EXPECT_FALSE( open.finish().has_value() );

    [[maybe_unused]] sw::test::ScopedAssertCapture assertCapture; // 범위가 단언을 가로챈다 — 쓰지 않는 구성에서도 선언 자체가 뜻이다
    sw::string                                     json;
    sw::JSONWriter                                 borrowed{ json };
    borrowed.valueNull();
    SW_EXPECT_FALSE( borrowed.finish().has_value() ); // 버퍼를 받은 쓰기기는 꺼낼 글이 없다
}

SW_TEST_FILE_END()

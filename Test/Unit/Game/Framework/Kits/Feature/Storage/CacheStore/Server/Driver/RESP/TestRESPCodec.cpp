#include "pch.h"

#include "Core/String/fixed_string.h"

#include "Game/Framework/Kits/Feature/Storage/CacheStore/Server/Driver/RESP/RESPParser.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestRESPCodec )

using namespace sw;

namespace
{
    struct RESPCodecTestUtil
    {
        static void append( RESPParser& parser, string_view text ) { parser.append( reinterpret_cast<const uint8*>( text.data() ), text.size() ); }

        /** @brief 글 전체를 한 번에 넣고 값 하나를 읽습니다. */
        static StreamParseResult parseOne( string_view text, RESPValue& outValue )
        {
            RESPParser parser;
            append( parser, text );
            return parser.next( outValue );
        }

        static RESPValue makeBulk( string_view text )
        {
            RESPValue value;
            value._type = ResponseType::BulkString;
            value._bytes.assign( text.data(), text.size() );
            return value;
        }
    };
    using Util = RESPCodecTestUtil;
} // namespace

// 명령은 늘 벌크 문자열 배열이다. 바이너리 값도 길이로 실린다.
SW_TEST_CASE( RESPCodecTest, CommandIsAnArrayOfBulkStrings )
{
    RESPCommand         command{ "SET" };
    const vector<uint8> value{ 0, '\r', '\n' };
    command.addText( "k" ).addBytes( value ).addInteger( -15 );
    constexpr const utf8* kArgumentCountField = "_argumentCount"; // `RESPCommand` 의 `PROPERTY( Transient )` 칸
    SW_EXPECT_EQUAL( test::ReflectedFieldRead::read<int32>( command, kArgumentCountField ), 4 );

    SecretBuffer bytes; // `AUTH` 비밀번호가 실리는 길이라 지우는 버퍼에만 쓴다
    bytes.appendByte( 'x' );
    command.appendTo( bytes );
    const string expected( "x*4\r\n$3\r\nSET\r\n$1\r\nk\r\n$3\r\n\0\r\n\r\n$3\r\n-15\r\n", 39 );
    SW_EXPECT_EQUAL( string( bytes.view() ), expected );
}

// 다섯 종류 값과 널 두 모양, 중첩 배열을 읽는다.
SW_TEST_CASE( RESPCodecTest, ParsesEveryValueKind )
{
    RESPValue value;
    SW_REQUIRE_TRUE( Util::parseOne( "+OK\r\n", value ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( value._type == ResponseType::SimpleString );
    SW_EXPECT_TRUE( value.isText( "OK" ) );

    SW_REQUIRE_TRUE( Util::parseOne( "-ERR bad\r\n", value ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( value.isError() );
    SW_EXPECT_FALSE( value.isText( "ERR bad" ) ); // 오류는 "답이 그 글이다" 로 치지 않는다
    SW_EXPECT_EQUAL( string( value.getText() ), string( "ERR bad" ) );

    SW_REQUIRE_TRUE( Util::parseOne( ":-42\r\n", value ) == StreamParseResult::Complete );
    SW_EXPECT_EQUAL( value._integer, int64{ -42 } );

    SW_REQUIRE_TRUE( Util::parseOne( "$0\r\n\r\n", value ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( value._type == ResponseType::BulkString );
    SW_EXPECT_TRUE( value._bytes.empty() );

    SW_REQUIRE_TRUE( Util::parseOne( "$-1\r\n", value ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( value.isNull() );
    SW_REQUIRE_TRUE( Util::parseOne( "*-1\r\n", value ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( value.isNull() );

    SW_REQUIRE_TRUE( Util::parseOne( "*2\r\n*1\r\n:1\r\n$2\r\nhi\r\n", value ) == StreamParseResult::Complete );
    SW_REQUIRE_EQUAL( value._listElement.size(), size_t{ 2 } );
    SW_EXPECT_EQUAL( value._listElement[0]._listElement[0]._integer, int64{ 1 } );
    SW_EXPECT_TRUE( value._listElement[1].isText( "hi" ) );
}

// 바이트가 몇 조각으로 와도 같은 값이고, 끝나지 않은 값은 기다린다. 값 뒤에 이어진 값도 차례로 나온다.
SW_TEST_CASE( RESPCodecTest, ByteByByteGivesTheSameValues )
{
    const string_view text = "*2\r\n$5\r\nhe\r\no\r\n:7\r\n+next\r\n";
    RESPParser        parser;
    RESPValue         value;
    vector<RESPValue> listValue;
    for ( const char byte : text )
    {
        Util::append( parser, string_view( &byte, 1 ) );
        const StreamParseResult result = parser.next( value );
        SW_REQUIRE_TRUE( result != StreamParseResult::Failed );
        if ( result == StreamParseResult::Complete )
            listValue.push_back( std::move( value ) ); // 값은 옮기기만 한다(몸이 지우는 버퍼다)
    }
    SW_REQUIRE_EQUAL( listValue.size(), size_t{ 2 } );
    SW_EXPECT_EQUAL( string( listValue[0]._listElement[0].getText() ), string( "he\r\no" ) );
    SW_EXPECT_EQUAL( listValue[0]._listElement[1]._integer, int64{ 7 } );
    SW_EXPECT_TRUE( listValue[1].isText( "next" ) );
    SW_EXPECT_TRUE( parser.next( value ) == StreamParseResult::NeedMore );

    RESPParser batch;
    Util::append( batch, text );
    SW_EXPECT_TRUE( batch.next( value ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( batch.next( value ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( value.isText( "next" ) );
    SW_EXPECT_TRUE( batch.next( value ) == StreamParseResult::NeedMore );
}

// 깨진 프레임은 오류이고, 그 뒤로도 오류다. reset 하면 새 연결처럼 읽는다.
SW_TEST_CASE( RESPCodecTest, MalformedFramesFailAndStayFailed )
{
    RESPValue value;
    for ( const string_view text : { string_view( "?x\r\n" ), string_view( "\r\n" ), string_view( "+a\rb\r\n" ), string_view( ":12a\r\n" ), string_view( ":+1\r\n" ), string_view( ": 1\r\n" ),
                                     string_view( "$-2\r\n" ), string_view( "$x\r\n" ), string_view( "$2\r\nabXY" ), string_view( "*-2\r\n" ), string_view( "*x\r\n" ), string_view( "*1\r\n?\r\n" ) } )
    {
        SW_EXPECT_TRUE( Util::parseOne( text, value ) == StreamParseResult::Failed );
    }

    RESPParser parser;
    Util::append( parser, "?\r\n" );
    SW_EXPECT_TRUE( parser.next( value ) == StreamParseResult::Failed );
    SW_EXPECT_TRUE( parser.hasFailed() );
    SW_EXPECT_NOT_EQUAL( string( parser.getFailureText() ), string() );
    Util::append( parser, "+OK\r\n" );
    SW_EXPECT_TRUE( parser.next( value ) == StreamParseResult::Failed );

    parser.reset();
    Util::append( parser, "+OK\r\n" );
    SW_EXPECT_TRUE( parser.next( value ) == StreamParseResult::Complete );
}

// 상한: 벌크 · 배열 · 중첩. 큰 배열 머리는 바이트가 오기 전에 메모리를 잡지 않고 기다린다.
SW_TEST_CASE( RESPCodecTest, LimitsAreEnforced )
{
    RESPValue                              value;
    fixed_string<constant::buffer::kMax32> header;
    formatstring( header, "$%#\r\n", RESPParser::kValueLimits._maxByteCount + 1 );
    SW_EXPECT_TRUE( Util::parseOne( header.view(), value ) == StreamParseResult::Failed );
    formatstring( header, "$%#\r\n", RESPParser::kValueLimits._maxByteCount );
    SW_EXPECT_TRUE( Util::parseOne( header.view(), value ) == StreamParseResult::NeedMore );
    formatstring( header, "*%#\r\n", RESPParser::kValueLimits._maxCount + 1 );
    SW_EXPECT_TRUE( Util::parseOne( header.view(), value ) == StreamParseResult::Failed );
    formatstring( header, "*%#\r\n", RESPParser::kValueLimits._maxCount );
    SW_EXPECT_TRUE( Util::parseOne( header.view(), value ) == StreamParseResult::NeedMore );

    StringBuilder<constant::buffer::kMax256> nested;
    for ( uint32 depth = 0; depth <= RESPParser::kValueLimits._maxDepth; ++depth )
    {
        nested.append( "*1\r\n" );
    }
    nested.append( ":1\r\n" );
    SW_EXPECT_TRUE( Util::parseOne( nested.view(), value ) == StreamParseResult::Failed );
}

// 결함: 벌크 하나 · 배열 원소 수의 상한만 있어, 끝나지 않는 큰 배열이 값 하나로 메모리를 끝없이 쌓았다. 끝나기 전에 쌓는 바이트에도 상한이 있다.
SW_TEST_CASE( RESPCodecTest, PendingBytesOfOneValueAreCapped )
{
    string element( "$1048576\r\n" );
    const string body( constant::memory::kBytesPerMegabyte, 'x' );
    element.append( body.data(), body.size() );
    element.append( "\r\n", 2 );

    RESPParser parser;
    RESPValue  value;
    Util::append( parser, "*100\r\n" );
    StreamParseResult last          = StreamParseResult::NeedMore;
    int32             appendedCount = 0;
    while ( last == StreamParseResult::NeedMore && appendedCount < 100 )
    {
        Util::append( parser, string_view( element ) );
        last = parser.next( value );
        ++appendedCount;
    }
    SW_EXPECT_TRUE( last == StreamParseResult::Failed );
    SW_EXPECT_TRUE( appendedCount * static_cast<int32>( element.size() ) > static_cast<int32>( RESPParser::kMaxPendingBytes ) );
    SW_EXPECT_TRUE( parser.hasFailed() );
}

// 결함: 줄 상한이 줄 끝을 아직 못 봤을 때만 적용돼, 같은 바이트가 조각으로 오면 오류이고 한 번에 오면 통과했다.
SW_TEST_CASE( RESPCodecTest, LineLimitDoesNotDependOnChunking )
{
    StringBuilder<constant::buffer::kMax256> longLine;
    longLine.append( '+' );
    longLine.append( string( static_cast<size_t>( RESPParser::kMaxLineSize ) + 1, 'a' ) );
    StringBuilder<constant::buffer::kMax256> terminated;
    terminated.appendFormat( "%#\r\n", longLine.view() );
    RESPValue value;
    SW_EXPECT_TRUE( Util::parseOne( terminated.view(), value ) == StreamParseResult::Failed );

    RESPParser chunked;
    Util::append( chunked, longLine.view() );
    SW_EXPECT_TRUE( chunked.next( value ) == StreamParseResult::Failed );

    StringBuilder<constant::buffer::kMax256> fitting;
    fitting.append( '+' );
    fitting.append( string( static_cast<size_t>( RESPParser::kMaxLineSize ) - 1, 'a' ) );
    fitting.append( "\r\n" );
    SW_EXPECT_TRUE( Util::parseOne( fitting.view(), value ) == StreamParseResult::Complete );
}

// 읽은 앞부분은 버퍼에서 당겨 지운다 - 값이 이어져도 그대로 읽힌다.
SW_TEST_CASE( RESPCodecTest, BufferCompactionKeepsTheRest )
{
    RESPParser                                parser;
    RESPValue                                 value;
    StringBuilder<constant::buffer::kMax8192> big;
    big.appendFormat( "$5000\r\n%#\r\n+partial", string( 5000, 'x' ) );
    Util::append( parser, big.view() );
    SW_REQUIRE_TRUE( parser.next( value ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( parser.next( value ) == StreamParseResult::NeedMore );
    Util::append( parser, "\r\n" );
    SW_REQUIRE_TRUE( parser.next( value ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( value.isText( "partial" ) );
}

// 끝나지 않은 배열을 읽은 원소를 쥐고 이어 읽어도, 조각이 어떻게 와도 한 번에 받은 것과 값이 같다(이어 읽기의 동등 보증).
// 다시 읽는 비용은 공개로 볼 값이 없고 시간 문턱은 쓰지 않아(Testing.md) 이 테스트가 잡지 못한다.
SW_TEST_CASE( RESPCodecTest, IncompleteArrayResumesWhereItStopped )
{
    const string_view text = "*3\r\n*2\r\n:1\r\n$3\r\nabc\r\n*0\r\n+tail\r\n";
    for ( const size_t chunkSize : { size_t{ 1 }, size_t{ 2 }, size_t{ 3 }, size_t{ 5 } } )
    {
        RESPParser parser;
        RESPValue  value;
        for ( size_t position = 0; position < text.size(); position += chunkSize )
        {
            Util::append( parser, text.substr( position, chunkSize ) );
            const bool bLastChunk = position + chunkSize >= text.size();
            SW_REQUIRE_TRUE( parser.next( value ) == ( bLastChunk ? StreamParseResult::Complete : StreamParseResult::NeedMore ) );
        }
        SW_REQUIRE_EQUAL( value._listElement.size(), size_t{ 3 } );
        SW_REQUIRE_EQUAL( value._listElement[0]._listElement.size(), size_t{ 2 } );
        SW_EXPECT_EQUAL( value._listElement[0]._listElement[0]._integer, int64{ 1 } );
        SW_EXPECT_TRUE( value._listElement[0]._listElement[1].isText( "abc" ) );
        SW_EXPECT_TRUE( value._listElement[1]._type == ResponseType::Array );
        SW_EXPECT_TRUE( value._listElement[1]._listElement.empty() );
        SW_EXPECT_TRUE( value._listElement[2].isText( "tail" ) );
        SW_EXPECT_TRUE( parser.next( value ) == StreamParseResult::NeedMore );
    }

    // 원소가 많은 배열을 한 바이트씩 받아도 끝에서 한 번만 완성되고 원소가 빠지지 않는다
    string wire( "*4000\r\n" );
    for ( int32 index = 0; index < 4000; ++index )
    {
        wire.append( ":7\r\n", 4 );
    }
    RESPParser parser;
    RESPValue  value;
    int32      completeCount = 0;
    for ( const char byte : wire )
    {
        Util::append( parser, string_view( &byte, 1 ) );
        completeCount += parser.next( value ) == StreamParseResult::Complete ? 1 : 0;
    }
    SW_EXPECT_EQUAL( completeCount, 1 );
    SW_EXPECT_EQUAL( value._listElement.size(), size_t{ 4000 } );
}

// 읽던 배열이 열린 채로 버퍼 앞을 당겨 지워도(원소는 오프셋이 아니라 값으로 쥔다) 이어 읽힌다.
SW_TEST_CASE( RESPCodecTest, OpenArraySurvivesBufferCompaction )
{
    RESPParser                                parser;
    RESPValue                                 value;
    StringBuilder<constant::buffer::kMax8192> first;
    first.appendFormat( "*3\r\n$5000\r\n%#\r\n+pa", string( 5000, 'x' ) );
    Util::append( parser, first.view() );
    SW_REQUIRE_TRUE( parser.next( value ) == StreamParseResult::NeedMore ); // 첫 원소를 읽어 두고 둘째 줄을 기다린다
    Util::append( parser, "rt\r\n" );                                       // 이 append 가 앞 5 KB 를 당겨 지운다
    SW_REQUIRE_TRUE( parser.next( value ) == StreamParseResult::NeedMore );
    Util::append( parser, "$1\r\nz\r\n" );
    SW_REQUIRE_TRUE( parser.next( value ) == StreamParseResult::Complete );
    SW_REQUIRE_EQUAL( value._listElement.size(), size_t{ 3 } );
    SW_EXPECT_EQUAL( value._listElement[0]._bytes.size(), size_t{ 5000 } );
    SW_EXPECT_TRUE( value._listElement[1].isText( "part" ) );
    SW_EXPECT_TRUE( value._listElement[2].isText( "z" ) );
}

// 읽다 만 배열은 reset 과 오류에서 지워진다 - 남으면 다음 스트림의 첫 값이 그 배열의 원소로 들어간다.
SW_TEST_CASE( RESPCodecTest, ResetDropsTheOpenArray )
{
    RESPParser parser;
    RESPValue  value;
    Util::append( parser, "*2\r\n:1\r\n" );
    SW_REQUIRE_TRUE( parser.next( value ) == StreamParseResult::NeedMore );
    parser.reset();
    Util::append( parser, "+OK\r\n" );
    SW_REQUIRE_TRUE( parser.next( value ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( value.isText( "OK" ) );

    Util::append( parser, "*2\r\n:1\r\n?\r\n" );
    SW_EXPECT_TRUE( parser.next( value ) == StreamParseResult::Failed );
    parser.reset();
    Util::append( parser, "+OK\r\n" );
    SW_REQUIRE_TRUE( parser.next( value ) == StreamParseResult::Complete );
    SW_EXPECT_TRUE( value.isText( "OK" ) );
}

// 점수는 정수이거나, 정확히 표현되는 범위 안의 정수인 실수 글이다.
SW_TEST_CASE( RESPCodecTest, IntegerTextAcceptsOnlyExactIntegers )
{
    int64 number = 0;
    SW_EXPECT_TRUE( Util::makeBulk( "20" ).tryReadIntegerText( number ) );
    SW_EXPECT_EQUAL( number, int64{ 20 } );
    SW_EXPECT_TRUE( Util::makeBulk( "-3" ).tryReadIntegerText( number ) );
    SW_EXPECT_EQUAL( number, int64{ -3 } );
    SW_EXPECT_TRUE( Util::makeBulk( "1e+3" ).tryReadIntegerText( number ) );
    SW_EXPECT_EQUAL( number, int64{ 1000 } );
    SW_EXPECT_TRUE( Util::makeBulk( "9007199254740992" ).tryReadIntegerText( number ) );

    for ( const string_view text : { string_view( "2.5" ), string_view( "1e+16" ), string_view( "9007199254740993" ), string_view( "inf" ), string_view( "nan" ), string_view( "abc" ), string_view( "" ) } )
    {
        SW_EXPECT_FALSE( Util::makeBulk( text ).tryReadIntegerText( number ) );
    }

    RESPValue integer;
    integer._type    = ResponseType::Integer;
    integer._integer = 7;
    SW_EXPECT_TRUE( integer.tryReadIntegerText( number ) );
    SW_EXPECT_EQUAL( number, int64{ 7 } );

    RESPValue null;
    SW_EXPECT_FALSE( null.tryReadIntegerText( number ) );
}

SW_TEST_FILE_END()

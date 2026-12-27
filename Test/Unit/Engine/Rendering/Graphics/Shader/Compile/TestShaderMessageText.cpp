#include "pch.h"

#include "Core/Math/BitUtil.h"
#include "Core/String/FormatString.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderMessageText.h"

#include "Framework/TestCaseRegistration.h"

#include "shared/gpu/gpu_message_ids.hlsli"

SW_TEST_FILE_BEGIN( TestShaderMessageText )

using namespace sw;

// 셰이더 메시지의 글(ShaderMessageText) — 전처리한 글의 `SW_GPU_TEXT_ID( 심각도, "글" )` 을 번호로 바꾸고 번호와 인자 비트를 다시 글로 푼다. 컴파일러 없음.

namespace
{
    struct ShaderMessageTextTestUtil
    {
        static string formatText( const utf8* pFormat, const uint32* pArgument, uint32 capacity )
        {
            const ShaderMessageText message{ 1u, "a.hlsl", pFormat };
            utf8                    textArray[128];
            message.format( pArgument, textArray, capacity );
            return string{ textArray };
        }

        static bool isRejected( string_view text )
        {
            string resolved;
            return ShaderMessageText::resolveAll( text, resolved ).has_value() == false;
        }
    };
} // namespace

/**
 * @brief [ShaderMessageTextTest] 표지는 번호로 바뀌고 나머지 글은 그대로다. 글은 `#line` 이 말한 파일 이름과 함께 나온다
 * @details 변이: `#line` 을 읽지 않으면 파일 이름이 비고, 표지 밖의 글자를 옮기지 않으면 바뀐 글이 다르다.
 */
SW_TEST_CASE( ShaderMessageTextTest, MarkersBecomeNumbers )
{
    const string_view text = "#line 1 \"C:\\\\shaders\\\\gpu\\\\cull.hlsl\"\nvoid f() { write( SW_GPU_TEXT_ID( 3, \"slot %u\" ), 1u ); }\n"
                             "  #line 7 \"shaders/mesh/morph.hlsl\"\r\nvoid g() { write( SW_GPU_TEXT_ID(1,\"slot %u\") ); }\n";
    string                                    resolved;
    const expected<vector<ShaderMessageText>> textList = ShaderMessageText::resolveAll( text, resolved );
    SW_REQUIRE_TRUE( textList.has_value() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, textList->size() );
    const ShaderMessageText& first  = ( *textList )[0];
    const ShaderMessageText& second = ( *textList )[1];
    SW_EXPECT_EQUAL( string( "cull.hlsl" ), first._source );
    SW_EXPECT_EQUAL( string( "morph.hlsl" ), second._source );
    SW_EXPECT_EQUAL( string( "slot %u" ), first._format );
    SW_EXPECT_TRUE( first._id != second._id );
    SW_EXPECT_TRUE( ShaderMessageText::getSeverity( first._id ) == LogLevel::Error );
    SW_EXPECT_TRUE( ShaderMessageText::getSeverity( second._id ) == LogLevel::Info );

    string expectedText{ "#line 1 \"C:\\\\shaders\\\\gpu\\\\cull.hlsl\"\nvoid f() { write( " };
    expectedText.append( to_string( first._id ) ).append( "u, 1u ); }\n  #line 7 \"shaders/mesh/morph.hlsl\"\r\nvoid g() { write( " );
    expectedText.append( to_string( second._id ) ).append( "u ); }\n" );
    SW_EXPECT_EQUAL( expectedText, resolved );
}

/**
 * @brief [ShaderMessageTextTest] 같은 파일의 같은 글은 자리가 여럿이어도 번호 하나다. 심각도가 다르면 번호가 다르다
 * @details 매크로 하나가 글을 두 번 펼친다(SW_GPU_LOG 의 예산과 기록). 두 번호가 갈리면 예산이 다른 번호의 것이 된다.
 */
SW_TEST_CASE( ShaderMessageTextTest, SameTextSharesOneNumber )
{
    string                                    resolved;
    const expected<vector<ShaderMessageText>> textList = ShaderMessageText::resolveAll( "SW_GPU_TEXT_ID( 1, \"a\" ) SW_GPU_TEXT_ID( 1, \"a\" ) SW_GPU_TEXT_ID( 2, \"a\" )", resolved );
    SW_REQUIRE_TRUE( textList.has_value() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, textList->size() );
    SW_EXPECT_TRUE( ShaderMessageText::getSeverity( ( *textList )[1]._id ) == LogLevel::Warning );
    constexpr uint32 kHashMask = ( 1u << SW_GPU_MESSAGE_SEVERITY_SHIFT ) - 1u;
    SW_EXPECT_EQUAL( ( *textList )[0]._id & kHashMask, ( *textList )[1]._id & kHashMask );
}

/** @brief [ShaderMessageTextTest] 표지가 없는 글은 그대로이고, 문자열 안의 표지와 이름이 더 긴 낱말은 표지가 아니다 */
SW_TEST_CASE( ShaderMessageTextTest, TextWithoutMarkersIsUntouched )
{
    const string_view                         text = "[patchconstantfunc( \"SW_GPU_TEXT_ID( 1, x )\" )]\nfloat SW_GPU_TEXT_IDX( float SW_GPU_TEXT ) { return 1.0f; }";
    string                                    resolved;
    const expected<vector<ShaderMessageText>> textList = ShaderMessageText::resolveAll( text, resolved );
    SW_REQUIRE_TRUE( textList.has_value() );
    SW_EXPECT_TRUE( textList->empty() );
    SW_EXPECT_EQUAL( string( text ), resolved );
}

/** @brief [ShaderMessageTextTest] 모르는 서식 · 넘치는 자리 · 역슬래시 · 따옴표로 적지 않은 글은 오류다. 셰이더 컴파일이 그 까닭으로 실패한다 */
SW_TEST_CASE( ShaderMessageTextTest, MalformedTextIsRejected )
{
    using Util = ShaderMessageTextTestUtil;
    SW_EXPECT_TRUE( Util::isRejected( "SW_GPU_TEXT_ID( 1, \"%s\" )" ) );
    SW_EXPECT_TRUE( Util::isRejected( "SW_GPU_TEXT_ID( 1, \"half %\" )" ) );
    SW_EXPECT_TRUE( Util::isRejected( "SW_GPU_TEXT_ID( 1, \"%.2f\" )" ) );
    SW_EXPECT_TRUE( Util::isRejected( "SW_GPU_TEXT_ID( 1, \"%u %u %u %u %u\" )" ) );
    SW_EXPECT_TRUE( Util::isRejected( "SW_GPU_TEXT_ID( 1, \"line\\n\" )" ) );
    SW_EXPECT_TRUE( Util::isRejected( "SW_GPU_TEXT_ID( 1, roughness )" ) );
    SW_EXPECT_TRUE( Util::isRejected( "SW_GPU_TEXT_ID( 0, \"a\" )" ) );
    SW_EXPECT_TRUE( Util::isRejected( "SW_GPU_TEXT_ID( 1, \"a" ) );
    SW_EXPECT_FALSE( Util::isRejected( "SW_GPU_TEXT_ID( 1, \"%u %d %f %x 100%%\" )" ) );
}

/** @brief [ShaderMessageTextTest] 서식 자리마다 다음 인자 비트를 그 종류로 풀고, 넘치면 끝 문자를 남기고 자른다 */
SW_TEST_CASE( ShaderMessageTextTest, FormatReadsArgumentsInOrder )
{
    using Util = ShaderMessageTextTestUtil;
    const uint32 arguments[SW_GPU_MESSAGE_ARG_COUNT]{ 7u, static_cast<uint32>( -3 ), BitUtil::floatToBits( 0.5f ), 0xABu };
    utf8         expectedArray[128];
    formatTruncated( expectedArray, sizeof( expectedArray ), "u 7 i -3 f %# h 0xab 100%", 0.5f ); // 실수 표기는 로그와 같은 것이다
    SW_EXPECT_EQUAL( string( expectedArray ), Util::formatText( "u %u i %d f %f h %x 100%%", arguments, 128 ) );
    SW_EXPECT_EQUAL( string( "u 7 i" ), Util::formatText( "u %u i %d f %f h %x", arguments, 6 ) );
}

/** @brief [ShaderMessageTextTest] DDC 에 적은 글을 번호로 되찾는다. 꼴이 다른 바이트는 빈 값이다 */
SW_TEST_CASE( ShaderMessageTextTest, EncodedTextRoundTrips )
{
    const ShaderMessageText           message{ 42u, "cull.hlsl", "slot %u" };
    const optional<ShaderMessageText> decoded = ShaderMessageText::decode( 42u, message.encode() );
    SW_REQUIRE_TRUE( decoded.has_value() );
    SW_EXPECT_EQUAL( 42u, decoded->_id );
    SW_EXPECT_EQUAL( message._source, decoded->_source );
    SW_EXPECT_EQUAL( message._format, decoded->_format );
    SW_EXPECT_FALSE( ShaderMessageText::decode( 42u, vector<uint8>{ 'a', 'b' } ).has_value() );
    SW_EXPECT_TRUE( ShaderMessageText::makeCacheDescription( 1u ) != ShaderMessageText::makeCacheDescription( 2u ) );
}

SW_TEST_FILE_END()

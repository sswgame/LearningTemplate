// StringUtil 의 UTF-8: 검증기 · 디코더 · UCS-2 변환의 판정 일치, 연속 바이트, 경계로 물러나기, 한 글자 디코드, UCS-2 대체, UTF-16 단위 왕복(JNI 글, 서로게이트 쌍 · 짝 없는 서로게이트).
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestUTF8Util )

using namespace sw;

namespace
{
    /**
     * @brief 검증기(`isValidUTF8`)와 디코더(`tryDecodeUTF8`)와 UCS-2 변환이 @p bytes 에 같은 판정을 내는가입니다.
     * @details 검증기가 true 면 디코더가 끝까지 오류 없이 소비해야 하고, UCS-2 의 U+FFFD 개수는 (잘못된 시퀀스 수 + 올바른 U+FFFD · 기본 평면 밖 글자 수)와 같아야 한다.
     */
    bool agree( const string& bytes )
    {
        size_t offset      = 0;
        size_t replaceable = 0;
        bool   bAllValid   = true;
        while ( offset < bytes.size() )
        {
            uint32     codepoint           = 0;
            const bool bValid              = StringUtil::tryDecodeUTF8( bytes, offset, codepoint );
            bAllValid                      = bAllValid && bValid;
            const bool bBecomesReplacement = codepoint == 0xFFFD || codepoint > 0xFFFF; // 올바른 U+FFFD 와 기본 평면 밖 글자도 U+FFFD 로 나온다
            if ( bValid == false || bBecomesReplacement )
                ++replaceable;
        }
        vector<uint16> listUnit;
        StringUtil::utf8ToUTF16Units( bytes, listUnit, StringUtil::UTF16Plane::BasicPlaneOnly );
        size_t replacementCount = 0;
        for ( const uint16 unit : listUnit )
        {
            if ( unit == 0xFFFD )
                ++replacementCount;
        }
        return StringUtil::isValidUTF8( bytes.c_str() ) == bAllValid && replacementCount == replaceable;
    }

    /** @brief @p bytes 와 그 모든 앞부분(잘린 시퀀스)이 일치하는지 세어 어긋난 개수를 돌려줍니다. */
    size_t countDisagreementsWithPrefixes( const string& bytes )
    {
        size_t count = 0;
        for ( size_t length = 1; length <= bytes.size(); ++length )
        {
            count += agree( bytes.substr( 0, length ) ) ? 0u : 1u;
        }
        return count;
    }
} // namespace

/**
 * @brief [UTF8UtilTest] 검증기와 디코더와 UCS-2 변환은 모든 1 · 2 바이트 입력과 3 · 4 바이트 경계값(overlong · 서로게이트 · 상한 초과 · 잘림)에서 같은 판정을 낸다
 */
SW_TEST_CASE( UTF8UtilTest, ValidatorAndDecoderAgreeOnEverySmallInputAndBoundary )
{
    size_t disagreements = 0;
    for ( uint32 first = 1; first < 256; ++first )
    {
        string one( 1, static_cast<utf8>( first ) );
        disagreements += agree( one ) ? 0u : 1u;
        for ( uint32 second = 1; second < 256; ++second )
        {
            string two = one;
            two += static_cast<utf8>( second );
            disagreements += agree( two ) ? 0u : 1u;
        }
    }

    const uint8 arrThreeLead[]    = { 0xE0, 0xE1, 0xEC, 0xED, 0xEE, 0xEF };
    const uint8 arrFourLead[]     = { 0xF0, 0xF1, 0xF3, 0xF4, 0xF5, 0xF7, 0xF8 };
    const uint8 arrSecond[]       = { 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0, 0xBF, 0xC0 };
    const uint8 arrContinuation[] = { 0x7F, 0x80, 0xBF, 0xC0 };
    for ( const uint8 lead : arrThreeLead )
    {
        for ( const uint8 second : arrSecond )
        {
            for ( const uint8 third : arrContinuation )
            {
                string bytes;
                bytes += static_cast<utf8>( lead );
                bytes += static_cast<utf8>( second );
                bytes += static_cast<utf8>( third );
                disagreements += countDisagreementsWithPrefixes( bytes );
            }
        }
    }
    for ( const uint8 lead : arrFourLead )
    {
        for ( const uint8 second : arrSecond )
        {
            for ( const uint8 third : arrContinuation )
            {
                for ( const uint8 fourth : arrContinuation )
                {
                    string bytes;
                    bytes += static_cast<utf8>( lead );
                    bytes += static_cast<utf8>( second );
                    bytes += static_cast<utf8>( third );
                    bytes += static_cast<utf8>( fourth );
                    disagreements += countDisagreementsWithPrefixes( bytes );
                }
            }
        }
    }
    SW_EXPECT_EQUAL( disagreements, size_t{ 0 } );

    // RFC 3629: 서로게이트(ED A0 80), overlong(C0 80 · E0 80 80), U+110000(F4 90 80 80)은 올바르지 않고 U+10FFFF(F4 8F BF BF)는 올바르다.
    SW_EXPECT_FALSE( StringUtil::isValidUTF8( "\xED\xA0\x80" ) );
    SW_EXPECT_FALSE( StringUtil::isValidUTF8( "\xC0\x80" ) );
    SW_EXPECT_FALSE( StringUtil::isValidUTF8( "\xE0\x80\x80" ) );
    SW_EXPECT_FALSE( StringUtil::isValidUTF8( "\xF4\x90\x80\x80" ) );
    SW_EXPECT_TRUE( StringUtil::isValidUTF8( "\xF4\x8F\xBF\xBF" ) );
}

/**
 * @brief [UTF8UtilTest] 연속 바이트 판정은 10xxxxxx 만 true 이고, 선두 바이트 · ASCII · 잘못된 바이트는 false 다
 */
SW_TEST_CASE( UTF8UtilTest, ContinuationIsOnlyTheTenBitPattern )
{
    SW_EXPECT_TRUE( CharUtil::isUTF8Continuation( static_cast<utf8>( 0x80 ) ) );
    SW_EXPECT_TRUE( CharUtil::isUTF8Continuation( static_cast<utf8>( 0xBF ) ) );
    SW_EXPECT_FALSE( CharUtil::isUTF8Continuation( 'a' ) );
    SW_EXPECT_FALSE( CharUtil::isUTF8Continuation( static_cast<utf8>( 0xC3 ) ) );
    SW_EXPECT_FALSE( CharUtil::isUTF8Continuation( static_cast<utf8>( 0xF0 ) ) );
}

// 단언 보고(Macros.cpp) · 스레드 이름(ThreadName.cpp)이 층 0 의 이 함수로 자른다. 잘못된 UTF-8 은 세 바이트까지만 물린다.
static_assert( CharUtil::floorToUTF8Boundary( "a\xEA\xB0\x80", 2 ) == 1, "글자 가운데에서 자르면 그 글자 앞으로 물린다" );
static_assert( CharUtil::floorToUTF8Boundary( "a\xEA\xB0\x80", 1 ) == 1, "글자 시작이면 그대로다" );
static_assert( CharUtil::floorToUTF8Boundary( "\x80\x80\x80\x80\x80", 4 ) == 1, "이어지는 바이트만 있으면 세 번만 물린다" );

/**
 * @brief [UTF8UtilTest] ASCII 판정은 0x7F 까지만 true 이고, 부호 있는 `utf8` 의 0x80 이상 바이트와 넓은 코드 포인트는 false 다
 */
SW_TEST_CASE( UTF8UtilTest, ASCIIStopsAtSevenBits )
{
    SW_EXPECT_TRUE( CharUtil::isASCII( '\0' ) );
    SW_EXPECT_TRUE( CharUtil::isASCII( static_cast<utf8>( 0x7F ) ) );
    SW_EXPECT_FALSE( CharUtil::isASCII( static_cast<utf8>( 0x80 ) ) );
    SW_EXPECT_FALSE( CharUtil::isASCII( static_cast<utf8>( 0xFF ) ) );
    SW_EXPECT_TRUE( CharUtil::isASCII( uint32{ 'z' } ) );
    SW_EXPECT_FALSE( CharUtil::isASCII( uint32{ 0xAC00 } ) );
    SW_EXPECT_FALSE( CharUtil::isASCII( static_cast<utf16>( 0x80 ) ) );
}

/**
 * @brief [UTF8UtilTest] 글자 한가운데 자르는 위치는 글자 시작으로 물러나고, 경계 · 끝 · 잘못된 연속 바이트 열에서는 멈춘다
 */
SW_TEST_CASE( UTF8UtilTest, BackOffStopsAtCharacterStarts )
{
    const string text = "a가😀b"; // 1 + 3 + 4 + 1 바이트
    SW_EXPECT_EQUAL( StringUtil::floorToUTF8Boundary( text, 0 ), size_t{ 0 } );
    SW_EXPECT_EQUAL( StringUtil::floorToUTF8Boundary( text, 1 ), size_t{ 1 } );
    SW_EXPECT_EQUAL( StringUtil::floorToUTF8Boundary( text, 2 ), size_t{ 1 } );
    SW_EXPECT_EQUAL( StringUtil::floorToUTF8Boundary( text, 3 ), size_t{ 1 } );
    SW_EXPECT_EQUAL( StringUtil::floorToUTF8Boundary( text, 4 ), size_t{ 4 } );
    SW_EXPECT_EQUAL( StringUtil::floorToUTF8Boundary( text, 7 ), size_t{ 4 } );
    SW_EXPECT_EQUAL( StringUtil::floorToUTF8Boundary( text, 8 ), size_t{ 8 } );
    SW_EXPECT_EQUAL( StringUtil::floorToUTF8Boundary( text, 9 ), text.size() );
    SW_EXPECT_EQUAL( StringUtil::floorToUTF8Boundary( text, 100 ), text.size() );

    // 연속 바이트만 이어지는 잘못된 글은 세 칸까지만 물러난다(끝없이 거슬러 가지 않는다).
    const string garbage( 8, static_cast<utf8>( 0x80 ) );
    SW_EXPECT_EQUAL( StringUtil::floorToUTF8Boundary( garbage, 6 ), size_t{ 3 } );
}

/**
 * @brief [UTF8UtilTest] 글자 하나 디코드는 올바른 글자만 true 로 읽고, 정확히 한 글자인 글만 단일로 인정한다
 */
SW_TEST_CASE( UTF8UtilTest, DecodeReportsValidityAndSingleCharacters )
{
    uint32 codepoint = 0;
    SW_EXPECT_TRUE( StringUtil::tryDecodeSingleCodepoint( "가", codepoint ) );
    SW_EXPECT_EQUAL( codepoint, uint32{ 0xAC00 } );
    SW_EXPECT_TRUE( StringUtil::tryDecodeSingleCodepoint( "😀", codepoint ) );
    SW_EXPECT_EQUAL( codepoint, uint32{ 0x1F600 } );
    SW_EXPECT_FALSE( StringUtil::tryDecodeSingleCodepoint( "", codepoint ) );
    SW_EXPECT_FALSE( StringUtil::tryDecodeSingleCodepoint( "가a", codepoint ) );
    SW_EXPECT_FALSE( StringUtil::tryDecodeSingleCodepoint( string_view( "\xE3\x81", 2 ), codepoint ) ); // 잘린 3 바이트 글자

    size_t offset = 0;
    SW_EXPECT_FALSE( StringUtil::tryDecodeUTF8( "\x80z", offset, codepoint ) ); // 선두가 될 수 없는 바이트
    SW_EXPECT_EQUAL( codepoint, uint32{ 0xFFFD } );
    SW_EXPECT_EQUAL( offset, size_t{ 1 } );
    SW_EXPECT_TRUE( StringUtil::tryDecodeUTF8( "\x80z", offset, codepoint ) );
    SW_EXPECT_EQUAL( codepoint, uint32{ 'z' } );
}

/**
 * @brief [UTF8UtilTest] UCS-2 변환은 기본 평면 글자를 그대로 두고, 평면 밖 글자와 잘못된 바이트를 U+FFFD 한 글자로 바꾼다
 */
SW_TEST_CASE( UTF8UtilTest, Ucs2ReplacesWhatItCannotHold )
{
    vector<uint16> listUnit;
    StringUtil::utf8ToUTF16Units( "a가😀\x80"
                                  "b",
                                  listUnit, StringUtil::UTF16Plane::BasicPlaneOnly ); // 끊은 리터럴: `\x80b` 로 붙으면 `b` 까지 16진 이스케이프가 된다
    SW_REQUIRE_EQUAL( listUnit.size(), size_t{ 5 } );
    SW_EXPECT_EQUAL( listUnit[0], uint16{ 'a' } );
    SW_EXPECT_EQUAL( listUnit[1], uint16{ 0xAC00 } );
    SW_EXPECT_EQUAL( listUnit[2], uint16{ 0xFFFD } );
    SW_EXPECT_EQUAL( listUnit[3], uint16{ 0xFFFD } );
    SW_EXPECT_EQUAL( listUnit[4], uint16{ 'b' } );
}

SW_TEST_CASE( UTF8UtilTest, UTF16UnitsRoundTripWithSurrogatePairs )
{
    // JNI 글 변환(`AndroidJNIString`)의 정본 — 한글(기본 평면) · 이모지 U+1F600(평면 밖, 서로게이트 쌍) · 빈 글.
    const string   text = "a\xED\x95\x9C\xF0\x9F\x98\x80";
    vector<uint16> listUnit;
    StringUtil::utf8ToUTF16Units( text, listUnit, StringUtil::UTF16Plane::SurrogatePair );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listUnit.size() );
    SW_REQUIRE_EQUAL( uint16{ 0x0061 }, listUnit[0] );
    SW_REQUIRE_EQUAL( uint16{ 0xD55C }, listUnit[1] );
    SW_REQUIRE_EQUAL( uint16{ 0xD83D }, listUnit[2] );
    SW_REQUIRE_EQUAL( uint16{ 0xDE00 }, listUnit[3] );
    string back;
    StringUtil::utf16UnitsToUTF8( listUnit.data(), listUnit.size(), back );
    SW_REQUIRE_TRUE( back == text );

    StringUtil::utf8ToUTF16Units( string_view{}, listUnit, StringUtil::UTF16Plane::SurrogatePair );
    SW_REQUIRE_TRUE( listUnit.empty() );
    back = "stale";
    StringUtil::utf16UnitsToUTF8( nullptr, 0, back );
    SW_REQUIRE_TRUE( back.empty() );
}

SW_TEST_CASE( UTF8UtilTest, UTF16UnitsReplaceLoneSurrogatesAndBadBytes )
{
    const string kReplacement = "\xEF\xBF\xBD"; // 아래 이어 붙인 비교 글은 끊은 리터럴로 쓴다(`\xBDA` 처럼 뒤 글자가 16진 이스케이프에 먹히지 않게)
    string       text;
    const uint16 arrLoneHigh[] = { 0xD83D, 0x0041 }; // 높은 서로게이트 뒤에 낮은 것이 없다
    StringUtil::utf16UnitsToUTF8( arrLoneHigh, 2, text );
    SW_REQUIRE_TRUE( text == "\xEF\xBF\xBD"
                             "A" );
    const uint16 arrLoneLow[] = { 0xDE00 }; // 낮은 서로게이트 홀로
    StringUtil::utf16UnitsToUTF8( arrLoneLow, 1, text );
    SW_REQUIRE_TRUE( text == kReplacement );
    const uint16 arrHighAtEnd[] = { 0x0041, 0xD83D }; // 끝에서 끊긴 쌍
    StringUtil::utf16UnitsToUTF8( arrHighAtEnd, 2, text );
    SW_REQUIRE_TRUE( text == "A\xEF\xBF\xBD" );
    const uint16 arrSwapped[] = { 0xDE00, 0xD83D }; // 순서가 뒤집힌 쌍은 둘 다 대체
    StringUtil::utf16UnitsToUTF8( arrSwapped, 2, text );
    SW_REQUIRE_TRUE( text == "\xEF\xBF\xBD\xEF\xBF\xBD" );

    // 반대 방향: 잘못된 UTF-8 · 수정 UTF-8 의 서로게이트 3 바이트(CESU-8)는 U+FFFD 한 단위다.
    vector<uint16> listUnit;
    StringUtil::utf8ToUTF16Units( "\xFF", listUnit, StringUtil::UTF16Plane::SurrogatePair );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listUnit.size() );
    SW_REQUIRE_EQUAL( uint16{ 0xFFFD }, listUnit[0] );
    StringUtil::utf8ToUTF16Units( "\xED\xA0\xBD", listUnit, StringUtil::UTF16Plane::SurrogatePair );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listUnit.size() );
    SW_REQUIRE_EQUAL( uint16{ 0xFFFD }, listUnit[0] );
}

SW_TEST_FILE_END()

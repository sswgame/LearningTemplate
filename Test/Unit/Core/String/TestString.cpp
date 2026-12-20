// 문자열 — StringUtil(대소문자 · 비교 · 분할 · 트림 · UTF-8 검증 · 변환 · CRC32 · 정수 · 실수 · 불리언 · 키=값 파서 · 줄과 열), hashed_string(FName 규칙 · intern 테이블),
// fixed_string(버퍼 안 쓰기 · 잘라 담기의 글자 경계 · data() 쓰기 · 자기 참조 · try_assign · 인자 형식이 고르는 서식 넘침 정책), StringBuilder(성장 · 이동 · 자기 참조), formatInto · formatTruncated(서식 · 자리표 · 큰 실수 · 용량 0 · 쓴 길이와 잘림).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Concurrency/thread.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/HashedStringPoolStorage.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/Log/ScopedGlobalLogBackend.h"

#include <sstream>

SW_TEST_FILE_BEGIN( TestString )

using namespace sw;

/**
 * @brief [StringTest] PascalCase 를 밑줄 낱말로 — 소문자 뒤 대문자, 대문자 줄 끝의 새 낱말(HTTPMethod), 약어만인 이름(UI)
 */
/**
 * @brief [StringTest] UTF-16 조각 끝에 걸린 상위 서로게이트는 빼고 다음 조각과 이어 바꾼다 — 따로 바꾸면 쌍이 깨진다(Windows 콘솔 입력 조각)
 */
SW_TEST_CASE( StringTest, UTF16ChunkKeepsSurrogatePairsWhole )
{
    const utf16 arrUnit[] = { static_cast<utf16>( 'a' ), static_cast<utf16>( 0xD83D ), static_cast<utf16>( 0xDE00 ) }; // a, U+1F600
    SW_EXPECT_EQUAL( size_t{ 1 }, StringUtil::findUTF16CompleteLength( arrUnit, 2 ) );                                 // 쌍의 앞 절반에서 잘렸다 — 그 하나를 뺀다
    SW_EXPECT_EQUAL( size_t{ 3 }, StringUtil::findUTF16CompleteLength( arrUnit, 3 ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, StringUtil::findUTF16CompleteLength( arrUnit, 1 ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, StringUtil::findUTF16CompleteLength( arrUnit, 0 ) );

    const utf16  arrJoined[] = { static_cast<utf16>( 0xD83D ), static_cast<utf16>( 0xDE00 ), 0 };
    const string joined      = StringUtil::utf16ToUTF8( arrJoined );
    SW_EXPECT_EQUAL( size_t{ 4 }, joined.size() ); // U+1F600 은 UTF-8 4 바이트다
}

/**
 * @brief [StringTest] C 식별자 판정 — 숫자로 시작하는 글 · 빈 글 · 부호 · `::` · 공백은 식별자가 아니다(리플렉션 파서 · 머티리얼 그래프가 이 하나를 쓴다)
 */
SW_TEST_CASE( StringTest, IdentifierRejectsLeadingDigitAndPunctuation )
{
    static_assert( StringUtil::isIdentifier( "_halfSize" ) && StringUtil::isIdentifier( "kMax2" ) && StringUtil::isIdentifier( "x" ), "영문자 · _ 로 시작하면 식별자다" );
    SW_EXPECT_FALSE( StringUtil::isIdentifier( "" ) );
    SW_EXPECT_FALSE( StringUtil::isIdentifier( "2x" ) );
    SW_EXPECT_FALSE( StringUtil::isIdentifier( "-_half" ) );
    SW_EXPECT_FALSE( StringUtil::isIdentifier( "Ns::kMax" ) );
    SW_EXPECT_FALSE( StringUtil::isIdentifier( "a b" ) );
}

SW_TEST_CASE( StringTest, SnakeCaseSplitsPascalWords )
{
    SW_EXPECT_EQUAL( sw::string_view( sw::StringUtil::toSnakeCase( "NotSignedIn", false ).c_str() ), sw::string_view( "not_signed_in" ) );
    SW_EXPECT_EQUAL( sw::string_view( sw::StringUtil::toSnakeCase( "HTTPMethod", false ).c_str() ), sw::string_view( "http_method" ) );
    SW_EXPECT_EQUAL( sw::string_view( sw::StringUtil::toSnakeCase( "UI", true ).c_str() ), sw::string_view( "UI" ) );
    SW_EXPECT_EQUAL( sw::string_view( sw::StringUtil::toSnakeCase( "PostProcess", true ).c_str() ), sw::string_view( "POST_PROCESS" ) );
}

/**
 * @brief [StringTest] 비워진 intern 테이블은 다시 세워진다 — 빈 채로 남지 않는다
 * @details 테이블 인스턴스는 `HashedStringPool::initialize` 안의 함수 지역 static 이라 두 번째
 *          initialize 에서는 생성자가 돌지 않는다. `shutdown` 이 `clear()` 로 0번 청크와 사전 정의
 *          이름까지 돌려준 뒤라, 그대로 두면 `hashed_string( NameType_float3 )` 의 `c_str()` 이
 *          nullptr 이고 새로 intern 되는 첫 문자열이 0번(`NameType_None`)을 받는다.
 *          전역 풀을 건드리면 다른 테스트가 들고 있는 인덱스가 어긋나므로 저장소만 따로 세워 본다.
 */
SW_TEST_CASE( StringTest, ClearedInternTableIsRebuiltNotLeftEmpty )
{
    const uint32 predefinedCount = static_cast<uint32>( sw::PredefinedNameType::Count );

    sw::HashedStringPoolStorage info;
    SW_EXPECT_EQUAL( predefinedCount, info._entryCount.load() );
    SW_REQUIRE_TRUE( info._entryTable.find( 0 ) != nullptr );

    info.clear();
    SW_EXPECT_EQUAL( uint32{ 0 }, info._entryCount.load() );
    SW_EXPECT_TRUE( info._entryTable.find( 0 ) == nullptr );

    info.initializeStorage();
    SW_EXPECT_EQUAL( predefinedCount, info._entryCount.load() );
    SW_EXPECT_TRUE( info._entryTable.find( 0 ) != nullptr );

    info.clear();
}

/**
 * @brief [StringTest] StringUtil 기본
 */
SW_TEST_CASE( StringTest, StringUtilBasic )
{
    SW_EXPECT_TRUE( sw::StringUtil::isNullOrEmpty( static_cast<const utf8*>( nullptr ) ) );
    SW_EXPECT_TRUE( sw::StringUtil::isNullOrEmpty( "" ) );
    SW_EXPECT_FALSE( sw::StringUtil::isNullOrEmpty( "Hello" ) );

    sw::string text = "  Hello World!  ";
    sw::string trimmed{ sw::StringUtil::trim( text ) };
    SW_EXPECT_EQUAL( sw::string( "Hello World!" ), trimmed );

    sw::string upper = sw::StringUtil::toUpper( "hello" );
    SW_EXPECT_EQUAL( sw::string( "HELLO" ), upper );

    sw::string lower = sw::StringUtil::toLower( "WORLD" );
    SW_EXPECT_EQUAL( sw::string( "world" ), lower );

    SW_EXPECT_TRUE( sw::StringUtil::equals( "RenderPass", "renderpass", TextCase::IgnoreCase ) );
    SW_EXPECT_FALSE( sw::StringUtil::equals( "RenderPass", "renderpass", TextCase::Exact ) );
    SW_EXPECT_TRUE( sw::StringUtil::equals( "HP", "hp", TextCase::IgnoreCase ) );
    SW_EXPECT_FALSE( sw::StringUtil::equals( "Hero", "hero!", TextCase::IgnoreCase ) );
    SW_EXPECT_TRUE( sw::StringUtil::equals( static_cast<const utf8*>( "Scene" ), "scene", TextCase::IgnoreCase ) );
    SW_EXPECT_FALSE( sw::StringUtil::equals( static_cast<const utf8*>( nullptr ), "x", TextCase::IgnoreCase ) );
    SW_EXPECT_EQUAL( 0, sw::StringUtil::compare( "abc", "abc" ) );
    SW_EXPECT_TRUE( sw::StringUtil::compare( "ABC", "abc", TextCase::IgnoreCase ) == 0 );
    SW_EXPECT_TRUE( sw::StringUtil::compare( "abc", "def" ) < 0 );
    SW_EXPECT_TRUE( sw::StringUtil::compare( "def", "abc" ) > 0 );
    // 포인터 판과 뷰 판은 한 규칙이다: 앞이 같으면 짧은 쪽이 작고, 0x80 이상 바이트는 ASCII 보다 크며, 널은 글보다 작다.
    const utf8* const pShort = "ab";
    const utf8* const pHigh  = "\xEA\xB0\x80";
    SW_EXPECT_TRUE( sw::StringUtil::compare( pShort, "abc" ) < 0 );
    SW_EXPECT_TRUE( sw::StringUtil::compare( pShort, "ABC", TextCase::IgnoreCase ) < 0 );
    SW_EXPECT_TRUE( sw::StringUtil::compare( pHigh, "z" ) > 0 );
    SW_EXPECT_TRUE( sw::StringUtil::compare( pHigh, "Z", TextCase::IgnoreCase ) > 0 );
    SW_EXPECT_TRUE( sw::StringUtil::compare( sw::string_view( pHigh ), sw::string_view( "z" ) ) > 0 );
    SW_EXPECT_TRUE( sw::StringUtil::compare( static_cast<const utf8*>( nullptr ), pShort ) < 0 );
    SW_EXPECT_TRUE( sw::StringUtil::equals( static_cast<const utf16*>( L"Scene" ), L"SCENE", TextCase::IgnoreCase ) );
    SW_EXPECT_TRUE( sw::StringUtil::compare( static_cast<const utf16*>( L"ab" ), L"abc" ) < 0 );

    const sw::vector<sw::string_view> parts = sw::StringUtil::split( "apple,banana,orange", "," );
    SW_EXPECT_EQUAL( static_cast<size_t>( 3 ), parts.size() );
    if ( parts.size() == 3 )
    {
        SW_EXPECT_EQUAL( sw::string( "apple" ), sw::string( parts[0] ) );
        SW_EXPECT_EQUAL( sw::string( "banana" ), sw::string( parts[1] ) );
        SW_EXPECT_EQUAL( sw::string( "orange" ), sw::string( parts[2] ) );
    }
}

/**
 * @brief [StringTest] hashed_string
 */
SW_TEST_CASE( StringTest, HashedString )
{
    sw::hashed_string defaultString;
    sw::hashed_string str1( "TestKey" );
    sw::hashed_string str2( "testkey" );
    sw::hashed_string str3( "TESTKEY" );
    sw::hashed_string str4( "OtherKey" );

    SW_EXPECT_TRUE( defaultString.empty() );
    SW_EXPECT_FALSE( str1.empty() );
    SW_EXPECT_TRUE( str1 == str2 );
    SW_EXPECT_TRUE( str1 == str3 );
    SW_EXPECT_EQUAL( str1.getIndex(), str2.getIndex() );
    SW_EXPECT_EQUAL( str1.getIndex(), str3.getIndex() );
    SW_EXPECT_TRUE( str1 != str4 );

    // 빈 이름의 글은 빈 글이고(경로 자리로 가도 'None' 파일을 찾지 않는다), 표시 글(`toString`)만 "None" 이다(FName 의 ToString)
    SW_EXPECT_TRUE( defaultString.view().empty() );
    SW_EXPECT_EQUAL( '\0', defaultString.c_str()[0] );
    SW_EXPECT_EQUAL( sw::string_view( "None" ), defaultString.toString() );
    SW_EXPECT_EQUAL( '\0', defaultString.toString().data()[4] );
    SW_EXPECT_EQUAL( sw::string_view( "TestKey" ), str1.toString() );
    // 읽기는 "None" 철자(대소문자 무시)를 빈 이름으로 되돌리고, 그 철자가 글로 새지 않는다
    SW_EXPECT_TRUE( sw::hashed_string( "None" ).empty() );
    SW_EXPECT_TRUE( sw::hashed_string( "nOnE" ).empty() );
    SW_EXPECT_TRUE( sw::hashed_string( "nOnE" ).view().empty() );
    SW_EXPECT_EQUAL( defaultString.getHash(), sw::hashed_string( "None" ).getHash() );
    // 로그 포매터는 이름을 표시 글로 쓴다
    sw::fixed_string<64> formatted;
    formatted.assignFormatTruncated( "[%#][%#]", defaultString, str1 );
    SW_EXPECT_EQUAL( sw::string_view( "[None][TestKey]" ), sw::string_view( formatted.c_str() ) );
}

/**
 * @brief [StringTest] `%#` 에 넘긴 Error 는 `문장: 대상` 이고, 대상이 비면 문장만이다
 * @details 부르는 쪽이 `"%# (%#)", e.message(), e.detail()` 로 펼치면 빈 대상이 `문장 ()` 로 찍혔다.
 */
SW_TEST_CASE( StringTest, ErrorFormatsAsMessageAndDetail )
{
    sw::fixed_string<sw::constant::buffer::kMax64> text;
    text.assignFormatTruncated( "[%#]", sw::Error{ sw::ErrorKind::NotFound, "no such file", "a/b.xml" } );
    SW_EXPECT_EQUAL( sw::string_view( "[no such file: a/b.xml]" ), text.view() );
    text.assignFormatTruncated( "[%#]", sw::Error{ sw::ErrorKind::InvalidArgument, "not a boolean" } );
    SW_EXPECT_EQUAL( sw::string_view( "[not a boolean]" ), text.view() );
}

/**
 * @brief [StringTest] hashed_string 은 FName 규칙이다 — 같음은 대소문자 무시, 표시는 적은 철자 그대로, 순서는 사전순 · 빠른 순을 고른다
 * @details 표시 철자를 처음 intern 된 것 하나로 나눠 쓰면 "Hero" 를 먼저 만든 뒤 `hashed_string( "hero" ).c_str()` 도 "Hero" 가 되어
 *          에디터의 `hero` → `Hero` 이름 바꾸기가 아무 일도 하지 않는다. `operator<` 가 intern 순서를 따르면 실행마다 순서가 달라진다.
 */
SW_TEST_CASE( StringTest, HashedStringFollowsFNameRules )
{
    const sw::hashed_string upper( "FNameRuleHero" );
    const sw::hashed_string lower( "fnamerulehero" );

    // 같음 · 해시는 대소문자를 무시한다(FName 의 ComparisonIndex)
    SW_EXPECT_TRUE( upper == lower );
    SW_EXPECT_EQUAL( upper.getIndex(), lower.getIndex() );
    SW_EXPECT_EQUAL( upper.getHash(), lower.getHash() );
    SW_EXPECT_EQUAL( sw::hashed_string::computeHash( "FNAMERULEHERO" ), lower.getHash() ); // 저장되는 해시는 철자와 무관하다

    // 표시는 적은 철자 그대로다(FName 의 DisplayIndex)
    SW_EXPECT_EQUAL( sw::string_view( "FNameRuleHero" ), sw::string_view( upper.c_str() ) );
    SW_EXPECT_EQUAL( sw::string_view( "fnamerulehero" ), sw::string_view( lower.c_str() ) );
    SW_EXPECT_TRUE( upper.isEqual( lower ) );
    SW_EXPECT_FALSE( upper.isEqual( lower, sw::TextCase::Exact ) );
    SW_EXPECT_TRUE( upper.isEqual( sw::hashed_string( "FNameRuleHero" ), sw::TextCase::Exact ) );

    // 찾기만 하는 조회는 철자를 새로 넣지 않는다 — 있는 철자면 그것, 없으면 그 이름의 첫 철자
    SW_EXPECT_EQUAL( sw::string_view( "fnamerulehero" ), sw::string_view( sw::hashed_string::findInterned( "fnamerulehero" ).c_str() ) );
    const sw::hashed_string found = sw::hashed_string::findInterned( "FNAMERULEHERO" );
    SW_EXPECT_TRUE( found == upper );
    SW_EXPECT_EQUAL( sw::string_view( "FNameRuleHero" ), sw::string_view( found.c_str() ) ); // 새 철자를 넣었다면 표시가 "FNAMERULEHERO" 가 된다
    SW_EXPECT_EQUAL( sw::string_view( "FNameRuleHero" ), sw::string_view( sw::hashed_string::findInterned( "FNAMERULEHERO" ).c_str() ) ); // 두 번째 조회도 같다(첫 조회가 철자를 넣어 뒤에 보였을 틈)

    // 해시 맵 키 — 철자가 달라도 같은 칸
    sw::unordered_map<sw::hashed_string, int32> mapNameToValue;
    mapNameToValue[upper] = 1;
    mapNameToValue[lower] = 2;
    SW_EXPECT_EQUAL( size_t( 1 ), mapNameToValue.size() );

    // 순서는 고른다 — 사전순(대소문자 무시)은 실행과 무관하고, 같은 이름은 어느 쪽도 앞이 아니다
    sw::vector<sw::hashed_string> listName{ sw::hashed_string( "FNameRuleCharlie" ), sw::hashed_string( "fnameRuleAlpha" ),
                                            sw::hashed_string( "FNAMERULEBRAVO" ) };
    VectorUtil::sort( listName, sw::HashedStringLexicalLess{} );
    SW_EXPECT_EQUAL( sw::string_view( "fnameRuleAlpha" ), sw::string_view( listName[0].c_str() ) );
    SW_EXPECT_EQUAL( sw::string_view( "FNAMERULEBRAVO" ), sw::string_view( listName[1].c_str() ) );
    SW_EXPECT_EQUAL( sw::string_view( "FNameRuleCharlie" ), sw::string_view( listName[2].c_str() ) );
    SW_EXPECT_FALSE( upper.lexicalLess( lower ) );
    SW_EXPECT_FALSE( lower.lexicalLess( upper ) );
    SW_EXPECT_FALSE( upper.fastLess( lower ) );
    SW_EXPECT_FALSE( lower.fastLess( upper ) );
}

/**
 * @brief [StringTest] fixed_string 동작
 */
SW_TEST_CASE( StringTest, FixedStringOperations )
{
    sw::fixed_string<64> fs( "Hello" );
    SW_EXPECT_EQUAL( 5u, fs.size() );
    SW_EXPECT_FALSE( fs.empty() );
    SW_EXPECT_EQUAL( sw::string( "Hello" ), sw::string( fs.c_str() ) );

    fs.append( " World" );
    SW_EXPECT_EQUAL( sw::string( "Hello World" ), sw::string( fs.c_str() ) );

    fs.push_back( '!' );
    SW_EXPECT_EQUAL( sw::string( "Hello World!" ), sw::string( fs.c_str() ) );

    sw::fixed_string<64> sub = fs.substr( 0, 5 );
    SW_EXPECT_EQUAL( sw::string( "Hello" ), sw::string( sub.c_str() ) );

    uint32 foundPosition = fs.find( "World" );
    SW_EXPECT_EQUAL( 6u, foundPosition );

    fs.erase( 5, 6 );
    SW_EXPECT_EQUAL( sw::string( "Hello!" ), sw::string( fs.c_str() ) );
}

/**
 * @brief [StringTest] fixed_string 전체 커버리지
 */
SW_TEST_CASE( StringTest, FixedStringFullCoverage )
{
    sw::fixed_string<32> fs( "Engine" );
    SW_EXPECT_EQUAL( 'E', fs.front() );
    SW_EXPECT_EQUAL( 'e', fs.back() );
    SW_EXPECT_EQUAL( 'g', fs[2] );
    SW_EXPECT_EQUAL( 'n', fs.at( 1 ) );

    fs.insert( 0, "Core" );
    SW_EXPECT_EQUAL( sw::string( "CoreEngine" ), sw::string( fs.c_str() ) );

    fs.pop_back();
    SW_EXPECT_EQUAL( sw::string( "CoreEngin" ), sw::string( fs.c_str() ) );

    fs += "e";
    SW_EXPECT_EQUAL( sw::string( "CoreEngine" ), sw::string( fs.c_str() ) );

    sw::fixed_string<32> fs2( "CoreEngine" );
    sw::fixed_string<32> fs3( "OtherEngine" );

    SW_EXPECT_EQUAL( 0, fs.compare( fs2 ) );
    SW_EXPECT_TRUE( fs.compare( fs3 ) != 0 );

    sw::fixed_wstring<32> wfs( L"WideString" );
    SW_EXPECT_EQUAL( 10u, wfs.size() );
    SW_EXPECT_FALSE( wfs.empty() );
}

/**
 * @brief [StringTest] 넘치는 글은 잘라 담는 이름(`assignTruncated` · `appendTruncated`)이나 실패하는 이름(`try_*`)으로만 들어가고, 기본 대입 · 이어 붙이기는 꼭 찬 데까지 담는다
 * @details 기본 대입 · 이어 붙이기가 넘치면 멈추므로(`requireCapacity`) 넘침은 이 테스트가 부르지 않는다. 버퍼 밖 쓰기는 `_arrData` 뒤(`_canary`)로 잡는다.
 */
SW_TEST_CASE( StringTest, FixedStringStaysInsideBuffer )
{
    /** @brief 문자열 바로 뒤에 감시값을 두어 버퍼 밖 쓰기를 잡는다. */
    struct Guarded
    {
        sw::fixed_string<8> _text;
        uint64              _canary;
    };

    static constexpr uint64 kCanary = 0xA5A5A5A5A5A5A5A5ull;
    const sw::string        longText( 64, 'x' );

    // 1) 잘라 담는 대입 — 용량 안에서 끝에 잘림 표지가 붙는다
    {
        Guarded guarded{};
        guarded._canary = kCanary;
        guarded._text.assignTruncated( longText.c_str() );

        SW_EXPECT_TRUE( guarded._text.size() <= 8u );
        SW_EXPECT_TRUE( StringUtil::endsWith( guarded._text.view(), FormatString::kEllipsis ) );
        SW_EXPECT_EQUAL( kCanary, guarded._canary );
    }

    // 2) 잘라 붙이기 — 앞 글은 지키고 남은 자리에 표지까지 넣는다
    {
        Guarded guarded{};
        guarded._canary = kCanary;
        guarded._text   = "abc";
        guarded._text.appendTruncated( "0123456789" );

        SW_EXPECT_TRUE( guarded._text.size() <= 8u );
        SW_EXPECT_TRUE( StringUtil::startsWith( guarded._text.view(), "abc" ) );
        SW_EXPECT_TRUE( StringUtil::endsWith( guarded._text.view(), FormatString::kEllipsis ) );
        SW_EXPECT_EQUAL( kCanary, guarded._canary );
    }

    // 3) 실패하는 대입 · 붙이기 — 넘치면 글을 바꾸지 않는다
    {
        Guarded guarded{};
        guarded._canary = kCanary;
        guarded._text   = "abc";
        SW_EXPECT_FALSE( guarded._text.try_assign( longText.c_str() ) );
        SW_EXPECT_FALSE( guarded._text.try_append( "0123456789" ) );

        SW_EXPECT_EQUAL( sw::string( "abc" ), sw::string( guarded._text.c_str() ) );
        SW_EXPECT_EQUAL( kCanary, guarded._canary );
    }

    // 4) 기본 붙이기 · push_back · 삽입은 꼭 찬 데까지 담는다
    {
        Guarded guarded{};
        guarded._canary = kCanary;
        guarded._text   = "abc";
        guarded._text.append( "0123" );
        guarded._text.push_back( '!' );

        SW_EXPECT_EQUAL( 8u, guarded._text.size() );
        SW_EXPECT_EQUAL( sw::string( "abc0123!" ), sw::string( guarded._text.c_str() ) );
        SW_EXPECT_EQUAL( kCanary, guarded._canary );

        guarded._text = "abcd";
        guarded._text.insert( 2, "0123" );
        SW_EXPECT_EQUAL( sw::string( "ab0123cd" ), sw::string( guarded._text.c_str() ) );
        SW_EXPECT_EQUAL( kCanary, guarded._canary );
    }

    // 6) 자기 대입 — 두 경로 모두 자기 버퍼를 자기에게 복사하지 않는다
    {
        Guarded guarded{};
        guarded._canary = kCanary;
        guarded._text   = "abcd";

        guarded._text = guarded._text; // 같은 타입 대입: this != &rhs 가드
        SW_EXPECT_EQUAL( sw::string( "abcd" ), sw::string( guarded._text.c_str() ) );

        guarded._text = guarded._text.c_str(); // 포인터 별칭 대입: pStr == _arrData 가드
        SW_EXPECT_EQUAL( sw::string( "abcd" ), sw::string( guarded._text.c_str() ) );
        SW_EXPECT_EQUAL( 4u, guarded._text.size() );
        SW_EXPECT_EQUAL( kCanary, guarded._canary );
    }

    // 7) 문자 채우기 생성자 · 더 큰 용량에서 좁혀 담기 — 맞으면 그대로, 넘치면 잘라 담는 이름으로
    {
        const sw::fixed_string<8>  filled( 8u, 'y' );
        const sw::fixed_string<64> big( longText.c_str() );
        const sw::fixed_string<64> shortText( "xyz" );
        const sw::fixed_string<8>  narrowed( shortText );
        sw::fixed_string<8>        clipped;
        clipped.assignTruncated( big.view() );

        SW_EXPECT_EQUAL( sw::string( "yyyyyyyy" ), sw::string( filled.c_str() ) );
        SW_EXPECT_EQUAL( 64u, big.size() );
        SW_EXPECT_EQUAL( sw::string( "xyz" ), sw::string( narrowed.c_str() ) );
        SW_EXPECT_TRUE( clipped.size() <= 8u );
        SW_EXPECT_TRUE( StringUtil::endsWith( clipped.view(), FormatString::kEllipsis ) );
    }
}

/**
 * @brief [StringTest] 포맷 문자열 유틸
 */
SW_TEST_CASE( StringTest, FormatStringUtility )
{
    utf8 buffer[sw::constant::buffer::kMax256] = {};

    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "Value: %#", 42 );
    SW_EXPECT_EQUAL( sw::string( "Value: 42" ), sw::string( buffer ) );

    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "Name: %#, Count: %#, Size: %#", "Subsystem", -10, 256u );
    SW_EXPECT_EQUAL( sw::string( "Name: Subsystem, Count: -10, Size: 256" ), sw::string( buffer ) );

    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "Hex: 0x%#, HEX: 0x%#", sw::Fmt( 255, sw::Format().hex() ), sw::Fmt( 255, sw::Format().hexUpper() ) );
    SW_EXPECT_EQUAL( sw::string( "Hex: 0xff, HEX: 0xFF" ), sw::string( buffer ) );

    // 2 진수도 to_chars 하나로 쓴다: 0, 음수 부호, uint64 최대값의 64 자리.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%# %# %#", sw::Fmt( 0, sw::Format().binary() ), sw::Fmt( -5, sw::Format().binary() ),
                         sw::Fmt( 0xABCDEFu, sw::Format().hexUpper() ) );
    SW_EXPECT_EQUAL( sw::string( "0 -101 ABCDEF" ), sw::string( buffer ) );
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%#", sw::Fmt( std::numeric_limits<uint64>::max(), sw::Format().binary() ) );
    SW_EXPECT_EQUAL( sw::string( 64, '1' ), sw::string( buffer ) );

    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "Progress: %#%% complete", 100 );
    SW_EXPECT_EQUAL( sw::string( "Progress: 100% complete" ), sw::string( buffer ) );
}

/**
 * @brief [StringTest] StringBuilder append/format
 */
SW_TEST_CASE( StringTest, StringBuilderAppendAndFormat )
{
    sw::StringBuilder<64> sb;
    sb.append( "Hello" );
    sb.append( ' ' );
    sb.append( 42 );
    SW_EXPECT_EQUAL( sw::string_view( "Hello 42" ), sw::string_view( sb.c_str() ) );
    SW_EXPECT_EQUAL( 8u, sb.size() );

    sb.appendFormat( " x=%#", 7 );
    SW_EXPECT_EQUAL( sw::string_view( "Hello 42 x=7" ), sw::string_view( sb.c_str() ) );

    sb.clear();
    SW_EXPECT_EQUAL( 0u, sb.size() );
    SW_EXPECT_EQUAL( sw::string_view( "" ), sw::string_view( sb.c_str() ) );
    SW_EXPECT_TRUE( sb.view().empty() );
}

/**
 * @brief [StringTest] StringBuilder 정적 용량 초과 성장
 */
SW_TEST_CASE( StringTest, StringBuilderGrowsBeyondStaticCapacity )
{
    sw::StringBuilder<8> sb;
    const uint32         initialCapacity = sb.capacity();
    SW_EXPECT_EQUAL( 8u, initialCapacity );

    sb.append( "0123456789ABCDEF" );
    SW_EXPECT_TRUE_MSG( sb.capacity() > initialCapacity, "StringBuilder should grow when content exceeds static capacity" );
    SW_EXPECT_EQUAL( sw::string_view( "0123456789ABCDEF" ), sw::string_view( sb.c_str() ) );
    SW_EXPECT_EQUAL( 16u, sb.size() );

    // 이동 생성자 검증 (힙 버퍼 이동)
    sw::StringBuilder<8> movedSb{ std::move( sb ) };
    SW_EXPECT_EQUAL( sw::string_view( "0123456789ABCDEF" ), sw::string_view( movedSb.c_str() ) );
    SW_EXPECT_EQUAL( 16u, movedSb.size() );
}

/**
 * @brief [StringTest] toString 은 스택 버퍼든 힙 버퍼든 지금 내용 전체를 복사한다(가운데 널 문자 포함)
 */
SW_TEST_CASE( StringTest, ToStringCopiesTheWholeContent )
{
    sw::StringBuilder<8> sb;
    sb.append( "abc" );
    SW_EXPECT_EQUAL( sw::string( "abc" ), sb.toString() );
    sb.append( "0123456789" );
    sb.append( '\0' );
    sb.append( 'z' );
    const sw::string grown = sb.toString();
    SW_EXPECT_EQUAL( 15u, static_cast<uint32>( grown.size() ) );
    SW_EXPECT_EQUAL( sw::string_view( sb.view() ), sw::string_view( grown ) );

    const sw::fixed_string<16> fixed( "name" );
    SW_EXPECT_EQUAL( sw::string( "name" ), fixed.toString() );
}

/**
 * @brief [StringTest] StringBuilder::secureZero 는 스택 버퍼 전체와 힙 버퍼를 0 으로 지우고 비운다
 */
SW_TEST_CASE( StringTest, StringBuilderSecureZeroWipesWholeBuffer )
{
    sw::StringBuilder<16> stackBuilder;
    stackBuilder.append( "secret-key" );
    stackBuilder.secureZero();
    SW_EXPECT_EQUAL( 0u, stackBuilder.size() );
    for ( uint32 index = 0; index < stackBuilder.capacity(); ++index )
    {
        SW_EXPECT_EQUAL( '\0', stackBuilder.c_str()[index] );
    }

    sw::StringBuilder<4> heapBuilder;
    heapBuilder.append( "secret-key-longer-than-the-stack-buffer" );
    SW_EXPECT_TRUE( heapBuilder.capacity() > 4u );
    heapBuilder.secureZero();
    SW_EXPECT_EQUAL( 0u, heapBuilder.size() );
    for ( uint32 index = 0; index < heapBuilder.capacity(); ++index )
    {
        SW_EXPECT_EQUAL( '\0', heapBuilder.c_str()[index] );
    }
}

/**
 * @brief [StringTest] StringBuilder::appendFormat 은 자기 `view()` 를 인자로 받아 힙에서 힙으로 늘어나도 옛 버퍼를 읽지 않는다
 * @details 다시 쓰기 전에 옛 힙 버퍼를 놓으면 인자가 해제된 메모리를 가리킨다(ASan 구성에서 use-after-free 로 잡힌다).
 */
SW_TEST_CASE( StringTest, StringBuilderAppendFormatAcceptsItsOwnView )
{
    sw::StringBuilder<8> sb;
    sb.append( "0123456789ABCDEFGHIJ" ); // 힙 버퍼로 옮겨 간다
    const uint32 heapCapacity = sb.capacity();
    sb.appendFormat( "%#|%#", sb.view(), sb.view() ); // 힙 용량을 넘겨 다시 늘린다
    SW_EXPECT_TRUE( sb.capacity() > heapCapacity );
    SW_EXPECT_EQUAL( sw::string_view( "0123456789ABCDEFGHIJ0123456789ABCDEFGHIJ|0123456789ABCDEFGHIJ" ), sb.view() );
}

/**
 * @brief [StringTest] StringBuilder 이동 생성 · 이동 대입이 스택 버퍼 · 힙 버퍼 모두에서 내용을 넘기고 원본을 빈 스택 상태로 되돌린다
 */
SW_TEST_CASE( StringTest, StringBuilderMoveTransfersStackAndHeapBuffers )
{
    // 스택 버퍼 → 이동 생성: 내용은 복사되고, 원본은 비고 다시 쓸 수 있다.
    sw::StringBuilder<8> stackSource;
    stackSource.append( "abc" );
    sw::StringBuilder<8> fromStack{ std::move( stackSource ) };
    SW_EXPECT_EQUAL( sw::string_view( "abc" ), sw::string_view( fromStack.c_str() ) );
    SW_EXPECT_EQUAL( 3u, fromStack.size() );
    SW_EXPECT_EQUAL( 8u, fromStack.capacity() );
    SW_EXPECT_EQUAL( 0u, stackSource.size() );
    SW_EXPECT_EQUAL( sw::string_view( "" ), sw::string_view( stackSource.c_str() ) );
    stackSource.append( "re" );
    SW_EXPECT_EQUAL( sw::string_view( "re" ), sw::string_view( stackSource.c_str() ) );

    // 힙 버퍼를 가진 대상에 힙 버퍼를 이동 대입: 대상의 옛 힙 버퍼는 해제되고(누수 검사), 원본은 스택 용량으로 돌아간다.
    sw::StringBuilder<8> heapTarget;
    heapTarget.append( "target-heap-buffer" );
    sw::StringBuilder<8> heapSource;
    heapSource.append( "source-heap-buffer!" );
    const uint32 heapCapacity = heapSource.capacity();
    heapTarget                = std::move( heapSource );
    SW_EXPECT_EQUAL( sw::string_view( "source-heap-buffer!" ), sw::string_view( heapTarget.c_str() ) );
    SW_EXPECT_EQUAL( 19u, heapTarget.size() );
    SW_EXPECT_EQUAL( heapCapacity, heapTarget.capacity() );
    SW_EXPECT_EQUAL( 8u, heapSource.capacity() );
    SW_EXPECT_EQUAL( 0u, heapSource.size() );
    SW_EXPECT_EQUAL( sw::string_view( "" ), sw::string_view( heapSource.c_str() ) );

    // 힙 버퍼를 가진 대상에 스택 버퍼를 이동 대입: 대상은 자기 스택 버퍼로 돌아온다.
    sw::StringBuilder<8> smallSource;
    smallSource.append( "xy" );
    heapTarget = std::move( smallSource );
    SW_EXPECT_EQUAL( sw::string_view( "xy" ), sw::string_view( heapTarget.c_str() ) );
    SW_EXPECT_EQUAL( 8u, heapTarget.capacity() );
    heapTarget.append( "z" );
    SW_EXPECT_EQUAL( sw::string_view( "xyz" ), sw::string_view( heapTarget.c_str() ) );
    SW_EXPECT_EQUAL( 0u, smallSource.size() );
}

/**
 * @brief [StringTest] fixed_string string_view 및 hash 지원 검증
 */
SW_TEST_CASE( StringTest, FixedStringModernFeatures )
{
    std::string_view     sv = "ModernCpp";
    sw::fixed_string<32> fs{ sv };
    SW_EXPECT_EQUAL( sw::string_view( "ModernCpp" ), sw::string_view( fs.c_str() ) );
    SW_EXPECT_EQUAL( 9u, fs.size() );
    SW_EXPECT_EQUAL( sv, fs.view() );

    SW_EXPECT_TRUE( fs.equals( "MODERNCPP", TextCase::IgnoreCase ) );
    SW_EXPECT_FALSE( fs.equals( "MODERNCPP", TextCase::Exact ) );
    SW_EXPECT_TRUE( fs.equals( sw::fixed_string<32>( "moderncpp" ), TextCase::IgnoreCase ) );
    SW_EXPECT_FALSE( fs.equals( "Other", TextCase::IgnoreCase ) );

    std::hash<sw::fixed_string<32>> hasher;
    size_t                          h1 = hasher( fs );
    size_t                          h2 = hasher( sw::fixed_string<32>( "ModernCpp" ) );
    SW_EXPECT_EQUAL( h1, h2 );

    // 대소문자는 구분한다 — operator== 와 같다.
    SW_EXPECT_NOT_EQUAL( hasher( sw::fixed_string<32>( "moderncpp" ) ), hasher( fs ) );
    // sw::string 의 기본 해시와 같다(이종 조회가 같은 버킷을 본다). 두 구성 모두 `DefaultHash<sw::string>` 이 기준이다.
    SW_EXPECT_EQUAL( sw::DefaultHash<sw::string>{}( sw::string( "ModernCpp" ) ), hasher( fs ) );
}

/**
 * @brief [StringTest] UTF-8 및 UTF-16 유니코드 상호 인코딩/디코딩 라운드트립 검증
 */
SW_TEST_CASE( StringTest, UnicodeConversionRoundTrip )
{
    // 한글, 이모지, 특수문자
    const utf8*       kOriginalUTF8 = "안녕하세요 Engine 🚀 (SW_Engine)";
    const sw::wstring utf16String   = sw::StringUtil::utf8ToUTF16( kOriginalUTF8 );
    SW_EXPECT_FALSE( utf16String.empty() );

    const sw::string roundTripUTF8 = sw::StringUtil::utf16ToUTF8( utf16String.c_str() );
    SW_EXPECT_EQUAL( sw::string_view( kOriginalUTF8 ), sw::string_view( roundTripUTF8.c_str() ) );
}

/**
 * @brief [StringTest] StringBuilder 복합 다중 appendFormat 및 무할당 성능 검증
 */
SW_TEST_CASE( StringTest, StringBuilderComplexFormatting )
{
    sw::StringBuilder<256> sb;
    sb.append( "Entity[" ).append( 42 ).append( "]: pos=(" );
    sb.append( 12.5f ).append( ", " ).append( -34.75f ).append( ")" );
    sb.append( "\n" );

    SW_EXPECT_EQUAL( sw::string_view( "Entity[42]: pos=(12.5, -34.75)\n" ), sw::string_view( sb.c_str() ) );
}

/**
 * @brief [StringTest] StringUtil::isValidUTF8 종합 유효성 및 경계/오류 시퀀스 검증
 */
SW_TEST_CASE( StringTest, StringUtilUTF8Validation )
{
    // 1) Null 및 빈 문자열
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( nullptr ) );
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( "" ) );

    // 2) 순수 ASCII (8바이트 미만 및 8바이트 이상 SWAR 경로)
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( "A" ) );
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( "Short" ) );
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( "Exactly8" ) );
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( "This is a int32 ASCII sentence for SWAR fast path testing." ) );

    // 3) 유효한 2바이트, 3바이트, 4바이트 UTF-8
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( "\xC2\xA9" ) );               // © (U+00A9)
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( "\xC3\xA9" ) );               // é (U+00E9)
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( "\xE2\x82\xAC" ) );           // € (U+20AC)
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( "안녕하세요 엔진 테스트" ) ); // 한글 3바이트
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( "\xF0\x9F\x9A\x80" ) );       // 🚀 (U+1F680)
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( "\xF0\x9F\x98\x80" ) );       // 😀 (U+1F600)

    // 4) 불완전/잘린 시퀀스 (Truncated sequences)
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xC2" ) );         // 2바이트 리드 바이트만 존재
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xE2\x82" ) );     // 3바이트 중 2바이트만 존재
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xF0\x9F\x9A" ) ); // 4바이트 중 3바이트만 존재

    // 5) 비정상 후속 바이트 (Invalid continuation bytes)
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xC2\x20" ) );         // 후속 바이트가 공백 (0x20 != 0x80..0xBF)
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xE2\x82\x20" ) );     // 3번째 바이트 비정상
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xF0\x9F\x9A\xC0" ) ); // 4번째 바이트 비정상

    // 6) Overlong 인코딩 (보안 취약점 방지 검증)
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xC0\xAF" ) );         // Overlong 2바이트 '/'
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xC1\xBF" ) );         // Overlong 2바이트
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xE0\x80\xAF" ) );     // Overlong 3바이트
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xF0\x80\x80\xAF" ) ); // Overlong 4바이트

    // 7) UTF-16 Surrogate 영역 (U+D800 ~ U+DFFF 금지)
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xED\xA0\x80" ) ); // U+D800
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xED\xBF\xBF" ) ); // U+DFFF

    // 8) 최대 유니코드 초과 (> U+10FFFF)
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xF4\x90\x80\x80" ) ); // U+110000
    SW_EXPECT_FALSE( sw::StringUtil::isValidUTF8( "\xF7\xBF\xBF\xBF" ) ); // 유효 범위 초과
}

/**
 * @brief [StringTest] CRC32 및 공백 트림 유틸리티 검증
 */
SW_TEST_CASE( StringTest, StringUtilCRCAndTransform )
{
    // CRC32 체크섬 계산 검증
    const uint32 crc1 = sw::Hash::compute<sw::HashAlgorithm::CRC32>( "123456789", 9 );
    const uint32 crc2 = sw::Hash::compute<sw::HashAlgorithm::CRC32>( "123456789", 9 );
    SW_EXPECT_EQUAL( 0xCBF43926u, crc1 ); // 표준 IEEE 802.3 CRC32("123456789") = 0xCBF43926
    SW_EXPECT_EQUAL( crc1, crc2 );

    // trimStart & trimEnd
    SW_EXPECT_EQUAL( sw::string( "Hello  " ), sw::StringUtil::trimStart( "  Hello  " ) );
    SW_EXPECT_EQUAL( sw::string( "  Hello" ), sw::StringUtil::trimEnd( "  Hello  " ) );
}

/**
 * @brief [StringTest] fixed_string 추가 고급 연산 (반복자, 비우기, 검색)
 */
SW_TEST_CASE( StringTest, FixedStringExtendedOperations )
{
    sw::fixed_string<32> str( "Antigravity" );

    // 범위 기반 for 루프 반복자 순회 검증
    size_t charCount{ 0 };
    for ( const utf8 ch : str )
    {
        if ( ch != '\0' )
            ++charCount;
    }
    SW_EXPECT_EQUAL( 11u, charCount );

    // find 및 substr
    SW_EXPECT_EQUAL( 0u, str.find( "Anti" ) );
    SW_EXPECT_EQUAL( 4u, str.find( "grav" ) );
    SW_EXPECT_TRUE( str.substr( 0, 4 ) == "Anti" );
    SW_EXPECT_TRUE( str.substr( 4 ) == "gravity" );
    SW_EXPECT_EQUAL( sw::fixed_string<32>::npos, str.find( "NotFound" ) );

    // clear
    str.clear();
    SW_EXPECT_TRUE( str.empty() );
    SW_EXPECT_EQUAL( 0u, str.size() );
    SW_EXPECT_EQUAL( sw::string_view( "" ), sw::string_view( str.c_str() ) );
}

/**
 * @brief [StringTest] fixed_string 에 assignFormat · data() 로 쓴 뒤 size() 와 뷰가 맞다
 */
SW_TEST_CASE( StringTest, FixedStringFormatAndAutoSync )
{
    // 1) assignFormat 동작 및 자동 길이 동기화
    sw::fixed_string<sw::constant::buffer::kMax64> stringFormat;
    stringFormat.assignFormat( "Item #%#: %# (%#)", 42, "Potion", sw::Fmt( 12.5, sw::Format( 2 ) ) );
    SW_EXPECT_FALSE( stringFormat.empty() );
    SW_EXPECT_EQUAL( sw::string_view( "Item #42: Potion (12.50)" ), sw::string_view( stringFormat.c_str() ) );
    SW_EXPECT_EQUAL( sw::StringUtil::strlen( "Item #42: Potion (12.50)" ), stringFormat.size() );
    SW_EXPECT_EQUAL( stringFormat.size(), stringFormat.length() );
    SW_EXPECT_EQUAL( std::string_view( "Item #42: Potion (12.50)" ), stringFormat.view() );

    // 2) data() 버퍼에 C API 처럼 직접 쓴다
    sw::fixed_string<sw::constant::buffer::kMax32> rawBuffer;
    SW_EXPECT_TRUE( rawBuffer.empty() );
    SW_EXPECT_EQUAL( 0u, rawBuffer.size() );

    // data()에 strcpy (ImGui::InputText 동작 모사)
    sw::StringUtil::strncpy( rawBuffer.data(), "HeroPlayer", rawBuffer.capacity() );

    // 길이 필드가 없으므로 empty(), size(), length(), view(), basic_string 변환이 버퍼를 바로 읽는다
    SW_EXPECT_FALSE( rawBuffer.empty() );
    SW_EXPECT_EQUAL( 10u, rawBuffer.size() );
    SW_EXPECT_EQUAL( 10u, rawBuffer.length() );
    SW_EXPECT_EQUAL( sw::string_view( "HeroPlayer" ), sw::string_view( rawBuffer.c_str() ) );
    SW_EXPECT_EQUAL( std::string_view( "HeroPlayer" ), rawBuffer.view() );

    const std::string stdString = rawBuffer;
    SW_EXPECT_EQUAL( std::string( "HeroPlayer" ), stdString );
    const sw::string swStr{ rawBuffer.c_str() };
    SW_EXPECT_EQUAL( sw::string( "HeroPlayer" ), swStr );

    // 범위 기반 for 도 같은 길이를 본다
    size_t iteratedCount = 0;
    for ( const utf8 ch : rawBuffer )
    {
        if ( ch != '\0' )
            ++iteratedCount;
    }
    SW_EXPECT_EQUAL( 10u, iteratedCount );
}

/**
 * @brief [StringTest] fixed_string 다양한 생성자, 대입 및 assign 동작 검증
 */
SW_TEST_CASE( StringTest, FixedStringConstructorsAndAssignments )
{
    // 1) 기본 생성자
    sw::fixed_string<32> defaultString;
    SW_EXPECT_TRUE( defaultString.empty() );
    SW_EXPECT_EQUAL( 0u, defaultString.size() );
    SW_EXPECT_EQUAL( 0u, defaultString.length() );
    SW_EXPECT_EQUAL( 32u, defaultString.capacity() );
    SW_EXPECT_EQUAL( 32u, defaultString.max_size() );
    SW_EXPECT_EQUAL( sw::string_view( "" ), sw::string_view( defaultString.c_str() ) );

    // 2) nullptr 생성자 (안전하게 빈 문자열로 초기화)
    sw::fixed_string<32> nullStr( static_cast<const utf8*>( nullptr ) );
    SW_EXPECT_TRUE( nullStr.empty() );
    SW_EXPECT_EQUAL( 0u, nullStr.size() );

    // 3) 채우기(fill) 생성자
    sw::fixed_string<32> fillStr( 5u, 'X' );
    SW_EXPECT_FALSE( fillStr.empty() );
    SW_EXPECT_EQUAL( 5u, fillStr.size() );
    SW_EXPECT_EQUAL( sw::string_view( "XXXXX" ), sw::string_view( fillStr.c_str() ) );

    // 4) std::string 및 std::string_view 생성자
    const std::string      stdStringSource = "FromStdString";
    const std::string_view svSource        = "FromView";
    sw::fixed_string<32>   fromStd( stdStringSource );
    sw::fixed_string<32>   fromSv( svSource );
    SW_EXPECT_EQUAL( sw::string_view( "FromStdString" ), sw::string_view( fromStd.c_str() ) );
    SW_EXPECT_EQUAL( sw::string_view( "FromView" ), sw::string_view( fromSv.c_str() ) );

    // 5) 복사 생성자 및 이동 생성자
    sw::fixed_string<32> copyStr( fromStd );
    SW_EXPECT_EQUAL( sw::string_view( "FromStdString" ), sw::string_view( copyStr.c_str() ) );
    sw::fixed_string<32> moveStr( std::move( copyStr ) );
    SW_EXPECT_EQUAL( sw::string_view( "FromStdString" ), sw::string_view( moveStr.c_str() ) );

    // 6) 대입 연산자들 (const char*, nullptr, std::string, std::string_view, fixed_string)
    sw::fixed_string<32> assignTarget;
    assignTarget = "AssignedCStr";
    SW_EXPECT_EQUAL( sw::string_view( "AssignedCStr" ), sw::string_view( assignTarget.c_str() ) );

    assignTarget = static_cast<const utf8*>( nullptr );
    SW_EXPECT_TRUE( assignTarget.empty() );
    SW_EXPECT_EQUAL( sw::string_view( "" ), sw::string_view( assignTarget.c_str() ) );

    assignTarget = stdStringSource;
    SW_EXPECT_EQUAL( sw::string_view( "FromStdString" ), sw::string_view( assignTarget.c_str() ) );

    assignTarget = svSource;
    SW_EXPECT_EQUAL( sw::string_view( "FromView" ), sw::string_view( assignTarget.c_str() ) );

    assignTarget = fillStr;
    SW_EXPECT_EQUAL( sw::string_view( "XXXXX" ), sw::string_view( assignTarget.c_str() ) );

    // 7) assign() 멤버 함수들
    assignTarget.assign( "NewAssign" );
    SW_EXPECT_EQUAL( sw::string_view( "NewAssign" ), sw::string_view( assignTarget.c_str() ) );
    assignTarget.assign( fromStd );
    SW_EXPECT_EQUAL( sw::string_view( "FromStdString" ), sw::string_view( assignTarget.c_str() ) );
}

/**
 * @brief [StringTest] fixed_string 비교 및 연산자 (==, !=, <, <=, >, >=, +, +=, <<, >>)
 */
SW_TEST_CASE( StringTest, FixedStringComparisonAndOperators )
{
    sw::fixed_string<32> strA( "Alpha" );
    sw::fixed_string<32> strA2( "Alpha" );
    sw::fixed_string<32> strB( "Beta" );

    // 비교 연산자 (fixed_string vs fixed_string)
    SW_EXPECT_TRUE( strA == strA2 );
    SW_EXPECT_FALSE( strA != strA2 );
    SW_EXPECT_TRUE( strA != strB );
    SW_EXPECT_TRUE( strA < strB );
    SW_EXPECT_TRUE( strA <= strB );
    SW_EXPECT_TRUE( strA <= strA2 );
    SW_EXPECT_TRUE( strB > strA );
    SW_EXPECT_TRUE( strB >= strA );
    SW_EXPECT_TRUE( strA2 >= strA );

    // 비교 연산자 (fixed_string vs const char*)
    SW_EXPECT_TRUE( strA == "Alpha" );
    SW_EXPECT_FALSE( strA == "Beta" );
    SW_EXPECT_TRUE( strA != "Beta" );
    SW_EXPECT_FALSE( strA != "Alpha" );

    // operator+ 및 operator+=
    sw::fixed_string<64> sum1 = strA + strB;
    SW_EXPECT_EQUAL( sw::string_view( "AlphaBeta" ), sw::string_view( sum1.c_str() ) );

    const sw::fixed_string<64> sum2{ strA + "Gamma" };
    SW_EXPECT_EQUAL( sw::string_view( "AlphaGamma" ), sw::string_view( sum2.c_str() ) );

    const sw::fixed_string<64> sum3{ "Prefix" + strA };
    SW_EXPECT_EQUAL( sw::string_view( "PrefixAlpha" ), sw::string_view( sum3.c_str() ) );

    sw::fixed_string<64> mutStr( "Base" );
    mutStr += "_";
    mutStr += strA;
    mutStr += '!';
    SW_EXPECT_EQUAL( sw::string_view( "Base_Alpha!" ), sw::string_view( mutStr.c_str() ) );

    // stream << 및 >> 연산자
    std::ostringstream outStream;
    outStream << strA;
    SW_EXPECT_EQUAL( std::string( "Alpha" ), outStream.str() );

    std::istringstream   inStream( "StreamedContent" );
    sw::fixed_string<32> streamTarget;
    inStream >> streamTarget;
    SW_EXPECT_EQUAL( sw::string_view( "StreamedContent" ), sw::string_view( streamTarget.c_str() ) );
}

/**
 * @brief [StringTest] fixed_string 최대 용량(N) 경계 조건 및 널 종단 무결성
 */
SW_TEST_CASE( StringTest, FixedStringBoundaryAndMaxCapacity )
{
    // 정확히 용량 16 문자를 채웠을 때 검증
    sw::fixed_string<16> maxStr( "0123456789ABCDEF" );
    SW_EXPECT_EQUAL( 16u, maxStr.size() );
    SW_EXPECT_EQUAL( 16u, maxStr.capacity() );
    SW_EXPECT_EQUAL( 16u, maxStr.max_size() );
    SW_EXPECT_EQUAL( sw::string_view( "0123456789ABCDEF" ), sw::string_view( maxStr.c_str() ) );
    SW_EXPECT_EQUAL( '\0', maxStr.data()[16] ); // 16번 인덱스는 항상 널 종단

    // 서식 글도 용량 16 을 다 쓴다. 넘치면 자르는 이름에서만 끝 세 칸을 잘림 표지로 바꾼다
    sw::fixed_string<16> fmtMax;
    fmtMax.assignFormat( "%#", "0123456789ABCDEF" );
    SW_EXPECT_EQUAL( sw::string_view( "0123456789ABCDEF" ), fmtMax.view() );
    fmtMax.assignFormatTruncated( "%#", "0123456789ABCDEFG" );
    SW_EXPECT_EQUAL( 16u, fmtMax.size() );
    SW_EXPECT_EQUAL( sw::string_view( "0123456789ABC..." ), sw::string_view( fmtMax.c_str() ) );
    SW_EXPECT_EQUAL( '\0', fmtMax.data()[16] );
}

/**
 * @brief [StringTest] fixed_string data() 버퍼 직접 변경 후 컨테이너 연산(insert, erase, append 등) 통합 검증
 */
SW_TEST_CASE( StringTest, FixedStringDirectMutationAndContainerOps )
{
    sw::fixed_string<64> str;
    // 1) data()로 직접 기록
    sw::StringUtil::strncpy( str.data(), "Player", str.capacity() );
    SW_EXPECT_EQUAL( 6u, str.size() );
    SW_EXPECT_EQUAL( sw::string_view( "Player" ), sw::string_view( str.c_str() ) );

    // 2) data() 수정 후 push_back
    str.push_back( '1' );
    SW_EXPECT_EQUAL( 7u, str.size() );
    SW_EXPECT_EQUAL( sw::string_view( "Player1" ), sw::string_view( str.c_str() ) );

    // 3) data() 수정 후 append
    str.append( "_Knight" );
    SW_EXPECT_EQUAL( 14u, str.size() );
    SW_EXPECT_EQUAL( sw::string_view( "Player1_Knight" ), sw::string_view( str.c_str() ) );

    // 4) data() 수정 후 insert
    str.insert( 0, "Hero_" );
    SW_EXPECT_EQUAL( 19u, str.size() );
    SW_EXPECT_EQUAL( sw::string_view( "Hero_Player1_Knight" ), sw::string_view( str.c_str() ) );

    // 5) data() 수정 후 erase
    str.erase( 0, 5 ); // "Hero_" 제거
    SW_EXPECT_EQUAL( 14u, str.size() );
    SW_EXPECT_EQUAL( sw::string_view( "Player1_Knight" ), sw::string_view( str.c_str() ) );

    // 6) data() 수정 후 find 및 substr
    SW_EXPECT_EQUAL( 8u, str.find( "Knight" ) );
    sw::fixed_string<64> sub = str.substr( 8, 6 );
    SW_EXPECT_EQUAL( sw::string_view( "Knight" ), sw::string_view( sub.c_str() ) );

    // 7) data() 수정 후 pop_back
    str.pop_back(); // 't' 제거
    SW_EXPECT_EQUAL( 13u, str.size() );
    SW_EXPECT_EQUAL( sw::string_view( "Player1_Knigh" ), sw::string_view( str.c_str() ) );
}

/**
 * @brief [StringTest] fixed_wstring (UTF-16) 광범위 동작 검증
 */
SW_TEST_CASE( StringTest, FixedWStringOperations )
{
    sw::fixed_wstring<32> wstr( L"UnicodeString" );
    SW_EXPECT_FALSE( wstr.empty() );
    SW_EXPECT_EQUAL( 13u, wstr.size() );
    SW_EXPECT_EQUAL( 32u, wstr.capacity() );
    SW_EXPECT_TRUE( wstr.view() == std::wstring_view( L"UnicodeString" ) );

    wstr.append( L"_W" );
    SW_EXPECT_EQUAL( 15u, wstr.size() );

    wstr.push_back( L'!' );
    SW_EXPECT_EQUAL( 16u, wstr.size() );

    wstr.insert( 0, L"Pre_" );
    SW_EXPECT_EQUAL( 20u, wstr.size() );

    wstr.erase( 0, 4 );
    SW_EXPECT_EQUAL( 16u, wstr.size() );

    SW_EXPECT_EQUAL( 0u, wstr.find( L"Unicode" ) );
    sw::fixed_wstring<32> sub = wstr.substr( 0, 7 );
    SW_EXPECT_EQUAL( 7u, sub.size() );
    SW_EXPECT_TRUE( sub == sw::fixed_wstring<32>( L"Unicode" ) );

    // std::hash 특수화 검증
    std::hash<sw::fixed_wstring<32>> hasher;
    size_t                           h1 = hasher( wstr );
    size_t                           h2 = hasher( sw::fixed_wstring<32>( wstr.c_str() ) );
    SW_EXPECT_EQUAL( h1, h2 );

    wstr.clear();
    SW_EXPECT_TRUE( wstr.empty() );
    SW_EXPECT_EQUAL( 0u, wstr.size() );
}

/**
 * @brief [StringTest] fixed_string 의 std::unordered_map 및 std::unordered_set 연동 검증
 */
SW_TEST_CASE( StringTest, FixedStringUnorderedContainers )
{
    // 1) std::unordered_set
    std::unordered_set<sw::fixed_string<32>> uniqueSet;
    uniqueSet.insert( sw::fixed_string<32>( "Entity_A" ) );
    uniqueSet.insert( sw::fixed_string<32>( "Entity_B" ) );
    uniqueSet.insert( sw::fixed_string<32>( "Entity_A" ) ); // 중복

    SW_EXPECT_EQUAL( 2u, uniqueSet.size() );
    SW_EXPECT_TRUE( uniqueSet.find( sw::fixed_string<32>( "Entity_A" ) ) != uniqueSet.end() );
    SW_EXPECT_TRUE( uniqueSet.find( sw::fixed_string<32>( "Entity_C" ) ) == uniqueSet.end() );

    // 2) std::unordered_map
    std::unordered_map<sw::fixed_string<32>, int32> mapScore;
    mapScore[sw::fixed_string<32>( "Player1" )] = 100;
    mapScore[sw::fixed_string<32>( "Player2" )] = 250;

    SW_EXPECT_EQUAL( 2u, mapScore.size() );
    SW_EXPECT_EQUAL( 100, mapScore[sw::fixed_string<32>( "Player1" )] );
    SW_EXPECT_EQUAL( 250, mapScore[sw::fixed_string<32>( "Player2" )] );
}

/**
 * @brief [StringTest] FormatString floatToString 및 폴백 널 종단 문자 보장 검증
 */
SW_TEST_CASE( StringTest, FormatStringFloatFallbackNullTerminator )
{
    utf8 textBuffer[sw::constant::buffer::kMax64]{ 0 };
    sw::formatTruncated( textBuffer, static_cast<uint32>( sizeof( textBuffer ) ), "Value: %#", 123.456f );
    sw::string formattedFloat( textBuffer );
    SW_EXPECT_FALSE( formattedFloat.empty() );
    SW_EXPECT_TRUE( formattedFloat.find( "123.45" ) != sw::string::npos );
    SW_EXPECT_EQUAL( '\0', textBuffer[formattedFloat.size()] );
}

/**
 * @brief [StringTest] StringBuilder 경계 크기 appendFormat 포맷팅 및 재할당 안전성 검증
 */
SW_TEST_CASE( StringTest, StringBuilderBoundaryAvailableMinusOne )
{
    sw::StringBuilder<256> builder;
    builder.append( "1234567890" );
    builder.appendFormat( "_%#_%#", 100, 200 );
    SW_EXPECT_EQUAL( sw::string( "1234567890_100_200" ), sw::string( builder.c_str() ) );
}

/**
 * @brief [StringTest] basic_fixed_string C 문자열 좌측 덧셈 연산자와 그 뒤 size()
 */
SW_TEST_CASE( StringTest, FixedStringOperatorPlusWithCStringLhs )
{
    sw::fixed_string<32> rhs( "World" );
    SW_EXPECT_EQUAL( 5u, rhs.size() );

    // C 문자열 좌측 덧셈: "Hello " + rhs
    auto combined = "Hello " + rhs;
    SW_EXPECT_EQUAL( sw::string( "Hello World" ), sw::string( combined.c_str() ) );
    SW_EXPECT_EQUAL( 11u, combined.size() );
}

/**
 * @brief [StringTest] 표준 서식 지정자(정밀도·너비·플래그)를 formatTruncated 가 이해하는지
 * @details `%#` 과 맨 변환 문자(`%d`, `%f`)만 알아보면 `%.3f` 가 `%.` 까지만 플레이스홀더로 먹히고
 *          `3f` 가 글자로 남아 조용히 틀린 출력이 나온다.
 */
SW_TEST_CASE( StringTest, FormatStringSupportsPrintfSpecifiers )
{
    utf8 buffer[128]{};

    // 정밀도 — `3f` 가 글자로 남으면 진다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%.3f", 3.14159f );
    SW_EXPECT_EQUAL( sw::string_view( "3.142" ), sw::string_view( buffer ) );

    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%.0f", 2.7f );
    SW_EXPECT_EQUAL( sw::string_view( "3" ), sw::string_view( buffer ) );

    // 너비 — 오른쪽 정렬이 기본.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "[%5d]", 42 );
    SW_EXPECT_EQUAL( sw::string_view( "[   42]" ), sw::string_view( buffer ) );

    // 왼쪽 정렬 플래그.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "[%-5d]", 42 );
    SW_EXPECT_EQUAL( sw::string_view( "[42   ]" ), sw::string_view( buffer ) );

    // 0 채우기.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "[%05d]", 42 );
    SW_EXPECT_EQUAL( sw::string_view( "[00042]" ), sw::string_view( buffer ) );

    // 부호 표시.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%+d", 42 );
    SW_EXPECT_EQUAL( sw::string_view( "+42" ), sw::string_view( buffer ) );

    // 너비 + 정밀도 조합.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "[%8.2f]", 3.14159f );
    SW_EXPECT_EQUAL( sw::string_view( "[    3.14]" ), sw::string_view( buffer ) );

    // 길이 수식어는 읽고 버린다 — 값의 타입은 인자가 정한다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%llu", static_cast<uint64>( 1234567890123ull ) );
    SW_EXPECT_EQUAL( sw::string_view( "1234567890123" ), sw::string_view( buffer ) );

    // 16진수는 서식 앞에 옵션이 붙어도 유지된다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%08x", 255u );
    SW_EXPECT_EQUAL( sw::string_view( "000000ff" ), sw::string_view( buffer ) );

    // 기존 %# 은 그대로 동작해야 한다 (하위호환).
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "Value: %#", 42 );
    SW_EXPECT_EQUAL( sw::string_view( "Value: 42" ), sw::string_view( buffer ) );

    // %% 는 리터럴 퍼센트.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%d%% done", 100 );
    SW_EXPECT_EQUAL( sw::string_view( "100% done" ), sw::string_view( buffer ) );
}

/**
 * @brief [StringTest] 서식이 붙은 긴 문자열이 임시 버퍼 크기에서 잘리지 않는지
 * @details 값은 스택 임시 버퍼(kTempBufferSize)를 거쳐 문자열이 된다. 문자열 인자가 그 버퍼를 건너뛰는
 *          지름길이 서식 없는 경로에만 있으면 `%s` 는 멀쩡한데 `%-20s` 처럼 폭을 주는 순간 버퍼 크기에서
 *          잘린다 — 로그에서 긴 메시지의 꼬리가 조용히 사라진다.
 */
SW_TEST_CASE( StringTest, FormatStringLongTextSurvivesWidthSpec )
{
    // 임시 버퍼(kTempBufferSize)보다 긴 문자열이어야 한다.
    sw::string longText;
    longText.reserve( 600 );
    for ( uint32 index = 0; index < 60; ++index )
    {
        longText += "0123456789";
    }

    utf8 buffer[1024]{};

    // 폭 지정이 붙어도 전체가 나와야 한다 (폭보다 길면 패딩은 없다).
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%-20s", longText.c_str() );
    SW_EXPECT_EQUAL( longText.size(), sw::StringUtil::strlen( buffer ) );
    SW_EXPECT_EQUAL( sw::string_view( longText.c_str() ), sw::string_view( buffer ) );

    // 서식 없는 경로도 그대로여야 한다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%#", longText.c_str() );
    SW_EXPECT_EQUAL( longText.size(), sw::StringUtil::strlen( buffer ) );

    // 짧은 문자열은 폭 맞춤이 실제로 적용된다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "[%-6s]", "ab" );
    SW_EXPECT_EQUAL( sw::string_view( "[ab    ]" ), sw::string_view( buffer ) );
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "[%6s]", "ab" );
    SW_EXPECT_EQUAL( sw::string_view( "[    ab]" ), sw::string_view( buffer ) );
}

/**
 * @brief [StringTest] `%#` 은 옵션이 붙지 않는 순수 자리표다 — 뒤 글자는 무조건 리터럴, 서식은 printf 형으로.
 * @details `#` 뒤를 서식으로 읽으면 `%#x%#`(가로x세로)가 가로를 16진수로 찍고(1280 → 500), `%#s`(초) 가
 *          단위 `s` 를 삼키고, `%#.txt` 가 `.tx` 를 잃어 로그 파일이 `.txt` 없이 남는다.
 */
SW_TEST_CASE( StringTest, PlaceholderNeverTakesSpecifiers )
{
    utf8 buffer[128]{};

    // `%#` 뒤의 'x' 는 리터럴이다 — 치수 로그의 "가로x세로".
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%#x%#", 1280, 720 );
    SW_EXPECT_EQUAL( sw::string_view( "1280x720" ), sw::string_view( buffer ) );

    // 단위를 붙여 쓴 로그 — 'd', 's', 't' 가 서식으로 읽히지 않는다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%#dB %#s %#time", 3, 2.5f, 7 );
    SW_EXPECT_EQUAL( sw::string_view( "3dB 2.5s 7time" ), sw::string_view( buffer ) ); // `%#` 실수는 가장 짧은 왕복 표기

    // 서식은 printf 형으로 — 너비·정렬·0채움·16진수·정밀도·부호. 타입은 인자가 정한다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "[%3d|%-5s|%08x|%.2f|%+d]", 7, "w", 255, 3.14159, 5 );
    SW_EXPECT_EQUAL( sw::string_view( "[  7|w    |000000ff|3.14|+5]" ), sw::string_view( buffer ) );

    // 공백은 플래그로 받지 않는다 — 뒤 단어의 첫 글자를 먹지 않아야 한다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%# x %#", 1280, 720 );
    SW_EXPECT_EQUAL( sw::string_view( "1280 x 720" ), sw::string_view( buffer ) );

    // 알아볼 수 없는 `%…` 는 리터럴이고 인자를 소비하지 않는다 — 뒤 인자가 밀리지 않아야 한다. `%%` 는 퍼센트.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "100% done, %q=%#, %%=%#, tail%", 1, 2 );
    SW_EXPECT_EQUAL( sw::string_view( "100% done, %q=1, %=2, tail%" ), sw::string_view( buffer ) );

    // 앞 구간이 넘치면 `%%` 를 하나로 쓴 뒤 바이트 단위로 자른다(앞 구간은 '%' 사이를 통째로 옮긴다).
    utf8 arrSmall[6]{};
    SW_EXPECT_TRUE( sw::formatInto( arrSmall, static_cast<uint32>( sizeof( arrSmall ) ), "ab%%cdef %#", 1 ).isTruncated() );
    SW_EXPECT_EQUAL( sw::string_view( "ab%cd" ), sw::string_view( arrSmall ) );

    // 인자 수 불일치는 Debug 에서 포맷을 훑는 자리의 단언(디버그 브레이크)이 잡는다 — 그래서 여기서 재현할 수 없다.
    // 세는 규칙만 고정한다: `%#`·printf 서식은 1, `%%`·모르는 `%…` 는 0. 리터럴은 컴파일 시점에도 셀 수 있다.
    static_assert( sw::FormatString::countPlaceholders( "a=%# b=%3d c=%.2f %% %q tail%" ) == 3, "%#, %3d, %.2f 만 자리표다" );
    static_assert( sw::FormatString::countPlaceholders( "no placeholders" ) == 0 );
    static_assert( sw::FormatString::countPlaceholders( "%#x%# %#s %#.txt" ) == 4 );
    SW_EXPECT_EQUAL( 2u, sw::FormatString::countPlaceholders( sw::string( "%#-%#" ) ) );
    static_assert( sw::FormatString::hasBareConversion( "a %d" ) && sw::FormatString::hasBareConversion( "%# %zu" ) && sw::FormatString::hasBareConversion( "%lld%#" ) );
    static_assert( sw::FormatString::hasBareConversion( "%# 100%% %02x %3d %-20s %.2f %p %x" ) == false, "서식 옵션이 있는 변환은 맨 변환이 아니다" );

    // 널 포인터는 종류와 무관하게 (null) — `nullptr` 리터럴과 널 `const utf8*` 가 string_view 지름길을 타면
    // strlen(nullptr) 로 죽는다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%# %# %# %-8s|", nullptr, static_cast<const void*>( nullptr ),
                      static_cast<const utf8*>( nullptr ), static_cast<const utf8*>( nullptr ) );
    SW_EXPECT_EQUAL( sw::string_view( "(null) (null) (null) (null)  |" ), sw::string_view( buffer ) );

    // printf 서식 + Fmt 값 — 변환은 Fmt 의 서식(16진수), 너비는 서식 문자열. "[unsupported type]" 이 나오면 진다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "[%6d]", sw::Fmt( 255, sw::Format().hex() ) );
    SW_EXPECT_EQUAL( sw::string_view( "[    ff]" ), sw::string_view( buffer ) );

    // 로그에 쓰이는 문장들 — 첫 글자가 변환 문자인 단어가 뒤에 온다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%# Passed, %# Failed", 3, 0 );
    SW_EXPECT_EQUAL( sw::string_view( "3 Passed, 0 Failed" ), sw::string_view( buffer ) );

    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%# of %# slots", 5, 8 );
    SW_EXPECT_EQUAL( sw::string_view( "5 of 8 slots" ), sw::string_view( buffer ) );

    // 변환 문자도 플래그도 아닌 구분자는 리터럴로 남는다 — 치수 로그는 이 형태를 쓴다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%#Ã%#", 1280, 720 );
    SW_EXPECT_EQUAL( sw::string_view( "1280Ã720" ), sw::string_view( buffer ) );

    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "(%#, %#)", 1280, 720 );
    SW_EXPECT_EQUAL( sw::string_view( "(1280, 720)" ), sw::string_view( buffer ) );

    // 의도된 16진수는 printf 형으로 쓴다.
    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "crc=%x", 255 );
    SW_EXPECT_EQUAL( sw::string_view( "crc=ff" ), sw::string_view( buffer ) );
}

/**
 * @brief [StringTest] stristr 은 널 종단자를 지나 읽지 않는다
 * @details `stristr` 은 `string_view( pStr, subLength )` 를 만들어 비교한다 — 남은 문자열이 검색어보다
 *          짧아도 길이를 `subLength` 으로 잡으므로, 읽어 보면 종단자 뒤로 넘어갈 것처럼 생겼다.
 *          실제로는 넘어가지 않는다. `equals` 의 비교 루프가 첫 불일치에서 끊기고, 널 종단자는
 *          검색어의 어떤 문자와도(검색어에는 널이 없다) 반드시 불일치하기 때문이다. 즉 안전한
 *          이유가 구현 세부(단축 평가)에 걸려 있다.
 *
 *          그 세부가 깨지면 바로 경계 초과 읽기가 된다 — 예컨대 비교를 한 번에 여러 바이트씩
 *          처리하도록 "최적화" 하는 순간이다. 그래서 가드 페이지로 고정한다: 문자열을 페이지
 *          마지막 바이트에 붙여 놓고 다음 페이지를 접근 불가로 만들면, 한 바이트라도 넘어가는
 *          순간 죽는다. 에디터 검색 필드가 이 경로를 매 프레임 탄다(필드보다 긴 검색어).
 */
SW_TEST_CASE( StringTest, StristrStopsAtTerminator )
{
    SW_EXPECT_TRUE( sw::StringUtil::stristr( "ab", "abcdefghij" ) == nullptr ); // 가드 페이지가 없는 플랫폼에서도 규칙은 같다
#if defined( SW_PLATFORM_WINDOWS )
    SYSTEM_INFO sysInfo{};
    GetSystemInfo( &sysInfo );
    const size_t pageSize = static_cast<size_t>( sysInfo.dwPageSize );

    // 두 페이지를 잡고 뒤 페이지를 접근 불가로 바꾼다.
    utf8* pBase = static_cast<utf8*>( VirtualAlloc( nullptr, pageSize * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE ) );
    SW_REQUIRE_TRUE( pBase != nullptr );

    DWORD oldProtect{ 0 };
    SW_EXPECT_TRUE( VirtualProtect( pBase + pageSize, pageSize, PAGE_NOACCESS, &oldProtect ) != 0 );

    // "ab\0" 의 종단자가 첫 페이지의 마지막 바이트가 되도록 붙인다.
    utf8* pHaystack = pBase + pageSize - 3;
    pHaystack[0]    = 'a';
    pHaystack[1]    = 'b';
    pHaystack[2]    = '\0';

    // 건초더미(2글자)보다 긴 검색어 — 길이만 보면 다음 페이지까지 읽어야 하는 모양이다.
    SW_EXPECT_TRUE( sw::StringUtil::stristr( pHaystack, "abcdefghij" ) == nullptr );
    SW_EXPECT_TRUE( sw::StringUtil::stristr( pHaystack, "bc" ) == nullptr );

    // 정상 동작도 같이 확인한다.
    SW_EXPECT_TRUE( sw::StringUtil::stristr( pHaystack, "AB" ) == pHaystack );
    SW_EXPECT_TRUE( sw::StringUtil::stristr( pHaystack, "b" ) == pHaystack + 1 );

    VirtualFree( pBase, 0, MEM_RELEASE );
#endif
}

/**
 * @brief [StringTest] 비-ASCII 바이트를 부호 없이 다룬다
 * @details `char` 의 부호성은 구현 정의이고, UTF-8 의 0x80 이상 바이트는 signed char 에서 음수다.
 *          그대로 int 로 넓히면 두 가지가 깨진다:
 *
 *          `compare` 가 한글처럼 비-ASCII 가 섞인 문자열을 ASCII 보다 작다고 답한다.
 *          `strcmp` 규약(부호 없는 바이트 비교)의 반대이고, 대소문자 구분 경로는 `uint8` 로
 *          비교하므로 두 모드가 서로 다른 순서를 낸다. 문자열 해시 쪽은 `TestHash.cpp` 가 든다.
 */
SW_TEST_CASE( StringTest, NonASCIIBytesAreUnsigned )
{
    // "가" = EA B0 80 — 모든 바이트가 signed char 에서 음수다.
    const sw::string korean{ "\xEA\xB0\x80" };
    const sw::string ascii{ "a" };

    // 부호 없는 바이트 비교라면 0xEA > 0x61 이므로 한글이 뒤에 온다.
    SW_EXPECT_TRUE( sw::StringUtil::compare( korean, ascii, TextCase::Exact ) > 0 );
    SW_EXPECT_TRUE( sw::StringUtil::compare( korean, ascii, TextCase::IgnoreCase ) > 0 );
    SW_EXPECT_TRUE( sw::StringUtil::compare( ascii, korean, TextCase::IgnoreCase ) < 0 );

    // 두 모드의 순서가 일치해야 한다.
    const int32 sensitive   = sw::StringUtil::compare( korean, ascii, TextCase::Exact );
    const int32 insensitive = sw::StringUtil::compare( korean, ascii, TextCase::IgnoreCase );
    SW_EXPECT_TRUE( ( sensitive > 0 ) == ( insensitive > 0 ) );

    // 포인터 오버로드도 같아야 한다.
    SW_EXPECT_TRUE( sw::StringUtil::compare( korean.c_str(), ascii.c_str(), TextCase::IgnoreCase ) > 0 );
}

/**
 * @brief [StringTest] `%#` 바로 뒤의 `.확장자` 는 리터럴이다 — 로그 파일 이름이 `.txt` 를 잃으면 안 된다.
 * @details `%#.txt` 를 "정밀도 0 + 길이 수식어 t + 16진수 x" 로 읽으면 `.tx` 가 사라지고 `t` 만 남는다.
 *          `%#` 은 두 글자만 소비한다. printf 형 정밀도(`%.2f`)와 `%#.%#`(버전 표기)은 그대로여야 한다.
 */
SW_TEST_CASE( StringTest, FormatPlaceholderFollowedByExtensionIsLiteral )
{
    utf8 buffer[128]{};

    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "LOG_%#-%#_%#.txt", 2026, 9, "8a19215712386c90" );
    SW_EXPECT_EQUAL( sw::string_view( "LOG_2026-9_8a19215712386c90.txt" ), sw::string_view( buffer ) );

    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "api %#.%#.%#", 1, 3, 250 );
    SW_EXPECT_EQUAL( sw::string_view( "api 1.3.250" ), sw::string_view( buffer ) );

    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%.2f", 3.14159 );
    SW_EXPECT_EQUAL( sw::string_view( "3.14" ), sw::string_view( buffer ) );

    sw::formatTruncated( buffer, static_cast<uint32>( sizeof( buffer ) ), "%#. done", "x" );
    SW_EXPECT_EQUAL( sw::string_view( "x. done" ), sw::string_view( buffer ) );
}

/**
 * @brief [StringTest] 큰 실수의 `%f` 는 고정소수점 자릿수를 전부 담는다 — |x| ≥ 1e121 에서 uint64 캐스트(UB)로 떨어지면 안 된다.
 * @details 1e300 의 double 값은 정수부 301자리(1000000000000000052504760255…)다. 그리고 값 변환은 목적지에 자리가 있으면
 *          바로 쓰고, 작은 버퍼에서는 임시를 거쳐 앞부분만 남긴다 — 두 경로의 결과가 같아야 한다.
 */
SW_TEST_CASE( StringTest, FormatStringHugeFloatAndDirectWrite )
{
    utf8 wide[1024]{};
    sw::formatTruncated( wide, static_cast<uint32>( sizeof( wide ) ), "%f", 1e300 );
    SW_REQUIRE_EQUAL( 301u + 7u, sw::StringUtil::strlen( wide ) ); // 301자리 + ".000000" — 짧으면 아래 substr 가 범위를 넘는다
    SW_EXPECT_TRUE( sw::string_view( wide ).substr( 0, 29 ) == "10000000000000000525047602552" );
    SW_EXPECT_TRUE( sw::string_view( wide ).substr( 301 ) == ".000000" );

    // 목적지가 넉넉한 경우(직접 쓰기)와 빠듯한 경우(임시 경유)가 같은 글자를 낸다. 빠듯한 쪽은 앞부분만 남는다.
    utf8 direct[1024]{};
    utf8 tight[12]{};
    sw::formatTruncated( direct, static_cast<uint32>( sizeof( direct ) ), "v=%# %#", 1234567, 3.5 );
    SW_EXPECT_TRUE( sw::formatInto( tight, static_cast<uint32>( sizeof( tight ) ), "v=%# %#", 1234567, 3.5 ).isTruncated() );
    SW_EXPECT_EQUAL( sw::string_view( "v=1234567 3.5" ), sw::string_view( direct ) ); // `%#` 은 가장 짧은 왕복 표기
    SW_EXPECT_EQUAL( sw::string_view( "v=1234567 3" ), sw::string_view( tight ) );
}

/**
 * @brief [StringTest] strncpy 가 플랫폼과 무관하게 언제나 끝을 맺고 넘치면 자르는지 검증
 * @details 플랫폼 함수에 그대로 넘기면 답이 갈린다. Windows 의 `strncpy_s( dst, length, src, length )`
 *          는 원본이 종결자까지 들어가지 않으면 목적지를 빈 문자열로 만들고 잘못된 파라미터
 *          핸들러를 부른다. Linux 의 `::strncpy` 는 `length` 글자를 복사하고 **종결자를
 *          붙이지 않는다** — 뒤이어 읽는 쪽이 버퍼 밖까지 훑는다.
 */
SW_TEST_CASE( StringTest, StrncpyAlwaysTerminatesAndTruncates )
{
    // 들어가는 경우 — 그대로 복사하고 끝을 맺는다
    {
        utf8 buffer[16]{};
        sw::StringUtil::strncpy( buffer, "Hero", 16 );
        SW_EXPECT_EQUAL( sw::string_view( "Hero" ), sw::string_view( buffer ) );
    }

    // 안 들어가는 경우 — 자르되 반드시 끝을 맺는다
    {
        // 마지막 칸까지 미리 더럽혀 두고, 종결자가 실제로 쓰이는지 본다.
        utf8 buffer[5] = { 'X', 'X', 'X', 'X', 'X' };
        sw::StringUtil::strncpy( buffer, "HeroPlayer", 5 );
        SW_EXPECT_EQUAL( sw::string_view( "Hero" ), sw::string_view( buffer ) );
    }

    // 길이 0 이면 아무것도 건드리지 않는다
    {
        utf8 buffer[4] = { 'a', 'b', 'c', '\0' };
        sw::StringUtil::strncpy( buffer, "zzz", 0 );
        SW_EXPECT_EQUAL( sw::string_view( "abc" ), sw::string_view( buffer ) );
    }

    // 널 원본이면 빈 문자열이 된다
    {
        utf8 buffer[4] = { 'a', 'b', 'c', '\0' };
        sw::StringUtil::strncpy( buffer, static_cast<const utf8*>( nullptr ), 4 );
        SW_EXPECT_EQUAL( sw::string_view( "" ), sw::string_view( buffer ) );
    }

    // utf16 판도 같은 규약이다
    {
        utf16 buffer[5] = { L'X', L'X', L'X', L'X', L'X' };
        sw::StringUtil::strncpy( buffer, L"HeroPlayer", 5 );
        SW_EXPECT_EQUAL( size_t( 4 ), sw::wstring_view( buffer ).size() );
    }
}

/**
 * @brief [StringTest] fixed_string::erase 가 큰 길이에서 첨자를 접지 않는지 검증
 * @details 판정을 `pos + length >= currentSize` 로 하면 `npos` 가 아닌 큰 길이가 들어올 때
 *          (끝-시작 이 뒤집힌 계산 같은 것) 그 합이 `uint32` 안에서 접혀 작은 수가 되고,
 *          "끝까지 지운다" 가 아니라 범위 이동 쪽으로 빠진다 — 거기서
 *          `_arrData + pos + length` 라는 엉뚱한 주소를 읽는다. 뺄셈 형태(`currentSize - pos`)로 판정해야 한다.
 */
SW_TEST_CASE( StringTest, FixedStringEraseWithHugeLengthDoesNotWrap )
{
    // npos 가 아닌 큰 길이 — 끝까지 지운 것과 같아야 한다
    {
        sw::fixed_string<32> str( "0123456789" );
        str.erase( 5, 0xFFFFFFFCu );
        SW_EXPECT_EQUAL( sw::string_view( "01234" ), sw::string_view( str.c_str() ) );
        SW_EXPECT_EQUAL( 5u, str.size() );
    }

    // 평범한 지우기는 그대로다
    {
        sw::fixed_string<32> str( "0123456789" );
        str.erase( 3, 4 );
        SW_EXPECT_EQUAL( sw::string_view( "012789" ), sw::string_view( str.c_str() ) );
        SW_EXPECT_EQUAL( 6u, str.size() );
    }

    // npos 는 끝까지
    {
        sw::fixed_string<32> str( "0123456789" );
        str.erase( 7 );
        SW_EXPECT_EQUAL( sw::string_view( "0123456" ), sw::string_view( str.c_str() ) );
    }
}

/**
 * @brief [StringTest] 용량 0 이면 버퍼에 아무것도 쓰지 않고 길이만 잰다(`snprintf( nullptr, 0, … )`)
 * @details `capacity - 1` 이 0 에서 뒤집히면 4,294,967,295 칸으로 보고 길이 제한 없이 복사한다. 한 칸짜리 힙 버퍼라 넘치면 ASAN 이 잡는다.
 */
SW_TEST_CASE( StringTest, FormatStringWithZeroCapacityWritesNothing )
{
    sw::vector<utf8>         oneBuffer( 1, utf8{ 'Z' } );
    const sw::FormatResult oneResult = sw::formatInto( oneBuffer.data(), 1, "hello" );
    SW_EXPECT_EQUAL( utf8{ 0 }, oneBuffer[0] );
    SW_EXPECT_EQUAL( 0u, oneResult.getLength() );
    SW_EXPECT_EQUAL( 5u, oneResult.getRequiredLength() );

    sw::vector<utf8>         tinyBuffer( 1, utf8{ 'Z' } );
    const sw::FormatResult zeroResult = sw::formatInto( tinyBuffer.data(), 0, "hello world %#", 42 );
    SW_EXPECT_EQUAL( utf8{ 'Z' }, tinyBuffer[0] );
    SW_EXPECT_TRUE( zeroResult.isTruncated() );
    SW_EXPECT_EQUAL( 14u, zeroResult.getRequiredLength() );

    const sw::FormatResult measured = sw::formatInto( nullptr, 0, "%#-%5d", "ab", 7 );
    SW_EXPECT_EQUAL( 0u, measured.getLength() );
    SW_EXPECT_EQUAL( 8u, measured.getRequiredLength() );
}

/**
 * @brief [StringTest] `formatInto` 결과 — 들어가면 쓴 길이 = 드는 길이, 넘치면 잘림과 다 쓰는 데 드는 길이, 빈 결과는 잘림이 아니다
 * @details 드는 길이 + 1 칸으로 다시 쓰면 한 번에 다 들어가야 한다(`StringBuilder` 가 이것으로 한 번만 다시 쓴다).
 *          한 번 잘린 뒤 짧은 값이 남은 몇 바이트에 들어가면 가운데가 빠진 글이 된다 — 잘린 뒤로는 쓰지 않는다.
 */
SW_TEST_CASE( StringTest, FormatIntoReportsLengthAndTruncation )
{
    sw::fixed_string<sw::constant::buffer::kMax16> text;
    const sw::FormatResult fitResult = sw::formatInto( text.data(), text.capacity() + 1, "id=%# %#", 42, "ok" );
    SW_EXPECT_FALSE( fitResult.isTruncated() );
    SW_EXPECT_EQUAL( 8u, fitResult.getLength() );
    SW_EXPECT_EQUAL( 8u, fitResult.getRequiredLength() );
    SW_EXPECT_EQUAL( sw::string_view( "id=42 ok" ), text.view() );

    // 종료 문자를 뺀 칸에 꼭 맞으면 잘림이 아니다.
    utf8                   arrExact[4]{};
    const sw::FormatResult exactResult = sw::formatInto( arrExact, 4, "%#", "abc" );
    SW_EXPECT_FALSE( exactResult.isTruncated() );
    SW_EXPECT_EQUAL( 3u, exactResult.getLength() );

    const sw::FormatResult emptyResult = sw::formatInto( arrExact, 4, "" );
    SW_EXPECT_FALSE( emptyResult.isTruncated() );
    SW_EXPECT_EQUAL( 0u, emptyResult.getLength() );
    SW_EXPECT_EQUAL( utf8{ 0 }, arrExact[0] );

    // "가"(3 바이트) 가 끝에 걸려 빠지고, 남은 두 바이트에 뒤의 "x" 가 들어가면 안 된다.
    utf8                   arrSmall[5]{};
    const sw::FormatResult cutResult = sw::formatInto( arrSmall, 5, "ab%#%#%5d", "가", "x", 7 );
    SW_EXPECT_TRUE( cutResult.isTruncated() );
    SW_EXPECT_EQUAL( 2u, cutResult.getLength() );
    SW_EXPECT_EQUAL( 11u, cutResult.getRequiredLength() );
    SW_EXPECT_EQUAL( sw::string_view( "ab" ), sw::string_view( arrSmall ) );

    sw::vector<utf8>       retryBuffer( cutResult.getRequiredLength() + 1, utf8{ 0 } );
    const sw::FormatResult retryResult = sw::formatInto( retryBuffer.data(), static_cast<uint32>( retryBuffer.size() ), "ab%#%#%5d", "가", "x", 7 );
    SW_EXPECT_FALSE( retryResult.isTruncated() );
    SW_EXPECT_EQUAL( sw::string_view( "ab가x    7" ), sw::string_view( retryBuffer.data(), retryResult.getLength() ) );
}

namespace
{
    /** @brief `TText::assignFormat( 서식, Args... )` 가 컴파일되면 true 입니다(인자 형식이 넘침 정책을 고르는지 컴파일 때 본다). */
    template <typename TVoid, typename TText, typename... Args>
    struct CanAssignFormatInternal : std::false_type
    {
    };

    template <typename TText, typename... Args>
    struct CanAssignFormatInternal<std::void_t<decltype( std::declval<TText&>().assignFormat( std::declval<sw::string_view>(), std::declval<Args>()... ) )>, TText, Args...>
        : std::true_type
    {
    };

    template <typename... Args>
    constexpr bool kCanAssignFormatInternal = CanAssignFormatInternal<void, sw::fixed_string<8>, Args...>::value;
} // namespace

/**
 * @brief [StringTest] `fixed_string` 서식의 넘침은 인자 형식이 정한다. 수 · 글자 상수만 받는 `assignFormat`, 잘라 표지를 붙이는 `*Truncated`, 넘치면 빈 글과 잘림 결과를 주는 `tryAssignFormat`
 * @details 대입은 앞 글보다 짧아도 꼬리를 0 으로 채운다(`data()` 로 직접 쓴 뒤 `size()` 가 맞아야 한다). 길이를 아는 서식이 넘치면 멈추므로 여기서 부르지 않는다.
 */
SW_TEST_CASE( StringTest, FixedStringFormatOverflowFollowsArgumentTypes )
{
    sw::fixed_string<8> text;
    text.assignFormat( "%#-%#", 1234, "xyz" );
    SW_EXPECT_EQUAL( sw::string_view( "1234-xyz" ), text.view() );

    text.assignFormat( "%#", 7 );
    SW_EXPECT_EQUAL( sw::string_view( "7" ), text.view() );
    SW_EXPECT_EQUAL( utf8{ 0 }, text.c_str()[2] );

    // 글 인자(이름 · 경로 · 까닭)는 실행 때에야 길이를 알아 넘치면 멈추는 이름으로는 컴파일되지 않는다. 용량보다 긴 글자 배열도 거른다.
    static_assert( kCanAssignFormatInternal<int32, const utf8 ( & )[4], float32, bool, sw::Format::Base, const void*, decltype( sw::Fmt( 255, sw::Format().hex() ) )> );
    static_assert( kCanAssignFormatInternal<sw::string_view> == false );
    static_assert( kCanAssignFormatInternal<const utf8*> == false );
    static_assert( kCanAssignFormatInternal<const sw::string&> == false );
    static_assert( kCanAssignFormatInternal<const sw::fixed_string<4>&> == false );
    static_assert( kCanAssignFormatInternal<const utf8 ( & )[16]> == false );

    // (b) 표시 · 로그 · 보고 글: 넘치면 글자 경계에서 잘라 끝에 표지를 붙인다. 꼬리는 0 이다.
    text.assignFormatTruncated( "%#/%#", 7, sw::string_view( "abcdefgh" ) );
    SW_EXPECT_EQUAL( sw::string_view( "7/abc..." ), text.view() );
    text.assignFormatTruncated( "%#", sw::string_view( "가나다" ) ); // 9 바이트 — 표지 자리 3 바이트를 비우면 "가" 까지만 든다
    SW_EXPECT_EQUAL( sw::string_view( "가..." ), text.view() );
    SW_EXPECT_EQUAL( utf8{ 0 }, text.c_str()[7] );

    // 이어 붙이기는 남은 칸이 표지보다 작으면 앞 글을 물려 표지 자리를 낸다.
    text.assignFormat( "%#", 123456 );
    text.appendFormatTruncated( "%#", sw::string_view( "xyz" ) );
    SW_EXPECT_EQUAL( sw::string_view( "12345..." ), text.view() );
    text.assignFormat( "%#", 7 );
    text.appendFormatTruncated( "/%#", 8 );
    text.appendFormatTruncated( "%03d", 5 );
    SW_EXPECT_EQUAL( sw::string_view( "7/8005" ), text.view() );

    // (a) 잘리면 안 되는 글(키 · 경로): 넘치면 빈 글로 두고 잘림을 담은 결과를 돌려준다. 잘린 앞부분을 키로 쓰지 않게 한다.
    const sw::FormatResult fitted = text.tryAssignFormat( "k/%#", sw::string_view( "ab" ) );
    SW_EXPECT_FALSE( fitted.isTruncated() );
    SW_EXPECT_EQUAL( sw::string_view( "k/ab" ), text.view() );
    const sw::FormatResult overflowed = text.tryAssignFormat( "k/%#", sw::string_view( "abcdefgh" ) );
    SW_EXPECT_TRUE( overflowed.isTruncated() );
    SW_EXPECT_EQUAL( 10u, overflowed.getRequiredLength() );
    SW_EXPECT_TRUE( text.empty() );

    // 맨 버퍼와 서식 없는 대입 · 이어 붙이기의 표시 글도 같은 정책이다.
    utf8 arrSmall[9]{};
    SW_EXPECT_EQUAL( 8u, sw::formatTruncated( arrSmall, static_cast<uint32>( sizeof( arrSmall ) ), "%#/%#", 7, "abcdefgh" ) );
    SW_EXPECT_EQUAL( sw::string_view( "7/abc..." ), sw::string_view( arrSmall ) );
    sw::fixed_string<8> cut;
    cut.assignTruncated( "가나다" ); // 9 바이트 — 표지 자리를 비우면 "가" 까지만 든다
    SW_EXPECT_EQUAL( sw::string_view( "가..." ), cut.view() );
    cut.assignTruncated( "ab" );
    cut.appendTruncated( "cdefghij" );
    SW_EXPECT_EQUAL( sw::string_view( "abcde..." ), cut.view() );
}

/**
 * @brief [StringTest] 길이에 끝이 없는 진행 글을 고정 버퍼 대기 글에 담아도 멈추지 않고 잘려 표지가 붙는다(에디터 자체 테스트 대기 글 282 자 넘침 멈춤의 꼴)
 * @details 2e67c1b64a 전에는 `fixed_string<256>::assignFormat( "editor self tests (%#)", 진행 글 )` 이 넘침 멈춤으로 에디터를 네 백엔드에서 죽였다.
 *          지금은 그 호출이 컴파일되지 않고, 표시 글 이름은 잘라 표지를 붙인다. 실패 보고(`self test %#: %#`)도 같다.
 */
SW_TEST_CASE( StringTest, UnknownLengthWaitTextIsTruncatedNotHalted )
{
    sw::string progress = "12 case(s) finished, last Editor.Panels.";
    while ( progress.size() < 282 ) // 2e67c1b64a 에서 멈춘 대기 글 길이
    {
        progress += "Inspector.ReorderComponentsKeepsSelection";
    }
    static_assert( CanAssignFormatInternal<void, sw::fixed_string<sw::constant::buffer::kMax256>, const sw::string&>::value == false );

    sw::fixed_string<sw::constant::buffer::kMax256> waitingFor;
    waitingFor.assignFormatTruncated( "editor self tests (%#)", progress );
    SW_EXPECT_EQUAL( sw::constant::buffer::kMax256, waitingFor.size() );
    SW_EXPECT_TRUE( sw::StringUtil::startsWith( waitingFor.view(), "editor self tests (12 case(s) finished" ) );
    SW_EXPECT_TRUE( sw::StringUtil::endsWith( waitingFor.view(), sw::FormatString::kEllipsis ) );

    sw::string reason = progress;
    reason += progress;
    sw::fixed_string<sw::constant::buffer::kMax512> failure;
    failure.assignFormatTruncated( "self test %#: %#", "Editor.Panels.Inspector", reason );
    SW_EXPECT_EQUAL( sw::constant::buffer::kMax512, failure.size() );
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( failure.c_str() ) );
    SW_EXPECT_TRUE( sw::StringUtil::endsWith( failure.view(), sw::FormatString::kEllipsis ) );
}

/** @brief [StringTest] 힙 글 자르기는 고정 버퍼와 같은 표지 · 글자 경계를 쓰고, 상한 안의 글과 표지보다 작은 상한은 표지 없이 둔다 */
SW_TEST_CASE( StringTest, HeapTruncationUsesTheSameMarker )
{
    SW_EXPECT_EQUAL( sw::string( "abc" ), sw::FormatString::truncateWithEllipsis( "abc", 3 ) );
    SW_EXPECT_EQUAL( sw::string( "ab..." ), sw::FormatString::truncateWithEllipsis( "abcdef", 5 ) );
    SW_EXPECT_EQUAL( sw::string( "ab" ), sw::FormatString::truncateWithEllipsis( "abcdef", 2 ) );
    const sw::string cut = sw::FormatString::truncateWithEllipsis( "a\xEA\xB0\x80\xEA\xB0\x80", 6 ); // "a가가" 에서 둘째 글자 중간
    SW_EXPECT_EQUAL( sw::string( "a..." ), cut );
}

/**
 * @brief [StringTest] `contains` 는 `startsWith` · `endsWith` 와 같은 규칙을 따른다
 * @details 셋은 같은 질문의 세 자리다. 가운데가 빠지면 부르는 쪽이 `str.find( sub ) != npos` 로
 *          손수 적고 그때마다 `bIgnoreCase` 를 잃는다. 빈 부분 문자열은 표준 `find` 와 같이 참이다.
 */
SW_TEST_CASE( StringTest, ContainsFollowsTheSameRulesAsItsTwoSiblings )
{
    using sw::StringUtil;

    SW_EXPECT_TRUE( StringUtil::contains( "levels/dungeon_01.scene", "dungeon" ) );
    SW_EXPECT_TRUE( StringUtil::contains( "levels/dungeon_01.scene", "levels" ) );
    SW_EXPECT_TRUE( StringUtil::contains( "levels/dungeon_01.scene", ".scene" ) );
    SW_EXPECT_TRUE( StringUtil::contains( "levels/dungeon_01.scene", "" ) );
    SW_EXPECT_TRUE( StringUtil::contains( "abc", "abc" ) );

    SW_EXPECT_TRUE( StringUtil::contains( "levels/dungeon_01.scene", "castle" ) == false );
    SW_EXPECT_TRUE( StringUtil::contains( "ab", "abc" ) == false );
    SW_EXPECT_TRUE( StringUtil::contains( "", "a" ) == false );

    // 대소문자 무시는 선택이고, 켜면 세 자리 어디서든 같게 동작한다.
    SW_EXPECT_TRUE( StringUtil::contains( "Levels/Dungeon_01.scene", "dungeon" ) == false );
    SW_EXPECT_TRUE( StringUtil::contains( "Levels/Dungeon_01.scene", "dungeon", TextCase::IgnoreCase ) );
    SW_EXPECT_TRUE( StringUtil::contains( "levels/DUNGEON.scene", "Dungeon", TextCase::IgnoreCase ) );
    SW_EXPECT_TRUE( StringUtil::startsWith( "Levels/Dungeon_01.scene", "levels", TextCase::IgnoreCase ) );
    SW_EXPECT_TRUE( StringUtil::endsWith( "Levels/Dungeon_01.SCENE", ".scene", TextCase::IgnoreCase ) );

    // 끝자리에 걸친 것도 찾는다 — 마지막 시작 위치를 빠뜨리기 쉬운 자리다.
    SW_EXPECT_TRUE( StringUtil::contains( "abcXYZ", "xyz", TextCase::IgnoreCase ) );
}

/**
 * @brief [StringTest] 정수 파서 셋(int32 · int64 · uint64)의 경계 — 부호 · 기수 접두사 · 최솟값 · 넘침 · 꼬리 글자
 * @details 셋이 같은 앞머리 처리(`splitIntegerToken`)를 쓰므로 그 규칙을 여기 못박는다. 최솟값은 절댓값이 최댓값 + 1 이라
 *          부호 없는 쪽으로 읽은 뒤 따로 다룬다 — 그 한 칸이 가장 틀리기 쉽다.
 */
SW_TEST_CASE( StringTest, IntegerParsersShareSignPrefixAndRangeRules )
{
    int32 value32{ 0 };
    SW_EXPECT_TRUE( sw::StringUtil::parseInt( " 42 ", value32 ) && value32 == 42 );
    SW_EXPECT_TRUE( sw::StringUtil::parseInt( "+7", value32 ) && value32 == 7 );
    SW_EXPECT_TRUE( sw::StringUtil::parseInt( "-2147483648", value32 ) && value32 == sw::MathUtil::kMinInt32 );
    SW_EXPECT_TRUE( sw::StringUtil::parseInt( "2147483647", value32 ) && value32 == sw::MathUtil::kMaxInt32 );
    SW_EXPECT_FALSE( sw::StringUtil::parseInt( "2147483648", value32 ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseInt( "-2147483649", value32 ) );
    SW_EXPECT_TRUE( sw::StringUtil::parseInt( "0x1F", value32, 0 ) && value32 == 31 );
    SW_EXPECT_TRUE( sw::StringUtil::parseInt( "1F", value32, 16 ) && value32 == 31 );
    SW_EXPECT_TRUE( sw::StringUtil::parseInt( "-0x10", value32, 16 ) && value32 == -16 );
    SW_EXPECT_TRUE( sw::StringUtil::parseInt( "017", value32, 0 ) && value32 == 17 ); // 기수 0 은 0x 만 본다 — 8 진 접두사는 없다
    SW_EXPECT_FALSE( sw::StringUtil::parseInt( "12a", value32 ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseInt( "-", value32 ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseInt( "", value32 ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseInt( "0x", value32, 16 ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseInt( "5", value32, 1 ) );

    int64 value64{ 0 };
    SW_EXPECT_TRUE( sw::StringUtil::parseInt64( "-9223372036854775808", value64 ) && value64 == sw::MathUtil::kMinInt64 );
    SW_EXPECT_TRUE( sw::StringUtil::parseInt64( "9223372036854775807", value64 ) && value64 == sw::MathUtil::kMaxInt64 );
    SW_EXPECT_FALSE( sw::StringUtil::parseInt64( "9223372036854775808", value64 ) );

    uint64 valueU64{ 0 };
    SW_EXPECT_TRUE( sw::StringUtil::parseUint64( "18446744073709551615", valueU64 ) && valueU64 == ~uint64{ 0 } );
    SW_EXPECT_TRUE( sw::StringUtil::parseUint64( "+0xff", valueU64, 0 ) && valueU64 == 255 );
    SW_EXPECT_FALSE( sw::StringUtil::parseUint64( "-1", valueU64 ) ); // 부호 없는 쪽은 `-` 를 받지 않는다
    SW_EXPECT_FALSE( sw::StringUtil::parseUint64( "18446744073709551616", valueU64 ) );
}

/**
 * @brief [StringTest] 엄격한 10 진 파서(`parseDecimalPrefix` · `parseDecimalDigits`) — 넘침 · 상한 · 부호 · 공백 · 남은 글자
 * @details 바깥 글 안의 숫자를 읽는 정본이다. 넘친 숫자를 감거나 앞자리만 읽지 않고 거절해야 하며, 실패하면 출력은 그대로다.
 */
SW_TEST_CASE( StringTest, DecimalParsersRejectOverflowSignAndTrailingText )
{
    uint64          value{ 7 };
    sw::string_view rest = "unchanged";
    SW_EXPECT_TRUE( sw::StringUtil::parseDecimalPrefix( "123:45", value, rest ) && value == 123 && rest == ":45" );
    SW_EXPECT_TRUE( sw::StringUtil::parseDecimalPrefix( "18446744073709551615", value, rest ) && value == ~uint64{ 0 } && rest.empty() );

    value = 7;
    rest  = "unchanged";
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalPrefix( "18446744073709551616/x", value, rest ) ); // 감지 않고 거절한다
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalPrefix( "", value, rest ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalPrefix( "x1", value, rest ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalPrefix( "+1", value, rest ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalPrefix( "-1", value, rest ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalPrefix( " 1", value, rest ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalPrefix( "1001", value, rest, 1000 ) ); // 상한은 숫자 열 전체 값에 건다
    SW_EXPECT_TRUE( value == 7 && rest == "unchanged" );

    SW_EXPECT_TRUE( sw::StringUtil::parseDecimalDigits( "65535", value, 65535 ) && value == 65535 );
    SW_EXPECT_TRUE( sw::StringUtil::parseDecimalDigits( "007", value ) && value == 7 );
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalDigits( "65536", value, 65535 ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalDigits( "12a", value ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalDigits( "12 ", value ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalDigits( "0x10", value ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalDigits( "", value ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseDecimalDigits( "99999999999999999999999", value ) );
}

/**
 * @brief [StringTest] 정수 목록 파서 — 구분자 · 부호 · 빈 글 · 깨진 토큰
 */
SW_TEST_CASE( StringTest, ParseIntListSplitsBySeparators )
{
    sw::vector<int32> list{ 9 };
    SW_EXPECT_TRUE( sw::StringUtil::parseIntList( " 1, -2\t3 ,,4 ", " ,\t", list ) );
    SW_EXPECT_TRUE( list.size() == 4 );
    SW_EXPECT_TRUE( list[0] == 1 && list[1] == -2 && list[2] == 3 && list[3] == 4 );

    SW_EXPECT_TRUE( sw::StringUtil::parseIntList( "5\n6\r\n7", " \n\r\t", list ) );
    SW_EXPECT_TRUE( list.size() == 3 );

    SW_EXPECT_TRUE( sw::StringUtil::parseIntList( "", " ", list ) ); // 빈 글은 빈 목록
    SW_EXPECT_TRUE( list.empty() );

    SW_EXPECT_FALSE( sw::StringUtil::parseIntList( "1 x 3", " ", list ) );
    SW_EXPECT_FALSE( sw::StringUtil::parseIntList( "1,2", " ", list ) ); // 쉼표가 구분자가 아니면 "1,2" 는 한 토큰이라 숫자가 아니다
}

/**
 * @brief [StringTest] 대소문자 변환과 비교의 utf16 판— utf8 판과 같은 뼈대(`mapEachChar` · `equalsView`)를 쓴다
 */
SW_TEST_CASE( StringTest, WideCaseMappingAndEqualsMatchNarrow )
{
    SW_EXPECT_TRUE( sw::StringUtil::toUpper( L"abcXyz09" ) == sw::wstring( L"ABCXYZ09" ) );
    SW_EXPECT_TRUE( sw::StringUtil::toLower( L"ABCxYZ09" ) == sw::wstring( L"abcxyz09" ) );
    SW_EXPECT_TRUE( sw::StringUtil::toUpper( static_cast<const utf16*>( nullptr ) ).empty() );
    SW_EXPECT_TRUE( sw::StringUtil::toLower( "" ).empty() );
    SW_EXPECT_TRUE( sw::StringUtil::toLower( sw::string_view( "ABCxYZ09" ).substr( 1, 4 ) ) == "bcxy" ); // 널로 끝나지 않는 조각
    SW_EXPECT_TRUE( sw::StringUtil::toLower( sw::string_view{} ).empty() );
    SW_EXPECT_TRUE( sw::StringUtil::equals( sw::wstring_view( L"Scene" ), sw::wstring_view( L"SCENE" ), TextCase::IgnoreCase ) );
    SW_EXPECT_FALSE( sw::StringUtil::equals( sw::wstring_view( L"Scene" ), sw::wstring_view( L"SCENE" ), TextCase::Exact ) );
    SW_EXPECT_FALSE( sw::StringUtil::equals( sw::wstring_view( L"Scene" ), sw::wstring_view( L"Scenes" ), TextCase::IgnoreCase ) );
}

/**
 * @brief [StringTest] 잘못된 UTF-8 은 U+FFFD 로 바뀌고, 그 뒤의 글자를 삼키지 않는다.
 * @details `utf8ToUTF16` 이 검증 없이 비트만 이어 붙이면 선두가 될 수 없는 바이트가 U+0000 이 되어 Win32 경로 API 에서 문자열이
 *          거기서 끊기고, 연속 바이트를 확인하지 않으면 잘린 시퀀스 뒤의 ASCII(`/` · `.`)를 삼킨다.
 */
SW_TEST_CASE( StringTest, UTF8ToUTF16ReplacesInvalidBytesWithoutSwallowing )
{
    SW_EXPECT_LOG( "StringUtil.InvalidUTF8" ); // 변환마다 나는 경고가 이 테스트가 보려는 동작이다
    // 선두가 될 수 없는 바이트 → U+FFFD, 뒤의 ASCII 는 그대로
    const sw::wstring stray = sw::StringUtil::utf8ToUTF16( "\x80"
                                                           "abc" );
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( stray.size() ) );
    SW_EXPECT_TRUE( stray[0] == 0xFFFD );
    SW_EXPECT_TRUE( stray[1] == L'a' && stray[2] == L'b' && stray[3] == L'c' );

    // 두 바이트 시퀀스가 ASCII 에서 끊겼다 → U+FFFD 하나 + 'A'(삼키지 않는다)
    const sw::wstring cut = sw::StringUtil::utf8ToUTF16( "\xC3"
                                                         "A/" );
    SW_REQUIRE_EQUAL( 3u, static_cast<uint32>( cut.size() ) );
    SW_EXPECT_TRUE( cut[0] == 0xFFFD );
    SW_EXPECT_TRUE( cut[1] == L'A' && cut[2] == L'/' );

    // 문자열 끝에서 잘렸다
    const sw::wstring tail = sw::StringUtil::utf8ToUTF16( "a"
                                                          "\xEA\xB0" );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( tail.size() ) );
    SW_EXPECT_TRUE( tail[0] == L'a' && tail[1] == 0xFFFD );

    // 과잉 인코딩('/' 를 두 바이트로) · 서로게이트 구간 → U+FFFD 한 글자
    const sw::wstring overlong = sw::StringUtil::utf8ToUTF16( "\xC0\xAF" );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( overlong.size() ) );
    SW_EXPECT_TRUE( overlong[0] == 0xFFFD );
    const sw::wstring surrogate = sw::StringUtil::utf8ToUTF16( "\xED\xA0\x80" );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( surrogate.size() ) );
    SW_EXPECT_TRUE( surrogate[0] == 0xFFFD );

    // 올바른 입력은 그대로
    const sw::wstring hangul = sw::StringUtil::utf8ToUTF16( "가/" );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( hangul.size() ) );
    SW_EXPECT_TRUE( hangul[0] == 0xAC00 && hangul[1] == L'/' );
}

namespace
{
    enum class SignedCodeInternal : int32
    {
        Negative = -1,
        Positive = 3
    };

    /** @brief 받은 로그 줄 수만 세는 백엔드입니다 — 넘침을 실패로 돌려주는 연산이 경고를 남기지 않는지 본다. */
    class CountingLogBackend final : public sw::ILogBackend
    {
    public:
        uint32     _writeCount{ 0 };
        sw::string _folderPath;
        void       initialize() override {}
        void       shutdown() override {}

        void writeEvent( const sw::LogEvent& /*event*/ ) override { ++_writeCount; }

        sw::Subscription registerLogWrittenListener( const sw::LogWrittenDelegate& listener ) override
        {
            (void)listener;
            return sw::Subscription{}; // 줄을 모으기만 하는 백엔드라 리스너를 받지 않는다
        }
        sw::string_view getLogFolderPath() override { return _folderPath; }
        sw::string      getLogFilePath() override { return sw::string{}; }
    };
} // namespace

/**
 * @brief [StringTest] 0 채움은 부호 뒤에 붙고, 부호 있는 열거형은 음수로 찍히고, 버퍼 끝에서는 UTF-8 글자 경계에서 자른다.
 * @details 틀리면 "%05d" 로 -42 가 "00-42", 열거형 -1 이 18446744073709551615 가 되고, 버퍼 끝에 걸친 한글 한 글자가 깨진 바이트로 남는다.
 */
SW_TEST_CASE( StringTest, FormatSignPaddingSignedEnumAndUTF8Truncation )
{
    sw::fixed_string<sw::constant::buffer::kMax64> text;
    text.assignFormat( "%05d", -42 );
    SW_EXPECT_EQUAL( sw::string_view( "-0042" ), sw::string_view( text.c_str() ) );

    text.assignFormat( "%#", SignedCodeInternal::Negative );
    SW_EXPECT_EQUAL( sw::string_view( "-1" ), sw::string_view( text.c_str() ) );

    // 버퍼 5 바이트(글자 4 바이트 + 종료) 에 "가나"(6 바이트) — "가" 3 바이트만 남아야 한다.
    utf8 arrSmall[5]{};
    SW_EXPECT_TRUE( sw::formatInto( arrSmall, 5, "%#", "가나" ).isTruncated() );
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( arrSmall ) );
    SW_EXPECT_EQUAL( sw::string_view( "가" ), sw::string_view( arrSmall ) );
}

/**
 * @brief [StringTest] `fixed_string` 은 `data()` 로 직접 쓴 뒤에도 복사가 맞고, 자기 자신을 끼워 넣어도 맞다. `StringBuilder` 는 자기 내용을 이어 붙여도 맞다.
 */
SW_TEST_CASE( StringTest, FixedStringAndBuilderSelfReference )
{
    sw::fixed_string<sw::constant::buffer::kMax64> source;
    sw::Memory::copy( source.data(), "hello", 6 ); // ImGui 입력칸처럼 버퍼에 직접 쓴다
    sw::fixed_string<sw::constant::buffer::kMax64> target{ "world" };
    target                                                = source;
    SW_EXPECT_EQUAL( sw::string_view( "hello" ), sw::string_view( target.c_str() ) );
    const sw::fixed_string<sw::constant::buffer::kMax64> copied( source );
    SW_EXPECT_EQUAL( sw::string_view( "hello" ), sw::string_view( copied.c_str() ) );

    sw::fixed_string<sw::constant::buffer::kMax64> selfInsert{ "abc" };
    selfInsert.insert( 1, selfInsert.c_str() );
    SW_EXPECT_EQUAL( sw::string_view( "aabcbc" ), sw::string_view( selfInsert.c_str() ) );

    sw::StringBuilder<sw::constant::buffer::kMax16> builder;
    builder.append( "0123456789" );
    for ( uint32 repeat = 0; repeat < 4; ++repeat )
    {
        builder.append( builder.view() );
    }
    SW_EXPECT_EQUAL( 160u, static_cast<uint32>( builder.view().size() ) );
    SW_EXPECT_TRUE( builder.view().substr( 150 ) == "0123456789" );
}

/**
 * @brief [StringTest] 부동소수 파서는 유한한 수만, 부호는 하나만 받는다
 * @details 앞의 `+` 를 떼고 `from_chars` 에 넘기면 `"+-5"` 가 -5 가 되고(`parseInt` 는 거절한다), "nan" · "inf" 를 받으면 설정 ·
 *          에셋의 그 글자가 트랜스폼 · 물리 값으로 조용히 흘러든다(NaN 은 비교마다 거짓이라 범위 검사도 지나간다).
 */
SW_TEST_CASE( StringTest, FloatParsersAcceptOnlyFiniteNumbersWithOneSign )
{
    float32 value32{ 0.0f };
    float64 value64{ 0.0 };
    SW_EXPECT_TRUE( sw::StringUtil::parseFloat( " 1.5 ", value32 ) && value32 == 1.5f );
    SW_EXPECT_TRUE( sw::StringUtil::parseFloat( "+2.25", value32 ) && value32 == 2.25f );
    SW_EXPECT_TRUE( sw::StringUtil::parseFloat( "-0.5", value32 ) && value32 == -0.5f );
    SW_EXPECT_TRUE( sw::StringUtil::parseDouble( "1e-3", value64 ) && value64 == 1e-3 );

    for ( const utf8* pBad : { "+-5", "++5", "+", "nan", "NaN", "inf", "-inf", "+inf", "infinity", "1e400", "0.5f", "" } )
    {
        SW_EXPECT_FALSE_MSG( sw::StringUtil::parseFloat( pBad, value32 ), pBad );
        SW_EXPECT_FALSE_MSG( sw::StringUtil::parseDouble( pBad, value64 ), pBad );
    }
}

/**
 * @brief [StringTest] 잘못된 UTF-8 바이트만 백슬래시 + `xNN` 으로 바뀌고 올바른 글자(한글 포함)는 그대로다 — 로그 한 줄이 통째로 깨지지 않는다
 * @details 한 바이트만 틀려도 줄 전체를 로캘 변환하면 C 로캘이라 Windows 에서는 한글까지 깨지고 glibc 에서는 줄이 빈다.
 */
SW_TEST_CASE( StringTest, EscapeInvalidUTF8KeepsValidText )
{
    const sw::string mixed = sw::StringUtil::escapeInvalidUTF8( "\xED\x95\x9C\xEA\xB8\x80 \xFF ok \xC3" ); // "한글 <FF> ok <잘린 2바이트>"
    SW_EXPECT_EQUAL( sw::string_view( "\xED\x95\x9C\xEA\xB8\x80 \\xFF ok \\xC3" ), sw::string_view( mixed.c_str() ) );
    SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( mixed.c_str() ) );

    SW_EXPECT_EQUAL( sw::string_view( "plain ascii" ), sw::string_view( sw::StringUtil::escapeInvalidUTF8( "plain ascii" ).c_str() ) );
    SW_EXPECT_EQUAL( sw::string_view( "\\xC0\\xAF" ), sw::string_view( sw::StringUtil::escapeInvalidUTF8( "\xC0\xAF" ).c_str() ) );          // overlong '/'
    SW_EXPECT_EQUAL( sw::string_view( "\\xED\\xA0\\x80" ), sw::string_view( sw::StringUtil::escapeInvalidUTF8( "\xED\xA0\x80" ).c_str() ) ); // 서로게이트
}

/**
 * @brief [StringTest] 바이트 오프셋 → 줄 · 열(1 부터, 열은 UTF-8 글자 수)
 */
SW_TEST_CASE( StringTest, LineAndColumnCountCharactersNotBytes )
{
    uint32 line   = 0;
    uint32 column = 0;
    sw::StringUtil::getLineAndColumn( "ab\ncd", 0, line, column );
    SW_EXPECT_TRUE( line == 1 && column == 1 );
    sw::StringUtil::getLineAndColumn( "ab\ncd", 4, line, column ); // 'd'
    SW_EXPECT_TRUE( line == 2 && column == 2 );
    sw::StringUtil::getLineAndColumn( "\xED\x95\x9C\xEA\xB8\x80x", 6, line, column ); // "한글" 뒤의 x — 6 바이트 뒤지만 3 번째 글자
    SW_EXPECT_TRUE( line == 1 && column == 3 );
    sw::StringUtil::getLineAndColumn( "ab", 99, line, column ); // 글 밖이면 끝 자리
    SW_EXPECT_TRUE( line == 1 && column == 3 );
}

/**
 * @brief [StringTest] 잘라 담는 대입 · 붙이기(`assignTruncated` · `appendTruncated`)는 글자 한가운데가 아니라 그 글자의 앞에서 자른다
 * @details 바이트 수로만 자르면 긴 한글 이름의 끝 글자가 반 토막(잘못된 UTF-8)으로 남아 에디터가 `?` 로 그린다. 용량마다 잘리는 바이트가 달라 셋을 본다.
 */
SW_TEST_CASE( StringTest, FixedStringTruncatesOnCharacterBoundary )
{
    const sw::string_view longKorean( "ab\xED\x95\x9C\xEA\xB8\x80\xED\x95\x9C\xEA\xB8\x80" ); // "ab한글한글" = 14 바이트

    sw::fixed_string<8>  assigned8;
    sw::fixed_string<9>  assigned9;
    sw::fixed_string<10> assigned10;
    sw::fixed_string<9>  appended( "x" );
    assigned8.assignTruncated( longKorean );
    assigned9.assignTruncated( longKorean );
    assigned10.assignTruncated( longKorean );
    appended.appendTruncated( longKorean );

    const sw::string_view arrText[]     = { assigned8.view(), assigned9.view(), assigned10.view(), appended.view() };
    const size_t          arrCapacity[] = { 8, 9, 10, 9 };
    for ( size_t index = 0; index < 4; ++index )
    {
        SW_EXPECT_TRUE( arrText[index].size() <= arrCapacity[index] );
        SW_EXPECT_TRUE( sw::StringUtil::isValidUTF8( sw::string( arrText[index] ).c_str() ) );
        SW_EXPECT_TRUE( sw::StringUtil::endsWith( arrText[index], FormatString::kEllipsis ) );
    }
    SW_EXPECT_TRUE( sw::StringUtil::startsWith( appended.view(), "x" ) );

    // 들어맞는 글은 그대로다.
    const sw::fixed_string<6> exact( "ab\xED\x95\x9C" );
    SW_EXPECT_EQUAL( sw::string_view( "ab\xED\x95\x9C" ), sw::string_view( exact.c_str() ) );
}

/**
 * @brief [StringTest] fixed_string 에 자기 버퍼 안쪽(포인터 · 뷰)을 대입해도 맞게 옮긴다
 * @details 시작 주소가 같은 자기 대입만 거르면 `s = s.c_str() + 2` 는 겹친 memcpy(정의되지 않은 동작)가 된다. Windows 의 memcpy 는 우연히 맞게 옮겨
 *          이 테스트는 여기서 늘 통과한다 — 겹침은 리눅스 ASan CI(`memcpy-param-overlap`)가 잡는다.
 */
SW_TEST_CASE( StringTest, FixedStringAssignFromItsOwnInterior )
{
    sw::fixed_string<sw::constant::buffer::kMax32> text{ "abcdef" };
    text                                                = text.c_str() + 2;
    SW_EXPECT_EQUAL( sw::string_view( "cdef" ), sw::string_view( text.c_str() ) );

    text = sw::string_view( text.c_str() + 1, 2 );
    SW_EXPECT_EQUAL( sw::string_view( "de" ), sw::string_view( text.c_str() ) );
}

/**
 * @brief [StringTest] fixed_string 은 배열 하나뿐이다 — `sizeof` 는 `(N + 1)` 문자를 정렬로 올린 값이고 비트 복사로 옮길 수 있다
 * @details 길이 캐시 필드가 있으면 `fixed_string<15>` 가 16 이 아니라 20 바이트가 되고, const `size()` 가 그 필드를 써 두 스레드의 읽기가 레이스가 된다.
 */
SW_TEST_CASE( StringTest, FixedStringSizeIsTheArrayOnly )
{
    static_assert( sizeof( sw::fixed_string<15> ) == 16, "fixed_string<15> holds 16 bytes" );
    static_assert( sizeof( sw::fixed_string<31> ) == 32, "fixed_string<31> holds 32 bytes" );
    static_assert( sizeof( sw::fixed_string<63> ) == 64, "fixed_string<63> holds 64 bytes" );
    static_assert( sizeof( sw::fixed_wstring<15> ) == 16 * sizeof( utf16 ), "fixed_wstring<15> holds 16 units" );
    static_assert( std::is_trivially_copyable_v<sw::fixed_string<15>>, "fixed_string copies as bytes" );

    SW_EXPECT_EQUAL( 16u, static_cast<uint32>( sizeof( sw::fixed_string<15> ) ) );
}

/**
 * @brief [StringTest] data() 로 널 없이 · 널과 함께 · 줄인 뒤 더 짧게 써도 size() 가 맞다
 * @details 바깥(ImGui · formatInto · Win32)은 API 를 모르고 `data()` 에 `max_size()` 자까지 쓴다. 길이를 정하는 연산(clear · 대입 · erase ·
 *          pop_back)이 새 끝 뒤를 0 으로 채우지 않으면 줄인 뒤 짧게 쓴 글 뒤에 옛 글자가 붙어 길이가 틀린다.
 */
SW_TEST_CASE( StringTest, FixedStringSizeAfterWritingThroughData )
{
    sw::fixed_string<8> text;

    // 널 없이 N 자 — 끝 칸(_arrData[N])은 늘 널이다.
    sw::Memory::copy( text.data(), "abcdefgh", 8 );
    SW_EXPECT_EQUAL( 8u, text.size() );
    SW_EXPECT_EQUAL( sw::string_view( "abcdefgh" ), sw::string_view( text.c_str() ) );

    // 널과 함께 짧게.
    sw::Memory::copy( text.data(), "abc", 4 );
    SW_EXPECT_EQUAL( 3u, text.size() );
    SW_EXPECT_EQUAL( sw::string_view( "abc" ), sw::string_view( text.c_str() ) );

    // clear 뒤 널 없이 짧게.
    text = "abcdefgh";
    text.clear();
    sw::Memory::copy( text.data(), "xyz", 3 );
    SW_EXPECT_EQUAL( 3u, text.size() );
    SW_EXPECT_EQUAL( sw::string_view( "xyz" ), sw::string_view( text.c_str() ) );

    // 짧은 대입(C 문자열 · 뷰 · 다른 용량) 뒤 널 없이 쓴다.
    text = "abcdefgh";
    text = "ab";
    sw::Memory::copy( text.data(), "pqr", 3 );
    SW_EXPECT_EQUAL( 3u, text.size() );

    text = "abcdefgh";
    text = sw::string_view( "ab" );
    sw::Memory::copy( text.data(), "pqrs", 4 );
    SW_EXPECT_EQUAL( 4u, text.size() );

    text                              = "abcdefgh";
    const sw::fixed_string<4> shorter{ "wx" }; // 다른 용량에서 대입
    text                              = shorter;
    sw::Memory::copy( text.data(), "12345", 5 );
    SW_EXPECT_EQUAL( 5u, text.size() );

    // erase(끝까지 · 가운데) 뒤.
    text = "abcdefgh";
    text.erase( 2 );
    sw::Memory::copy( text.data(), "1234", 4 );
    SW_EXPECT_EQUAL( 4u, text.size() );

    text = "abcdefgh";
    text.erase( 1, 3 ); // "aefgh"
    SW_EXPECT_EQUAL( sw::string_view( "aefgh" ), sw::string_view( text.c_str() ) );
    sw::Memory::copy( text.data(), "123456", 6 );
    SW_EXPECT_EQUAL( 6u, text.size() );

    // pop_back 뒤.
    text = "abcd";
    text.pop_back();
    sw::Memory::copy( text.data(), "1234", 4 );
    SW_EXPECT_EQUAL( 4u, text.size() );

    // 길이를 정하는 연산 뒤 꼬리는 모두 0 이다.
    text = "abcdefgh";
    text = "a";
    for ( uint32 index = 1; index <= text.max_size(); ++index )
    {
        SW_EXPECT_EQUAL( '\0', std::as_const( text ).data()[index] );
    }
}

/**
 * @brief [StringTest] 두 스레드가 같은 const fixed_string 의 size() 를 동시에 불러도 맞는 값을 읽는다
 * @details const `size()` 는 아무것도 쓰지 않는다. 길이 캐시를 `mutable` 로 쓰면 읽기끼리 데이터 레이스다 — 리눅스 TSan CI(`CI-Debug-TSAN`)가
 *          이 케이스에서 그것을 잡는다(Windows Debug 의 경합 검출기는 맨 배열 접근을 보지 않는다).
 */
SW_TEST_CASE( StringTest, FixedStringConcurrentSizeReadsWriteNothing )
{
    const sw::fixed_string<64> shared( "concurrent readers" );
    constexpr uint32           kReadCount = 20000;

    uint32     arrMismatch[2] = { 0, 0 };
    sw::thread first( ThreadTestAccess::getKey(), "TestWorker", [&shared, &arrMismatch]()
    {
        for ( uint32 index = 0; index < kReadCount; ++index )
        {
            arrMismatch[0] += ( shared.size() == 18u ) ? 0u : 1u;
        }
    } );
    sw::thread second( ThreadTestAccess::getKey(), "TestWorker", [&shared, &arrMismatch]()
    {
        for ( uint32 index = 0; index < kReadCount; ++index )
        {
            arrMismatch[1] += ( shared.view().size() == 18u ) ? 0u : 1u;
        }
    } );
    first.join();
    second.join();

    SW_EXPECT_EQUAL( 0u, arrMismatch[0] );
    SW_EXPECT_EQUAL( 0u, arrMismatch[1] );
}

/**
 * @brief [StringTest] try_assign · try_append 는 넘치면 바꾸지 않고 false 를 돌려주며 경고하지 않는다
 */
SW_TEST_CASE( StringTest, FixedStringTryAssignAndAppend )
{
    CountingLogBackend sink;
    {
        const sw::test::ScopedGlobalLogBackend swappedBackend{ sink };

        sw::fixed_string<5> text;
        SW_EXPECT_TRUE( text.try_assign( "abc" ) );
        SW_EXPECT_EQUAL( sw::string_view( "abc" ), sw::string_view( text.c_str() ) );
        SW_EXPECT_FALSE( text.try_assign( "abcdef" ) );
        SW_EXPECT_EQUAL( sw::string_view( "abc" ), sw::string_view( text.c_str() ) );
        SW_EXPECT_TRUE( text.try_append( "de" ) );
        SW_EXPECT_EQUAL( sw::string_view( "abcde" ), sw::string_view( text.c_str() ) );
        SW_EXPECT_FALSE( text.try_append( "f" ) );
        SW_EXPECT_EQUAL( sw::string_view( "abcde" ), sw::string_view( text.c_str() ) );

        // 짧게 대입하면 꼬리가 0 이 된다.
        SW_EXPECT_TRUE( text.try_assign( sw::string_view( "xy" ) ) );
        SW_EXPECT_EQUAL( 2u, text.size() );
        sw::Memory::copy( text.data(), "123", 3 );
        SW_EXPECT_EQUAL( 3u, text.size() );

        // nullptr 는 빈 글이다. 자기 버퍼 안쪽도 맞게 옮긴다.
        SW_EXPECT_TRUE( text.try_assign( static_cast<const utf8*>( nullptr ) ) );
        SW_EXPECT_TRUE( text.empty() );
        SW_EXPECT_TRUE( text.try_assign( "abcde" ) );
        SW_EXPECT_TRUE( text.try_assign( text.c_str() + 2 ) );
        SW_EXPECT_EQUAL( sw::string_view( "cde" ), sw::string_view( text.c_str() ) );
        SW_EXPECT_TRUE( text.try_append( text.view() ) == false );
        SW_EXPECT_EQUAL( sw::string_view( "cde" ), sw::string_view( text.c_str() ) );
    }
    SW_EXPECT_EQUAL( 0u, sink._writeCount );
}

/**
 * @brief [StringTest] decodeUTF8 · appendUTF8 는 글자 단위로 왕복하고, 잘못된 바이트는 U+FFFD 로 읽고도 앞으로 나아간다
 * @details 의사 로컬라이제이션 · 메시지 포맷이 글자 단위로 글을 바꾼다 — 바이트 단위로 바꾸면 한글 · 이모지가 깨진다.
 */
SW_TEST_CASE( StringTest, UTF8DecodeAndAppendRoundTrip )
{
    const sw::string_view kText = "a\xC3\xA9\xEA\xB0\x80\xF0\x9F\x9A\x80"; // a é 가 🚀
    size_t                offset{ 0 };
    SW_EXPECT_EQUAL( uint32( 'a' ), sw::StringUtil::decodeUTF8( kText, offset ) );
    SW_EXPECT_EQUAL( uint32( 0xE9 ), sw::StringUtil::decodeUTF8( kText, offset ) );
    SW_EXPECT_EQUAL( uint32( 0xAC00 ), sw::StringUtil::decodeUTF8( kText, offset ) );
    SW_EXPECT_EQUAL( uint32( 0x1F680 ), sw::StringUtil::decodeUTF8( kText, offset ) );
    SW_EXPECT_EQUAL( kText.size(), offset );
    SW_EXPECT_EQUAL( uint32( 0 ), sw::StringUtil::decodeUTF8( kText, offset ) );

    sw::string rebuilt;
    for ( const uint32 codepoint : { uint32( 'a' ), uint32( 0xE9 ), uint32( 0xAC00 ), uint32( 0x1F680 ) } )
    {
        sw::StringUtil::appendUTF8( rebuilt, codepoint );
    }
    SW_EXPECT_TRUE( rebuilt == kText );

    const sw::string_view kBroken = "\xC2x";
    size_t                brokenOffset{ 0 };
    SW_EXPECT_EQUAL( uint32( 0xFFFD ), sw::StringUtil::decodeUTF8( kBroken, brokenOffset ) );
    SW_EXPECT_TRUE( brokenOffset >= 1u );
    SW_EXPECT_EQUAL( uint32( 'x' ), sw::StringUtil::decodeUTF8( kBroken, brokenOffset ) );

    // 글자 수는 디코더와 같은 규칙으로 센다 — 바이트 수가 아니고, 잘린 시퀀스는 한 글자다
    SW_EXPECT_EQUAL( uint32( 4 ), sw::StringUtil::countCodepoints( kText ) );
    SW_EXPECT_EQUAL( uint32( 2 ), sw::StringUtil::countCodepoints( kBroken ) );
    SW_EXPECT_EQUAL( uint32( 0 ), sw::StringUtil::countCodepoints( "" ) );
}

/**
 * @brief [StringTest] 불리언 글은 한 표(`tryParseBool`)로 읽고, 읽지 못하면 실패를 알리며 값은 그대로다
 * @details 설정 · 텔레메트리 동의 · 개발 명령이 저마다 `== "true"` · `"on"` · `"1"` 을 비교해 같은 값이 길마다 다르게 읽혔다. 철자 표는 `tryParseBool` 하나다.
 */
SW_TEST_CASE( StringTest, BoolTextIsReadByOneTable )
{
    const utf8* const arrTrue[]    = { "true", "TRUE", "True", "1", "yes", "Yes", "on", "ON", "  true  " };
    const utf8* const arrFalse[]   = { "false", "FALSE", "0", "no", "No", "off", "OFF", " 0 " };
    const utf8* const arrUnknown[] = { "", "ture", "2", "-1", "y", "n", "enabled", "truex" };
    for ( const utf8* pText : arrTrue )
    {
        bool bValue{ false };
        SW_EXPECT_TRUE_MSG( sw::StringUtil::tryParseBool( pText, bValue ) && bValue, pText );
    }
    for ( const utf8* pText : arrFalse )
    {
        bool bValue{ true };
        SW_EXPECT_TRUE_MSG( sw::StringUtil::tryParseBool( pText, bValue ) && bValue == false, pText );
    }
    for ( const utf8* pText : arrUnknown )
    {
        bool bValue{ true };
        SW_EXPECT_FALSE_MSG( sw::StringUtil::tryParseBool( pText, bValue ), pText );
        SW_EXPECT_TRUE_MSG( bValue, pText ); // 읽지 못하면 값은 그대로
    }
}

/**
 * @brief [StringTest] `키=값` 은 첫 구분자에서 나누고 앞뒤 공백을 자르며, 구분자가 없거나 키가 비면 거절하고 출력은 그대로다
 * @details 호출부마다 `find( '=' )` 를 손으로 쓰면 빈 키(`=1`)를 받는 곳과 거절하는 곳이 갈렸다.
 */
SW_TEST_CASE( StringTest, KeyValueSplitsAtTheFirstSeparator )
{
    sw::string_view key{ "unchanged" };
    sw::string_view value{ "unchanged" };
    SW_EXPECT_TRUE( sw::StringUtil::trySplitKeyValue( "  name = a=b  ", key, value ) );
    SW_EXPECT_TRUE( key == "name" );
    SW_EXPECT_TRUE( value == "a=b" );
    SW_EXPECT_TRUE( sw::StringUtil::trySplitKeyValue( "flag=", key, value ) );
    SW_EXPECT_TRUE( key == "flag" && value.empty() );
    SW_EXPECT_TRUE( sw::StringUtil::trySplitKeyValue( "Host: example.com", key, value, ':' ) );
    SW_EXPECT_TRUE( key == "Host" && value == "example.com" );

    key   = "unchanged";
    value = "unchanged";
    SW_EXPECT_FALSE( sw::StringUtil::trySplitKeyValue( "noSeparator", key, value ) );
    SW_EXPECT_FALSE( sw::StringUtil::trySplitKeyValue( " = 1", key, value ) );
    SW_EXPECT_FALSE( sw::StringUtil::trySplitKeyValue( "", key, value ) );
    SW_EXPECT_TRUE( key == "unchanged" && value == "unchanged" );
}

// 작은 버퍼에 한글이 경계에 걸리면 포맷이 글자 시작까지 물러나 끝까지 채우지 않는다 — 그것을 "다 들어갔다" 로 보면 뒤가 잘린 채 끝났다(감사 C-10).
// 접두 길이를 바꿔 경계가 글자 안 여러 자리에 오게 한다.
SW_TEST_CASE( StringTest, AppendFormatGrowsAcrossUTF8Boundary )
{
    const sw::string_view text = "a가나다라마바"; // 19 바이트 — StringBuilder<16> 의 경계가 글자 안에 걸린다
    for ( const sw::string_view prefix : { sw::string_view{ "" }, sw::string_view{ "a" }, sw::string_view{ "ab" } } )
    {
        sw::StringBuilder<16> builder;
        builder.appendFormat( "%#%#", prefix, text );
        sw::string expected( prefix );
        expected += text;
        SW_EXPECT_TRUE( builder.view() == expected );
    }
}

/**
 * @brief [StringTest] sw::string 의 짧은 글 ↔ 힙 경계 — 용량 23(utf8) · 11(64 비트 utf16 두 바이트)에서 한 글자씩 넘나들어도 글 · 널 문자가 맞고, 짧은 글은 할당하지 않는다
 * @details 마지막 칸은 짧은 글의 남은 칸 수다. 꽉 찬 짧은 글은 그 칸(0)이 곧 널 문자다.
 */
SW_TEST_CASE( StringTest, SmallBufferBoundary )
{
    const size_t smallCapacity = sw::string{}.capacity();
    if constexpr ( sw::kUsesStdContainers == false )
    {
        SW_EXPECT_EQUAL( sizeof( void* ) * 3 - 1, smallCapacity );
        SW_EXPECT_EQUAL( sizeof( void* ) * 3 / sizeof( utf16 ) - 1, sw::wstring{}.capacity() );
        SW_EXPECT_TRUE( sw::is_bitwise_relocatable_v<sw::string> );
    }

    sw::string grown;
    for ( size_t length = 0; length < smallCapacity * 3; ++length )
    {
        const sw::string filled( length, 'q' );
        SW_EXPECT_EQUAL( length, filled.size() );
        SW_EXPECT_EQUAL( '\0', filled.c_str()[length] );
        SW_EXPECT_TRUE( grown == filled );
        SW_EXPECT_EQUAL( '\0', grown.c_str()[grown.size()] );
        SW_EXPECT_TRUE( filled.capacity() >= length );

        const sw::string copied = filled;
        sw::string       moved  = copied;
        const sw::string taken  = std::move( moved );
        SW_EXPECT_TRUE( copied == filled && taken == filled );
        SW_EXPECT_TRUE( moved.empty() );
        grown.push_back( 'q' );
    }
    while ( grown.empty() == false )
    {
        grown.pop_back();
        SW_EXPECT_EQUAL( '\0', grown.c_str()[grown.size()] );
    }
    SW_EXPECT_TRUE( grown.capacity() > smallCapacity );
    grown.assign( "short" );
    grown.shrink_to_fit();
    SW_EXPECT_EQUAL( smallCapacity, grown.capacity() );
    SW_EXPECT_TRUE( grown == "short" );

    uint64 allocationCount = 0;
    {
        const sw::test::ScopedAllocationCount counter;
        const sw::string                      full( smallCapacity, 'x' );
        sw::string                            copied = full;
        copied.erase( 3, 4 );
        copied.insert( 0, "abcd" );
        SW_EXPECT_EQUAL( smallCapacity, copied.size() );
        allocationCount = counter.getCount();
    }
    if constexpr ( sw::test::ScopedAllocationCount::kCountsAreActive )
        SW_EXPECT_EQUAL( uint64{ 0 }, allocationCount );
}

/**
 * @brief [StringTest] 자기 글의 일부를 넣어도(대입 · append · insert · replace) 원본이 키우기 · 밀기에 덮이지 않는다 — 짧은 글과 힙 글, 자리가 남을 때와 다시 잡을 때 모두
 */
SW_TEST_CASE( StringTest, SelfAliasedEditsKeepTheSource )
{
    const sw::string arrBase[] = { sw::string( "abcdef" ), sw::string( "abcdefghijklmnopqrstuvwxyz0123456789" ) };
    for ( const sw::string& base : arrBase )
    {
        for ( const size_t extra : { size_t( 0 ), size_t( 64 ) } )
        {
            sw::string same = base;
            same.reserve( base.size() + extra );
            sw::string& alias = same;
            same              = alias;
            SW_EXPECT_TRUE( same == base );
            same.assign( same.data() + 2, 3 );
            SW_EXPECT_TRUE( same == "cde" );

            sw::string appended = base;
            appended.reserve( base.size() + extra );
            appended.append( appended );
            SW_EXPECT_EQUAL( base.size() * 2, appended.size() );
            SW_EXPECT_TRUE( appended.substr( 0, base.size() ) == base && appended.substr( base.size() ) == base );

            sw::string inserted = base;
            inserted.reserve( base.size() + extra );
            inserted.insert( 1, inserted.data(), 4 ); // 밀리는 구간과 겹친다
            SW_EXPECT_TRUE( inserted.substr( 0, 6 ) == "aabcdb" );
            SW_EXPECT_TRUE( inserted.substr( 5 ) == base.substr( 1 ) );

            sw::string replaced = base;
            replaced.reserve( base.size() + extra );
            replaced.replace( 0, 2, sw::string_view( replaced ).substr( 1, 4 ) );
            SW_EXPECT_TRUE( replaced.substr( 0, 4 ) == "bcde" );
            SW_EXPECT_TRUE( replaced.substr( 4 ) == base.substr( 2 ) );
        }
    }
    sw::string swapped = arrBase[0];
    sw::string other   = arrBase[1];
    swapped.swap( other );
    swapped.swap( swapped );
    SW_EXPECT_TRUE( swapped == arrBase[1] && other == arrBase[0] );
}

/**
 * @brief [StringTest] 바꾸기 · 지우기 · 반복자 입구 · 비교가 std::string 과 같은 결과를 낸다 — 리터럴 0 위치(널 포인터 상수)도 위치 오버로드로 간다
 */
SW_TEST_CASE( StringTest, EditsMatchTheStandardString )
{
    sw::string  text( "0123456789" );
    std::string expected( "0123456789" );
    const auto  matches = [&text, &expected]
    { return sw::string_view( text ) == sw::string_view( expected.data(), expected.size() ); };

    text.insert( 0, 2, '-' );
    expected.insert( 0, 2, '-' );
    SW_EXPECT_TRUE( matches() );
    text.insert( 0, "head:" );
    expected.insert( 0, "head:" );
    SW_EXPECT_TRUE( matches() );
    text.erase( 0, 3 );
    expected.erase( 0, 3 );
    SW_EXPECT_TRUE( matches() );
    text.replace( 2, 4, "a much longer piece than before" );
    expected.replace( 2, 4, "a much longer piece than before" );
    SW_EXPECT_TRUE( matches() );
    text.replace( 1, sw::string::npos, 3, '#' );
    expected.replace( 1, std::string::npos, 3, '#' );
    SW_EXPECT_TRUE( matches() );
    SW_EXPECT_EQUAL( '!', *text.insert( text.begin() + 1, '!' ) );
    expected.insert( expected.begin() + 1, '!' );
    SW_EXPECT_TRUE( matches() );
    text.erase( std::remove( text.begin(), text.end(), '#' ), text.end() );
    expected.erase( std::remove( expected.begin(), expected.end(), '#' ), expected.end() );
    SW_EXPECT_TRUE( matches() );
    text.resize( 40, 'z' );
    expected.resize( 40, 'z' );
    SW_EXPECT_TRUE( matches() );
    text.resize( 2 );
    expected.resize( 2 );
    SW_EXPECT_TRUE( matches() );

    // 입력 반복자(한 번만 도는 것)와 글자가 아닌 원소 구간
    std::istringstream stream( "streamed" );
    text.assign( std::istreambuf_iterator<utf8>( stream ), std::istreambuf_iterator<utf8>() );
    SW_EXPECT_TRUE( text == "streamed" );
    const vector<uint8> listByte{ 'b', 'y', 't', 'e' };
    text.insert( text.begin() + 2, listByte.begin(), listByte.end() );
    SW_EXPECT_TRUE( text == "stbytereamed" );

    SW_EXPECT_TRUE( "abc" == sw::string( "abc" ) && sw::string_view( "abc" ) == sw::string( "abc" ) && sw::string( "abc" ) == sw::string_view( "abc" ) );
    SW_EXPECT_TRUE( "abb" < sw::string( "abc" ) && sw::string( "abc" ) < sw::string_view( "abd" ) && sw::string( "ab" ) < sw::string( "abc" ) );
    SW_EXPECT_TRUE( sw::string( "a\0b", 3 ) != sw::string( "a" ) );
    SW_EXPECT_EQUAL( size_t( 3 ), sw::string( "a/b/c" ).rfind( '/' ) );
    SW_EXPECT_TRUE( sw::string( "a/b/c" ).find( "x" ) == sw::string::npos );
}

/**
 * @brief [StringTest] 범위 밖 위치는 예외 없이 개발 구성에서 단언하고 끝으로 자른다
 */
SW_TEST_CASE( StringTest, OutOfRangePositionsAssertAndClamp )
{
    if constexpr ( sw::kUsesStdContainers )
        SW_TEST_SKIP( "자체 구현만의 계약이다(std::string 은 std::out_of_range 를 던진다)" );
    const sw::test::ScopedAssertCapture assertCapture;
    sw::string                          text( "abc" );
    SW_EXPECT_TRUE( text.substr( 4 ).empty() );
    text.insert( 9, "d" );
    SW_EXPECT_TRUE( text == "abcd" );
    text.erase( 4 ); // 끝은 범위 안이다
    SW_EXPECT_TRUE( text == "abcd" );
    if constexpr ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 2u, assertCapture.getCount() );
}

/**
 * @brief [StringTest] 빈 글의 pop_back · 끝 밖 반복자 erase · 뒤집힌 반복자 쌍은 글을 바꾸지 않는다
 * @details 범위 검사는 배포에서 사라진다. 그 뒤에 가드가 없으면 pop_back 은 `truncate( SIZE_MAX )` 로 범위 밖에 쓰고,
 *          erase 는 openGap 의 뒤쪽 글자 수가 언더플로한다. 가로채기 안에서 불러 검사 뒤의 가드까지 지나가게 한다.
 */
SW_TEST_CASE( StringTest, PopBackAndEraseOutOfRangeLeaveTextUnchanged )
{
    if constexpr ( sw::kUsesStdContainers )
        SW_TEST_SKIP( "자체 구현만의 계약이다(std::string 에서는 미정의 동작)" );
    const sw::test::ScopedAssertCapture assertCapture;
    sw::string                          empty;
    empty.pop_back();
    SW_EXPECT_TRUE( empty.empty() );

    sw::string text( "abc" );
    SW_EXPECT_TRUE( text.erase( text.begin() + 3 ) == text.end() );
    SW_EXPECT_TRUE( text == "abc" );
    SW_EXPECT_TRUE( text.erase( text.begin() + 2, text.begin() + 1 ) == text.end() );
    SW_EXPECT_TRUE( text == "abc" );
    if constexpr ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 3u, assertCapture.getCount() );

    // 범위 안 호출은 그대로 동작한다
    text.erase( text.begin() + 1, text.begin() + 2 );
    SW_EXPECT_TRUE( text == "ac" );
    text.pop_back();
    SW_EXPECT_TRUE( text == "a" );
}

SW_TEST_FILE_END()

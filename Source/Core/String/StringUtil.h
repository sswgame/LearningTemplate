/**
 * @file StringUtil.h
 * @brief UTF 변환 · 해시 · 분할 · 트림 같은 문자열 유틸리티입니다(입력은 널 종료 utf8* / utf16*).
 */
#pragma once
#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"

namespace sw
{
    class Error;

    // ------------------------------------------------------------------------------
    // 1) to_string — 숫자 → sw::string (StringUtil 분류의 자유 함수)
    // ------------------------------------------------------------------------------
    /** @brief int32 를 십진 문자열로 바꿉니다. */
    SW_API string to_string( int32 value );
    /** @brief uint32 를 십진 문자열로 바꿉니다. */
    SW_API string to_string( uint32 value );
    /** @brief int64 를 십진 문자열로 바꿉니다. */
    SW_API string to_string( int64 value );
    /** @brief uint64 를 십진 문자열로 바꿉니다. */
    SW_API string to_string( uint64 value );
    /**
     * @brief `long` · `unsigned long` 이 고정 폭 형식과 다른 형식인 대상(wasm32 — size_t 가 32 비트 unsigned long 인데 uint32 는 unsigned int)에서 size_t · ptrdiff_t 를 받습니다.
     * @details 같은 형식인 대상(Windows · Linux x64)에서는 조건이 거짓이라 생기지 않는다 — 위 고정 폭 오버로드가 받는다.
     */
    // NOLINTBEGIN(google-runtime-int): 고정 폭 별칭과 다른 형식인 `long` · `unsigned long` 자체를 가리는 오버로드다
    template <typename T,
              typename = std::enable_if_t<( std::is_same_v<T, unsigned long> && std::is_same_v<unsigned long, uint32> == false && std::is_same_v<unsigned long, uint64> == false ) ||
                                          ( std::is_same_v<T, long> && std::is_same_v<long, int32> == false && std::is_same_v<long, int64> == false )>>
    // NOLINTEND(google-runtime-int)
    string to_string( T value )
    {
        if constexpr ( std::is_signed_v<T> )
            return to_string( static_cast<int64>( value ) );
        else
            return to_string( static_cast<uint64>( value ) );
    }
    /** @brief float32 를 십진 문자열로 바꿉니다. */
    SW_API string to_string( float32 value );
    /** @brief float64 를 십진 문자열로 바꿉니다. */
    SW_API string to_string( float64 value );

    /** @brief `StringUtil::split` 의 선택입니다. 기본은 아무것도 바꾸지 않는다(빈 토큰도 남는다 — `"a,,b"` → `a` · 빈 글 · `b`). */
    struct StringSplitParams
    {
        bool        _bTrim{ false };        ///< 토큰마다 앞뒤 공백을 뗀다
        bool        _bDropEmpty{ false };   ///< (자른 뒤) 빈 토큰을 버린다
        utf8        _quote{ '\0' };         ///< 이 글자 한 쌍 사이의 구분자에서는 가르지 않는다(따옴표는 토큰에 남는다). `'\0'` 이면 따옴표가 없다
        bool        _bQuoteEscape{ false }; ///< 따옴표 안의 `\` 는 다음 글자를 그대로 둔다(`\"` 가 따옴표를 닫지 않는다)
        string_view _bracketPairs{};        ///< 여는 · 닫는 글자를 쌍으로 이어 적은 글(`"<>()"`). 열린 괄호 안의 구분자에서는 가르지 않는다(종류를 가리지 않고 깊이 하나로 센다)
    };

    /** @brief `StringUtil::utf8ToUTF16Units` 가 기본 다국어 평면 밖 글자를 어떻게 담을지입니다. */
    enum class UTF16Plane : uint8
    {
        SurrogatePair,  ///< 서로게이트 쌍 두 단위(UTF-16)
        BasicPlaneOnly, ///< U+FFFD 한 단위(UCS-2)
    };

    // ------------------------------------------------------------------------------
    // 2) StringUtil — UTF 변환 · 해시 · 분할 · 트림(모두 static)
    // ------------------------------------------------------------------------------
    struct SW_API StringUtil
    {
        static constexpr int32  kDecimalBase            = 10; ///< 수를 읽고 쓰는 기본 진법
        static constexpr int32  kHexBase                = 16;
        static constexpr int32  kMaxNumberBase          = 36;    ///< 숫자 열과 영문자 스물여섯으로 적을 수 있는 가장 큰 진법
        static constexpr int32  kDefaultPrecisionOrBase = -1;    ///< 형식의 기본 표기(정수는 10진, 실수는 가장 짧은 왕복 표기)
        static constexpr uint32 kUTF8OneByteMask        = 0x80u; ///< UTF-8 첫 바이트의 길이 표지(RFC 3629) — 마스크와 그 값
        static constexpr uint32 kUTF8OneByteTag         = 0x00u;
        static constexpr uint32 kUTF8TwoByteMask        = 0xE0u;
        static constexpr uint32 kUTF8TwoByteTag         = 0xC0u;
        static constexpr uint32 kUTF8ThreeByteMask      = 0xF0u;
        static constexpr uint32 kUTF8ThreeByteTag       = 0xE0u;
        static constexpr uint32 kUTF8FourByteMask       = 0xF8u;
        static constexpr uint32 kUTF8FourByteTag        = 0xF0u;

        static constexpr const utf8*  kWhiteSpace  = " \n\r\t\f\v";
        static constexpr const utf16* kWhiteSpaceW = L" \n\r\t\f\v";

        /** @brief 오류를 `문장: 대상` 한 꼴의 글로 바꿉니다(대상이 비면 문장만). `formatstring` 에 `Error` 를 그대로 넘긴 글과 같다. */
        [[nodiscard]] static string toString( const Error& error );
        /** @brief @p text 가 @p maxBytes 를 넘으면 글자 경계에서 잘라 끝에 잘림 표지(`constant::log::kTruncatedMarker`)를 붙이고, @p maxBytes 가 표지보다 작으면 자르기만 합니다. */
        [[nodiscard]] static string truncateWithEllipsis( string_view text, size_t maxBytes );
        /** @brief 비밀(비밀번호 · 토큰)의 바이트를 0 으로 덮고 비웁니다. 드라이버에 넘긴 뒤의 임시 사본에 부릅니다. */
        static void wipeSecret( string& inoutSecret );
        /** @brief 낱말마다 `wipeSecret` 을 부르고 목록을 비웁니다(비밀 인자가 들 수 있는 명령 줄을 나눈 사본). */
        static void wipeSecret( vector<string>& inoutListSecret );
        /** @brief UTF-8 문자열이 nullptr 이거나 비어 있는지 확인합니다. */
        static bool isNullOrEmpty( const utf8* pStr );
        /** @brief UTF-16 문자열이 nullptr 이거나 비어 있는지 확인합니다. */
        static bool isNullOrEmpty( const utf16* pStr );

        /** @brief 바이트열이 올바른 UTF-8 인지 검사합니다. */
        static bool isValidUTF8( const utf8* pInput );
        /** @brief 길이를 아는 글자의 UTF-8 검사입니다. 가운데의 NUL 도 올바른 UTF-8 로 봅니다 - 글자 규칙은 부르는 쪽이 더합니다. */
        static bool isValidUTF8( string_view text );
        /**
         * @brief 올바른 UTF-8 은 그대로 두고, 잘못된 바이트만 백슬래시 + `xNN`(16진 두 자리) 넉 자로 바꿉니다. 결과는 늘 올바른 UTF-8 입니다.
         * @details 로그가 이것을 쓴다. 한 바이트만 틀려도 줄 전체를 로캘 변환하면, `setlocale` 을 부르는 곳이 없어 C 로캘이라
         *          Windows 에서는 멀쩡한 한글까지 깨지고 glibc 에서는 줄이 통째로 빈다. 무슨 바이트였는지가 남아 원인도 찾을 수 있다.
         */
        static string escapeInvalidUTF8( string_view text );

        /**
         * @brief JSON 문자열 본문 이스케이프가 조각을 넘기는 함수입니다 — 고정 버퍼에 쓰는 쪽(`JSONWriter`)도 할당 없이 받는다.
         */
        using JSONAppendFunction = void ( * )( void* pContext, string_view piece );
        /**
         * @brief @p text 를 JSON 문자열 본문으로 이스케이프해 조각마다 @p pAppend 로 넘깁니다(따옴표는 붙이지 않는다). 그대로 둘 글자는 이어진 한 조각으로 넘긴다.
         * @details 규칙 하나: 따옴표 · 역슬래시는 `\"` · `\\`, 짧은 이스케이프가 있는 제어 문자는 `\b \f \n \r \t`, 나머지 제어 문자는 `\u00xx`(소문자),
         *          올바른 UTF-8 은 그대로, 잘못된 UTF-8 바이트는 `\ufffd` 로 바꾼다(출력이 늘 올바른 JSON 이다 — nlohmann `dump` 의 replace 와 같은 바이트).
         *          엔진 JSON 쓰기(`JSONWriter`) · 구조화 로그(`JSONLinesLogOutput`)가 같은 바이트를 낸다 — Godot `String::json_escape` 자리.
         */
        static void escapeJSON( string_view text, JSONAppendFunction pAppend, void* pContext );
        /** @brief `escapeJSON` 의 결과를 @p inoutText 뒤에 붙입니다(따옴표는 붙이지 않는다). */
        static void appendJSONEscaped( string& inoutText, string_view text );
        /**
         * @brief @p text 의 @p inoutOffset 위치에서 UTF-8 글자 하나를 읽어 코드 포인트를 돌려주고, 오프셋을 그 글자 뒤로 옮깁니다.
         * @details 잘못된 바이트는 U+FFFD 로 읽고 한 바이트 이상 넘깁니다(무한 반복이 없습니다). 오프셋이 끝이면 0 을 돌려주고 옮기지 않습니다.
         */
        static uint32 decodeUTF8( string_view text, size_t& inoutOffset );
        /** @brief UTF-8 글 @p text 의 코드 포인트 수입니다. 잘못된 바이트는 `decodeUTF8` 처럼 U+FFFD 한 글자로 센다(글자 수 제한 · 읽는 시간의 기준). */
        [[nodiscard]] static uint32 countCodepoints( string_view text );

        /**
         * @brief 선두 바이트가 알리는 UTF-8 시퀀스 길이(1 ~ 4)입니다. 선두가 될 수 없는 바이트(이어지는 바이트 · 0xF8 이상)는 0 입니다.
         * @details 시퀀스 길이 규칙은 여기 하나다. 값 범위(overlong · 서로게이트 · U+10FFFF 초과)는 이 길이를 쓰는 디코더(`decodeUTF8`)가 판정한다.
         *          바이트로 자르거나 한 글자 지우는 코드가 연속 바이트 판정을 제각각 쓰면 한 벌만 고쳐지고 나머지가 틀린 채 남는다 — 판정과 물러나기는 이 형식 하나다.
         */
        [[nodiscard]] static constexpr uint32 getUTF8SequenceLength( uint8 leadByte )
        {
            if ( ( leadByte & kUTF8OneByteMask ) == kUTF8OneByteTag )
                return 1;
            if ( ( leadByte & kUTF8TwoByteMask ) == kUTF8TwoByteTag )
                return 2;
            if ( ( leadByte & kUTF8ThreeByteMask ) == kUTF8ThreeByteTag )
                return 3;
            if ( ( leadByte & kUTF8FourByteMask ) == kUTF8FourByteTag )
                return CharUtil::kMaxUTF8CharacterBytes;
            return 0;
        }

        /**
         * @brief @p text 를 바이트 @p cut 에서 자를 때 글자 한가운데가 아닌 가장 가까운 앞 경계(글자 시작)를 돌려줍니다.
         * @details @p cut 이 @p text 길이 이상이면 길이를 돌려준다. UTF-8 글자는 최대 4 바이트라 이어지는 바이트(10xxxxxx)를 세 번까지만 물린다(잘못된 UTF-8 을 끝없이 거슬러 가지 않는다).
         */
        [[nodiscard]] static constexpr size_t floorToUTF8Boundary( string_view text, size_t cut )
        {
            if ( cut >= text.size() )
                return text.size();
            // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): `cut` 이 길이 안임을 위에서 봤다 — 받는 쪽은 그 앞 바이트만 읽는다
            return CharUtil::floorToUTF8Boundary( text.data(), cut );
        }
        /**
         * @brief `decodeUTF8` 와 같게 글자 하나를 읽되, 올바른 UTF-8 이었는지 돌려줍니다(false 면 @p outCodepoint 는 U+FFFD).
         * @details 오프셋이 끝이면 false 이고 옮기지 않습니다. 잘못된 시퀀스는 `decodeUTF8` 가 정한 길이만큼 넘어간다(글자마다 직접 비트를 풀지 말고 이것을 쓴다).
         */
        [[nodiscard]] static bool tryDecodeUTF8( string_view text, size_t& inoutOffset, uint32& outCodepoint );
        /** @brief @p text 가 올바른 글자 정확히 하나(그 밖의 바이트 없음)이면 그 코드 포인트를 @p outCodepoint 에 담고 true 입니다. 빈 글 · 두 글자 이상 · 잘못된 UTF-8 은 false 입니다. */
        [[nodiscard]] static bool tryDecodeSingleCodepoint( string_view text, uint32& outCodepoint );
        /** @brief 앞에서 글자 @p count 개가 차지하는 바이트 길이입니다. 글자가 모자라면 글 길이입니다. */
        [[nodiscard]] static size_t getCodepointByteOffset( string_view text, uint32 count );
        /**
         * @brief UTF-8 글을 16 비트 코드 단위로 바꿉니다. 평면 밖 글자(이모지 등)는 @p plane 이 정한다. 잘못된 바이트는 U+FFFD 입니다.
         * @details `wchar_t` 너비와 상관없이 16 비트다. JNI `NewString`(Java 글은 UTF-16)은 `SurrogatePair` 로 받는다(`NewStringUTF` 는 수정 UTF-8 이라 4 바이트 글자를 잘못 읽는다).
         *          UCS-2 만 받는 경로(X11 코어 글꼴의 `XDrawString16`)는 `BasicPlaneOnly` 다. 평면 처리만 다른 두 입구를 하나로 접었다(Godot `String::utf16` 처럼 변환은 하나다).
         */
        static void utf8ToUTF16Units( string_view text, vector<uint16>& outListUnit, UTF16Plane plane );
        /**
         * @brief UTF-16 코드 단위 @p count 개를 UTF-8 로 @p outText 에 담습니다. 서로게이트 쌍은 한 글자, 짝 없는 서로게이트는 U+FFFD 입니다.
         * @details JNI `GetStringChars`(Java 글)가 낸 단위를 받는다. `GetStringUTFChars` 는 수정 UTF-8 이라 평면 밖 글자를 3 바이트 두 개(CESU-8)로 깨뜨리므로 쓰지 않는다.
         */
        static void utf16UnitsToUTF8( const uint16* pUnit, size_t count, string& outText );
        /** @brief 코드 포인트 하나를 UTF-8 로 @p inoutText 끝에 덧붙입니다. */
        static void appendUTF8( string& inoutText, uint32 codepoint );
        /** @brief 유니코드 표기 `U+XXXX`(대문자 16진 4 ~ 6 자리)를 읽습니다. 형식이 틀리거나 유니코드 범위 밖 · 서로게이트이면 false 이고 @p outCodepoint 는 그대로입니다. */
        [[nodiscard]] static bool tryParseCodepointNotation( string_view text, uint32& outCodepoint );
        /** @brief 글의 바이트를 그대로 @p outBytes 에 담습니다(앞 내용은 버린다 — 요청 본문 · BLOB 칸). */
        static void assignBytes( vector<uint8>& outBytes, string_view text ) { outBytes.assign( reinterpret_cast<const uint8*>( text.data() ), reinterpret_cast<const uint8*>( text.data() ) + text.size() ); }
        /** @brief 글의 바이트를 새 `vector<uint8>` 로 돌려줍니다. */
        [[nodiscard]] static vector<uint8> toBytes( string_view text )
        {
            vector<uint8> bytes;
            assignBytes( bytes, text );
            return bytes;
        }
        /** @brief 바이트로 읽은 UTF-8 파일 내용을 @p outText 에 담습니다(BOM 은 뗀다). `assignBytes` 의 반대 방향입니다. */
        static void assignTextWithoutBom( string& outText, const vector<uint8>& bytes )
        {
            const string_view text = skipUTF8Bom( string_view{ reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() } );
            outText.assign( text.data(), text.size() );
        }
        /**
         * @brief 바이트 오프셋이 몇째 줄 · 몇째 글자인지 셉니다(둘 다 1 부터). 열은 바이트가 아니라 UTF-8 글자 수입니다.
         * @details 파서 오류를 `경로:줄:열` 로 적을 때 쓴다 — IDE 터미널은 그 형식을 눌러 그 위치로 간다. 오프셋이 글 밖이면 끝 위치입니다.
         */
        static void getLineAndColumn( string_view text, size_t byteOffset, uint32& outLine, uint32& outColumn );

        /** @brief UTF-8 문자열을 UTF-16(sw::wstring)으로 바꿉니다. */
        static wstring utf8ToUTF16( const utf8* pInput );
        /** @brief UTF-16 문자열을 UTF-8(sw::string)로 바꿉니다. */
        static string utf16ToUTF8( const utf16* pInput );
        /** @brief 조각 @p pUnits 의 앞 @p count 단위 가운데 서로게이트 쌍을 자르지 않는 길이입니다. 끝이 짝 없는 상위 서로게이트면 그 하나를 뺀다(다음 조각과 이어 바꾼다). */
        static size_t findUTF16CompleteLength( const utf16* pUnits, size_t count );

        /** @brief C 식별자(영문자 · `_` 로 시작하고 영문자 · 숫자 · `_` 만)인지 봅니다. 빈 글은 아닙니다. */
        [[nodiscard]] static constexpr bool isIdentifier( const string_view text ) noexcept
        {
            if ( text.empty() || CharUtil::isIdentifierStart( text.front() ) == false )
                return false;
            for ( const utf8 ch : text )
            {
                if ( CharUtil::isIdentifierChar( ch ) == false )
                    return false;
            }
            return true;
        }

        /** @brief UTF-8 문자열 전체를 대문자로 변환합니다. */
        static string toUpper( const utf8* pInput );
        /** @brief UTF-16 문자열 전체를 대문자로 변환합니다. */
        static wstring toUpper( const utf16* pInput );
        /** @brief UTF-8 문자열 전체를 소문자로 변환합니다. */
        static string toLower( const utf8* pInput );
        /** @brief 글 조각(@p text) 전체를 소문자로 변환합니다(ASCII 만). `toLower( string( text ).c_str() )` 로 임시 문자열을 만들지 않고 이것을 씁니다. */
        static string toLower( string_view text );
        /** @brief UTF-16 문자열 전체를 소문자로 변환합니다. */
        static wstring toLower( const utf16* pInput );
        /**
         * @brief PascalCase 식별자를 밑줄로 낱말을 가른 이름으로 바꿉니다(ASCII). `NotSignedIn` → `not_signed_in`, `HTTPMethod` → `http_method`, `UI` → `ui`.
         * @details 열거자 이름에서 지표 라벨 · 셰이더 define 을 만들 때 씁니다. @p bUpper 이면 `NOT_SIGNED_IN` 입니다.
         */
        static string toSnakeCase( string_view pascalName, bool bUpper );

        /** @brief 문자열 안의 특정 문자를 다른 문자로 바꿉니다. */
        static void replaceChar( string& inoutString, utf8 fromChar, utf8 toChar );
        /** @brief 문자열 안의 특정 문자를 다른 문자로 바꿉니다(UTF-16). */
        static void replaceChar( wstring& inoutString, utf16 fromChar, utf16 toChar );
        /** @brief 부분 문자열 from 을 to 로 바꾼 새 문자열을 반환합니다. */
        static string replace( string_view input, string_view from, string_view to );

        /** @brief 두 문자열이 같은지 확인합니다(대소문자 무시 옵션). */
        static bool equals( string_view lhs, string_view rhs, TextCase textCase = TextCase::Exact ) noexcept;
        /** @brief 두 문자열이 같은지 확인합니다(대소문자 무시 옵션). */
        static bool equals( wstring_view lhs, wstring_view rhs, TextCase textCase = TextCase::Exact ) noexcept;
        /** @brief 두 C 문자열이 같은지 확인합니다(nullptr 안전, 대소문자 무시 옵션). */
        static bool equals( const utf8* pLhs, const utf8* pRhs, TextCase textCase = TextCase::Exact ) noexcept;
        /** @brief 두 C 문자열이 같은지 확인합니다(nullptr 안전, 대소문자 무시 옵션). */
        static bool equals( const utf16* pLhs, const utf16* pRhs, TextCase textCase = TextCase::Exact ) noexcept;

        /** @brief 두 문자열을 사전순으로 비교합니다(작으면 음수, 같으면 0, 크면 양수). */
        static int32 compare( string_view lhs, string_view rhs, TextCase textCase = TextCase::Exact ) noexcept;
        /** @brief 두 문자열을 사전순으로 비교합니다(작으면 음수, 같으면 0, 크면 양수). */
        static int32 compare( wstring_view lhs, wstring_view rhs, TextCase textCase = TextCase::Exact ) noexcept;
        /** @brief 두 C 문자열을 사전순으로 비교합니다(nullptr 안전, 작으면 음수, 같으면 0, 크면 양수). */
        static int32 compare( const utf8* pLhs, const utf8* pRhs, TextCase textCase = TextCase::Exact ) noexcept;
        /** @brief 두 C 문자열을 사전순으로 비교합니다(nullptr 안전, 작으면 음수, 같으면 0, 크면 양수). */
        static int32 compare( const utf16* pLhs, const utf16* pRhs, TextCase textCase = TextCase::Exact ) noexcept;

        /** @brief 문자열이 prefix 로 시작하는지 확인합니다(할당 없음). */
        static bool startsWith( string_view str, string_view prefix, TextCase textCase = TextCase::Exact ) noexcept;
        /** @brief 문자열이 UTF-8 BOM(0xEF, 0xBB, 0xBF)으로 시작하면 그것을 건너뛴 string_view 를 반환합니다. */
        static string_view skipUTF8Bom( string_view text );
        /** @brief 버퍼가 UTF-8 BOM(0xEF, 0xBB, 0xBF)으로 시작하면 포인터와 크기를 3바이트 건너뛰도록 고칩니다. */
        static void skipUTF8Bom( const uint8*& pData, size_t& size );
        /**
         * @brief 키 · 토픽 · 코드 · 이름에 쓰는 토큰 글인지 봅니다 — 길이 1..@p maxSize, 글자는 모두 `[0-9a-z]` 이거나 @p extraCharacters 에 든 것(`"_."` 처럼).
         * @details 허용 목록 검사다(그 밖의 바이트인 대문자 · 공백 · 널 · 비 ASCII 는 모두 거절). 대문자를 받지 않는 것은 같은 값이 두 키가 되지 않게 하려는 것이다.
         *          신뢰하지 않는 글이 키 · id 로 드는 경계(온라인 저장소 · 버스 · 원격 설정 · 원장 · 미니게임 이름)가 모두 이 하나를 쓴다.
         */
        [[nodiscard]] static bool isTokenText( string_view text, int32 maxSize, string_view extraCharacters ) noexcept;
        /** @brief 문자열이 suffix 로 끝나는지 확인합니다(할당 없음). */
        static bool endsWith( string_view str, string_view suffix, TextCase textCase = TextCase::Exact ) noexcept;
        /**
         * @brief 문자열 안 어딘가에 부분 문자열이 있는지 확인합니다(할당 없음).
         * @details `startsWith` · `endsWith` 의 짝입니다. `str.find( sub ) != npos` 로 직접 적으면 `TextCase::IgnoreCase` 를 잃습니다
         *          (대소문자를 무시하는 짝 함수와 판정이 갈라져 `Dungeon_01` 만 던전이 아니게 되는 식).
         * @return 있으면 true. `sub` 가 비어 있으면 true 입니다(표준 `find` 와 같습니다).
         */
        static bool contains( string_view str, string_view sub, TextCase textCase = TextCase::Exact ) noexcept;
        /**
         * @brief `*`(0 글자 이상, '/' 도 넘는다) · `?`(한 글자) 와일드카드 @p pattern 이 @p text 전체에 맞는지 봅니다(ASCII 대소문자 무시).
         * @details 글자 단위의 바탕 매처입니다. 경로에는 `/` 를 넘지 않는 `matchesPathPattern` 을 씁니다(이 함수를 경로에 직접 쓰면 `*` 가 폴더를 넘는다).
         */
        static bool matchesWildcard( string_view pattern, string_view text ) noexcept;
        /**
         * @brief 경로 패턴 @p pattern 이 @p path(`/` 구분, 호출부가 구분자를 맞춘다)에 맞는지 봅니다. 팩 쿠커 제외 패턴과 에디터 임포트 규칙이 함께 쓰는 마디 매칭입니다.
         * @details `/` 없는 패턴은 파일 이름에만 맞춥니다. `/` 가 있으면 경로를 마디(폴더 이름 · 파일 이름) 단위로 맞춥니다.
         *          마디 안의 `*` · `?` 는 마디를 넘지 않고, 마디 하나가 통째로 `**` 이면 0 개 이상의 마디에 맞습니다. 대소문자는 가리지 않습니다.
         */
        [[nodiscard]] static bool matchesPathPattern( string_view pattern, string_view path );
        /** @brief @p listPattern 가운데 하나라도 @p path 에 맞으면 true 입니다(`matchesPathPattern`). 빈 목록은 아무것에도 맞지 않는다. */
        [[nodiscard]] static bool matchesAnyPathPattern( const vector<string>& listPattern, string_view path );

        /** @brief string_view 의 앞 공백을 제거한 뷰를 반환합니다. */
        static string_view trimStart( string_view input );

        /** @brief string_view 의 뒤 공백을 제거한 뷰를 반환합니다. */
        static string_view trimEnd( string_view input );

        /** @brief string_view 의 앞뒤 공백을 제거한 뷰를 반환합니다(할당 없음). */
        static string_view trim( string_view input );

        /**
         * @brief @p input 앞뒤에서 @p chars 에 든 글자를 뗀 뷰입니다(C# `string.Trim( char[] )`, 언리얼 `FString::TrimChar`).
         * @details 공백 정의가 문법마다 다를 때 쓴다. HTTP 의 OWS 는 공백 · 탭뿐이라 `trim` 처럼 `\f` · `\v` 까지 떼면 다른 해석기와 값이 갈린다.
         */
        [[nodiscard]] static constexpr string_view trim( string_view input, string_view chars )
        {
            const size_t start = input.find_first_not_of( chars );
            if ( start == string_view::npos )
                return input.substr( input.size() );
            return input.substr( start, input.find_last_not_of( chars ) - start + 1 );
        }

        /**
         * @brief 양끝의 큰따옴표 한 쌍을 뗀 뷰입니다. 한쪽에만 있으면 값의 글자로 보고 그대로 둡니다. 공백은 건드리지 않습니다(언리얼 `FString::TrimQuotes`).
         * @details 이스케이프(`\"`)는 풀지 않는다 — 풀어야 하는 글은 `InstancedStructText::unquote` 다.
         */
        [[nodiscard]] static constexpr string_view trimQuotes( string_view text )
        {
            const bool bQuoted = text.size() >= 2 && text.front() == '"' && text.back() == '"';
            return bQuoted ? text.substr( 1, text.size() - 2 ) : text;
        }

        /**
         * @brief @p text 의 @p inoutCursor 자리에서 토큰 하나를 꺼내 @p outToken 에 담고 커서를 다음 토큰으로 옮깁니다. 더 꺼낼 토큰이 없으면 false 입니다.
         * @details 나누기 규칙의 몸통은 이 함수 하나다(`forEachToken` · `split` · `takeLine` · `PathRules::forEachComponent` 가 이것을 부른다, 언리얼
         *          `UE::String::ParseTokens` 자리). 커서는 0 에서 시작하고 마지막 토큰을 꺼내면 글 끝을 넘는다 — 그래서 `"a,"` 는 `a` 와 빈 토큰이고 빈 글은
         *          빈 토큰 하나다(파이썬 `str.split( sep )` 과 같다). 따옴표(`_quote`) · 괄호(`_bracketPairs`) 안의 구분자는 가르지 않는다.
         */
        [[nodiscard]] static bool takeToken( string_view text, size_t& inoutCursor, string_view separators, const StringSplitParams& params, string_view& outToken )
        {
            while ( inoutCursor <= text.size() )
            {
                const size_t tokenStart = inoutCursor;
                const size_t tokenEnd   = findTokenEnd( text, tokenStart, separators, params );
                inoutCursor             = tokenEnd + 1;
                string_view token       = text.substr( tokenStart, tokenEnd - tokenStart );
                if ( params._bTrim )
                    token = trim( token );
                if ( params._bDropEmpty == false || token.empty() == false )
                {
                    outToken = token;
                    return true;
                }
            }
            return false;
        }

        /**
         * @brief @p text 의 @p inoutCursor 자리에서 줄 하나를 꺼내 @p outLine 에 담고 커서를 다음 줄로 옮깁니다. 더 꺼낼 줄이 없으면 false 입니다.
         * @details 유니티 `StringReader.ReadLine`, 언리얼 `FParse::Line` 자리다. `\n` 으로 나눈 `takeToken` 에서 줄 규칙 둘만 더한다: 끝 `\r` 하나를 떼고,
         *          `\n` 은 줄 끝이라 `\n` 으로 끝난 글 뒤에 빈 줄을 더 만들지 않는다(빈 글은 줄이 없다).
         *          끝에 `\n` 이 없는 마지막 줄도 꺼낸다 — 아직 덜 받은 줄을 기다려야 하는 스트림 버퍼에는 맞지 않는다.
         */
        [[nodiscard]] static bool takeLine( string_view text, size_t& inoutCursor, string_view& outLine )
        {
            if ( inoutCursor >= text.size() || takeToken( text, inoutCursor, "\n", {}, outLine ) == false )
                return false;
            if ( outLine.empty() == false && outLine.back() == '\r' )
                outLine.remove_suffix( 1 );
            return true;
        }

        /**
         * @brief @p text 를 줄마다 나눠 @p callback( string_view line ) 을 부릅니다. 할당하지 않습니다.
         * @details 줄 규칙은 `takeLine` 이다(CRLF 글도 같은 줄, 빈 줄도 넘기고, 빈 글은 줄이 없다). 콜백이 `bool` 을 돌려주면 false 에서 멈춥니다.
         */
        template <typename TCallback>
        static void forEachLine( string_view text, TCallback&& callback )
        {
            size_t      cursor = 0;
            string_view line;
            while ( takeLine( text, cursor, line ) )
            {
                if ( invokeTokenCallback( callback, line ) == false )
                    return;
            }
        }

        /**
         * @brief @p separators 의 아무 글자로 나눈 토큰마다 @p callback( string_view token ) 을 부릅니다. 할당하지 않습니다.
         * @details 토큰 규칙은 `takeToken` 이고 @p params 는 `split` 과 같다. 콜백이 `bool` 을 돌려주면 false 에서 멈춥니다.
         */
        template <typename TCallback>
        static void forEachToken( string_view text, string_view separators, const StringSplitParams& params, TCallback&& callback )
        {
            size_t      cursor = 0;
            string_view token;
            while ( takeToken( text, cursor, separators, params, token ) )
            {
                if ( invokeTokenCallback( callback, token ) == false )
                    return;
            }
        }

        /**
         * @brief 빈 토큰을 버리는 `forEachToken` 입니다(구분자가 이어져도 빈 토큰을 넘기지 않는다).
         * @code
         *     StringUtil::forEachToken( "Spring, Fall", ",; ", [&]( string_view token ) { ... } );
         * @endcode
         */
        template <typename TCallback>
        static void forEachToken( string_view text, string_view separators, TCallback&& callback )
        {
            forEachToken( text, separators, kSplitDropEmpty, std::forward<TCallback>( callback ) );
        }

        /**
         * @brief @p separators 의 아무 글자에서 나눈 토큰 목록입니다(원본을 가리키는 뷰 — 원본이 살아 있는 동안만 쓴다).
         * @details `forEachToken` 이 넘기는 토큰을 모은다. 호출부에서 `find` · `substr` 루프를 다시 짜지 않는다. 목록이 필요 없으면 `forEachToken`,
         *          줄은 `forEachLine` 이다. 따옴표 · 괄호 예: 어노테이션 인자 `a, "x, y"` · 형식 철자 `map<K, V>, f32(_x,_y)`.
         */
        [[nodiscard]] static vector<string_view> split( string_view text, string_view separators, StringSplitParams params = {} );
        /** @brief `split` 의 토큰을 `string` 으로 복사한 목록입니다(원본이 사라진 뒤에도 쓰는 목록 · 멤버로 둘 목록). 호출부가 뷰 목록을 `string` 으로 옮기는 루프를 다시 짜지 않는다. */
        [[nodiscard]] static vector<string> splitToStrings( string_view text, string_view separators, StringSplitParams params = {} );
        /** @brief `split` 의 흔한 선택입니다. 토큰 앞뒤 공백을 떼고 빈 토큰을 버린다(목록 값 `"A, B"`). */
        static constexpr StringSplitParams kSplitTrimDropEmpty{ ._bTrim = true, ._bDropEmpty = true };
        /** @brief `split` 의 흔한 선택입니다. 빈 토큰만 버리고 공백은 둔다. */
        static constexpr StringSplitParams kSplitDropEmpty{ ._bDropEmpty = true };
        /**
         * @brief 사람이 적은 명령 · 인자 줄을 낱말로 나눕니다. 공백(스페이스 · 탭 · 줄바꿈)이 가르고, 큰따옴표 사이는 공백이 있어도 한 낱말이다(따옴표는 뺀다 — `-a="x y"` 는 `-a=x y`, `""` 는 빈 낱말 하나).
         * @details 역슬래시 이스케이프는 없고 셸이 아니다(`$` `;` `&` 는 글자 그대로). 콘솔 · 시나리오 명령 줄과 프로세스 인자 줄이 함께 쓴다.
         *          나누기는 `split`(따옴표 `"`, 빈 토큰 버림)이고 여기서는 따옴표 글자만 뺀다.
         */
        [[nodiscard]] static vector<string> splitQuotedTokens( string_view line );

        /** @brief 문자열 길이(문자 수)를 반환합니다. */
        static uint32 strlen( const utf8* pStr );
        /** @brief 문자열 길이(문자 수)를 반환합니다. */
        static uint32 strlen( const utf16* pStr );

        /**
         * @brief 원본을 목적지에 복사합니다. 항상 NUL 로 끝나고, 들어가지 않으면 자릅니다.
         * @param length 목적지 버퍼의 크기(문자 수)입니다. 종료 문자 몫을 포함합니다.
         * @details 플랫폼 함수에 맡기지 않습니다 — Windows 의 `strncpy_s( dst, length, src, length )` 는 원본이 종료 문자까지
         *          들어가지 않으면 목적지를 빈 문자열로 만들고 잘못된 매개변수 핸들러를 부르고, `::strncpy` 는 `length` 글자를
         *          복사하고 종료 문자를 붙이지 않습니다. 잘라 낼 때도 반드시 끝을 맺는 하나의 규칙으로 맞춥니다.
         */
        static void strncpy( utf8* pOutDestination, const utf8* pSource, uint32 length );
        /** @brief 위와 같습니다. 항상 NUL 로 끝나고, 들어가지 않으면 자릅니다. */
        static void strncpy( utf16* pOutDestination, const utf16* pSource, uint32 length );

        /** @brief 부분 문자열이 처음 나오는 위치를 반환합니다. */
        static const utf8* strstr( const utf8* pStr, const utf8* pSubstr );
        /** @brief 부분 문자열이 처음 나오는 위치를 반환합니다. */
        static const utf16* strstr( const utf16* pStr, const utf16* pSubstr );

        /** @brief 문자가 처음 나오는 위치를 반환합니다. */
        static const utf8* strchr( const utf8* pStr, utf8 ch );
        /** @brief 문자가 처음 나오는 위치를 반환합니다. */
        static const utf16* strchr( const utf16* pStr, utf16 ch );

        /**
         * @brief 불리언 토큰(`true` · `false` · `1` · `0` · `yes` · `no` · `on` · `off`, 대소문자 무시)을 읽습니다. 아니면 false 이고 값은 그대로입니다.
         * @details 앞뒤 공백을 자른 뒤 비교합니다. 폴백 값을 받는 형식은 두지 않습니다 — "ture" 가 조용히 false 가 되지 않게 호출부가 실패를 다룹니다.
         */
        [[nodiscard]] static bool tryParseBool( string_view token, bool& outbValue );

        /**
         * @brief `키=값` 한 토막을 첫 @p separator 에서 나누고 키와 값의 앞뒤 공백을 자릅니다(할당 없음).
         * @return 구분자가 없거나 키가 비면 false 이고 출력은 그대로입니다. 값은 비어도 됩니다(`key=`).
         * @details 호출부마다 `find( '=' )` · `substr` 을 손으로 쓰면 공백 자르기 · 빈 키 거절이 길마다 달라져 이 하나로 모읍니다.
         */
        [[nodiscard]] static bool trySplitKeyValue( string_view text, string_view& outKey, string_view& outValue, utf8 separator = '=' );
        /**
         * @brief @p text 를 첫 @p separator 에서 앞뒤 두 조각으로 나눕니다(구분자는 어느 쪽에도 들지 않는다, 할당 없음). 언리얼 `FString::Split` 자리다.
         * @return 구분자가 없으면 false 이고 출력은 그대로입니다. 공백을 자르거나 빈 조각을 거절하지 않는다(그 판단은 부르는 쪽 · `trySplitKeyValue`).
         */
        [[nodiscard]] static constexpr bool trySplitOnce( string_view text, utf8 separator, string_view& outLeft, string_view& outRight )
        {
            const size_t separatorPosition = text.find( separator );
            if ( separatorPosition == string_view::npos )
                return false;
            outLeft  = text.substr( 0, separatorPosition );
            outRight = text.substr( separatorPosition + 1 );
            return true;
        }

        /**
         * @brief @p listItem 의 원소를 @p projection 으로 글로 바꿔 @p separator 로 이어 @p inoutText 뒤에 붙입니다(언리얼 `FString::JoinBy`).
         * @details @p inoutText 는 `string` 이나 `StringBuilder` 다(둘 다 `append( string_view )` 를 가진다). 투영은 거기에 붙일 수 있는 글(`string_view` · `string` · `const utf8*`)을 돌려준다.
         *          이음마다 `if ( index > 0 )` 구분자 손 처리를 두지 않는다.
         */
        template <typename TText, typename TRange, typename TProjection>
        static void appendJoined( TText& inoutText, const TRange& listItem, string_view separator, TProjection&& projection )
        {
            bool bFirst = true;
            for ( const auto& item : listItem )
            {
                if ( bFirst == false )
                    inoutText.append( separator );
                bFirst = false;
                inoutText.append( projection( item ) );
            }
        }
        /** @brief 글 원소 목록 @p listItem 을 @p separator 로 이어 @p inoutText 뒤에 붙입니다. */
        template <typename TText, typename TRange>
        static void appendJoined( TText& inoutText, const TRange& listItem, string_view separator )
        {
            appendJoined( inoutText, listItem, separator, []( const auto& item ) -> const auto&
            { return item; } );
        }
        /** @brief 글 원소 목록 @p listItem 을 @p separator 로 이은 글입니다(언리얼 `FString::Join`). */
        template <typename TRange>
        [[nodiscard]] static string join( const TRange& listItem, string_view separator )
        {
            string joined;
            appendJoined( joined, listItem, separator );
            return joined;
        }

        /**
         * @brief string_view 토큰을 32비트 실수로 파싱합니다(할당 없음).
         * @return 성공하면 true, 실패하면 false(outValue 는 바꾸지 않습니다)
         */
        [[nodiscard]] static bool parseFloat( string_view token, float32& outValue );

        /**
         * @brief @p separators 로 나뉜 실수(`"1 0.5 0"` · `"(1, 2, 3)"`)가 정확히 @p count 개일 때만 읽습니다(할당 없음).
         * @details 토큰이 모자라거나 남거나 숫자가 아니면 false 이고 @p pOutValue 는 그대로입니다(개수 비교를 호출부에 맡기지 않는 형식).
         */
        [[nodiscard]] static bool parseExactFloats( string_view text, string_view separators, float32* pOutValue, uint32 count );

        /**
         * @brief string_view 토큰을 64비트 실수로 파싱합니다(할당 없음).
         * @return 성공하면 true, 실패하면 false(outValue 는 바꾸지 않습니다)
         */
        [[nodiscard]] static bool parseDouble( string_view token, float64& outValue );
        /**
         * @brief 유한한 float32 를 사람이 적은 십진 값의 float64 로 넓힙니다(가장 짧은 왕복 글을 float64 로 읽은 값 — 0.27f 는 0.27).
         * @details 그대로 넓히면 0.27f 가 0.27000001072883606 이다. 다른 float32 는 다른 값이 되고 float32 로 좁히면 원래 값이다(자릿수로 반올림하면 이웃 값이 합쳐진다).
         */
        [[nodiscard]] static float64 toWrittenDouble( float32 value );

        /**
         * @brief string_view 토큰을 32비트 정수로 파싱합니다(할당 없음).
         * @return 성공하면 true, 실패하면 false(outValue 는 바꾸지 않습니다)
         */
        [[nodiscard]] static bool parseInt( string_view token, int32& outValue, int32 base = kDecimalBase );

        /**
         * @brief @p separators 로 나뉜 32비트 정수(부호 허용) 목록을 @p outListValue 에 읽습니다.
         * @details 먼저 비웁니다. 빈 글은 빈 목록으로 성공이고, 숫자가 아닌 토큰이 있으면 false 입니다(그때 목록은 거기까지 읽은 값입니다).
         */
        [[nodiscard]] static bool parseIntList( string_view text, string_view separators, vector<int32>& outListValue );

        /**
         * @brief string_view 토큰을 64비트 정수로 파싱합니다(할당 없음).
         * @return 성공하면 true, 실패하면 false(outValue 는 바꾸지 않습니다)
         */
        [[nodiscard]] static bool parseInt64( string_view token, int64& outValue, int32 base = kDecimalBase );

        /**
         * @brief string_view 토큰을 64비트 부호 없는 정수로 파싱합니다(할당 없음).
         * @return 성공하면 true, 실패하면 false(outValue 는 바꾸지 않습니다)
         */
        [[nodiscard]] static bool parseUint64( string_view token, uint64& outValue, int32 base = kDecimalBase );

        /**
         * @brief @p text 앞의 10 진 숫자 열(`[0-9]+`)을 읽고 그 뒤 글을 @p outRest 에 둡니다. 바깥 글 안의 숫자를 읽는 정본이라 손 `value * 10 + ( ch - '0' )` 루프를 따로 두지 않는다.
         * @details 공백 · 부호 · `0x` 는 받지 않는다(그런 토큰은 `parseUint64`). 숫자가 없거나 숫자 열 전체 값이 @p maxValue 를 넘으면(uint64 넘침 포함) false 이고
         *          두 출력은 그대로다. 자릿수에서 끊어 읽지 않으므로 긴 숫자가 감기거나 앞자리만 읽히는 일이 없다.
         */
        [[nodiscard]] static bool parseDecimalPrefix( string_view text, uint64& outValue, string_view& outRest, uint64 maxValue = std::numeric_limits<uint64>::max() );

        /** @brief @p text 전체가 10 진 숫자 열이고 값이 @p maxValue 이하일 때만 true 입니다. 빈 글 · 공백 · 부호 · 남은 글자 · 넘침은 false(@p outValue 그대로). */
        [[nodiscard]] static bool parseDecimalDigits( string_view text, uint64& outValue, uint64 maxValue = std::numeric_limits<uint64>::max() );

        /**
         * @brief 정수 · 부동소수점 숫자를 할당 없이 버퍼에 포맷하고, 쓴 길이를 반환합니다.
         * @param precisionOrBase 정수면 진법(기본 10), 실수면 소수점 아래 자릿수(기본 -1: 가장 짧은 표현)
         */
        template <typename T>
        static uint32 formatNumber( utf8* pOutBuffer, uint32 capacity, T value, int32 precisionOrBase = kDefaultPrecisionOrBase )
        {
            if ( pOutBuffer == nullptr || capacity == 0 )
                return 0;

            utf8* const          pLast = pOutBuffer + capacity - 1; // 널 문자 한 칸을 남긴다
            std::to_chars_result result{ pOutBuffer, std::errc::value_too_large };
            if constexpr ( std::is_floating_point_v<T> )
            {
                result = ( precisionOrBase < 0 ) ? std::to_chars( pOutBuffer, pLast, value ) : std::to_chars( pOutBuffer, pLast, value, std::chars_format::fixed, precisionOrBase );
            }
            else
            {
                static_assert( std::is_integral_v<T> || std::is_enum_v<T>, "formatNumber: 정수 · 실수만 받는다" );
                result = std::to_chars( pOutBuffer, pLast, value, ( precisionOrBase <= 0 ) ? kDecimalBase : precisionOrBase );
            }
            const uint32 writtenLength = ( result.ec == std::errc{} ) ? static_cast<uint32>( result.ptr - pOutBuffer ) : 0;
            pOutBuffer[writtenLength]  = '\0';
            return writtenLength;
        }

        /** @brief @p text 안의 @p character 개수입니다(줄 수 세기 등). */
        static uint32 countChar( string_view text, utf8 character )
        {
            uint32 count = 0;
            for ( const utf8 current : text )
            {
                count += current == character ? 1u : 0u;
            }
            return count;
        }

        /**
         * @brief `formatNumber` 로 쓴 숫자를 @p inoutText 뒤에 붙입니다(인자 뜻도 같다). 숫자를 글에 붙이는 정본이다 — 호출부마다 `to_chars` 감싸기를 두지 않는다.
         * @details 64 글자에 들어가지 않는 값(고정 소수점의 아주 큰 실수)은 `formatNumber` 처럼 아무것도 붙이지 않습니다.
         */
        template <typename T>
        static void appendNumber( string& inoutText, T value, int32 precisionOrBase = kDefaultPrecisionOrBase )
        {
            utf8         arrBuffer[constant::buffer::kMax64];
            const uint32 length = formatNumber( arrBuffer, constant::buffer::kMax64, value, precisionOrBase );
            inoutText.append( arrBuffer, length );
        }

        /** @brief 음이 아닌 정수 @p value 를 @p minDigits 자리가 되도록 앞에 0 을 채워 붙입니다(`7`, 2 → `07`). 날짜 · 시각 · 시간대 · 고정 소수 글이 함께 쓴다. */
        static void appendPaddedNumber( string& inoutText, uint64 value, uint32 minDigits )
        {
            utf8         arrBuffer[constant::buffer::kMax32];
            const uint32 length = formatNumber( arrBuffer, constant::buffer::kMax32, value );
            for ( uint32 count = length; count < minDigits; ++count )
            {
                inoutText.push_back( '0' );
            }
            inoutText.append( arrBuffer, length );
        }

        /** @brief 바이트 수를 사람이 읽는 글로 씁니다: 1 KiB 아래는 `512 B`, 그 위는 소수 둘째 자리의 `KB` · `MB` · `GB`(1024 배). 에디터 메모리 · 프로파일러 창이 함께 쓴다. */
        [[nodiscard]] static string formatByteSize( uint64 bytes )
        {
            string text;
            if ( bytes < constant::memory::kBytesPerKilobyte )
            {
                appendNumber( text, bytes );
                text += " B";
                return text;
            }
            const bool   bUnderMegabyte = bytes < constant::memory::kBytesPerMegabyte;
            const bool   bUnderGigabyte = bytes < constant::memory::kBytesPerGigabyte;
            const size_t unit           = bUnderMegabyte ? constant::memory::kBytesPerKilobyte : ( bUnderGigabyte ? constant::memory::kBytesPerMegabyte : constant::memory::kBytesPerGigabyte );
            appendNumber( text, static_cast<float64>( bytes ) / static_cast<float64>( unit ), 2 );
            text += bUnderMegabyte ? " KB" : ( bUnderGigabyte ? " MB" : " GB" );
            return text;
        }

        /**
         * @brief 글 조각 하나를 받는 순회 콜백을 부르고 계속할지 돌려줍니다. 콜백이 `bool` 을 돌려주면 그 값, 아니면 늘 true 입니다.
         * @details `forEachToken` · `forEachLine` · `PathRules::forEachComponent` · `forEachAncestorFolder` 가 함께 쓴다(멈출 수 있는 콜백 규칙이 한 곳이다).
         */
        template <typename TCallback>
        static bool invokeTokenCallback( TCallback& callback, string_view token )
        {
            if constexpr ( std::is_same_v<std::invoke_result_t<TCallback&, string_view>, bool> )
            {
                return callback( token );
            }
            else
            {
                callback( token );
                return true;
            }
        }

    private:
        /** @brief @p tokenStart 부터 토큰이 끝나는 자리(구분자 자리, 없으면 글 끝)입니다. 따옴표 · 괄호 안의 구분자는 건너뜁니다. */
        [[nodiscard]] static constexpr size_t findTokenEnd( string_view text, size_t tokenStart, string_view separators, const StringSplitParams& params )
        {
            if ( params._quote == '\0' && params._bracketPairs.empty() )
            {
                const size_t separator = text.find_first_of( separators, tokenStart ); // 따옴표 · 괄호가 없는 가장 흔한 길
                return separator == string_view::npos ? text.size() : separator;
            }
            bool  bInQuote = false;
            int32 depth    = 0; // 짝이 안 맞는 닫는 괄호는 음수로 남아 그 뒤를 가르지 않는다
            for ( size_t index = tokenStart; index < text.size(); ++index )
            {
                const utf8 character = text[index];
                if ( bInQuote )
                {
                    if ( params._bQuoteEscape && character == '\\' )
                        ++index;
                    else if ( character == params._quote )
                        bInQuote = false;
                    continue;
                }
                if ( params._quote != '\0' && character == params._quote )
                {
                    bInQuote = true;
                    continue;
                }
                const size_t bracketIndex = params._bracketPairs.find( character );
                if ( bracketIndex != string_view::npos )
                {
                    depth += bracketIndex % 2 == 0 ? 1 : -1;
                    continue;
                }
                if ( depth == 0 && separators.find( character ) != string_view::npos )
                    return index;
            }
            return text.size();
        }
    };
} // namespace sw

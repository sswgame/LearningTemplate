/**
 * @file CharUtil.h
 * @brief 글자 하나의 ASCII 판정 · 대소문자 변환과 16진수 글자 ↔ 값 변환입니다. 할당 · 로그가 없어 크래시 경로와 낮은 층도 씁니다.
 * @details `Hash::compute` 의 대소문자 무시와 `StringUtil` 의 글 단위 변환이 이 대소문자 정의를 쓴다. `string` 을 돌려주는 16진 편의는 `HexUtil`(층 4)에 있다.
 *          언리얼 `TChar`, Godot `char_utils.h` 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /** @brief 16진수 글자 `a`~`f` 의 대소문자입니다. */
    enum class HexCase : uint8
    {
        Lower,
        Upper,
    };

    /** @enum TextCase @brief 글을 견주거나 해시할 때 ASCII 대소문자를 어떻게 볼지입니다. `Hash::compute` 는 기본값을 두지 않는다(이름 · 경로는 무시, 다이제스트는 철자 그대로라 부르는 쪽이 고른다). */
    enum class TextCase : uint8
    {
        Exact,      ///< 철자 그대로 본다(콘텐츠 · 설정 다이제스트)
        IgnoreCase, ///< ASCII 대문자를 소문자로 보고 견준다(이름 · 경로 · 에셋 id)
    };

    /**
     * @struct CharUtil
     * @brief 글자 하나를 다루는 static 도우미입니다. 대소문자는 ASCII('A'~'Z')만 바꾸고 그 밖의 글자는 그대로 둔다(`utf8` · `utf16` 모두).
     *        16진을 읽는 쪽은 대소문자를 가리지 않고, 실패하면 출력을 건드리지 않는다.
     */
    struct SW_API CharUtil
    {
        /** @brief 16진수 한 자리가 담는 비트 수입니다. */
        static constexpr uint32 kBitsPerHexDigit = 4;

        /** @brief `uint64` 가 담는 16진수 자리 수입니다. */
        static constexpr uint32 kMaxHexDigitCount = 16;

        /** @brief 십진 숫자 글자 수(`0`~`9`)입니다. 16진 글자 `a` 의 값이기도 하다. */
        static constexpr uint32 kDecimalDigitCount = 10;

        /** @brief ASCII 의 마지막 글자 값입니다. 이보다 큰 바이트는 UTF-8 다중 바이트 글자의 한 조각이다. */
        static constexpr uint8 kMaxASCII = 0x7F;

        // 판정은 모두 ASCII 만 본다(로캘을 타는 `std::isalpha` 류를 쓰지 않는다). `utf8` · `utf16` · 코드 포인트 모두 받는다.
        /**
         * @brief ASCII(0 ~ 0x7F) 글자인지입니다. UTF-8 바이트면 한 바이트 글자이고, 아니면 다중 바이트 글자의 조각입니다.
         * @details 부호 있는 `utf8` 의 음수(0x80 이상 바이트)는 부호 확장된 큰 값이 되어 false 다. 바이트마다 `< 0x80` 을 손으로 쓰지 않는다.
         */
        template <typename CharT>
        [[nodiscard]] static constexpr bool isASCII( const CharT ch ) noexcept
        {
            return static_cast<uint32>( ch ) <= kMaxASCII;
        }
        template <typename CharT>
        [[nodiscard]] static constexpr bool isDigit( const CharT ch ) noexcept
        {
            return CharT( '0' ) <= ch && ch <= CharT( '9' );
        }
        template <typename CharT>
        [[nodiscard]] static constexpr bool isUpper( const CharT ch ) noexcept
        {
            return CharT( 'A' ) <= ch && ch <= CharT( 'Z' );
        }
        template <typename CharT>
        [[nodiscard]] static constexpr bool isLower( const CharT ch ) noexcept
        {
            return CharT( 'a' ) <= ch && ch <= CharT( 'z' );
        }
        template <typename CharT>
        [[nodiscard]] static constexpr bool isAlpha( const CharT ch ) noexcept
        {
            return isUpper( ch ) || isLower( ch );
        }
        template <typename CharT>
        [[nodiscard]] static constexpr bool isAlphaNumeric( const CharT ch ) noexcept
        {
            return isAlpha( ch ) || isDigit( ch );
        }
        /** @brief 16진 글자(`0`~`9` · `a`~`f` · `A`~`F`)인지입니다. 값이 필요하면 `tryParseHexDigit` 입니다. */
        template <typename CharT>
        [[nodiscard]] static constexpr bool isHexDigit( const CharT ch ) noexcept
        {
            return isDigit( ch ) || ( CharT( 'a' ) <= ch && ch <= CharT( 'f' ) ) || ( CharT( 'A' ) <= ch && ch <= CharT( 'F' ) );
        }
        /** @brief @p text 의 글자가 모두 소문자 16진이면 true 입니다(빈 글도 true — 길이는 부르는 쪽이 본다). */
        [[nodiscard]] static constexpr bool isLowerHexText( string_view text ) noexcept
        {
            for ( const utf8 character : text )
            {
                if ( isLowerHexDigit( character ) == false )
                    return false;
            }
            return true;
        }
        /** @brief 길이가 1..@p maxSize 이고 모든 글자가 @p isAllowed 이면 true 입니다. 바깥에서 온 id · 토큰의 모양 검사입니다. */
        template <typename TIsAllowed>
        [[nodiscard]] static constexpr bool isBoundedText( string_view text, size_t maxSize, TIsAllowed isAllowed ) noexcept
        {
            if ( text.empty() || text.size() > maxSize )
                return false;
            for ( const utf8 character : text )
            {
                if ( isAllowed( character ) == false )
                    return false;
            }
            return true;
        }
        /** @brief 공백 · 탭 · 줄 바꿈(`\r` · `\n`)인지입니다. JSON · XML 이 공백으로 보는 네 글자다(`\f` · `\v` 는 넣지 않는다). */
        template <typename CharT>
        [[nodiscard]] static constexpr bool isJSONSpace( const CharT ch ) noexcept
        {
            return ch == CharT( ' ' ) || ch == CharT( '\t' ) || ch == CharT( '\r' ) || ch == CharT( '\n' );
        }
        /** @brief 공백 · 탭(C 의 `isblank`)인지입니다. 줄 안의 들여쓰기 · 줄 끝 여백을 가를 때 쓴다(줄 바꿈은 `isJSONSpace`). */
        template <typename CharT>
        [[nodiscard]] static constexpr bool isBlank( const CharT ch ) noexcept
        {
            return ch == CharT( ' ' ) || ch == CharT( '\t' );
        }
        /** @brief `isJSONSpace` 에 `\f` · `\v` 를 더한 여섯 글자(C 로캘 `isspace`)인지입니다. 사람이 쓴 글 다듬기(`StringUtil::trim`)가 쓴다. */
        template <typename CharT>
        [[nodiscard]] static constexpr bool isSpace( const CharT ch ) noexcept
        {
            return isJSONSpace( ch ) || ch == CharT( '\f' ) || ch == CharT( '\v' );
        }
        /** @brief 경로 구분자(`/` · `\`)인지입니다. 경로 규칙(`PathRules`)과 층 0 의 소스 경로 판정(`SourcePathUtil.h`)이 함께 쓴다. */
        [[nodiscard]] static constexpr bool isPathSeparator( const utf8 ch ) noexcept { return ch == '/' || ch == '\\'; }
        /** @brief C 식별자의 첫 글자(영문자 · `_`)인지입니다. */
        template <typename CharT>
        [[nodiscard]] static constexpr bool isIdentifierStart( const CharT ch ) noexcept
        {
            return isAlpha( ch ) || ch == CharT( '_' );
        }
        /** @brief C 식별자의 글자(영문자 · 숫자 · `_`)인지입니다. */
        template <typename CharT>
        [[nodiscard]] static constexpr bool isIdentifierChar( const CharT ch ) noexcept
        {
            return isAlphaNumeric( ch ) || ch == CharT( '_' );
        }

        // 이름 글자 집합. 문법마다 식별자 글자에 문장 부호 몇 개를 더한 꼴이라, 표준이 있는 집합은 이름을 붙이고 나머지는 `isAnyOf` 로 더한다.
        /** @brief @p set 에 든 글자인지입니다(식별자 글자에 문법의 문장 부호를 더할 때 — `isIdentifierChar( ch ) || isAnyOf( ch, ".:" )`). */
        [[nodiscard]] static constexpr bool isAnyOf( const utf8 ch, const string_view set ) noexcept { return set.find( ch ) != string_view::npos; }
        /**
         * @brief XML 1.0 이름의 첫 바이트(NameStartChar)인지입니다 — ASCII 영문자 · `_` · `:` 과 UTF-8 의 비 ASCII 바이트.
         * @details 비 ASCII 이름 글자는 바이트 단위로 받는다(글자마다 유니코드 범위를 가리지 않는다 — pugixml 과 같은 근사).
         */
        [[nodiscard]] static constexpr bool isXMLNameStartByte( const utf8 ch ) noexcept
        {
            return isAlpha( ch ) || ch == '_' || ch == ':' || isASCII( ch ) == false;
        }
        /** @brief XML 1.0 이름의 바이트(NameChar)인지입니다 — 첫 바이트 집합에 숫자 · `-` · `.` 을 더한다. */
        [[nodiscard]] static constexpr bool isXMLNameByte( const utf8 ch ) noexcept { return isXMLNameStartByte( ch ) || isDigit( ch ) || ch == '-' || ch == '.'; }
        /** @brief HTTP 토큰 글자(RFC 9110 `tchar` — 영숫자와 ``!#$%&'*+-.^_`|~``)인지입니다. 헤더 이름 · 메서드가 이 집합이다. */
        [[nodiscard]] static constexpr bool isHTTPTokenChar( const utf8 ch ) noexcept { return isAlphaNumeric( ch ) || isAnyOf( ch, "!#$%&'*+-.^_`|~" ); }

        /** @brief UTF-8 글자 하나의 최대 바이트 수입니다. */
        static constexpr uint32 kMaxUTF8CharacterBytes = 4;
        /** @brief 이어지는 바이트(10xxxxxx)를 가리는 위 두 비트와 그 값입니다. */
        static constexpr uint8 kUTF8ContinuationMask = 0xC0u;
        static constexpr uint8 kUTF8ContinuationBits = 0x80u;

        /** @brief UTF-8 글자의 이어지는 바이트(10xxxxxx)인가입니다. 글자의 선두 바이트(ASCII 포함)와 잘못된 바이트(0xF8 이상)는 false 입니다. */
        template <typename TChar>
        [[nodiscard]] static constexpr bool isUTF8Continuation( TChar value ) noexcept
        {
            return ( static_cast<uint8>( value ) & kUTF8ContinuationMask ) == kUTF8ContinuationBits;
        }

        /**
         * @brief @p cut 위치에서 자를 때 글자 한가운데가 아니도록 가장 가까운 앞 글자 시작으로 물러난 위치를 돌려줍니다(길이를 모르는 버퍼 — 길이를 알면 `StringUtil::floorToUTF8Boundary`).
         * @details @p pText 는 @p cut 위치를 읽을 수 있어야 한다(`pText[cut]` 이 잘려 나가는 첫 바이트). 잘못된 UTF-8 을 끝없이 거슬러 가지 않도록
         *          이어지는 바이트를 `kMaxUTF8CharacterBytes - 1` 번까지만 물린다. 0 아래로는 가지 않는다. 층 0 이라 단언 보고 · 스레드 이름도 이것으로 자른다.
         */
        template <typename TChar>
        [[nodiscard]] static constexpr size_t floorToUTF8Boundary( const TChar* pText, size_t cut ) noexcept
        {
            for ( uint32 step = 0; step + 1 < kMaxUTF8CharacterBytes && cut > 0 && isUTF8Continuation( pText[cut] ); ++step )
            {
                --cut;
            }
            return cut;
        }

        // 유니코드 경계 값입니다(표준 값). UTF-16 은 기본 다국어 평면 밖의 글자를 앞 반쪽 · 뒤 반쪽 서로게이트 쌍으로 적는다.
        static constexpr uint32 kHighSurrogateFirst   = 0xD800;  ///< 앞 반쪽 U+D800 ~ U+DBFF 의 시작(서로게이트 구간의 시작)
        static constexpr uint32 kLowSurrogateFirst    = 0xDC00;  ///< 뒤 반쪽 U+DC00 ~ U+DFFF 의 시작
        static constexpr uint32 kSurrogateLast        = 0xDFFF;  ///< 서로게이트 구간의 끝
        static constexpr uint32 kSurrogatePayloadBits = 10;      ///< 반쪽 하나가 싣는 비트 수
        static constexpr uint32 kSurrogatePairFirst   = 0x10000; ///< 기본 다국어 평면 밖의 첫 코드 포인트
        static constexpr uint32 kReplacementCodepoint = 0xFFFD;  ///< 풀지 못한 글자 자리에 넣는 대체 문자 U+FFFD

        /** @brief UTF-16 단위가 쌍의 앞 반쪽인지입니다. */
        [[nodiscard]] static constexpr bool isHighSurrogate( const uint32 unit ) noexcept { return kHighSurrogateFirst <= unit && unit < kLowSurrogateFirst; }
        /** @brief UTF-16 단위가 쌍의 뒤 반쪽인지입니다. */
        [[nodiscard]] static constexpr bool isLowSurrogate( const uint32 unit ) noexcept { return kLowSurrogateFirst <= unit && unit <= kSurrogateLast; }
        /** @brief 서로게이트 쌍(@p high · @p low)이 적는 코드 포인트입니다. 두 인자가 앞 · 뒤 반쪽인지는 부르는 쪽이 먼저 본다. */
        [[nodiscard]] static constexpr uint32 combineSurrogatePair( const uint32 high, const uint32 low ) noexcept
        {
            return kSurrogatePairFirst + ( ( high - kHighSurrogateFirst ) << kSurrogatePayloadBits ) + ( low - kLowSurrogateFirst );
        }

        /** @brief ASCII 대문자를 소문자로 바꿉니다. 그 밖의 글자는 그대로입니다. */
        template <typename CharT>
        [[nodiscard]] static constexpr CharT toLower( const CharT ch ) noexcept
        {
            return isUpper( ch ) ? static_cast<CharT>( ch + ( CharT( 'a' ) - CharT( 'A' ) ) ) : ch;
        }

        /** @brief ASCII 소문자를 대문자로 바꿉니다. 그 밖의 글자는 그대로입니다. */
        template <typename CharT>
        [[nodiscard]] static constexpr CharT toUpper( const CharT ch ) noexcept
        {
            return isLower( ch ) ? static_cast<CharT>( ch - ( CharT( 'a' ) - CharT( 'A' ) ) ) : ch;
        }

        /**
         * @brief @p value 를 높은 자리부터 @p digitCount 글자로 @p pOut 에 씁니다(끝의 NUL 은 쓰지 않습니다).
         * @details 값이 @p digitCount 자리보다 크면 낮은 자리만 남고, 16 자리보다 많이 요구하면 앞을 `0` 으로 채웁니다.
         */
        static void writeHexDigits( utf8* pOut, uint64 value, uint32 digitCount, HexCase hexCase ) noexcept
        {
            const utf8 letterBase = hexCase == HexCase::Upper ? 'A' : 'a';
            for ( uint32 index = 0; index < digitCount; ++index )
            {
                const uint32 digitIndex = digitCount - 1 - index;
                const uint32 digit      = digitIndex < kMaxHexDigitCount ? static_cast<uint32>( ( value >> ( digitIndex * kBitsPerHexDigit ) ) & 0xFu ) : 0u;
                pOut[index]             = static_cast<utf8>( digit < kDecimalDigitCount ? '0' + digit : letterBase + ( digit - kDecimalDigitCount ) );
            }
        }

        /** @brief 글자 하나(`0`~`9` · `a`~`f` · `A`~`F`)를 0~15 로 읽습니다. 그 밖의 글자면 false 입니다. */
        [[nodiscard]] static constexpr bool tryParseHexDigit( utf8 digit, uint32& outValue ) noexcept
        {
            if ( isDigit( digit ) )
            {
                outValue = static_cast<uint32>( digit - '0' );
                return true;
            }
            if ( 'a' <= digit && digit <= 'f' )
            {
                outValue = static_cast<uint32>( digit - 'a' ) + kDecimalDigitCount;
                return true;
            }
            if ( 'A' <= digit && digit <= 'F' )
            {
                outValue = static_cast<uint32>( digit - 'A' ) + kDecimalDigitCount;
                return true;
            }
            return false;
        }

        /** @brief 1~16 글자의 16진수 글자 전체를 값 하나로 읽습니다. 비었거나 16 글자를 넘거나 16진수가 아닌 글자가 있으면 false 이고 @p outValue 는 그대로입니다. */
        [[nodiscard]] static constexpr bool tryParseHexFixed( string_view text, uint64& outValue ) noexcept
        {
            if ( text.empty() || text.size() > kMaxHexDigitCount )
                return false;
            uint64 value = 0;
            for ( const utf8 character : text )
            {
                uint32 digit = 0;
                if ( tryParseHexDigit( character, digit ) == false )
                    return false;
                value = ( value << kBitsPerHexDigit ) | digit;
            }
            outValue = value;
            return true;
        }

        /**
         * @brief 글자 두 개마다 바이트 하나로 읽어 @p pOut 에 @p byteCount 바이트를 씁니다. 글자 수가 `byteCount * 2` 가 아니거나 16진수가 아닌 글자가 있으면 false 이고, 뒤쪽에서 실패하면 앞 바이트는 이미 써 있습니다(성공한 때만 읽습니다).
         * @note 층 0 이라 `span`(Container)을 받지 못해 포인터와 개수를 받습니다.
         */
        [[nodiscard]] static bool tryParseHexBytes( string_view text, uint8* pOut, uint32 byteCount ) noexcept
        {
            if ( text.size() != static_cast<size_t>( byteCount ) * 2 )
                return false;
            for ( size_t byteIndex = 0; byteIndex < byteCount; ++byteIndex )
            {
                const size_t textIndex = byteIndex * 2;
                uint32       high      = 0;
                uint32       low       = 0;
                if ( tryParseHexDigit( text[textIndex], high ) == false || tryParseHexDigit( text[textIndex + 1], low ) == false )
                    return false;
                pOut[byteIndex] = static_cast<uint8>( ( high << kBitsPerHexDigit ) | low );
            }
            return true;
        }

    private:
        /** @brief 소문자 16진 글자(`0`~`9` · `a`~`f`)인지입니다. 대문자를 받지 않는 저장 형식(GUID · 다이제스트 글)에 쓴다. */
        template <typename CharT>
        [[nodiscard]] static constexpr bool isLowerHexDigit( const CharT ch ) noexcept
        {
            return isDigit( ch ) || ( CharT( 'a' ) <= ch && ch <= CharT( 'f' ) );
        }
    };

    static_assert( CharUtil::toLower( 'Q' ) == 'q' && CharUtil::toLower( L'Q' ) == L'q' && CharUtil::toLower( '1' ) == '1', "ASCII 대문자만 소문자가 된다" );
    static_assert( CharUtil::toUpper( 'q' ) == 'Q' && CharUtil::toUpper( L'q' ) == L'Q' && CharUtil::toUpper( '1' ) == '1', "ASCII 소문자만 대문자가 된다" );
} // namespace sw

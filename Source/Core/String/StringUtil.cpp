#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Core/Base/CharUtil.h"
#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct StringUtilInternal
        {
            static constexpr int32  kUTF8TwoBytePayloadMask      = 0x1F; ///< UTF-8 첫 바이트가 싣는 비트(RFC 3629)
            static constexpr int32  kUTF8ThreeBytePayloadMask    = 0x0F;
            static constexpr int32  kUTF8FourBytePayloadMask     = 0x07;
            static constexpr int32  kUTF8TwoByteMinCodepoint     = 0x80; ///< 이보다 작은 값을 두 바이트로 적으면 과장 표기다
            static constexpr int32  kUTF8ThreeByteMinCodepoint   = 0x800;
            static constexpr uint32 kUTF8OneByteMaxCodepoint     = 0x7F;
            static constexpr uint32 kUTF8TwoByteMaxCodepoint     = 0x7FF;
            static constexpr int32  kUTF8ContinuationPayloadMask = 0x3F; ///< 이어지는 바이트가 싣는 6 비트
            static constexpr int32  kUTF8ContinuationLead        = 0x80;
            static constexpr int32  kUTF8TwoByteLead             = 0xC0;
            static constexpr int32  kUTF8ThreeByteLead           = 0xE0;
            static constexpr int32  kUTF8FourByteLead            = 0xF0;
            static constexpr int32  kNonASCIIBit                 = 0x80;                  ///< 이 비트가 서면 ASCII 가 아니다
            static constexpr uint64 kNonASCIIBlockMask           = 0x8080808080808080ULL; ///< 여덟 바이트 가운데 하나라도 ASCII 가 아닌가
            static constexpr int32  kEscapeReserveSlack          = 16;
            static constexpr int32  kFirstPrintableASCII         = 0x20; ///< 이보다 작은 바이트는 제어 문자다

            /**
             * @brief 목적지 버퍼에 원본을 채우고 반드시 NUL 로 끝냅니다. 들어가지 않으면 자릅니다.
             * @details 두 오버로드(utf8 · utf16)가 같은 규칙을 따르도록 한 곳에 둡니다(플랫폼 함수를 부르면 플랫폼마다 결과가 다릅니다).
             */
            template <typename CharType>
            static void copyTerminated( CharType* pOutDestination, const CharType* pSource, uint32 length )
            {
                if ( pOutDestination == nullptr || length == 0 )
                    return;
                if ( pSource == nullptr )
                {
                    pOutDestination[0] = CharType{};
                    return;
                }

                uint32 copiedCount = 0;
                while ( copiedCount + 1 < length && pSource[copiedCount] != CharType{} )
                {
                    pOutDestination[copiedCount] = pSource[copiedCount];
                    ++copiedCount;
                }
                pOutDestination[copiedCount] = CharType{};
            }

            static constexpr uint32 kMaxUnicodeCodepoint  = 0x10FFFF;
            static constexpr uint32 kSurrogatePayloadMask = 0x3FF;
            static constexpr int32  kDecimalBase          = 10;

            struct UTF8LeadInfo
            {
                size_t _sequenceLength;
                uint32 _initialBits;
                uint32 _minCodepoint;
            };

            /**
             * @brief UTF-8 선행 바이트로 멀티바이트 시퀀스의 길이(1 ~ 4바이트)와 초기 비트를 분류합니다.
             */
            static constexpr UTF8LeadInfo classifyUTF8LeadByte( const uint8 leadByte ) noexcept
            {
                switch ( StringUtilInternal::getUTF8SequenceLength( leadByte ) ) // 길이 규칙은 StringUtil 하나, 여기는 길이별 초기 비트와 최소 코드 포인트만
                {
                    case 1:
                        return { 1, leadByte, 0 };
                    case 2:
                        return { 2, static_cast<uint32>( leadByte & kUTF8TwoBytePayloadMask ), kUTF8TwoByteMinCodepoint };
                    case 3:
                        return { 3, static_cast<uint32>( leadByte & kUTF8ThreeBytePayloadMask ), kUTF8ThreeByteMinCodepoint };
                    case 4:
                        return { 4, static_cast<uint32>( leadByte & kUTF8FourBytePayloadMask ), CharUtil::kSurrogatePairFirst };
                    default:
                        return { 0, 0, 0 };
                }
            }

            /** @brief @p position 부터 8 바이트가 모두 ASCII 인 덩어리를 건너뛴 위치입니다(64 비트 SWAR, 한 번에 8 글자). */
            static size_t skipASCIIBlocks( const uint8* pData, size_t position, const size_t length ) noexcept
            {
                while ( position + 8 <= length )
                {
                    uint64 chunk{ 0 };
                    Memory::copy( &chunk, pData + position, 8 );
                    if ( ( chunk & kNonASCIIBlockMask ) != 0 )
                        break;
                    position += 8;
                }
                return position;
            }

            /**
             * @brief 바이트 배열이 UTF-8 인코딩 규칙을 지키는지 검증합니다.
             * @details
             * - 64비트 SWAR(SIMD Within A Register) 빠른 검사:
             *   대부분의 텍스트(로그 포맷, 태그, 영문 등)가 7비트 ASCII(0x00 ~ 0x7F)라는 점을 이용해, `uint64` 로 8바이트씩 읽어
             *   최상위 비트 마스크(`0x8080808080808080ULL`)로 한 번에 8바이트를 검사합니다.
             * - 멀티바이트 시퀀스 검증:
             *   ASCII 가 아닌 바이트를 만났을 때만 2 ~ 4바이트 UTF-8 선행 바이트를 분류하고, 후속 바이트(0x80 ~ 0xBF) · overlong ·
             *   서로게이트(0xD800 ~ 0xDFFF) · 유니코드 최대 범위를 검사합니다.
             */
            static bool isValidUTF8( const uint8* pData, const size_t length ) noexcept
            {
                size_t position = skipASCIIBlocks( pData, 0, length );
                while ( position < length )
                {
                    // 1바이트 ASCII 문자(0x00 ~ 0x7F) 뒤에는 다시 8바이트 빠른 검사를 시도한다
                    if ( ( pData[position] & kNonASCIIBit ) == 0 )
                    {
                        position = skipASCIIBlocks( pData, position + 1, length );
                        continue;
                    }

                    // 2 ~ 4바이트 멀티바이트 시퀀스는 디코더와 같은 한 해석(`decodeUTF8Sequence`)으로 검증한다 - 검증기와 디코더가 다르게 판정하지 않는다.
                    const DecodedCodepoint decoded = decodeUTF8Sequence( reinterpret_cast<const utf8*>( pData ) + position, length - position );
                    if ( decoded._bValid == false )
                        return false;
                    position += decoded._byteCount;
                }
                return true;
            }

            struct DecodedCodepoint
            {
                uint32 _codepoint;
                size_t _byteCount; ///< 이 글자로 소비한 바이트 수. 잘못된 입력이어도 1 이상입니다.
                bool   _bValid;    ///< 올바른 UTF-8 이었으면 true. false 면 `_codepoint` 는 U+FFFD 입니다.
            };

            /**
             * @brief UTF-8 한 글자를 읽습니다. 잘못된 입력은 U+FFFD 한 글자로 바꾸고, 읽을 수 있는 다음 바이트부터 다시 시작합니다.
             * @details 주의: 검증 없이 비트만 이어 붙이면 선두가 될 수 없는 바이트(0x80~0xBF · 0xF8~0xFF)가 U+0000 이 되어 Win32
             *          경로 API 에서 문자열이 그 위치에서 끊기고, 연속 바이트를 확인하지 않으면 잘린 시퀀스 뒤의 ASCII(`/` · `.`)를 삼킵니다
             *          (CP949 로 된 한글 경로가 UTF-8 로 잘못 들어오면 경로가 조용히 다른 파일을 가리킵니다). 대체 방식은 유니코드 권고(최대
             *          부분 시퀀스마다 U+FFFD 하나)를 따릅니다.
             */
            static DecodedCodepoint decodeUTF8Sequence( const utf8* pData, const size_t remaining ) noexcept
            {
                const UTF8LeadInfo lead = classifyUTF8LeadByte( static_cast<uint8>( pData[0] ) );
                if ( lead._sequenceLength == 0 )
                    return { CharUtil::kReplacementCodepoint, 1, false };

                uint32 codepoint = lead._initialBits;
                for ( size_t byteIndex = 1; byteIndex < lead._sequenceLength; ++byteIndex )
                {
                    // 잘렸거나 연속 바이트가 아니면 거기까지를 한 글자로 치고, 그 바이트부터 다시 읽는다(삼키지 않는다).
                    const bool bTruncated = byteIndex >= remaining;
                    if ( bTruncated || CharUtil::isUTF8Continuation( pData[byteIndex] ) == false )
                        return { CharUtil::kReplacementCodepoint, byteIndex, false };
                    codepoint = ( codepoint << 6 ) | ( static_cast<uint8>( pData[byteIndex] ) & kUTF8ContinuationPayloadMask );
                }

                const bool bIsOverlong       = codepoint < lead._minCodepoint;
                const bool bIsSurrogate      = ( CharUtil::kHighSurrogateFirst <= codepoint ) && ( codepoint <= CharUtil::kSurrogateLast );
                const bool bIsOutOfRange     = codepoint > kMaxUnicodeCodepoint;
                const bool bInvalidCodepoint = bIsOverlong || bIsSurrogate || bIsOutOfRange;
                if ( bInvalidCodepoint )
                    return { CharUtil::kReplacementCodepoint, lead._sequenceLength, false };

                return { codepoint, lead._sequenceLength, true };
            }

            /** @brief 코드 포인트 하나를 UTF-16 단위로 @p outValue 끝에 붙입니다 — 평면 밖은 서로게이트 쌍이다(인코딩은 여기 하나). */
            template <typename TUnitContainer>
            static void appendUTF16Units( TUnitContainer& outValue, const uint32 codepoint )
            {
                using Unit = typename TUnitContainer::value_type;
                if ( codepoint < CharUtil::kSurrogatePairFirst )
                {
                    outValue.push_back( static_cast<Unit>( codepoint ) );
                    return;
                }
                const uint32 value = codepoint - CharUtil::kSurrogatePairFirst;
                outValue.push_back( static_cast<Unit>( CharUtil::kHighSurrogateFirst + ( value >> CharUtil::kSurrogatePayloadBits ) ) );
                outValue.push_back( static_cast<Unit>( CharUtil::kLowSurrogateFirst + ( value & kSurrogatePayloadMask ) ) );
            }

            /**
             * @brief UTF-16 단위 열 @p pUnit(@p count 개)의 @p inoutIndex 자리 글자 하나를 읽고 다음 자리로 옮깁니다 — 쌍은 한 글자, 짝 없는 서로게이트는 U+FFFD(디코딩은 여기 하나).
             */
            template <typename TUnit>
            static uint32 decodeUTF16Unit( const TUnit* pUnit, const size_t count, size_t& inoutIndex )
            {
                const uint32 unit = static_cast<uint32>( pUnit[inoutIndex] );
                ++inoutIndex;
                if ( unit < CharUtil::kHighSurrogateFirst || unit > CharUtil::kSurrogateLast )
                    return unit;
                const uint32 next                = inoutIndex < count ? static_cast<uint32>( pUnit[inoutIndex] ) : 0u;
                const bool   bNextIsLowSurrogate = CharUtil::isLowSurrogate( next );
                if ( unit >= CharUtil::kLowSurrogateFirst || bNextIsLowSurrogate == false )
                    return CharUtil::kReplacementCodepoint;
                ++inoutIndex;
                return CharUtil::combineSurrogatePair( unit, next );
            }

            static void appendWideChar( wstring& outValue, const uint32 codepoint )
            {
                if constexpr ( sizeof( utf16 ) == 2 )
                    appendUTF16Units( outValue, codepoint );
                else
                    outValue.push_back( static_cast<utf16>( codepoint ) );
            }

            static void appendUTF8( string& outValue, const uint32 codepoint )
            {
                if ( codepoint <= kUTF8OneByteMaxCodepoint )
                {
                    outValue.push_back( static_cast<utf8>( codepoint ) );
                }
                else if ( codepoint <= kUTF8TwoByteMaxCodepoint )
                {
                    outValue.push_back( static_cast<utf8>( kUTF8TwoByteLead | ( codepoint >> 6 ) ) );
                    outValue.push_back( static_cast<utf8>( kUTF8ContinuationLead | ( codepoint & kUTF8ContinuationPayloadMask ) ) );
                }
                else if ( codepoint <= 0xFFFF )
                {
                    outValue.push_back( static_cast<utf8>( kUTF8ThreeByteLead | ( codepoint >> 12 ) ) );
                    outValue.push_back( static_cast<utf8>( kUTF8ContinuationLead | ( ( codepoint >> 6 ) & kUTF8ContinuationPayloadMask ) ) );
                    outValue.push_back( static_cast<utf8>( kUTF8ContinuationLead | ( codepoint & kUTF8ContinuationPayloadMask ) ) );
                }
                else
                {
                    outValue.push_back( static_cast<utf8>( kUTF8FourByteLead | ( codepoint >> 18 ) ) );
                    outValue.push_back( static_cast<utf8>( kUTF8ContinuationLead | ( ( codepoint >> 12 ) & kUTF8ContinuationPayloadMask ) ) );
                    outValue.push_back( static_cast<utf8>( kUTF8ContinuationLead | ( ( codepoint >> 6 ) & kUTF8ContinuationPayloadMask ) ) );
                    outValue.push_back( static_cast<utf8>( kUTF8ContinuationLead | ( codepoint & kUTF8ContinuationPayloadMask ) ) );
                }
            }

            /** @brief `to_string` 여섯 오버로드의 몸체입니다 — 숫자 쓰기는 `StringUtil::appendNumber` 하나다(최단 왕복 표현이라 64 글자 안에 늘 든다). */
            template <typename T>
            static string numberToString( T value )
            {
                string text;
                StringUtil::appendNumber( text, value );
                return text;
            }

            /**
             * @brief 문자를 하나씩 바꾼 사본을 만듭니다. `toUpper` · `toLower` 의 utf8 · utf16 네 벌이 같은 뼈대(길이 재기 · 크기 잡기 · 한 글자씩 변환)를 씁니다.
             * @details 바꾸는 규칙만 호출하는 쪽이 넘깁니다. utf8 은 ASCII 만, utf16 은 ASCII 밖을 C 런타임(`towupper` · `towlower`)에 맡깁니다.
             */
            template <typename StringType, typename CharType, typename MapFn>
            static StringType mapEachChar( const CharType* pInput, MapFn&& mapChar )
            {
                if ( StringUtil::isNullOrEmpty( pInput ) )
                    return {};

                const size_t length = StringUtil::strlen( pInput );
                StringType   result;
                result.resize( length );
                for ( size_t charIndex = 0; charIndex < length; ++charIndex )
                {
                    result[charIndex] = mapChar( pInput[charIndex] );
                }
                return result;
            }

            /** @brief 길이가 같고 글자마다 같으면 true 입니다. 대소문자 무시는 ASCII 만 합니다. `string_view` · `wstring_view` 가 함께 씁니다. */
            template <typename ViewType>
            static bool equalsView( ViewType lhs, ViewType rhs, TextCase textCase ) noexcept
            {
                if ( lhs.size() != rhs.size() )
                    return false;
                if ( textCase == TextCase::Exact )
                    return lhs == rhs;
                for ( size_t charIndex = 0; charIndex < lhs.size(); ++charIndex )
                {
                    if ( lhs[charIndex] != rhs[charIndex] && CharUtil::toLower( lhs[charIndex] ) != CharUtil::toLower( rhs[charIndex] ) )
                        return false;
                }
                return true;
            }

            /**
             * @brief 글자를 부호 없이 견줘 첫 차이를, 앞이 같으면 길이 차이의 부호를 돌려줍니다. `string_view` · `wstring_view` 가 함께 씁니다.
             * @details `char` 를 그대로 int 로 넓히면 UTF-8 의 0x80 이상 바이트가 음수가 되어, 한글처럼 ASCII 가 아닌 글자가 섞인 글이 ASCII 보다
             *          작다고 나온다(strcmp 규약과 반대). 정렬 · 이진 검색이 이 함수를 쓰므로 부호 없이 견준다.
             */
            template <typename ViewType>
            static int32 compareView( ViewType lhs, ViewType rhs, TextCase textCase ) noexcept
            {
                using UnsignedChar     = std::make_unsigned_t<typename ViewType::value_type>;
                const size_t minLength = ( lhs.size() < rhs.size() ) ? lhs.size() : rhs.size();
                const bool   bFold     = textCase == TextCase::IgnoreCase;
                for ( size_t charIndex = 0; charIndex < minLength; ++charIndex )
                {
                    const int32 c1 = static_cast<int32>( static_cast<UnsignedChar>( bFold ? CharUtil::toLower( lhs[charIndex] ) : lhs[charIndex] ) );
                    const int32 c2 = static_cast<int32>( static_cast<UnsignedChar>( bFold ? CharUtil::toLower( rhs[charIndex] ) : rhs[charIndex] ) );
                    if ( c1 != c2 )
                        return c1 - c2;
                }
                if ( lhs.size() == rhs.size() )
                    return 0;
                return lhs.size() < rhs.size() ? -1 : 1;
            }

            /**
             * @brief 부동소수 토큰을 `from_chars` 로 유한한 수로만 읽습니다(`parseFloat` · `parseDouble`).
             * @details 앞의 `+` 하나는 받는다(`from_chars` 가 받지 않는다). 그 뒤에 또 부호가 오면 숫자가 아니다 — `+` 를 제거하고 그냥
             *          넘기면 `"+-5"` 가 -5 가 된다(`parseInt` 는 거절한다). 그리고 `from_chars` 는 "nan" · "inf" 를 받는데, 설정 · 에셋의
             *          그 글자가 트랜스폼 · 물리 값으로 조용히 흘러들면 원인을 찾기 어렵다(NaN 은 비교마다 거짓이라 범위 검사도 지나간다).
             *          float32 는 float32 로 바로 읽는다(배 정밀도를 거치면 드물게 반올림이 두 번 일어난다).
             */
            template <typename TFloat>
            [[nodiscard]] static bool parseFiniteFloatToken( string_view token, TFloat& outValue )
            {
                string_view trimmed = StringUtil::trim( token );
                if ( trimmed.empty() )
                    return false;
                if ( trimmed.front() == '+' )
                {
                    trimmed.remove_prefix( 1 );
                    const bool bMalformedSignedNumber = trimmed.empty() || trimmed.front() == '-' || trimmed.front() == '+';
                    if ( bMalformedSignedNumber )
                        return false;
                }

                TFloat value{ 0 };
                const auto [ptr, ec]         = std::from_chars( trimmed.data(), trimmed.data() + trimmed.size(), value );
                const bool bFloatParseFailed = ec != std::errc{} || ptr != trimmed.data() + trimmed.size() || MathUtil::isFinite( value ) == false;
                if ( bFloatParseFailed )
                    return false;
                outValue = value;
                return true;
            }

            /**
             * @brief 정수 토큰의 앞부분(공백 · 부호(`+`, 허용하면 `-`) · 기수 접두사(`0x`))을 잘라 냅니다.
             * @details `parseInt` · `parseInt64` · `parseUint64` 가 함께 씁니다. 기수가 0 이면 접두사로 정하고
             *          (없으면 10), 기수 16 은 `0x` 가 있어도 되고 없어도 됩니다. 부호를 허용하지 않는 쪽(`uint64`)은 `-` 를 남겨 두어
             *          `from_chars` 가 거부하게 합니다.
             * @return 숫자 부분이 남고 기수가 [2, 36] 이면 true
             */
            static bool splitIntegerToken( string_view token, bool bAllowNegative, int32& inoutBase, string_view& outDigits, bool& outbNegative )
            {
                string_view trimmed = StringUtil::trim( token );
                outbNegative        = false;
                if ( trimmed.empty() )
                    return false;

                if ( trimmed.front() == '+' )
                {
                    trimmed.remove_prefix( 1 );
                }
                else if ( bAllowNegative && trimmed.front() == '-' )
                {
                    outbNegative = true;
                    trimmed.remove_prefix( 1 );
                }
                if ( trimmed.empty() )
                    return false;

                const bool bHexPrefix = trimmed.size() >= 2 && trimmed[0] == '0' && ( trimmed[1] == 'x' || trimmed[1] == 'X' );
                if ( inoutBase == 0 )
                    inoutBase = bHexPrefix ? StringUtil::kHexBase : StringUtil::kDecimalBase;
                if ( inoutBase == StringUtil::kHexBase && bHexPrefix )
                    trimmed.remove_prefix( 2 );

                const bool bInvalidBaseOrDigits = inoutBase < 2 || inoutBase > StringUtil::kMaxNumberBase || trimmed.empty();
                if ( bInvalidBaseOrDigits )
                    return false;
                outDigits = trimmed;
                return true;
            }

            /** @brief 남은 글자가 모두 숫자여야 true 입니다. 뒤에 다른 것이 붙어 있으면 실패입니다. */
            template <typename UnsignedType>
            [[nodiscard]] static bool parseDigitsExact( string_view digits, int32 base, UnsignedType& outValue )
            {
                const auto [ptr, ec] = std::from_chars( digits.data(), digits.data() + digits.size(), outValue, base );
                return ec == std::errc{} && ptr == digits.data() + digits.size();
            }

            /** @brief 부호 있는 정수를 읽습니다. 절댓값을 부호 없는 타입으로 읽고 범위를 확인합니다(최솟값의 절댓값은 최댓값 + 1 입니다). */
            template <typename SignedType, typename UnsignedType>
            [[nodiscard]] static bool parseSignedInteger( string_view token, int32 base, SignedType kMinValue, SignedType kMaxValue, SignedType& outValue )
            {
                string_view digits;
                bool        bNegative{ false };
                if ( splitIntegerToken( token, true, base, digits, bNegative ) == false )
                    return false;

                UnsignedType magnitude{ 0 };
                if ( parseDigitsExact( digits, base, magnitude ) == false )
                    return false;

                const UnsignedType maxMagnitude = static_cast<UnsignedType>( kMaxValue );
                if ( bNegative )
                {
                    if ( magnitude > maxMagnitude + 1 )
                        return false;
                    outValue = ( magnitude == maxMagnitude + 1 ) ? kMinValue : -static_cast<SignedType>( magnitude );
                    return true;
                }
                if ( magnitude > maxMagnitude )
                    return false;
                outValue = static_cast<SignedType>( magnitude );
                return true;
            }

            /** @brief 잘못된 UTF-8 바이트를 대신하는 글자(U+FFFD)입니다. */
            static constexpr string_view kReplacement = "\\ufffd";

            /** @brief 따로 적는 이스케이프가 있는 제어 문자이면 그 글자(`n` 등), 없으면 0 입니다. */
            static utf8 getShortEscape( utf8 character )
            {
                switch ( character )
                {
                    case '\b':
                        return 'b';
                    case '\f':
                        return 'f';
                    case '\n':
                        return 'n';
                    case '\r':
                        return 'r';
                    case '\t':
                        return 't';
                    case '"':
                        return '"';
                    case '\\':
                        return '\\';
                    default:
                        return 0;
                }
            }

            static void appendToString( void* pContext, string_view piece ) { static_cast<string*>( pContext )->append( piece ); }

            /** @brief UTF-8 BOM 세 바이트입니다. */
            static constexpr uint8  kUTF8BomByte0 = 0xEF;
            static constexpr uint8  kUTF8BomByte1 = 0xBB;
            static constexpr uint8  kUTF8BomByte2 = 0xBF;
            static constexpr size_t kUTF8BomSize  = 3;

            /** @brief @p pData 의 앞 @p size 바이트가 BOM 으로 시작하는지 봅니다. */
            static bool hasUTF8Bom( const uint8* pData, size_t size )
            {
                return pData != nullptr && size >= kUTF8BomSize && pData[0] == kUTF8BomByte0 && pData[1] == kUTF8BomByte1 && pData[2] == kUTF8BomByte2;
            }

            /**
             * @brief 선두 바이트가 알리는 UTF-8 시퀀스 길이(1 ~ 4)입니다. 선두가 될 수 없는 바이트(이어지는 바이트 · 0xF8 이상)는 0 입니다.
             * @details 시퀀스 길이 규칙은 여기 하나다. 값 범위(overlong · 서로게이트 · U+10FFFF 초과)는 이 길이를 쓰는 디코더(`decodeUTF8`)가 판정한다.
             *          바이트로 자르거나 한 글자 지우는 코드가 연속 바이트 판정을 제각각 쓰면 한 벌만 고쳐지고 나머지가 틀린 채 남는다 — 판정과 물러나기는 이 형식 하나다.
             */
            static uint32 getUTF8SequenceLength( uint8 leadByte )
            {
                if ( ( leadByte & StringUtil::kUTF8OneByteMask ) == StringUtil::kUTF8OneByteTag )
                    return 1;
                if ( ( leadByte & StringUtil::kUTF8TwoByteMask ) == StringUtil::kUTF8TwoByteTag )
                    return 2;
                if ( ( leadByte & StringUtil::kUTF8ThreeByteMask ) == StringUtil::kUTF8ThreeByteTag )
                    return 3;
                if ( ( leadByte & StringUtil::kUTF8FourByteMask ) == StringUtil::kUTF8FourByteTag )
                    return CharUtil::kMaxUTF8CharacterBytes;
                return 0;
            }
        };

        /** @brief 패턴 마디 @p patternIndex 부터가 경로 마디 @p textIndex 부터에 모두 맞는지 봅니다. 마디 `**` 만 폴더를 넘습니다. */
        bool matchesPathSegmentsInternal( const vector<string_view>& listPattern, size_t patternIndex, const vector<string_view>& listText, size_t textIndex )
        {
            while ( patternIndex < listPattern.size() )
            {
                if ( listPattern[patternIndex] == "**" )
                {
                    for ( size_t skipIndex = textIndex; skipIndex <= listText.size(); ++skipIndex )
                    {
                        if ( matchesPathSegmentsInternal( listPattern, patternIndex + 1, listText, skipIndex ) )
                            return true;
                    }
                    return false;
                }
                if ( textIndex >= listText.size() || StringUtil::matchesWildcard( listPattern[patternIndex], listText[textIndex] ) == false )
                    return false;
                ++patternIndex;
                ++textIndex;
            }
            return textIndex == listText.size();
        }
    } // namespace

    string StringUtil::toString( const Error& error )
    {
        string text{ error.message() };
        if ( error.detail().empty() == false )
            text.append( ": " ).append( error.detail() );
        return text;
    }

    string StringUtil::truncateWithEllipsis( const string_view text, const size_t maxBytes )
    {
        constexpr string_view kMarker = constant::log::kTruncatedMarker;
        if ( text.size() <= maxBytes )
            return string{ text };
        const bool bMarker = maxBytes >= kMarker.size();
        string     result{ text.substr( 0, floorToUTF8Boundary( text, bMarker ? maxBytes - kMarker.size() : maxBytes ) ) };
        if ( bMarker )
            result.append( kMarker );
        return result;
    }

    /**
     * @brief 32비트 부호 있는 정수를 문자열로 바꿉니다(포맷은 스택 버퍼에서 합니다).
     */
    string to_string( int32 value )
    {
        return StringUtilInternal::numberToString( value );
    }

    /**
     * @brief 32비트 부호 없는 정수를 문자열로 변환합니다.
     */
    string to_string( uint32 value )
    {
        return StringUtilInternal::numberToString( value );
    }

    /**
     * @brief 64비트 정수를 문자열로 변환합니다.
     */
    string to_string( int64 value )
    {
        return StringUtilInternal::numberToString( value );
    }

    /**
     * @brief 64비트 부호 없는 정수를 문자열로 변환합니다.
     */
    string to_string( uint64 value )
    {
        return StringUtilInternal::numberToString( value );
    }

    /**
     * @brief 32비트 부동소수점 숫자를 문자열로 변환합니다.
     */
    string to_string( float32 value )
    {
        return StringUtilInternal::numberToString( value );
    }

    /**
     * @brief 64비트 배정밀도 부동소수점 숫자를 문자열로 변환합니다.
     */
    string to_string( float64 value )
    {
        return StringUtilInternal::numberToString( value );
    }

    void StringUtil::wipeSecret( string& inoutSecret )
    {
        Memory::secureZero( inoutSecret.data(), inoutSecret.size() );
        inoutSecret.clear();
    }

    void StringUtil::wipeSecret( vector<string>& inoutListSecret )
    {
        for ( string& secret : inoutListSecret )
        {
            wipeSecret( secret );
        }
        inoutListSecret.clear();
    }

    bool StringUtil::isNullOrEmpty( const utf8* pStr )
    {
        return ( pStr == nullptr || *pStr == '\0' );
    }

    bool StringUtil::isNullOrEmpty( const utf16* pStr )
    {
        return ( pStr == nullptr || *pStr == L'\0' );
    }

    wstring StringUtil::utf8ToUTF16( const utf8* pInput )
    {
        if ( isNullOrEmpty( pInput ) )
            return {};

        const size_t length = strlen( pInput );
        wstring      result{};
        result.reserve( length );

        // 잘못된 입력은 어서트가 아니라 대체 문자다. 이 입력은 파일 이름 · 사용자 글자처럼 밖에서 온다.
        bool   bHadInvalidSequence{ false };
        size_t position{ 0 };
        while ( position < length )
        {
            const uint8 byte0 = static_cast<uint8>( pInput[position] );
            if ( CharUtil::isASCII( byte0 ) )
            {
                result.push_back( static_cast<utf16>( byte0 ) );
                ++position;
                continue;
            }

            const StringUtilInternal::DecodedCodepoint decoded = StringUtilInternal::decodeUTF8Sequence( pInput + position, length - position );
            StringUtilInternal::appendWideChar( result, decoded._codepoint );
            position += decoded._byteCount;
            if ( decoded._bValid == false )
                bHadInvalidSequence = true;
        }

        if ( bHadInvalidSequence )
            SW_LOW_LEVEL_WARNING_ID( "StringUtil.InvalidUTF8", "utf8ToUTF16: input is not valid UTF-8; invalid bytes were replaced with U+FFFD" );
        return result;
    }

    size_t StringUtil::findUTF16CompleteLength( const utf16* pUnits, size_t count )
    {
        if ( pUnits == nullptr || count == 0 )
            return 0;
        const uint32 last         = static_cast<uint32>( pUnits[count - 1] );
        const bool   bHighPending = CharUtil::isHighSurrogate( last );
        return bHighPending ? count - 1 : count;
    }

    string StringUtil::utf16ToUTF8( const utf16* pInput )
    {
        if ( isNullOrEmpty( pInput ) )
            return {};

        const size_t length = strlen( pInput );
        string       result{};
        result.reserve( length );

        size_t position{ 0 };
        while ( position < length )
        {
            uint32 codepoint = pInput[position];
            if ( CharUtil::isASCII( codepoint ) )
            {
                result.push_back( static_cast<utf8>( codepoint ) );
                ++position;
                continue;
            }

            // POSIX 의 4 바이트 wchar_t 에도 서로게이트가 올 수 있다(Windows 에서 온 글). 짝 없이 그대로 옮기면 UTF-8 이 아니어서 아래 단언에서 죽는다.
            StringUtilInternal::appendUTF8( result, StringUtilInternal::decodeUTF16Unit( pInput, length, position ) );
        }

        SW_LOW_LEVEL_ASSERT( isValidUTF8( result.c_str() ), "Not a UTF-8 string" );
        return result;
    }

    bool StringUtil::isValidUTF8( string_view text )
    {
        return StringUtilInternal::isValidUTF8( reinterpret_cast<const uint8*>( text.data() ), text.size() );
    }

    string StringUtil::toUpper( const utf8* pInput )
    {
        return StringUtilInternal::mapEachChar<string>( pInput, []( utf8 ch )
        { return CharUtil::toUpper( ch ); } );
    }

    wstring StringUtil::toUpper( const utf16* pInput )
    {
        return StringUtilInternal::mapEachChar<wstring>( pInput, []( utf16 ch )
        { return CharUtil::isASCII( ch ) ? CharUtil::toUpper( ch ) : static_cast<utf16>( std::towupper( static_cast<wint_t>( ch ) ) ); } );
    }

    string StringUtil::toLower( const utf8* pInput )
    {
        return StringUtilInternal::mapEachChar<string>( pInput, []( utf8 ch )
        { return CharUtil::toLower( ch ); } );
    }

    string StringUtil::toLower( string_view text )
    {
        string result( text );
        for ( utf8& ch : result )
        {
            ch = CharUtil::toLower( ch );
        }
        return result;
    }

    wstring StringUtil::toLower( const utf16* pInput )
    {
        return StringUtilInternal::mapEachChar<wstring>( pInput, []( utf16 ch )
        { return CharUtil::isASCII( ch ) ? CharUtil::toLower( ch ) : static_cast<utf16>( std::towlower( static_cast<wint_t>( ch ) ) ); } );
    }

    string StringUtil::toSnakeCase( string_view pascalName, bool bUpper )
    {
        string result;
        result.reserve( pascalName.size() + pascalName.size() / 2 );
        for ( size_t index = 0; index < pascalName.size(); ++index )
        {
            const utf8 ch             = pascalName[index];
            const bool bUpperChar     = CharUtil::isUpper( ch );
            const bool bPreviousLower = index > 0 && ( CharUtil::isLower( pascalName[index - 1] ) || CharUtil::isDigit( pascalName[index - 1] ) );
            const bool bPreviousUpper = index > 0 && CharUtil::isUpper( pascalName[index - 1] );
            const bool bNextLower     = index + 1 < pascalName.size() && CharUtil::isLower( pascalName[index + 1] );
            const bool bWordStart     = bUpperChar && ( bPreviousLower || ( bPreviousUpper && bNextLower ) ); // `HTTPMethod` 의 M 은 대문자 줄의 끝이자 새 낱말이다
            if ( bWordStart )
                result.push_back( '_' );
            result.push_back( bUpper ? CharUtil::toUpper( ch ) : CharUtil::toLower( ch ) );
        }
        return result;
    }

    void StringUtil::replaceChar( string& inoutString, const utf8 fromChar, const utf8 toChar )
    {
        for ( utf8& ch : inoutString )
        {
            if ( ch == fromChar )
                ch = toChar;
        }
    }

    void StringUtil::replaceChar( wstring& inoutString, const utf16 fromChar, const utf16 toChar )
    {
        for ( utf16& ch : inoutString )
        {
            if ( ch == fromChar )
                ch = toChar;
        }
    }

    string StringUtil::replace( string_view input, string_view from, string_view to )
    {
        if ( input.empty() || from.empty() )
            return string{ input.data(), input.size() };

        string result;
        result.reserve( input.size() );
        size_t startPosition = 0;
        size_t findPosition  = input.find( from, startPosition );
        while ( findPosition != string_view::npos )
        {
            const string_view prefix = input.substr( startPosition, findPosition - startPosition );
            result.append( prefix.data(), prefix.size() );
            result.append( to.data(), to.size() );
            startPosition = findPosition + from.size();
            findPosition  = input.find( from, startPosition );
        }
        const string_view suffix = input.substr( startPosition );
        result.append( suffix.data(), suffix.size() );
        return result;
    }

    bool StringUtil::equals( string_view lhs, string_view rhs, TextCase textCase ) noexcept
    {
        return StringUtilInternal::equalsView( lhs, rhs, textCase );
    }

    bool StringUtil::equals( wstring_view lhs, wstring_view rhs, TextCase textCase ) noexcept
    {
        return StringUtilInternal::equalsView( lhs, rhs, textCase );
    }

    bool StringUtil::equals( const utf8* pLhs, const utf8* pRhs, TextCase textCase ) noexcept
    {
        if ( pLhs == pRhs )
            return true;
        if ( pLhs == nullptr || pRhs == nullptr )
            return false;
        return StringUtilInternal::equalsView( string_view( pLhs ), string_view( pRhs ), textCase );
    }

    bool StringUtil::equals( const utf16* pLhs, const utf16* pRhs, TextCase textCase ) noexcept
    {
        if ( pLhs == pRhs )
            return true;
        if ( pLhs == nullptr || pRhs == nullptr )
            return false;
        return StringUtilInternal::equalsView( wstring_view( pLhs ), wstring_view( pRhs ), textCase );
    }

    int32 StringUtil::compare( string_view lhs, string_view rhs, TextCase textCase ) noexcept
    {
        return StringUtilInternal::compareView( lhs, rhs, textCase );
    }

    int32 StringUtil::compare( wstring_view lhs, wstring_view rhs, TextCase textCase ) noexcept
    {
        return StringUtilInternal::compareView( lhs, rhs, textCase );
    }

    // 널 포인터는 같은 포인터가 아니면 비어 있지 않은 글보다 작다. 그 밖은 뷰 판과 같은 규칙이다.
    int32 StringUtil::compare( const utf8* pLhs, const utf8* pRhs, TextCase textCase ) noexcept
    {
        if ( pLhs == pRhs )
            return 0;
        if ( pLhs == nullptr || pRhs == nullptr )
            return pLhs == nullptr ? -1 : 1; // 널이 앞선다
        return StringUtilInternal::compareView( string_view( pLhs ), string_view( pRhs ), textCase );
    }

    int32 StringUtil::compare( const utf16* pLhs, const utf16* pRhs, TextCase textCase ) noexcept
    {
        if ( pLhs == pRhs )
            return 0;
        if ( pLhs == nullptr || pRhs == nullptr )
            return pLhs == nullptr ? -1 : 1; // 널이 앞선다
        return StringUtilInternal::compareView( wstring_view( pLhs ), wstring_view( pRhs ), textCase );
    }

    bool StringUtil::startsWith( string_view str, string_view prefix, TextCase textCase ) noexcept
    {
        return str.size() >= prefix.size() && equals( str.substr( 0, prefix.size() ), prefix, textCase );
    }

    bool StringUtil::endsWith( string_view str, string_view suffix, TextCase textCase ) noexcept
    {
        return str.size() >= suffix.size() && equals( str.substr( str.size() - suffix.size() ), suffix, textCase );
    }

    bool StringUtil::contains( string_view str, string_view sub, TextCase textCase ) noexcept
    {
        if ( sub.empty() )
            return true;
        if ( str.size() < sub.size() )
            return false;
        if ( textCase == TextCase::Exact )
            return str.find( sub ) != string_view::npos;

        // 대소문자를 무시할 때는 시작 위치마다 `equals` 로 확인한다. 사본을 만들지 않는다.
        // 첫 글자가 맞는 자리에서만 조각을 견주어 자리마다 조각을 견주는 비용(줄 길이 × 검색어 길이)을 피한다.
        const size_t lastStart  = str.size() - sub.size();
        const utf8   firstLower = CharUtil::toLower( sub.front() );
        for ( size_t start = 0; start <= lastStart; ++start )
        {
            if ( CharUtil::toLower( str[start] ) != firstLower )
                continue;
            if ( equals( str.substr( start, sub.size() ), sub, TextCase::IgnoreCase ) )
                return true;
        }
        return false;
    }

    bool StringUtil::matchesWildcard( string_view pattern, string_view text ) noexcept
    {
        // 별표 하나를 기억해 두고 어긋나면 그 별표 뒤부터 다시 맞춘다(되돌아가기 한 칸).
        size_t patternIndex = 0;
        size_t textIndex    = 0;
        size_t starIndex    = string_view::npos;
        size_t matchIndex   = 0;
        while ( textIndex < text.size() )
        {
            const bool bPatternLeft = patternIndex < pattern.size();
            // 별표를 글자 비교보다 먼저 본다. 글에 `*` 가 있으면 패턴의 `*` 가 그 글자로 먹혀 와일드카드 노릇을 못 한다.
            const bool bStar        = bPatternLeft && pattern[patternIndex] == '*';
            const bool bCharMatches = bPatternLeft && bStar == false && ( pattern[patternIndex] == '?' || CharUtil::toLower( pattern[patternIndex] ) == CharUtil::toLower( text[textIndex] ) );
            if ( bStar )
            {
                starIndex  = patternIndex++;
                matchIndex = textIndex;
            }
            else if ( bCharMatches )
            {
                ++patternIndex;
                ++textIndex;
            }
            else if ( starIndex != string_view::npos )
            {
                patternIndex = starIndex + 1;
                textIndex    = ++matchIndex;
            }
            else
            {
                return false;
            }
        }
        while ( patternIndex < pattern.size() && pattern[patternIndex] == '*' )
        {
            ++patternIndex;
        }
        return patternIndex == pattern.size();
    }

    bool StringUtil::matchesPathPattern( string_view pattern, string_view path )
    {
        if ( pattern.find( '/' ) == string_view::npos )
        {
            const size_t lastSlash = path.rfind( '/' );
            return matchesWildcard( pattern, lastSlash == string_view::npos ? path : path.substr( lastSlash + 1 ) );
        }

        return matchesPathSegmentsInternal( split( pattern, "/", kSplitDropEmpty ), 0, split( path, "/", kSplitDropEmpty ), 0 );
    }

    bool StringUtil::matchesAnyPathPattern( const vector<string>& listPattern, string_view path )
    {
        for ( const string& pattern : listPattern )
        {
            if ( matchesPathPattern( pattern, path ) )
                return true;
        }
        return false;
    }

    string_view StringUtil::trimStart( string_view input )
    {
        size_t start{ 0 };
        while ( start < input.size() && CharUtil::isSpace( input[start] ) )
        {
            ++start;
        }
        return input.substr( start );
    }

    string_view StringUtil::trimEnd( string_view input )
    {
        size_t end = input.size();
        while ( end > 0 && CharUtil::isSpace( input[end - 1] ) )
        {
            --end;
        }
        return input.substr( 0, end );
    }

    string_view StringUtil::trim( string_view input )
    {
        return trimEnd( trimStart( input ) );
    }

    uint32 StringUtil::strlen( const utf8* pStr )
    {
        if ( isNullOrEmpty( pStr ) )
            return 0;
        return static_cast<uint32>( std::char_traits<utf8>::length( pStr ) );
    }

    uint32 StringUtil::strlen( const utf16* pStr )
    {
        if ( isNullOrEmpty( pStr ) )
            return 0;
        return static_cast<uint32>( std::char_traits<utf16>::length( pStr ) );
    }

    void StringUtil::strncpy( utf8* pOutDestination, const utf8* pSource, const uint32 length )
    {
        StringUtilInternal::copyTerminated( pOutDestination, pSource, length );
    }

    void StringUtil::strncpy( utf16* pOutDestination, const utf16* pSource, const uint32 length )
    {
        StringUtilInternal::copyTerminated( pOutDestination, pSource, length );
    }

    const utf8* StringUtil::strstr( const utf8* pStr, const utf8* pSubstr )
    {
        if ( isNullOrEmpty( pStr ) || isNullOrEmpty( pSubstr ) )
            return nullptr;
        return ::strstr( pStr, pSubstr );
    }

    const utf16* StringUtil::strstr( const utf16* pStr, const utf16* pSubstr )
    {
        if ( isNullOrEmpty( pStr ) || isNullOrEmpty( pSubstr ) )
            return nullptr;
        return wcsstr( pStr, pSubstr );
    }

    const utf8* StringUtil::strchr( const utf8* pStr, const utf8 ch )
    {
        if ( pStr == nullptr )
            return nullptr;
        return ::strchr( pStr, ch );
    }

    const utf16* StringUtil::strchr( const utf16* pStr, const utf16 ch )
    {
        if ( pStr == nullptr )
            return nullptr;
        return wcschr( pStr, ch );
    }

    bool StringUtil::tryParseBool( string_view token, bool& outbValue )
    {
        const string_view trimmed    = trim( token );
        const bool        bTrueToken = trimmed == "1" || equals( trimmed, "true", TextCase::IgnoreCase ) || equals( trimmed, "yes", TextCase::IgnoreCase ) || equals( trimmed, "on", TextCase::IgnoreCase );
        if ( bTrueToken )
        {
            outbValue = true;
            return true;
        }
        const bool bFalseToken = trimmed == "0" || equals( trimmed, "false", TextCase::IgnoreCase ) || equals( trimmed, "no", TextCase::IgnoreCase ) || equals( trimmed, "off", TextCase::IgnoreCase );
        if ( bFalseToken )
        {
            outbValue = false;
            return true;
        }
        return false;
    }

    bool StringUtil::trySplitKeyValue( string_view text, string_view& outKey, string_view& outValue, utf8 separator )
    {
        string_view left;
        string_view right;
        if ( trySplitOnce( text, separator, left, right ) == false || trim( left ).empty() )
            return false;
        outKey   = trim( left );
        outValue = trim( right );
        return true;
    }

    bool StringUtil::parseFloat( string_view token, float32& outValue )
    {
        return StringUtilInternal::parseFiniteFloatToken( token, outValue );
    }

    vector<string_view> StringUtil::split( string_view text, string_view separators, StringSplitParams params )
    {
        vector<string_view> listToken;
        forEachToken( text, separators, params, [&listToken]( string_view token )
        { listToken.push_back( token ); } );
        return listToken;
    }

    vector<string> StringUtil::splitToStrings( string_view text, string_view separators, StringSplitParams params )
    {
        vector<string> listToken;
        forEachToken( text, separators, params, [&listToken]( string_view token )
        { listToken.emplace_back( token ); } );
        return listToken;
    }

    vector<string> StringUtil::splitQuotedTokens( string_view line )
    {
        // 줄에는 비밀 인자(개발 명령의 비밀번호)가 들 수 있다. 목록 · 낱말이 늘며 옮긴 사본은 지울 수 없으므로 크기를 먼저 잡아 늘지 않게 한다.
        const vector<string_view> listView = split( line, " \t\r\n", { ._bDropEmpty = true, ._quote = '"' } );
        vector<string>            listToken;
        listToken.reserve( listView.size() );
        for ( const string_view token : listView )
        {
            string& word = listToken.emplace_back(); // `""` 는 따옴표를 빼면 빈 낱말 하나다
            word.reserve( token.size() );
            for ( const utf8 character : token )
            {
                if ( character != '"' )
                    word += character;
            }
        }
        return listToken;
    }

    bool StringUtil::parseExactFloats( string_view text, string_view separators, float32* pOutValue, uint32 count )
    {
        if ( pOutValue == nullptr || count == 0 )
            return false;
        // 1차: 개수와 숫자 여부만 확인한다(출력은 건드리지 않는다). 2차: 검증된 토큰을 쓴다.
        uint32 tokenCount = 0;
        bool   bValid     = true;
        forEachToken( text, separators, [&]( string_view token )
        {
            float32 value = 0.0f;
            if ( tokenCount >= count || parseFloat( token, value ) == false )
            {
                bValid = false;
                return false;
            }
            ++tokenCount;
            return true;
        } );
        if ( bValid == false || tokenCount != count )
            return false;
        uint32 writeIndex = 0;
        forEachToken( text, separators, [&]( string_view token )
        {
            if ( parseFloat( token, pOutValue[writeIndex++] ) == false ) // 1차에서 검증한 토큰이라 실패하지 않는다
                bValid = false;
        } );
        return bValid;
    }

    bool StringUtil::parseDouble( string_view token, float64& outValue )
    {
        return StringUtilInternal::parseFiniteFloatToken( token, outValue );
    }

    float64 StringUtil::toWrittenDouble( float32 value )
    {
        float64    widened = static_cast<float64>( value );
        const bool bParsed = parseDouble( StringUtilInternal::numberToString( value ), widened );
        SW_ASSERT( bParsed );
        return widened;
    }

    bool StringUtil::parseInt( string_view token, int32& outValue, int32 base )
    {
        return StringUtilInternal::parseSignedInteger<int32, uint32>( token, base, MathUtil::kMinInt32, MathUtil::kMaxInt32, outValue );
    }

    bool StringUtil::parseIntList( string_view text, string_view separators, vector<int32>& outListValue )
    {
        outListValue.clear();
        bool bValid = true;
        forEachToken( text, separators, [&]( string_view token )
        {
            int32 value = 0;
            if ( parseInt( token, value ) == false )
            {
                bValid = false;
                return false;
            }
            outListValue.push_back( value );
            return true;
        } );
        return bValid;
    }

    bool StringUtil::parseInt64( string_view token, int64& outValue, int32 base )
    {
        return StringUtilInternal::parseSignedInteger<int64, uint64>( token, base, MathUtil::kMinInt64, MathUtil::kMaxInt64, outValue );
    }

    bool StringUtil::parseUint64( string_view token, uint64& outValue, int32 base )
    {
        string_view digits;
        bool        bNegative{ false };
        if ( StringUtilInternal::splitIntegerToken( token, false, base, digits, bNegative ) == false )
            return false;
        return StringUtilInternal::parseDigitsExact( digits, base, outValue );
    }

    bool StringUtil::parseDecimalPrefix( string_view text, uint64& outValue, string_view& outRest, const uint64 maxValue )
    {
        // 부호 없는 from_chars 는 공백 · `+` · `-` 를 받지 않고, 넘치면 숫자 열 끝을 가리키며 out_of_range 를 준다.
        uint64 value{ 0 };
        const auto [ptr, ec] = std::from_chars( text.data(), text.data() + text.size(), value, StringUtilInternal::kDecimalBase );
        if ( ec != std::errc{} || value > maxValue )
            return false;
        outValue = value;
        outRest  = text.substr( static_cast<size_t>( ptr - text.data() ) );
        return true;
    }

    bool StringUtil::parseDecimalDigits( string_view text, uint64& outValue, const uint64 maxValue )
    {
        uint64      value{ 0 };
        string_view rest;
        if ( parseDecimalPrefix( text, value, rest, maxValue ) == false || rest.empty() == false )
            return false;
        outValue = value;
        return true;
    }

    bool StringUtil::isValidUTF8( const utf8* pInput )
    {
        if ( pInput == nullptr )
            return false;
        return StringUtilInternal::isValidUTF8( reinterpret_cast<const uint8*>( pInput ), strlen( pInput ) );
    }

    void StringUtil::getLineAndColumn( string_view text, size_t byteOffset, uint32& outLine, uint32& outColumn )
    {
        const size_t end    = byteOffset < text.size() ? byteOffset : text.size();
        uint32       line   = 1;
        uint32       column = 1;
        for ( size_t index = 0; index < end; ++index )
        {
            const uint8 byte = static_cast<uint8>( text[index] );
            if ( byte == '\n' )
            {
                ++line;
                column = 1;
            }
            else if ( CharUtil::isUTF8Continuation( byte ) == false ) // 이어지는 바이트(10xxxxxx)는 세지 않는다 — 열은 글자 수다
            {
                ++column;
            }
        }
        outLine   = line;
        outColumn = column;
    }

    uint32 StringUtil::countCodepoints( string_view text )
    {
        uint32 count  = 0;
        size_t offset = 0;
        while ( offset < text.size() )
        {
            (void)decodeUTF8( text, offset );
            ++count;
        }
        return count;
    }

    uint32 StringUtil::decodeUTF8( string_view text, size_t& inoutOffset )
    {
        if ( inoutOffset >= text.size() )
            return 0;
        const StringUtilInternal::DecodedCodepoint decoded = StringUtilInternal::decodeUTF8Sequence( text.data() + inoutOffset, text.size() - inoutOffset );
        inoutOffset += decoded._byteCount;
        return decoded._codepoint;
    }

    size_t StringUtil::getCodepointByteOffset( string_view text, uint32 count )
    {
        size_t offset = 0;
        for ( uint32 index = 0; index < count && offset < text.size(); ++index )
        {
            (void)decodeUTF8( text, offset );
        }
        return offset;
    }

    bool StringUtil::tryDecodeUTF8( string_view text, size_t& inoutOffset, uint32& outCodepoint )
    {
        if ( inoutOffset >= text.size() )
        {
            outCodepoint = CharUtil::kReplacementCodepoint;
            return false;
        }
        const StringUtilInternal::DecodedCodepoint decoded = StringUtilInternal::decodeUTF8Sequence( text.data() + inoutOffset, text.size() - inoutOffset );
        inoutOffset += decoded._byteCount;
        outCodepoint = decoded._codepoint;
        return decoded._bValid;
    }

    bool StringUtil::tryDecodeSingleCodepoint( string_view text, uint32& outCodepoint )
    {
        size_t offset = 0;
        return tryDecodeUTF8( text, offset, outCodepoint ) && offset == text.size();
    }

    void StringUtil::utf8ToUTF16Units( string_view text, vector<uint16>& outListUnit, UTF16Plane plane )
    {
        using Internal = StringUtilInternal;
        outListUnit.clear();
        size_t offset = 0;
        while ( offset < text.size() )
        {
            uint32 codepoint = 0;
            (void)tryDecodeUTF8( text, offset, codepoint ); // 잘못된 시퀀스면 U+FFFD 다
            if ( plane == UTF16Plane::BasicPlaneOnly && codepoint >= CharUtil::kSurrogatePairFirst )
                codepoint = CharUtil::kReplacementCodepoint;
            Internal::appendUTF16Units( outListUnit, codepoint );
        }
    }

    void StringUtil::utf16UnitsToUTF8( const uint16* pUnit, size_t count, string& outText )
    {
        using Internal = StringUtilInternal;
        outText.clear();
        size_t index = 0;
        while ( index < count )
        {
            Internal::appendUTF8( outText, Internal::decodeUTF16Unit( pUnit, count, index ) );
        }
    }

    void StringUtil::appendUTF8( string& inoutText, uint32 codepoint )
    {
        StringUtilInternal::appendUTF8( inoutText, codepoint );
    }

    bool StringUtil::tryParseCodepointNotation( string_view text, uint32& outCodepoint )
    {
        constexpr string_view kPrefix          = "U+";
        const bool            bDigitCountValid = kPrefix.size() + 4 <= text.size() && text.size() <= kPrefix.size() + 6;
        if ( startsWith( text, kPrefix ) == false || bDigitCountValid == false )
            return false;
        uint32 value{ 0 };
        for ( const utf8 ch : text.substr( kPrefix.size() ) )
        {
            uint32 digit{ 0 };
            if ( CharUtil::isLower( ch ) || CharUtil::tryParseHexDigit( ch, digit ) == false ) // U+ 표기는 대문자 16진만 받는다
                return false;
            value = value * StringUtil::kHexBase + digit;
        }
        const bool bSurrogate = CharUtil::kHighSurrogateFirst <= value && value <= CharUtil::kSurrogateLast;
        if ( value > StringUtilInternal::kMaxUnicodeCodepoint || bSurrogate )
            return false;
        outCodepoint = value;
        return true;
    }

    string StringUtil::escapeInvalidUTF8( string_view text )
    {
        string result;
        result.reserve( text.size() + StringUtilInternal::kEscapeReserveSlack );
        size_t position = 0;
        while ( position < text.size() )
        {
            const StringUtilInternal::DecodedCodepoint decoded = StringUtilInternal::decodeUTF8Sequence( text.data() + position, text.size() - position );
            if ( decoded._bValid )
            {
                result.append( text.data() + position, decoded._byteCount );
                position += decoded._byteCount;
                continue;
            }
            // 잘못된 바이트 하나를 `\xNN` 으로. 디코더가 몇 바이트를 묶었든 첫 바이트만 적고 한 바이트 간다 — 뒤 바이트가 올바른 글자의 시작일 수 있다.
            const uint8 byte = static_cast<uint8>( text[position] );
            utf8        arrDigit[2]{};
            CharUtil::writeHexDigits( arrDigit, byte, 2, HexCase::Upper );
            result.append( "\\x" );
            result.append( arrDigit, 2 );
            ++position;
        }
        return result;
    }

    // ------------------------------------------------------------------------------
    // JSON 문자열 이스케이프
    // ------------------------------------------------------------------------------

    void StringUtil::escapeJSON( string_view text, JSONAppendFunction pAppend, void* pContext )
    {
        using Internal  = StringUtilInternal;
        size_t runBegin = 0;
        size_t offset   = 0;
        while ( offset < text.size() )
        {
            const uint8 byte   = static_cast<uint8>( text[offset] );
            const bool  bPlain = StringUtilInternal::kFirstPrintableASCII <= byte && CharUtil::isASCII( byte ) && byte != '"' && byte != '\\';
            if ( bPlain )
            {
                ++offset;
                continue;
            }
            if ( CharUtil::isASCII( byte ) == false )
            {
                // 여러 바이트 글자: 올바르면 그대로 둔 채 지나가고, 잘못된 바이트만 U+FFFD 로 바꾼다.
                const size_t charBegin = offset;
                uint32       codepoint = 0;
                if ( tryDecodeUTF8( text, offset, codepoint ) )
                    continue;
                pAppend( pContext, text.substr( runBegin, charBegin - runBegin ) );
                pAppend( pContext, Internal::kReplacement );
                runBegin = offset;
                continue;
            }
            pAppend( pContext, text.substr( runBegin, offset - runBegin ) );
            const utf8 shortEscape = Internal::getShortEscape( static_cast<utf8>( byte ) );
            if ( shortEscape != 0 )
            {
                const utf8 arrEscape[2]{ '\\', shortEscape };
                pAppend( pContext, string_view{ arrEscape, 2 } );
            }
            else
            {
                utf8 arrEscape[6]{ '\\', 'u', '0', '0', 0, 0 };
                CharUtil::writeHexDigits( arrEscape + 4, byte, 2, HexCase::Lower );
                pAppend( pContext, string_view{ arrEscape, 6 } );
            }
            ++offset;
            runBegin = offset;
        }
        pAppend( pContext, text.substr( runBegin ) );
    }

    void StringUtil::appendJSONEscaped( string& inoutText, string_view text )
    {
        escapeJSON( text, &StringUtilInternal::appendToString, &inoutText );
    }

    string_view StringUtil::skipUTF8Bom( string_view text )
    {
        if ( StringUtilInternal::hasUTF8Bom( reinterpret_cast<const uint8*>( text.data() ), text.size() ) )
            return text.substr( StringUtilInternal::kUTF8BomSize );
        return text;
    }

    bool StringUtil::isTokenText( string_view text, int32 maxSize, string_view extraCharacters ) noexcept
    {
        const bool bFits = maxSize >= 0 && text.size() <= static_cast<size_t>( maxSize );
        if ( text.empty() || bFits == false )
            return false;
        for ( const utf8 ch : text )
        {
            const bool bAllowed = CharUtil::isLower( ch ) || CharUtil::isDigit( ch ) || CharUtil::isAnyOf( ch, extraCharacters );
            if ( bAllowed == false )
                return false;
        }
        return true;
    }
} // namespace sw

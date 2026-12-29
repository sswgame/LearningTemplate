#include "pch.h"

#include "Engine/Text/Localization/PseudoLocalizer.h"

#include "Core/Base/CharUtil.h"
#include "Core/String/MarkupToken.h"
#include "Core/String/StringUtil.h"

#include "Engine/Text/Localization/TextFormatter.h"

namespace sw
{
    namespace
    {
        struct PseudoLocalizerInternal
        {
            /** @brief A..Z, a..z 의 악센트 짝(코드 포인트)입니다. 읽을 수 있으면서 한눈에 원문이 아님을 알 수 있는 글자들입니다. */
            static constexpr uint32 kUpperArray[26] = { 0x0226, 0x0181, 0x0187, 0x1E12, 0x1E16, 0x0191, 0x0193, 0x0126, 0x012A, 0x0134, 0x0136, 0x013F, 0x1E3E,
                                                        0x0220, 0x01FE, 0x01A4, 0x024A, 0x0158, 0x015E, 0x0166, 0x016C, 0x1E7C, 0x1E86, 0x1E8A, 0x1E8E, 0x1E90 };
            static constexpr uint32 kLowerArray[26] = { 0x0227, 0x0180, 0x0188, 0x1E13, 0x1E17, 0x0192, 0x0260, 0x0127, 0x012B, 0x0135, 0x0137, 0x0140, 0x1E3F,
                                                        0x019E, 0x01FF, 0x01A5, 0x024B, 0x0159, 0x015F, 0x0167, 0x016D, 0x1E7D, 0x1E87, 0x1E8B, 0x1E8F, 0x1E91 };

            /** @brief 폭 없는 공백(ZWSP)입니다. 원문이 리치 텍스트 표기(`[`)로 시작하면 바깥 괄호 `[` 와 붙어 `[[`(글자 `[`)로 읽히지 않게 사이에 둡니다. */
            static constexpr uint32 kZeroWidthSpace = 0x200B;

            static bool isVowel( utf8 character )
            {
                const utf8 lower = CharUtil::toLower( character );
                return lower == 'a' || lower == 'e' || lower == 'i' || lower == 'o' || lower == 'u';
            }

            /** @brief 표기가 없는 글 조각의 ASCII 글자를 바꿉니다. */
            static string accentPlainText( string_view plainText )
            {
                string result;
                result.reserve( plainText.size() * 3 );
                for ( const utf8 character : plainText )
                {
                    uint32 codepoint{ 0 };
                    if ( CharUtil::isUpper( character ) )
                        codepoint = PseudoLocalizerInternal::kUpperArray[character - 'A'];
                    else if ( CharUtil::isLower( character ) )
                        codepoint = PseudoLocalizerInternal::kLowerArray[character - 'a'];
                    if ( codepoint == 0 )
                    {
                        result.push_back( character );
                        continue;
                    }
                    StringUtil::appendUTF8( result, codepoint );
                    if ( PseudoLocalizerInternal::isVowel( character ) )
                        StringUtil::appendUTF8( result, codepoint );
                }
                return result;
            }

            /**
             * @brief 텍스트 조각 하나를 변환합니다. ASCII 글자는 악센트 글자로 바꾸고, 모음은 한 번 더 써서 길이를 약 40 % 늘립니다. 구문 문자(`{` `}` `'` `#`)는 그대로 둡니다.
             * @details 리치 텍스트 표기(`[b]`, `[color=…]`, `[[`. `MarkupToken` 참고)도 그대로 둔다.
             */
            static string accentLiteral( string_view literalText )
            {
                string result;
                result.reserve( literalText.size() * 3 );
                // 리치 텍스트 표기(`[b]`, `[color=accent]`, `[[`)는 그대로 둔다. 태그 이름과 값을 바꾸면 의사 문화권에서 표기가 깨진다.
                size_t      offset = 0;
                MarkupToken token{};
                while ( MarkupToken::read( literalText, offset, token ) )
                {
                    if ( token._type != MarkupTokenType::Text )
                    {
                        result.append( token._text.data(), token._text.size() );
                        continue;
                    }
                    result.append( PseudoLocalizerInternal::accentPlainText( token._text ) );
                }
                return result;
            }
        };
    } // namespace

    string PseudoLocalizer::transform( string_view pattern, PseudoLocaleMode mode )
    {
        if ( mode == PseudoLocaleMode::None )
            return string( pattern );
        string result;
        if ( mode == PseudoLocaleMode::Mirrored )
            StringUtil::appendUTF8( result, kRightToLeftOverride );
        result.push_back( '[' );
        const string mapped = TextFormatter::mapLiteralText( pattern, &PseudoLocalizerInternal::accentLiteral );
        if ( mapped.empty() == false && mapped.front() == '[' )
            StringUtil::appendUTF8( result, PseudoLocalizerInternal::kZeroWidthSpace );
        result.append( mapped );
        result.push_back( ']' );
        if ( mode == PseudoLocaleMode::Mirrored )
            StringUtil::appendUTF8( result, kPopDirectionalFormat );
        return result;
    }
} // namespace sw

#include "pch.h"

#include "Engine/Text/RichTextParser.h"

#include "Core/Base/CharUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/MarkupToken.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct RichTextParserInternal
        {
            static constexpr uint32  kDefaultColor   = 0xFFFFFFFFu;
            static constexpr size_t  kShortHexLength = 7; ///< #rrggbb
            static constexpr size_t  kLongHexLength  = 9; ///< #rrggbbaa
            static constexpr float32 kMaxSizeScale   = 16.0f;

            struct TagRow;

            /** @brief 열린(짝이 맞은) 태그 하나의 스타일 기여입니다. */
            struct ActiveTag
            {
                string_view   _name{};
                float32       _sizeScale{ 1.0f };
                uint32        _colorRGBA{ kDefaultColor };
                uint16        _colorToken{ 0 };
                const TagRow* _pRow{ nullptr }; ///< 아는 태그의 줄(`findTagRow`). 모르는 태그는 nullptr
            };

            /** @brief 아는 태그 하나의 줄입니다 — 이름, 여는 태그의 값 읽기(틀리면 false), 열린 태그의 스타일 얹기. */
            struct TagRow
            {
                string_view _name;
                bool ( *_pReadValue )( string_view value, vector<string>& inoutListColorName, unordered_map<string_view, uint16>& inoutMapColorToken, ActiveTag& outTag );
                void ( *_pApplyStyle )( const ActiveTag& tag, RichTextSpan& inoutSpan );
            };

            /** @brief `#rrggbb` 와 `#rrggbbaa` 를 0xRRGGBBAA 로 읽습니다. 태그 글은 `#` 없는 값을 색 이름으로 읽으므로 `Color::fromHex` 의 짧은 꼴 · `#` 생략은 받지 않습니다. */
            [[nodiscard]] static bool parseHexColor( string_view value, uint32& outRGBA )
            {
                const bool bHexShape = ( value.size() == kShortHexLength || value.size() == kLongHexLength ) && value.front() == '#';
                Color      color;
                if ( bHexShape == false || Color::fromHex( value, color ) == false )
                    return false;
                outRGBA = color.toRGBA();
                return true;
            }

            /** @brief 색 이름(스타일 변수)인지 확인합니다. ASCII 글자로 시작하고, 글자, 숫자, `_`, `.`, `-` 로 이루어져야 합니다. */
            static bool isColorName( string_view value )
            {
                if ( value.empty() )
                    return false;
                if ( CharUtil::isAlpha( value.front() ) == false )
                    return false;
                for ( const utf8 character : value )
                {
                    if ( CharUtil::isAlphaNumeric( character ) == false && CharUtil::isAnyOf( character, "_.-" ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 값이 없어야 하는 태그(`[b]` · `[i]`)입니다. */
            static bool readNoValue( string_view value, vector<string>&, unordered_map<string_view, uint16>&, ActiveTag& )
            {
                return value.empty();
            }

            /** @brief `[color=#rrggbb]` 또는 `[color=이름]` 입니다. 이름은 토큰으로 바꿔 싣는다. */
            static bool readColorValue( string_view value, vector<string>& inoutListColorName, unordered_map<string_view, uint16>& inoutMapColorToken, ActiveTag& outTag )
            {
                if ( parseHexColor( value, outTag._colorRGBA ) )
                    return true;
                if ( isColorName( value ) == false )
                    return false;
                const auto found = inoutMapColorToken.find( value );
                if ( found != inoutMapColorToken.end() )
                {
                    outTag._colorToken = found->second;
                    return true;
                }
                // 토큰은 uint16 이고 0 이 "이름 없음" 이다. 이름이 그보다 많으면 토큰이 돌아 앞 이름의 색으로 칠해지므로 태그를 거절한다.
                if ( inoutListColorName.size() >= std::numeric_limits<uint16>::max() )
                    return false;
                inoutListColorName.emplace_back( value );
                outTag._colorToken = static_cast<uint16>( inoutListColorName.size() );
                inoutMapColorToken.emplace( value, outTag._colorToken );
                return true;
            }

            static bool readSizeValue( string_view value, vector<string>&, unordered_map<string_view, uint16>&, ActiveTag& outTag )
            {
                float32 scale = 0.0f;
                if ( StringUtil::parseFloat( value, scale ) == false )
                    return false;
                outTag._sizeScale = scale;
                return 0.0f < scale && scale <= kMaxSizeScale;
            }

            static void applyBold( const ActiveTag&, RichTextSpan& inoutSpan )
            {
                inoutSpan._bBold = SW_TRUE;
            }

            static void applyItalic( const ActiveTag&, RichTextSpan& inoutSpan )
            {
                inoutSpan._bItalic = SW_TRUE;
            }

            static void applyColor( const ActiveTag& tag, RichTextSpan& inoutSpan )
            {
                inoutSpan._colorRGBA  = tag._colorRGBA;
                inoutSpan._colorToken = tag._colorToken;
            }

            /** @brief 태그마다 상한을 봐도 포갠 배율은 곱으로 커진다. 합친 값도 같은 상한으로 자른다([size=16] 서른두 겹이면 float 무한대). */
            static void applySize( const ActiveTag& tag, RichTextSpan& inoutSpan )
            {
                inoutSpan._sizeScale = MathUtil::min( inoutSpan._sizeScale * tag._sizeScale, kMaxSizeScale );
            }

            /** @brief 이름 @p name 의 태그 줄입니다. 모르는 태그면 nullptr 입니다. 태그 표는 여기 하나라 태그를 더할 때 고치는 곳은 이 표의 한 줄이다. */
            static const TagRow* findTagRow( string_view name )
            {
                static constexpr TagRow kArrTag[] = {
                    {    "b",    &readNoValue,   &applyBold},
                    {    "i",    &readNoValue, &applyItalic},
                    {"color", &readColorValue,  &applyColor},
                    { "size",  &readSizeValue,   &applySize},
                };
                for ( const TagRow& row : kArrTag )
                {
                    if ( name == row._name )
                        return &row;
                }
                return nullptr;
            }

            /**
             * @brief 여는 태그의 값을 읽어 기여를 채웁니다. 모르는 태그이거나 값이 틀리면(필요한데 없거나, 있으면 안 되는데 있거나, 읽지 못하면) false 입니다.
             * @param inoutMapColorToken 색 이름 → 토큰 표입니다. 키는 표기 원문을 가리킨다. 목록을 앞에서부터 찾으면 이름이 많은 표기의 파싱이 이름 수의 제곱이 된다.
             */
            [[nodiscard]] static bool readOpenTag( const MarkupToken& token, vector<string>& inoutListColorName, unordered_map<string_view, uint16>& inoutMapColorToken, ActiveTag& outTag )
            {
                outTag       = ActiveTag{};
                outTag._name = token._name;
                outTag._pRow = findTagRow( token._name );
                return outTag._pRow != nullptr && outTag._pRow->_pReadValue( token._value, inoutListColorName, inoutMapColorToken, outTag );
            }

            /** @brief 지금 열린 태그들의 합친 스타일로 구간의 틀을 채웁니다(바이트 필드는 비웁니다). 기본 스타일이면 false 입니다. */
            static bool tryMakeStyle( const vector<ActiveTag>& listActive, RichTextSpan& outSpan )
            {
                outSpan = RichTextSpan{};
                for ( const ActiveTag& tag : listActive )
                {
                    if ( tag._pRow != nullptr )
                        tag._pRow->_pApplyStyle( tag, outSpan );
                }
                return listActive.empty() == false;
            }

            static bool hasSameStyle( const RichTextSpan& a, const RichTextSpan& b )
            {
                return a._colorRGBA == b._colorRGBA && a._sizeScale == b._sizeScale && a._colorToken == b._colorToken && a._bBold == b._bBold && a._bItalic == b._bItalic;
            }

            /** @brief 평문 뒤에 @p text 를 붙이고, 스타일이 있으면 구간을 잇거나 새로 엽니다. */
            static void appendText( string_view text, const vector<ActiveTag>& listActive, RichTextParseResult& inoutResult )
            {
                if ( text.empty() )
                    return;
                const uint32 firstByte = static_cast<uint32>( inoutResult._plainText.size() );
                inoutResult._plainText.append( text.data(), text.size() );
                RichTextSpan style{};
                if ( tryMakeStyle( listActive, style ) == false )
                    return;
                if ( inoutResult._listSpan.empty() == false )
                {
                    RichTextSpan& last         = inoutResult._listSpan.back();
                    const bool    bAdjacent    = last._firstByte + last._byteCount == firstByte;
                    const bool    bExtendsLast = bAdjacent && hasSameStyle( last, style );
                    if ( bExtendsLast )
                    {
                        last._byteCount += static_cast<uint32>( text.size() );
                        return;
                    }
                }
                style._firstByte = firstByte;
                style._byteCount = static_cast<uint32>( text.size() );
                inoutResult._listSpan.push_back( style );
            }
        };
    } // namespace

    void RichTextParseResult::parse( string_view markup, RichTextParseResult& outResult )
    {
        using Internal = RichTextParserInternal;
        outResult      = RichTextParseResult{};

        // 1) 토큰을 읽고 짝을 맞춘다. 아는 여는 태그(값이 맞는 것)와 같은 이름의 닫는 태그가 바르게 중첩될 때만 표기로 본다.
        vector<MarkupToken> listToken;
        size_t              offset = 0;
        MarkupToken         token{};
        while ( MarkupToken::read( markup, offset, token ) )
        {
            listToken.push_back( token );
        }
        vector<uint8>                      listValid( listToken.size(), static_cast<uint8>( 0 ) );
        vector<Internal::ActiveTag>        listOpenTag( listToken.size() );
        vector<size_t>                     listOpenIndex;
        unordered_map<string_view, uint16> mapColorToken;
        for ( size_t index = 0; index < listToken.size(); ++index )
        {
            const MarkupToken& current = listToken[index];
            if ( current._type == MarkupToken::Type::OpenTag )
            {
                if ( Internal::readOpenTag( current, outResult._listColorName, mapColorToken, listOpenTag[index] ) )
                    listOpenIndex.push_back( index );
                continue;
            }
            if ( current._type != MarkupToken::Type::CloseTag || listOpenIndex.empty() )
                continue;
            const size_t openIndex = listOpenIndex.back();
            if ( listToken[openIndex]._name == current._name )
            {
                listValid[openIndex] = 1;
                listValid[index]     = 1;
                listOpenIndex.pop_back();
            }
        }

        // 2) 평문과 구간: 짝이 맞은 태그만 스타일을 바꾸고, 나머지 태그는 글자 그대로 남긴다.
        vector<Internal::ActiveTag> listActive;
        for ( size_t index = 0; index < listToken.size(); ++index )
        {
            const MarkupToken& current = listToken[index];
            switch ( current._type )
            {
                case MarkupToken::Type::Text:
                {
                    Internal::appendText( current._text, listActive, outResult );
                    break;
                }
                case MarkupToken::Type::EscapedBracket:
                {
                    outResult._bHasMarkup = SW_TRUE;
                    Internal::appendText( "[", listActive, outResult );
                    break;
                }
                case MarkupToken::Type::OpenTag:
                case MarkupToken::Type::CloseTag:
                {
                    if ( listValid[index] == 0 )
                    {
                        ++outResult._problemCount;
                        SW_LOG_WARNING_ID( "Text.RichTextBadTag", "[Text] Rich text tag '%#' is unknown, unpaired or has a bad value - it is shown as plain text: \"%#\"", string( current._text ).c_str(),
                                           string( markup ).c_str() );
                        Internal::appendText( current._text, listActive, outResult );
                        break;
                    }
                    outResult._bHasMarkup = SW_TRUE;
                    if ( current._type == MarkupToken::Type::OpenTag )
                        listActive.push_back( listOpenTag[index] );
                    else
                        listActive.pop_back();
                    break;
                }
            }
        }
    }

    uint32 RichTextParser::expandActionTags( string_view markup, const RichTextActionGlyphResolver& resolve, string& outText )
    {
        static constexpr string_view kActionTag = "[action=";
        outText.clear();
        uint32 expandedCount = 0;
        size_t cursor        = 0;
        while ( cursor < markup.size() )
        {
            // 글자 [ 는 [[ 로 쓴다. 둘을 그대로 옮기고 넘어간다(다음 파싱이 하나로 줄인다).
            if ( markup.compare( cursor, 2, "[[" ) == 0 )
            {
                outText.append( "[[" );
                cursor += 2;
                continue;
            }
            const size_t close = markup.compare( cursor, kActionTag.size(), kActionTag ) == 0 ? markup.find( ']', cursor + kActionTag.size() ) : string_view::npos;
            if ( close == string_view::npos || resolve.isBound() == false )
            {
                outText.push_back( markup[cursor] );
                ++cursor;
                continue;
            }
            const string_view action = markup.substr( cursor + kActionTag.size(), close - cursor - kActionTag.size() );
            outText.append( resolve( action ) );
            ++expandedCount;
            cursor = close + 1;
        }
        return expandedCount;
    }
} // namespace sw

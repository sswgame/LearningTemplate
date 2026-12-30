#include "pch.h"

#include "Editor/Base/Workspace/Asset/CatalogXMLText.h"

#include "Core/Base/CharUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/TextCursor.h"

#include "Dev/Engine/Data/Serialization/XML/XMLWriter.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

namespace sw::editor
{
    namespace
    {
        struct CatalogXMLTextInternal
        {
            static constexpr string_view kCrLf                = "\r\n";
            static constexpr int32       kDecimalBase         = 10; ///< `StringUtil::parseUint64` 의 밑 인자 형식
            static constexpr int32       kHexBase             = 16;
            static constexpr uint64      kMaxUnicodeCodepoint = 0x10FFFF; ///< 문자 참조가 가리킬 수 있는 가장 큰 코드 포인트

            static bool isNameChar( utf8 ch ) { return CharUtil::isJSONSpace( ch ) == false && ch != '/' && ch != '>' && ch != '=' && ch != '<' && ch != '"' && ch != '\''; }

            static bool startsWithAt( string_view text, size_t position, string_view literal ) { return text.compare( position, literal.size(), literal ) == 0; }

            /** @brief @p offset 자리의 읽기 오류입니다. 문장은 무엇이 틀렸는지(리터럴), 대상은 `line N, column M` 이다. */
            static Error fail( string_view text, size_t offset, const utf8* pWhat ) { return TextCursor{ text, offset }.makeError( pWhat ); }

            static string_view detectNewline( string_view text ) { return text.find( kCrLf ) != string_view::npos ? kCrLf : string_view( "\n" ); }

            static string makeAttributeText( string_view name, string_view value )
            {
                string result = " ";
                result.append( name.data(), name.size() );
                result += "=\"";
                XMLWriter::appendEscaped( result, value, true );
                result += "\"";
                return result;
            }

            static string joinPieces( string_view head, string_view middle, string_view tail )
            {
                string result;
                result.reserve( head.size() + middle.size() + tail.size() );
                result.append( head.data(), head.size() );
                result.append( middle.data(), middle.size() );
                result.append( tail.data(), tail.size() );
                return result;
            }

            /**
             * @brief @p lessThan 의 `<` 가 주석 · CDATA · 처리 지시문 · 선언이면 끝까지 건너뛰어 @p outPosition 을 그 다음으로 두고 true 입니다. 그런 마크업이 아니면 false, 끝나지 않았으면 오류입니다.
             * @details 순서가 곧 의미입니다(`<!--` · `<![CDATA[` 가 `<!` 보다 앞).
             */
            static expected<bool> skipNonElementMarkup( string_view text, size_t lessThan, size_t& outPosition )
            {
                struct Rule
                {
                    string_view _prefix;
                    string_view _terminator;
                    const utf8* _pError;
                };
                static constexpr Rule kArrRule[] = {
                    {     "<!--", "-->",                "unterminated comment"},
                    {"<![CDATA[", "]]>",          "unterminated CDATA section"},
                    {       "<?",  "?>", "unterminated processing instruction"},
                    {       "<!",   ">",            "unterminated declaration"},
                };
                for ( const Rule& rule : kArrRule )
                {
                    if ( startsWithAt( text, lessThan, rule._prefix ) == false )
                        continue;
                    const size_t endPosition = text.find( rule._terminator, lessThan + rule._prefix.size() );
                    if ( endPosition == string_view::npos )
                        return unexpected( fail( text, lessThan, rule._pError ) );
                    outPosition = endPosition + rule._terminator.size();
                    return true;
                }
                return false;
            }

            /** @brief `</이름>` 을 읽어 열려 있는 요소를 닫습니다. @p lessThan 은 `</` 의 `<` 위치이고, 성공하면 @p outPosition 이 `>` 다음입니다. */
            static expected<void> closeElement( string_view text, size_t lessThan, vector<CatalogXMLElement>& listElement, vector<int32>& listOpen, size_t& outPosition )
            {
                const size_t greaterThan = text.find( '>', lessThan + 2 );
                if ( greaterThan == string_view::npos )
                    return unexpected( fail( text, lessThan, "unterminated closing tag" ) );
                size_t nameEnd = greaterThan;
                while ( nameEnd > lessThan + 2 && CharUtil::isJSONSpace( text[nameEnd - 1] ) )
                {
                    --nameEnd;
                }
                const string_view name = text.substr( lessThan + 2, nameEnd - ( lessThan + 2 ) );
                if ( listOpen.empty() )
                    return unexpected( fail( text, lessThan, "closing tag without an opening tag" ) );
                CatalogXMLElement& open = listElement[static_cast<size_t>( listOpen.back() )];
                if ( string_view( open._name ) != name )
                    return unexpected( fail( text, lessThan, "closing tag does not match the open element" ) );
                open._closeBegin = static_cast<uint32>( lessThan );
                open._end        = static_cast<uint32>( greaterThan + 1 );
                listOpen.pop_back();
                outPosition = greaterThan + 1;
                return {};
            }

            /** @brief 시작 태그 안의 속성 하나(`이름 = "값"`)를 @p cursor 에서 읽습니다. */
            [[nodiscard]] static expected<void> readAttribute( TextCursor& cursor, CatalogXMLElement::Attribute& outAttribute )
            {
                outAttribute._nameBegin = static_cast<uint32>( cursor.getPosition() );
                outAttribute._name      = string( cursor.readWhile( isNameChar ) );
                if ( outAttribute._name.empty() )
                    return unexpected( cursor.makeError( "unexpected character in a start tag" ) );
                cursor.skipSpace();
                if ( cursor.consume( '=' ) == false )
                    return unexpected( cursor.makeError( "attribute without a value" ) );
                cursor.skipSpace();
                const utf8 quote = cursor.peek();
                if ( quote != '"' && quote != '\'' )
                    return unexpected( cursor.makeError( "attribute value must be quoted" ) );
                const size_t closeOffset = cursor.getRest().find( quote, 1 );
                if ( closeOffset == string_view::npos )
                    return unexpected( cursor.makeError( "unterminated attribute value" ) );
                const size_t valueBegin  = cursor.getPosition() + 1;
                const size_t valueEnd    = cursor.getPosition() + closeOffset;
                outAttribute._valueBegin = static_cast<uint32>( valueBegin );
                outAttribute._valueEnd   = static_cast<uint32>( valueEnd );
                outAttribute._value      = CatalogXMLText::unescapeAttributeValue( cursor.getText().substr( valueBegin, valueEnd - valueBegin ) );
                cursor.setPosition( valueEnd + 1 );
                return {};
            }

            /** @brief `<이름 속성…>` 또는 `<이름 속성…/>` 시작 태그를 읽어 @p outElement 에 채웁니다. */
            [[nodiscard]] static expected<void> readStartTag( string_view text, size_t lessThan, CatalogXMLElement& outElement )
            {
                outElement._begin = static_cast<uint32>( lessThan );
                TextCursor cursor{ text, lessThan + 1 };
                outElement._name = string( cursor.readWhile( isNameChar ) );
                if ( outElement._name.empty() )
                    return unexpected( fail( text, lessThan, "element without a name" ) );

                while ( true )
                {
                    cursor.skipSpace();
                    if ( cursor.isAtEnd() )
                        return unexpected( fail( text, lessThan, "unterminated start tag" ) );
                    if ( cursor.consume( '>' ) )
                    {
                        outElement._startTagEnd = static_cast<uint32>( cursor.getPosition() );
                        return {};
                    }
                    if ( cursor.peek() == '/' )
                    {
                        if ( cursor.consume( "/>" ) == false )
                            return unexpected( cursor.makeError( "stray '/' in a start tag" ) );
                        outElement._bSelfClosing = true;
                        outElement._startTagEnd  = static_cast<uint32>( cursor.getPosition() );
                        return {};
                    }

                    CatalogXMLElement::Attribute attribute;
                    const expected<void>         read = readAttribute( cursor, attribute );
                    if ( read.has_value() == false )
                        return read;
                    outElement._listAttribute.push_back( std::move( attribute ) );
                }
            }
        };
    } // namespace

    optional<uint32> CatalogXMLElement::findAttribute( string_view name ) const
    {
        for ( size_t index = 0; index < _listAttribute.size(); ++index )
        {
            if ( string_view( _listAttribute[index]._name ) == name )
                return static_cast<uint32>( index );
        }
        return nullopt;
    }

    const string* CatalogXMLElement::findAttributeValue( string_view name ) const
    {
        const optional<uint32> index = findAttribute( name );
        return index.has_value() ? &_listAttribute[*index]._value : nullptr;
    }

    string_view CatalogXMLElement::getAttributeValue( string_view name ) const
    {
        const string* pValue = findAttributeValue( name );
        return pValue != nullptr ? string_view( *pValue ) : string_view{};
    }

    expected<void> CatalogXMLText::parse( string_view text )
    {
        // 읽다가 실패하면 앞에서 채운 요소와 루트 번호가 남아 `isParsed()` 가 참이 된다 — 실패하면 모두 비워 "깨진 문서는 테이블이 없다" 를 지킨다.
        const expected<void> parsed = parseInternal( text );
        if ( parsed.has_value() )
            return parsed;
        _listElement.clear();
        _rootIndex.reset();
        return parsed;
    }

    expected<void> CatalogXMLText::parseInternal( string_view text )
    {
        using Internal = CatalogXMLTextInternal;
        _listElement.clear();
        _rootIndex.reset();

        vector<int32> listOpen;
        size_t        position = 0;
        const size_t  size     = text.size();
        while ( position < size )
        {
            const size_t lessThan = text.find( '<', position );
            if ( lessThan == string_view::npos )
                break;

            const expected<bool> bSkipped = Internal::skipNonElementMarkup( text, lessThan, position );
            if ( bSkipped.has_value() == false )
                return unexpected( bSkipped.error() );
            if ( *bSkipped )
                continue;
            if ( Internal::startsWithAt( text, lessThan, "</" ) )
            {
                const expected<void> closed = Internal::closeElement( text, lessThan, _listElement, listOpen, position );
                if ( closed.has_value() == false )
                    return closed;
                continue;
            }

            CatalogXMLElement element;
            expected<void>    started = Internal::readStartTag( text, lessThan, element );
            if ( started.has_value() == false )
                return started;

            element._parent = listOpen.empty() ? optional<int32>{} : optional<int32>{ listOpen.back() };
            if ( element._parent.has_value() == false && _rootIndex.has_value() )
                return unexpected( Internal::fail( text, lessThan, "more than one root element" ) );
            const bool   bSelfClosing = element._bSelfClosing;
            const uint32 startTagEnd  = element._startTagEnd;
            if ( bSelfClosing )
            {
                element._closeBegin = startTagEnd;
                element._end        = startTagEnd;
            }
            const int32 index = static_cast<int32>( _listElement.size() );
            _listElement.push_back( std::move( element ) );
            const optional<int32> parentIndex = _listElement[static_cast<size_t>( index )]._parent;
            if ( parentIndex.has_value() )
                _listElement[static_cast<size_t>( *parentIndex )]._listChild.push_back( index );
            else
                _rootIndex = index;
            if ( bSelfClosing == false )
                listOpen.push_back( index );
            position = startTagEnd;
        }

        if ( listOpen.empty() == false )
        {
            const CatalogXMLElement& open = _listElement[static_cast<size_t>( listOpen.back() )];
            return unexpected( Internal::fail( text, open._begin, "element is never closed" ) );
        }
        if ( _rootIndex.has_value() == false )
            return unexpected( Error{ Error::Type::NotFound, "no root element" } );
        return {};
    }

    expected<string> CatalogXMLText::setAttributeValue( string_view text, const CatalogXMLElement& element, string_view name, string_view value )
    {
        const optional<uint32> attributeIndex = element.findAttribute( name );
        if ( attributeIndex.has_value() )
        {
            const CatalogXMLElement::Attribute& attribute = element._listAttribute[*attributeIndex];
            string                              escaped;
            XMLWriter::appendEscaped( escaped, value, true );
            return CatalogXMLTextInternal::joinPieces( text.substr( 0, attribute._valueBegin ), escaped, text.substr( attribute._valueEnd ) );
        }
        if ( name.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "attribute name is empty" } );
        size_t insertAt = element._begin + 1 + element._name.size();
        if ( element._listAttribute.empty() == false )
            insertAt = static_cast<size_t>( element._listAttribute.back()._valueEnd ) + 1;
        return CatalogXMLTextInternal::joinPieces( text.substr( 0, insertAt ), CatalogXMLTextInternal::makeAttributeText( name, value ), text.substr( insertAt ) );
    }

    expected<string> CatalogXMLText::removeAttribute( string_view text, const CatalogXMLElement& element, string_view name )
    {
        const optional<uint32> attributeIndex = element.findAttribute( name );
        if ( attributeIndex.has_value() == false )
            return unexpected( Error{ Error::Type::NotFound, "the element has no such attribute", name } );
        const CatalogXMLElement::Attribute& attribute = element._listAttribute[*attributeIndex];
        size_t                              begin     = attribute._nameBegin;
        while ( begin > 0 && CharUtil::isJSONSpace( text[begin - 1] ) )
        {
            --begin;
        }
        return CatalogXMLTextInternal::joinPieces( text.substr( 0, begin ), string_view{}, text.substr( static_cast<size_t>( attribute._valueEnd ) + 1 ) );
    }

    expected<string> CatalogXMLText::appendChildElement( string_view text, const CatalogXMLElement& parent, const vector<CatalogXMLElement>& listElement, string_view name,
                                                         const vector<CatalogXMLNewAttribute>& listAttribute )
    {
        if ( name.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "element name is empty" } );
        string child = "<";
        child.append( name.data(), name.size() );
        for ( const CatalogXMLNewAttribute& attribute : listAttribute )
        {
            child += CatalogXMLTextInternal::makeAttributeText( attribute._name, attribute._value );
        }
        child += " />";
        return appendChildText( text, parent, listElement, child );
    }

    optional<int32> CatalogXMLText::findChildIndex( const CatalogXMLElement& element, string_view name ) const
    {
        for ( const int32 childIndex : element._listChild )
        {
            if ( string_view{ getElement( childIndex )._name } == name )
                return childIndex;
        }
        return nullopt;
    }

    string CatalogXMLText::readLineIndent( string_view text, size_t offset )
    {
        size_t lineStart = offset;
        while ( lineStart > 0 && text[lineStart - 1] != '\n' )
        {
            --lineStart;
        }
        size_t indentEnd = lineStart;
        while ( indentEnd < text.size() && CharUtil::isBlank( text[indentEnd] ) )
        {
            ++indentEnd;
        }
        return string( text.substr( lineStart, indentEnd - lineStart ) );
    }

    string CatalogXMLText::appendChildText( string_view text, const CatalogXMLElement& parent, const vector<CatalogXMLElement>& listElement, string_view childText )
    {
        const string_view newline      = CatalogXMLTextInternal::detectNewline( text );
        const string      parentIndent = readLineIndent( text, parent._begin );
        string            indent       = parentIndent;
        indent += '\t';
        if ( parent._listChild.empty() == false )
            indent = readLineIndent( text, listElement[static_cast<size_t>( parent._listChild.back() )]._begin );
        const string child{ childText };

        if ( parent._bSelfClosing )
        {
            size_t tagTail = static_cast<size_t>( parent._startTagEnd ) - 2; // `/>` 의 `/`
            while ( tagTail > 0 && CharUtil::isJSONSpace( text[tagTail - 1] ) )
            {
                --tagTail;
            }
            string middle = ">";
            middle.append( newline.data(), newline.size() );
            middle += indent;
            middle += child;
            middle.append( newline.data(), newline.size() );
            middle += parentIndent;
            middle += "</";
            middle += parent._name;
            middle += ">";
            return CatalogXMLTextInternal::joinPieces( text.substr( 0, tagTail ), middle, text.substr( parent._startTagEnd ) );
        }

        size_t lineStart = parent._closeBegin;
        while ( lineStart > 0 && CharUtil::isBlank( text[lineStart - 1] ) )
        {
            --lineStart;
        }
        const bool bCloseTagOwnsLine = lineStart == 0 || text[lineStart - 1] == '\n';
        string     middle;
        if ( bCloseTagOwnsLine )
        {
            middle = indent;
            middle += child;
            middle.append( newline.data(), newline.size() );
            return CatalogXMLTextInternal::joinPieces( text.substr( 0, lineStart ), middle, text.substr( lineStart ) );
        }
        middle.append( newline.data(), newline.size() );
        middle += indent;
        middle += child;
        middle.append( newline.data(), newline.size() );
        middle += parentIndent;
        return CatalogXMLTextInternal::joinPieces( text.substr( 0, parent._closeBegin ), middle, text.substr( parent._closeBegin ) );
    }

    string CatalogXMLText::replaceElement( string_view text, const CatalogXMLElement& element, string_view elementText )
    {
        return CatalogXMLTextInternal::joinPieces( text.substr( 0, element._begin ), elementText, text.substr( element._end ) );
    }

    expected<string> CatalogXMLText::removeElement( string_view text, const CatalogXMLElement& element )
    {
        if ( element._parent.has_value() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the root element cannot be removed" } );
        size_t begin = element._begin;
        while ( begin > 0 && CharUtil::isBlank( text[begin - 1] ) )
        {
            --begin;
        }
        size_t end = element._end;
        while ( end < text.size() && CharUtil::isBlank( text[end] ) )
        {
            ++end;
        }
        const bool bLineStart = begin == 0 || text[begin - 1] == '\n';
        const bool bLineEnd   = end >= text.size() || text[end] == '\n' || text[end] == '\r';
        if ( bLineStart && bLineEnd )
        {
            if ( end < text.size() && text[end] == '\r' )
                ++end;
            if ( end < text.size() && text[end] == '\n' )
                ++end;
            return CatalogXMLTextInternal::joinPieces( text.substr( 0, begin ), string_view{}, text.substr( end ) );
        }
        return CatalogXMLTextInternal::joinPieces( text.substr( 0, element._begin ), string_view{}, text.substr( element._end ) );
    }

    expected<string> CatalogXMLText::duplicateElement( string_view text, const CatalogXMLElement& element )
    {
        if ( element._parent.has_value() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the root element cannot be duplicated" } );
        const string_view newline = CatalogXMLTextInternal::detectNewline( text );
        string            middle;
        middle.append( newline.data(), newline.size() );
        middle += readLineIndent( text, element._begin );
        const string_view original = text.substr( element._begin, element._end - element._begin );
        middle.append( original.data(), original.size() );
        return CatalogXMLTextInternal::joinPieces( text.substr( 0, element._end ), middle, text.substr( element._end ) );
    }

    string CatalogXMLText::unescapeAttributeValue( string_view text )
    {
        StringBuilder<constant::buffer::kMax1024> out;
        for ( size_t index = 0; index < text.size(); ++index )
        {
            if ( text[index] == '&' )
            {
                const string_view remaining = text.substr( index );
                if ( StringUtil::startsWith( remaining, "&amp;" ) )
                {
                    out.append( '&' );
                    index += 4;
                }
                else if ( StringUtil::startsWith( remaining, "&lt;" ) )
                {
                    out.append( '<' );
                    index += 3;
                }
                else if ( StringUtil::startsWith( remaining, "&gt;" ) )
                {
                    out.append( '>' );
                    index += 3;
                }
                else if ( StringUtil::startsWith( remaining, "&quot;" ) )
                {
                    out.append( '"' );
                    index += 5;
                }
                else if ( StringUtil::startsWith( remaining, "&apos;" ) )
                {
                    out.append( '\'' );
                    index += 5;
                }
                else if ( StringUtil::startsWith( remaining, "&#" ) && remaining.find( ';' ) != string_view::npos )
                {
                    // 문자 참조(`&#9;` · `&#x1F600;`) — 쓰는 쪽(`XMLWriter::appendEscaped`)이 속성 값의 탭 · 줄바꿈을 이렇게 쓴다.
                    const size_t      end       = remaining.find( ';' );
                    const bool        bHex      = remaining.size() > 2 && ( remaining[2] == 'x' || remaining[2] == 'X' );
                    const string_view digits    = remaining.substr( bHex ? 3 : 2, end - ( bHex ? 3 : 2 ) );
                    uint64            codepoint = 0;
                    const bool        bParsed   = digits.empty() == false && StringUtil::parseUint64( digits, codepoint, bHex ? CatalogXMLTextInternal::kHexBase : CatalogXMLTextInternal::kDecimalBase );
                    if ( bParsed && codepoint <= CatalogXMLTextInternal::kMaxUnicodeCodepoint )
                    {
                        string encoded;
                        StringUtil::appendUTF8( encoded, static_cast<uint32>( codepoint ) );
                        out.append( encoded.c_str() );
                        index += end;
                    }
                    else
                    {
                        out.append( text[index] );
                    }
                }
                else
                {
                    out.append( text[index] );
                }
            }
            else
            {
                out.append( text[index] );
            }
        }
        return out.toString();
    }

    expected<void> CatalogXMLSource::assign( string text )
    {
        _text = std::move( text );
        return _parsed.parse( _text );
    }

    expected<void> CatalogXMLSource::accept( expected<string> edited )
    {
        if ( edited.has_value() == false )
            return unexpected( edited.error() );
        CatalogXMLText       parsed;
        const expected<void> result = parsed.parse( *edited );
        if ( result.has_value() == false )
            return result;
        _text   = std::move( *edited );
        _parsed = std::move( parsed );
        return result;
    }
} // namespace sw::editor

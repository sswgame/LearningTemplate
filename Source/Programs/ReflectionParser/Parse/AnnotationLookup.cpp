#include "pch.h"

#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"

#include "Core/Foundation/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Reflection/ReflectionEnumNames.h"

#include "Programs/ReflectionParser/Parse/AnnotationFields.h"
#include "Programs/ReflectionParser/Parse/CursorReader.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/TypeMap/TypeSpelling.h"

namespace sw
{
    namespace
    {
        struct AnnotationLookupInternal
        {
            /**
             * @brief `key="value"` 또는 `key=value` 형태의 단일 토큰에서 따옴표를 고려하여 값 문자열을 추출합니다.
             */
            static string parseAnnotationStringValue( string_view token, size_t eqPos )
            {
                string value; // 반환은 모두 이 객체다(복사 없이 돌려준다)
                size_t valueStart = eqPos + 1;
                while ( valueStart < token.size() && ( token[valueStart] == ' ' || token[valueStart] == '\t' ) )
                {
                    ++valueStart;
                }

                if ( valueStart >= token.size() )
                    return value;

                if ( token[valueStart] == '"' )
                {
                    // 따옴표 안의 이스케이프를 푼다(`\"` · `\\` · `\n` · `\t` · `\r`) — 첫 안쪽 따옴표에서 값을 끝내면
                    // `Tooltip = "Say \"hi\""` 가 `Say \` 로 조용히 잘린다. 생성기는 값을 다시 C++ 문자열로 이스케이프한다(`CodeEmit::escapeCppString`).
                    for ( size_t charIndex = valueStart + 1; charIndex < token.size(); ++charIndex )
                    {
                        const utf8 character = token[charIndex];
                        if ( character == '"' )
                            return value;
                        if ( character == '\\' && charIndex + 1 < token.size() )
                        {
                            const utf8 escaped = token[++charIndex];
                            value.push_back( escaped == 'n' ? '\n' : escaped == 't' ? '\t'
                                                                 : escaped == 'r'   ? '\r'
                                                                                    : escaped );
                            continue;
                        }
                        value.push_back( character );
                    }
                    value.clear(); // 닫는 따옴표가 없다
                    return value;
                }

                size_t valueEnd = valueStart;
                while ( valueEnd < token.size() )
                {
                    const utf8 character = token[valueEnd];
                    if ( character == ' ' || character == '\t' )
                        break;
                    ++valueEnd;
                }
                value.assign( token.data() + valueStart, valueEnd - valueStart );
                return value;
            }

            /**
             * @brief 따옴표 없는 값이 공백으로 갈라졌는지 봅니다(`Units = m / s`).
             * @details 따옴표 없는 값은 첫 공백에서 끝나므로 뒷조각이 조용히 버려진다 — clang-format 은 `m/s` 를 `m / s` 로 띄우고, 그러면 `m` 이 단위 표를 통과한다.
             */
            static bool isUnquotedValueSplit( const string_view token, const size_t eqPos ) noexcept
            {
                const string_view value = StringUtil::trim( token.substr( eqPos + 1 ) );
                if ( value.empty() || value.front() == '"' )
                    return false;
                return value.find_first_of( " \t" ) != string_view::npos;
            }

            /** @brief 식별자를 `::` 로만 이은 C++ 이름(`kMaxX`, `Ns::kMaxX`)인지 봅니다. 빈 조각 · 부호 · 공백은 거절합니다. */
            static bool isQualifiedName( const string_view name )
            {
                for ( const string_view part : TypeSpelling::splitScopes( name ) )
                {
                    if ( StringUtil::isIdentifier( part ) == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief `MaxCount` 값의 꼴입니다. 1 이상의 32 비트 정수이거나, C++ 정수 상수 이름(`kMaxSlotCount`, `LedgerConstant::kMaxMemoSize`)이어야 합니다.
             * @details 실수는 읽어 반올림하지 않습니다. 이름이 가리키는 상수가 있는지 · 값이 범위 안인지는 선언을 아는 `AstVisitor` 가 봅니다.
             */
            static bool isCountValue( const string_view value )
            {
                const string_view trimmed = StringUtil::trim( value );
                uint64            parsed  = 0;
                if ( StringUtil::parseUint64( trimmed, parsed ) )
                    return 1 <= parsed && parsed <= static_cast<uint64>( std::numeric_limits<uint32>::max() );
                return isQualifiedName( trimmed );
            }

            /**
             * @brief `Min` · `Max` 값의 꼴입니다. 쉼표로 나눈 항마다 숫자 · 필드 이름(`-_halfSize`) · 상수 이름(`kMaxLevel`, `Ns::kMaxLevel`) 중 하나여야 합니다.
             * @details `0.5f` 처럼 C++ 습관의 접미사가 붙은 숫자는 어느 꼴도 아니라 거절합니다(조용히 0 이 되지 않게).
             */
            static bool isRangeExpression( const string_view value )
            {
                const vector<ParsedRangeTerm> listTerm = ParsedRangeExpr::splitTerms( value );
                for ( const ParsedRangeTerm& term : listTerm )
                {
                    if ( term._kind == RangeTermKind::Invalid )
                        return false;
                }
                return listTerm.empty() == false;
            }

            struct AttrSearch
            {
                string_view _prefix;
                string      _spelling;
            };

            /** @brief 어휘 부모의 자식을 차례로 보며 @p _target 바로 앞 형제를 찾습니다. */
            struct SiblingSearch
            {
                CXCursor               _target;
                CXCursor               _previous;
                CXCursor               _found;
                uint8                  _bHasPrevious : 1;
                uint8                  _bFound       : 1;
                [[maybe_unused]] uint8 _reserved     : 6;
            };

            static CXChildVisitResult attrSearchVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                const CXCursorKind kind = clang_getCursorKind( cursor );
                if ( kind != CXCursor_AnnotateAttr && kind != CXCursor_UnexposedAttr )
                    return CXChildVisit_Continue;

                AttrSearch*    pSearch    = static_cast<AttrSearch*>( data );
                const CXString cxSpelling = clang_getCursorSpelling( cursor );
                const utf8*    pText      = clang_getCString( cxSpelling );
                const bool     bMatch     = pText != nullptr && string_view( pText ).find( pSearch->_prefix ) != string_view::npos;
                if ( bMatch )
                    pSearch->_spelling = pText;
                clang_disposeString( cxSpelling );
                return bMatch ? CXChildVisit_Break : CXChildVisit_Continue;
            }

            static CXChildVisitResult stringLiteralVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_getCursorKind( cursor ) != CXCursor_StringLiteral )
                    return CXChildVisit_Continue;
                *static_cast<string*>( data ) = CursorReader::getCursorSpelling( cursor );
                return CXChildVisit_Break;
            }

            /** @brief libclang 이 다시 쓴 문자열 리터럴 철자(`"…"`, C 이스케이프 · 팔진 `\ooo`)를 원본 바이트로 풉니다. 모양이 다르면 빈 문자열입니다. */
            static string unescapeLiteralSpelling( const string_view spelling )
            {
                // clang `StringLiteral::outputString` 의 거꾸로다: 앞뒤 따옴표, `\\` `\"` `\a\b\f\n\r\t\v`, 인쇄할 수 없는 바이트는 `\ooo`(팔진 셋).
                const bool bQuoted = spelling.size() >= 2 && spelling.front() == '"' && spelling.back() == '"';
                if ( bQuoted == false )
                    return {};
                const string_view body = spelling.substr( 1, spelling.size() - 2 );
                string            result;
                result.reserve( body.size() );
                for ( size_t index = 0; index < body.size(); ++index )
                {
                    const utf8 character = body[index];
                    if ( character != '\\' )
                    {
                        result.push_back( character );
                        continue;
                    }
                    if ( ++index >= body.size() )
                        return {};
                    const utf8 escaped = body[index];
                    switch ( escaped )
                    {
                        case 'a':
                            result.push_back( '\a' );
                            break;
                        case 'b':
                            result.push_back( '\b' );
                            break;
                        case 'f':
                            result.push_back( '\f' );
                            break;
                        case 'n':
                            result.push_back( '\n' );
                            break;
                        case 'r':
                            result.push_back( '\r' );
                            break;
                        case 't':
                            result.push_back( '\t' );
                            break;
                        case 'v':
                            result.push_back( '\v' );
                            break;
                        default:
                        {
                            const bool bOctal = escaped >= '0' && escaped <= '7';
                            if ( bOctal == false )
                            {
                                result.push_back( escaped ); // `\\` · `\"` · `\'`
                                break;
                            }
                            uint32 value  = 0;
                            size_t digits = 0;
                            while ( digits < 3 && index < body.size() && body[index] >= '0' && body[index] <= '7' )
                            {
                                value = value * 8 + static_cast<uint32>( body[index] - '0' );
                                ++index;
                                ++digits;
                            }
                            --index;
                            result.push_back( static_cast<utf8>( value & 0xFFu ) );
                            break;
                        }
                    }
                }
                return result;
            }

            static CXChildVisitResult siblingSearchVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                SiblingSearch* pSearch = static_cast<SiblingSearch*>( data );
                if ( clang_equalCursors( cursor, pSearch->_target ) != 0 )
                {
                    pSearch->_bFound = SW_TRUE;
                    if ( pSearch->_bHasPrevious == SW_TRUE )
                        pSearch->_found = pSearch->_previous;
                    return CXChildVisit_Break;
                }
                pSearch->_previous     = cursor;
                pSearch->_bHasPrevious = SW_TRUE;
                return CXChildVisit_Continue;
            }

            static CXChildVisitResult bodyMarkerVisitor( CXCursor cursor, CXCursor, CXClientData data )
            {
                if ( clang_getCursorKind( cursor ) != CXCursor_CXXMethod || CursorReader::isStringEqual( clang_getCursorSpelling( cursor ), annotation::kReflectBodyMarkerFn ) == false )
                    return CXChildVisit_Continue;
                *static_cast<bool*>( data ) = AnnotationLookup::findAnnotateAttr( cursor, annotation::kReflectBodyPrefix ).empty() == false;
                return CXChildVisit_Break;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    vector<ParsedRangeTerm> ParsedRangeExpr::splitTerms( const string_view text )
    {
        vector<ParsedRangeTerm> listTerm;
        for ( const string_view part : StringUtil::split( text, ",", { ._bTrim = true, ._bDropEmpty = true } ) )
        {
            ParsedRangeTerm& term = listTerm.emplace_back();
            term._text            = part;
            term._number          = 0.0;
            term._kind            = RangeTermKind::Invalid;
            term._bNegate         = SW_FALSE;
            if ( StringUtil::parseDouble( part, term._number ) )
            {
                term._kind = RangeTermKind::Number;
                continue;
            }
            const bool bNegate = part.front() == '-';
            term._bNegate      = bNegate ? SW_TRUE : SW_FALSE;
            term._name         = bNegate ? part.substr( 1 ) : part;
            // 필드 이름은 `_` 로 시작한다(필드 이름 규칙). 그 밖의 이름은 상수다.
            if ( term._name.empty() == false && term._name.front() == '_' )
                term._kind = StringUtil::isIdentifier( term._name ) ? RangeTermKind::Field : RangeTermKind::Invalid;
            else if ( AnnotationLookupInternal::isQualifiedName( term._name ) )
                term._kind = RangeTermKind::Constant;
        }
        return listTerm;
    }

    string_view AnnotationLookup::annotationArgumentText( string_view spelling, string_view prefix )
    {
        const size_t pos = spelling.find( prefix );
        if ( pos == string_view::npos )
            return {};
        return spelling.substr( pos + prefix.size() );
    }

    vector<string> AnnotationLookup::splitAnnotationArgs( string_view args )
    {
        while ( args.empty() == false && ( args.back() == ')' || args.back() == ';' ) )
        {
            args.remove_suffix( 1 );
        }
        while ( args.empty() == false && ( args.front() == '(' || args.front() == ';' ) )
        {
            args.remove_prefix( 1 );
        }

        // 따옴표 안의 `\"` 는 따옴표를 닫지 않는다. 닫는 것으로 세면 그 뒤의 쉼표에서 토큰이 갈라진다(뒷조각은 "모르는 토큰").
        vector<string> listToken;
        for ( const string_view token : StringUtil::split( args, ",", { ._bTrim = true, ._bDropEmpty = true, ._quote = '"', ._bQuoteEscape = true } ) )
            listToken.emplace_back( token );
        return listToken;
    }

    /**
     * @details 토큰 하나는 두 꼴입니다 — 단독 토큰 `X`(플래그 · 넷 역할)와 `key = value`. 키 철자가 곧 필드 표(`PredefinedAnnotationField.xxx`)의
     *          줄 이름이고, 그 줄이 값을 넣습니다. 네 스코프가 이 루프 하나를 씁니다(같은 철자가 스코프마다 다르게 동작하지 않게).
     */
    template <typename TParsed>
    void AnnotationLookup::apply( const string_view annotationSpelling, TParsed& target, vector<string>& outListUnknownToken )
    {
        const AnnotationScope<TParsed>& scope  = getAnnotationScope<TParsed>();
        const string_view               prefix = scope._pDesc->_pPrefix;
        const size_t                    begin  = annotationSpelling.find( prefix );
        if ( begin == string_view::npos )
            return;

        for ( const string& token : splitAnnotationArgs( annotationSpelling.substr( begin + prefix.size() ) ) )
        {
            const size_t                    eqPos  = token.find( '=' );
            const bool                      bBare  = ( eqPos == string::npos );
            const AnnotationField<TParsed>* pField = nullptr;
            string                          valueText; // 이스케이프를 푼 값 — `value` 가 이것을 본다
            string_view                     value;
            if ( bBare )
            {
                // 단독 토큰은 플래그 줄, 아니면 넷 역할 이름이다(`FUNCTION( Server )` 는 NetRole 줄에 "Server" 를 넣는다).
                pField = scope.findField( token );
                if ( pField != nullptr && pField->_value != AnnotationValue::Bool )
                    pField = nullptr;
                FunctionNetRole role = FunctionNetRole::Local;
                if ( pField == nullptr && tryParseFunctionNetRole( token, role ) && role != FunctionNetRole::Local )
                {
                    pField = scope.findField( annotation::kNetRoleField );
                    value  = token;
                }
            }
            else
            {
                // `키 = 값` — 넷 역할 줄은 키로 적지 않는다(역할 이름이 토큰이다).
                pField = scope.findField( StringUtil::trim( string_view( token.data(), eqPos ) ) );
                if ( pField != nullptr && pField->_value == AnnotationValue::NetRole )
                    pField = nullptr;
                valueText = AnnotationLookupInternal::parseAnnotationStringValue( token, eqPos );
                value     = valueText;
            }

            if ( pField == nullptr )
            {
                outListUnknownToken.push_back( token );
                continue;
            }
            if ( bBare == false && AnnotationLookupInternal::isUnquotedValueSplit( token, eqPos ) )
            {
                StringBuilder<constant::buffer::kMax256> entry;
                entry.appendFormat( "%#  (value has spaces - quote it)", token );
                outListUnknownToken.emplace_back( entry.view() );
                continue;
            }

            // 숫자를 받는 줄에 숫자가 아닌 값(`Min = 0.5f` · `Max = ten`)은 거절한다(조용히 0 이 되지 않게).
            float32 number{ 0.0f };
            if ( pField->_value == AnnotationValue::Float && StringUtil::parseFloat( value, number ) == false )
            {
                StringBuilder<constant::buffer::kMax256> entry;
                entry.appendFormat( "%#  (value is not a number)", token );
                outListUnknownToken.emplace_back( entry.view() );
                continue;
            }
            if ( pField->_value == AnnotationValue::Range && AnnotationLookupInternal::isRangeExpression( value ) == false )
            {
                StringBuilder<constant::buffer::kMax256> entry;
                entry.appendFormat( "%#  (value is not a number or a list of numbers and field names)", token );
                outListUnknownToken.emplace_back( entry.view() );
                continue;
            }
            if ( pField->_value == AnnotationValue::Count && AnnotationLookupInternal::isCountValue( value ) == false )
            {
                StringBuilder<constant::buffer::kMax256> entry;
                entry.appendFormat( "%#  (value is not a whole number of at least 1 or an integer constant name)", token );
                outListUnknownToken.emplace_back( entry.view() );
                continue;
            }
            pField->_pApply( target, value );
        }
    }

    template void AnnotationLookup::apply<ParsedTypeInfo>( string_view, ParsedTypeInfo&, vector<string>& );
    template void AnnotationLookup::apply<ParsedEnumInfo>( string_view, ParsedEnumInfo&, vector<string>& );
    template void AnnotationLookup::apply<ParsedPropertyInfo>( string_view, ParsedPropertyInfo&, vector<string>& );
    template void AnnotationLookup::apply<ParsedFunctionInfo>( string_view, ParsedFunctionInfo&, vector<string>& );
    template void AnnotationLookup::apply<ParsedEnumeratorInfo>( string_view, ParsedEnumeratorInfo&, vector<string>& );

    string AnnotationLookup::findAnnotateAttr( const CXCursor cursor, const string_view prefix )
    {
        AnnotationLookupInternal::AttrSearch search{ prefix, {} };
        clang_visitChildren( cursor, AnnotationLookupInternal::attrSearchVisitor, &search );
        return std::move( search._spelling );
    }

    string AnnotationLookup::readMarker( const CXCursor cursor, const ReflectAnnotationDesc& desc )
    {
        if ( clang_getCursorKind( cursor ) != CXCursor_StaticAssert )
            return {};
        string literal;
        clang_visitChildren( cursor, AnnotationLookupInternal::stringLiteralVisitor, &literal );
        string spelling = AnnotationLookupInternal::unescapeLiteralSpelling( literal );
        if ( StringUtil::startsWith( spelling, desc._pPrefix ) == false )
            return {};
        return spelling;
    }

    string AnnotationLookup::findPreviousSiblingMarker( const CXCursor declaration, const ReflectAnnotationDesc& desc )
    {
        if ( clang_Cursor_isNull( declaration ) != 0 )
            return {};
        const CXCursor                          definition = clang_getCursorDefinition( declaration );
        AnnotationLookupInternal::SiblingSearch search{};
        search._target       = clang_Cursor_isNull( definition ) == 0 ? definition : declaration;
        search._previous     = clang_getNullCursor();
        search._found        = clang_getNullCursor();
        search._bHasPrevious = SW_FALSE;
        search._bFound       = SW_FALSE;
        clang_visitChildren( clang_getCursorLexicalParent( search._target ), AnnotationLookupInternal::siblingSearchVisitor, &search );
        if ( search._bFound == SW_FALSE || clang_Cursor_isNull( search._found ) != 0 )
            return {};
        return readMarker( search._found, desc );
    }

    bool AnnotationLookup::isReflectedRecord( const CXCursor declaration )
    {
        if ( clang_Cursor_isNull( declaration ) != 0 )
            return false;
        const CXCursor definition = clang_getCursorDefinition( declaration );
        if ( clang_Cursor_isNull( definition ) != 0 )
            return false; // 정의를 못 보는 선언(전방 선언만)은 본문 표식을 볼 수 없다
        bool bBody = false;
        clang_visitChildren( definition, AnnotationLookupInternal::bodyMarkerVisitor, &bBody );
        return bBody;
    }

    void AnnotationLookup::reportUnknownTokens( const ReflectAnnotationDesc& desc, const string_view owner, const vector<string>& listUnknownToken )
    {
        for ( const string& token : listUnknownToken )
        {
            SW_LOG_ERROR_ID( "AstVisitor.ERRORUnknownTokenSpellings", "ERROR: %#() on '%#' has an unknown token '%#'. Keys are listed in PredefinedAnnotationField.xxx [%#]; "
                                                                      "a free-form editor hint is written Meta = \"Key\" or Meta = \"Key=Value\".",
                             desc._pMacroName, owner, token, desc._pScope );
        }
    }
} // namespace sw

#include "pch.h"

#include "Programs/ReflectionParser/Parse/AnnotationApply.h"

#include "Core/Foundation/TypeAliases.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/string_splitter.h"

#include "Engine/Reflection/ReflectionEnumNames.h"

#include "Programs/ReflectionParser/Parse/AnnotationFields.h"
#include "Programs/ReflectionParser/Parse/ParsedReflection.h"
#include "Programs/ReflectionParser/Parse/ReflectAnnotation.h"

namespace sw
{
    namespace
    {
        struct AnnotationApplyInternal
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

            /** @brief `-` 를 앞에 붙일 수 있는 C++ 식별자인지 봅니다(범위 식의 필드 이름 한 항입니다). */
            static bool isFieldNameTerm( string_view term ) noexcept
            {
                if ( term.empty() == false && term.front() == '-' )
                    term.remove_prefix( 1 );
                if ( term.empty() )
                    return false;
                for ( size_t charIndex = 0; charIndex < term.size(); ++charIndex )
                {
                    const utf8 character   = term[charIndex];
                    const bool bLetter     = ( 'a' <= character && character <= 'z' ) || ( 'A' <= character && character <= 'Z' ) || character == '_';
                    const bool bDigit      = '0' <= character && character <= '9';
                    const bool bLaterDigit = bDigit && charIndex > 0;
                    if ( bLetter == false && bLaterDigit == false )
                        return false;
                }
                return true;
            }

            /** @brief 이름 조각을 `::` 하나로만 이은 C++ 이름(`kMaxX`, `Ns::kMaxX`)인지 봅니다. 빈 조각 · 부호 · 공백은 거절합니다. */
            static bool isQualifiedName( const string_view name )
            {
                string_view rest = name;
                while ( true )
                {
                    const size_t      separator   = rest.find( "::" );
                    const string_view part        = rest.substr( 0, separator );
                    const bool        bIdentifier = part.empty() == false && part.front() != '-' && isFieldNameTerm( part );
                    if ( bIdentifier == false )
                        return false;
                    if ( separator == string_view::npos )
                        return true;
                    rest = rest.substr( separator + 2 );
                }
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
             * @brief `Min` · `Max` 값의 꼴입니다. 쉼표로 나눈 항마다 숫자이거나 필드 이름(`-_halfSize`)이거나 상수 이름(`kMaxLevel`, `Ns::kMaxLevel`)이어야 합니다.
             * @details 이름이 필드인지 상수인지는 `_` 로 시작하는지로 갈립니다(`PropertyResolver::resolvePropertyConstants`). `0.5f` 처럼 C++ 습관의 접미사가 붙은 숫자는 어느 쪽도 아니므로 거절합니다. 조용히 0 이 되지 않게 하려는 것입니다.
             */
            static bool isRangeExpression( const string_view value )
            {
                if ( StringUtil::trim( value ).empty() )
                    return false;
                const string_splitter parts( value, { "," } );
                for ( const string_view part : parts.getSplitList() )
                {
                    const string_view term = StringUtil::trim( part );
                    float32           number{ 0.0f };
                    const string_view name = term.empty() == false && term.front() == '-' ? term.substr( 1 ) : term;
                    if ( StringUtil::parseFloat( term, number ) == false && isQualifiedName( name ) == false )
                        return false;
                }
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    string_view AnnotationApply::annotationArgumentText( string_view spelling, string_view prefix )
    {
        const size_t pos = spelling.find( prefix );
        if ( pos == string_view::npos )
            return {};
        return spelling.substr( pos + prefix.size() );
    }

    vector<string> AnnotationApply::splitAnnotationArgs( string_view args )
    {
        while ( args.empty() == false && ( args.back() == ')' || args.back() == ';' ) )
        {
            args.remove_suffix( 1 );
        }
        while ( args.empty() == false && ( args.front() == '(' || args.front() == ';' ) )
        {
            args.remove_prefix( 1 );
        }

        vector<string> listToken;
        bool           bInQuote   = false;
        size_t         tokenStart = 0;

        for ( size_t charIndex = 0; charIndex < args.size(); ++charIndex )
        {
            const utf8 character = args[charIndex];
            // 따옴표 안의 `\"` 는 따옴표를 닫지 않는다 — 닫는 것으로 세면 그 뒤의 쉼표에서 토큰이 갈라진다(뒷조각은 "모르는 토큰").
            if ( character == '\\' && bInQuote )
            {
                ++charIndex;
                continue;
            }
            if ( character == '"' )
            {
                bInQuote = ( bInQuote == false );
                continue;
            }
            if ( character == ',' && bInQuote == false )
            {
                if ( charIndex > tokenStart )
                {
                    string_view token = StringUtil::trim( args.substr( tokenStart, charIndex - tokenStart ) );
                    if ( token.empty() == false )
                        listToken.emplace_back( token );
                }
                tokenStart = charIndex + 1;
            }
        }
        if ( args.size() > tokenStart )
        {
            string_view token = StringUtil::trim( args.substr( tokenStart ) );
            if ( token.empty() == false )
                listToken.emplace_back( token );
        }
        return listToken;
    }

    /**
     * @details 토큰 하나는 두 꼴입니다 — 단독 토큰 `X`(플래그 · 넷 역할)와 `key = value`. 키 철자가 곧 필드 표(`PredefinedAnnotationField.xxx`)의
     *          줄 이름이고, 그 줄이 값을 넣습니다. 네 스코프가 이 루프 하나를 씁니다(같은 철자가 스코프마다 다르게 동작하지 않게).
     */
    template <typename TParsed>
    void AnnotationApply::apply( const string_view annotationSpelling, TParsed& target, vector<string>& outListUnknownToken )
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
                valueText = AnnotationApplyInternal::parseAnnotationStringValue( token, eqPos );
                value     = valueText;
            }

            if ( pField == nullptr )
            {
                outListUnknownToken.push_back( token );
                continue;
            }
            if ( bBare == false && AnnotationApplyInternal::isUnquotedValueSplit( token, eqPos ) )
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
            if ( pField->_value == AnnotationValue::Range && AnnotationApplyInternal::isRangeExpression( value ) == false )
            {
                StringBuilder<constant::buffer::kMax256> entry;
                entry.appendFormat( "%#  (value is not a number or a list of numbers and field names)", token );
                outListUnknownToken.emplace_back( entry.view() );
                continue;
            }
            if ( pField->_value == AnnotationValue::Count && AnnotationApplyInternal::isCountValue( value ) == false )
            {
                StringBuilder<constant::buffer::kMax256> entry;
                entry.appendFormat( "%#  (value is not a whole number of at least 1 or an integer constant name)", token );
                outListUnknownToken.emplace_back( entry.view() );
                continue;
            }
            pField->_pApply( target, value );
        }
    }

    template void AnnotationApply::apply<ParsedTypeInfo>( string_view, ParsedTypeInfo&, vector<string>& );
    template void AnnotationApply::apply<ParsedEnumInfo>( string_view, ParsedEnumInfo&, vector<string>& );
    template void AnnotationApply::apply<ParsedPropertyInfo>( string_view, ParsedPropertyInfo&, vector<string>& );
    template void AnnotationApply::apply<ParsedFunctionInfo>( string_view, ParsedFunctionInfo&, vector<string>& );
    template void AnnotationApply::apply<ParsedEnumeratorInfo>( string_view, ParsedEnumeratorInfo&, vector<string>& );
} // namespace sw

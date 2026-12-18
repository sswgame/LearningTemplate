#include "pch.h"

#include "Programs/ReflectionParser/Parse/ParsedHeader.h"

#include "Core/Base/TypeAliases.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/TypeMap/TypeSpelling.h"

namespace sw
{
    vector<ParsedRangeTerm> ParsedRangeExpr::splitTerms( const string_view text )
    {
        vector<ParsedRangeTerm> listTerm;
        for ( const string_view part : StringUtil::split( text, ",", StringUtil::kSplitTrimDropEmpty ) )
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
            else if ( TypeSpelling::isScopedIdentifier( term._name ) )
                term._kind = RangeTermKind::Constant;
        }
        return listTerm;
    }

    ParsedEditCondition ParsedEditCondition::split( const string_view text )
    {
        ParsedEditCondition condition{};
        const string_view   trimmed          = StringUtil::trim( text );
        const size_t        equalsPosition   = trimmed.find( "==" );
        const size_t        operatorPosition = equalsPosition != string_view::npos ? equalsPosition : trimmed.find( "!=" );
        string_view         subject          = trimmed;
        if ( operatorPosition != string_view::npos )
        {
            subject          = StringUtil::trim( trimmed.substr( 0, operatorPosition ) );
            condition._op    = trimmed.substr( operatorPosition, 2 );
            condition._value = StringUtil::trim( trimmed.substr( operatorPosition + 2 ) );
        }
        const bool bNegate = subject.empty() == false && subject.front() == '!';
        condition._bNegate = bNegate ? SW_TRUE : SW_FALSE;
        condition._subject = bNegate ? StringUtil::trim( subject.substr( 1 ) ) : subject;
        return condition;
    }
} // namespace sw

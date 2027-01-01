#include "pch.h"

#include "Engine/Data/Serialization/Serializer/StrictReadResult.h"

#include "Core/String/StringBuilder.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    StrictReadResult::StrictReadResult( const TypeInfo& typeInfo, const SerializeReadResult result, vector<SchemaOrphanValue> listOrphan, SourceContractErrors sourceErrors )
        : _pTypeInfo{ &typeInfo }
        , _listOrphan{ std::move( listOrphan ) }
        , _sourceErrors{ std::move( sourceErrors ) }
        , _result{ result }
    {
    }

    bool StrictReadResult::isRead() const noexcept
    {
        return _result == SerializeReadResult::Read && _listOrphan.empty() && _sourceErrors._listMissing.empty() && _sourceErrors._listRepeatedKey.empty();
    }

    bool StrictReadResult::report( const string_view sourceName ) const
    {
        const utf8* const pTypeName = _pTypeInfo->_name.c_str();
        if ( _result == SerializeReadResult::NotParsed )
        {
            // 왜 못 읽었는지(`Xml.ParseError` · `Xml.WrongRoot`)는 안쪽이 이미 알렸다 — 어느 파일인지를 더한다.
            SW_LOG_ERROR_ID( "Serialization.NotRead", "%#: not a readable <%#> document", sourceName, pTypeName );
            return false;
        }
        for ( const SchemaOrphanValue& orphan : _listOrphan )
        {
            SW_LOG_ERROR_ID( "Serialization.OrphanValue", "%#: '%#' is unknown to %# or its value '%#' cannot be read", sourceName, orphan.getDisplayName(), pTypeName, orphan._text.c_str() );
        }
        for ( const string& missingPath : _sourceErrors._listMissing )
        {
            SW_LOG_ERROR_ID( "Serialization.RequiredMissing", "%#: <%#> has no required '%#' or it is empty (PROPERTY( Required ) - the initial value is not a default)", sourceName, pTypeName,
                             missingPath.c_str() );
        }
        for ( const string& repeatedKey : _sourceErrors._listRepeatedKey )
        {
            SW_LOG_ERROR_ID( "Serialization.RepeatedKey", "%#: <%#> 의 열쇠가 겹친다 - %# (열쇠 하나는 원소 하나다. 뒤 것이 덮거나 찾기가 앞 것만 본다)", sourceName, pTypeName, repeatedKey.c_str() );
        }
        return isRead();
    }

    SerializeReadResult StrictReadResult::reportResult( const string_view sourceName ) const
    {
        if ( report( sourceName.empty() ? string_view( _pTypeInfo->_name.c_str() ) : sourceName ) )
            return SerializeReadResult::Read;
        return _result == SerializeReadResult::NotParsed ? SerializeReadResult::NotParsed : SerializeReadResult::Rejected;
    }

    string StrictReadResult::describe() const
    {
        if ( _result == SerializeReadResult::NotParsed )
            return string( "not a readable document" );
        StringBuilder<constant::buffer::kMax512> problem;
        for ( const SchemaOrphanValue& orphan : _listOrphan )
        {
            if ( problem.view().empty() == false )
                problem.append( "; " );
            problem.appendFormat( "unknown key '%#' or a value that cannot be read (%#)", orphan.getDisplayName(), orphan._text );
        }
        for ( const string& missingPath : _sourceErrors._listMissing )
        {
            if ( problem.view().empty() == false )
                problem.append( "; " );
            problem.appendFormat( "required '%#' is missing or empty", missingPath );
        }
        for ( const string& repeatedKey : _sourceErrors._listRepeatedKey )
        {
            if ( problem.view().empty() == false )
                problem.append( "; " );
            problem.appendFormat( "repeated key %#", repeatedKey );
        }
        if ( _result == SerializeReadResult::Rejected )
            problem.append( problem.view().empty() ? "a value outside its PROPERTY( Min, Max )" : "; a value outside its PROPERTY( Min, Max )" );
        return problem.toString();
    }
} // namespace sw

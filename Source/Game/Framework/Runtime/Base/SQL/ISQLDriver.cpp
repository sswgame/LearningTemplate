#include "pch.h"

#include "Game/Framework/Runtime/Base/SQL/ISQLDriver.h"

namespace sw
{
    SQLValue SQLValue::makeInt64( int64 value )
    {
        SQLValue sqlValue;
        sqlValue._integer = value;
        sqlValue._type    = SQLValueType::Int64;
        return sqlValue;
    }

    SQLValue SQLValue::makeText( string_view text )
    {
        SQLValue sqlValue;
        sqlValue._bytes = SecretBytes( text.data(), text.size() );
        sqlValue._type  = SQLValueType::Text;
        return sqlValue;
    }

    SQLValue SQLValue::makeBlob( const uint8* pData, size_t size )
    {
        SQLValue sqlValue;
        SW_ASSERT( pData != nullptr || size == 0 );
        if ( size > 0 )
            sqlValue._bytes = SecretBytes( pData, size );
        sqlValue._type = SQLValueType::Blob;
        return sqlValue;
    }
} // namespace sw

#include "pch.h"

#include "Engine/World/Object/GameObject/ComponentHandle.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    string ComponentHandle::toText() const
    {
        StringBuilder<constant::buffer::kMax64> text;
        text.append( _objectID ).append( ':' ).append( _componentID );
        return text.toString();
    }

    bool ComponentHandle::assign( const string_view text )
    {
        const string_view trimmed = StringUtil::trim( text );
        const size_t      sep     = trimmed.find( ':' );
        if ( sep == string_view::npos )
            return false;
        uint64     objectID{ 0 };
        uint64     componentID{ 0 };
        const bool bParsed = StringUtil::parseUint64( trimmed.substr( 0, sep ), objectID, StringUtil::kDecimalBase ) &&
                             StringUtil::parseUint64( trimmed.substr( sep + 1 ), componentID, StringUtil::kDecimalBase );
        if ( bParsed )
            *this = makeOwned( objectID, componentID );
        return bParsed;
    }

    string ComponentHandle::toString() const
    {
        StringBuilder<constant::buffer::kMax64> text;
        text.append( _objectID ).append( '/' ).append( _componentID );
        return text.toString();
    }
} // namespace sw

#include "pch.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Core/String/StringUtil.h"

namespace sw
{
    bool CatalogKeyBase::assign( string_view text )
    {
        const string_view id = StringUtil::trimQuotes( StringUtil::trim( text ) );
        _key                 = id.empty() ? hashed_string{} : hashed_string( id.data(), static_cast<uint32>( id.size() ) );
        return true;
    }
} // namespace sw

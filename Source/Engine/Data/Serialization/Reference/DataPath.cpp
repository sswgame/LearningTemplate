#include "pch.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Core/Log/Logger.h"

#include "Engine/Data/Content/AssetIndex.h"

namespace sw
{
    string DataPath::toText() const
    {
        return AssetIndex::makeIndexedReferenceText( _path );
    }

    bool DataPath::assign( string_view text )
    {
        expected<AssetReferenceTarget> target = AssetIndex::readReferenceText( text );
        if ( target.has_value() == false )
        {
            SW_LOG_ERROR_ID( "DataPath.ReferenceNotResolved", "'%#' is %# - the field keeps '%#'", target.error().detail(), target.error().message(), _path );
            return false;
        }
        _path = std::move( target->_path );
        return true;
    }
} // namespace sw

#include "pch.h"

#include "Engine/Data/Content/Pack/PackEntryStorageRule.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    expected<PackEntryStorage> PackEntryStorageRule::select( string_view relativePath, const vector<string>& listStoredExtension )
    {
        for ( const string& extension : listStoredExtension )
        {
            if ( StringUtil::endsWith( relativePath, extension, TextCase::IgnoreCase ) )
                return PackEntryStorage::Stored;
        }
        if ( StringUtil::endsWith( relativePath, kRangeReadExtension, TextCase::IgnoreCase ) )
        {
            SW_LOG_ERROR_ID( "PackEntryStorageRule.CompressedTextureEntry", "Pack: '%#' would be block-compressed - mip streaming reads texture ranges; add '.dds' to the stored extensions",
                             relativePath );
            return unexpected( Error{ Error::Type::InvalidArgument, "a range-read texture must be stored uncompressed", relativePath } );
        }
        return PackEntryStorage::Blocks;
    }
} // namespace sw

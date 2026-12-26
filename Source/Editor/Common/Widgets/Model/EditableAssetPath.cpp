#include "pch.h"

#include "Editor/Common/Widgets/Model/EditableAssetPath.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"

namespace sw::editor
{
    EditableAssetPath::EditableAssetPath( const DataPath& initial )
        : _committed{ initial.get() }
        , _draft{ initial.get() }
    {
    }

    bool EditableAssetPath::commit( string_view text )
    {
        if ( isAssetID( text ) == false )
        {
            const string rejected{ text };
            SW_LOG_WARNING_ID( "EditableAssetPath.NotAssetPathDomain", "'%#' is not an asset path (domain/folder/file) - keeping '%#'", rejected.c_str(), _committed.c_str() );
            return false;
        }
        const string path = PathUtil::normalizeSeparators( StringUtil::trim( text ) );
        _draft            = path;
        if ( path == _committed )
            return false;
        _committed = path;
        return true;
    }

    bool EditableAssetPath::isAssetID( string_view text )
    {
        const string_view trimmed = StringUtil::trim( text );
        return trimmed.empty() == false && PathUtil::isAbsolutePath( trimmed ) == false;
    }
} // namespace sw::editor

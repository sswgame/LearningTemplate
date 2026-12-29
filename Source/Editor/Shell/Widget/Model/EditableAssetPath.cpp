#include "pch.h"

#include "Editor/Shell/Widget/Model/EditableAssetPath.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"

namespace sw::editor
{
    namespace
    {
        /** @brief @p text 가 확정할 수 있는 에셋 id 인지 봅니다(앞뒤 공백을 뺀 글이 비지 않고 OS 절대 경로가 아니다). */
        bool isAssetID( string_view text )
        {
            const string_view trimmed = StringUtil::trim( text );
            return trimmed.empty() == false && PathUtil::isAbsolutePath( trimmed ) == false;
        }
    } // namespace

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
} // namespace sw::editor

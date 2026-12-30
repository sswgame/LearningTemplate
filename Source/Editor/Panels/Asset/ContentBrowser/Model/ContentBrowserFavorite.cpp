#include "pch.h"

#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserFavorite.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Editor/Base/Config/EditorDefaultAssets.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserViewModel.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

namespace sw::editor
{
    AbsolutePath ContentBrowserFavorite::findFolder( const vector<string>& listGamePackRoot ) const
    {
        if ( _pack == ContentBrowserFavoritePack::Engine )
            return ContentBrowserViewModel::findAssetFile( PathUtil::joinPath( constant::path::kEnginePack, _folder ) );
        // 게임 폴더는 게임이 싣는 팩 차례로 처음 있는 자리다(게임 팩이 먼저 — 미니게임 팩에만 있는 폴더도 찾는다).
        for ( const string& packRoot : listGamePackRoot )
        {
            AbsolutePath folder = ContentBrowserViewModel::findAssetFile( PathUtil::joinPath( packRoot, _folder ) );
            if ( folder.empty() == false )
                return folder;
        }
        return {};
    }

    const vector<ContentBrowserFavorite>& ContentBrowserFavoriteList::load()
    {
        const uint32 revision = EditorDataLocalization::getRevision();
        if ( _bLoaded == SW_TRUE && _revision == revision )
            return _listFavorite;
        ContentBrowserFavoriteTable table;
        const string&               tablePath = editor::EditorSubsystem::getSubsystem<const EditorDefaultAssets>()._contentBrowserFavorites.get();
        if ( ReflectedXMLFile::loadDesc( AssetID{ tablePath }, table ) == false )
            SW_LOG_ERROR_ID( "ContentBrowser.FavoritesCannotRead", "Content browser favorites '%#' could not be read strictly - the list is empty", tablePath );
        for ( ContentBrowserFavorite& favorite : table._listFavorite )
        {
            favorite._label = EditorDataLocalization::localize( favorite._label );
        }
        _listFavorite = std::move( table._listFavorite );
        _revision     = revision;
        _bLoaded      = SW_TRUE;
        return _listFavorite;
    }
} // namespace sw::editor

#include "pch.h"

#include "Editor/Panels/ContentBrowser/Model/ContentBrowserFavorite.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Editor/Common/Config/EditorDefaultAssets.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/Localization/EditorDataLocalization.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Panels/ContentBrowser/Model/ContentBrowserViewModel.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 읽은 표와 지금 언어로 푼 이름입니다. 에디터 범위의 상태라 에디터 범위와 함께 처음으로 돌아간다. */
        struct ContentBrowserFavoriteState
        {
            vector<ContentBrowserFavorite> _listFavorite{};
            uint32                         _revision{ 0 };       ///< 푼 때의 현지화 글 판
            uint8                          _bLoaded{ SW_FALSE }; ///< 표를 읽었다(실패해도 다시 읽지 않는다 — 오류는 한 번)
        };
    } // namespace

    AbsolutePath ContentBrowserFavorite::findFolder( const vector<string>& listGamePackRoot ) const
    {
        if ( _pack == ContentBrowserFavoritePack::Engine )
            return ContentBrowserViewModel::findAssetFile( PathText::joinPath( constant::path::kEnginePack, _folder ) );
        // 게임 폴더는 게임이 싣는 팩 차례로 처음 있는 자리다(게임 팩이 먼저 — 미니게임 팩에만 있는 폴더도 찾는다).
        for ( const string& packRoot : listGamePackRoot )
        {
            AbsolutePath folder = ContentBrowserViewModel::findAssetFile( PathText::joinPath( packRoot, _folder ) );
            if ( folder.empty() == false )
                return folder;
        }
        return {};
    }

    const vector<ContentBrowserFavorite>& ContentBrowserFavorite::getFavorites()
    {
        ContentBrowserFavoriteState& state    = getEditorState<ContentBrowserFavoriteState>();
        const uint32                 revision = LocalizedText::getRevision();
        if ( state._bLoaded == SW_TRUE && state._revision == revision )
            return state._listFavorite;
        ContentBrowserFavoriteTable table;
        const string&               tablePath = editor::getSubsystem<const EditorDefaultAssets>()._contentBrowserFavorites.get();
        if ( ReflectedXMLFile::loadDesc( AssetID{ tablePath }, table ) == false )
            SW_LOG_ERROR_ID( "ContentBrowser.FavoritesCannotRead", "Content browser favorites '%#' could not be read strictly - the list is empty", tablePath );
        for ( ContentBrowserFavorite& favorite : table._listFavorite )
        {
            favorite._label = EditorDataLocalization::localize( favorite._label );
        }
        state._listFavorite = std::move( table._listFavorite );
        state._revision     = revision;
        state._bLoaded      = SW_TRUE;
        return state._listFavorite;
    }
} // namespace sw::editor

// ContentBrowserFavoriteTest — 즐겨찾기 폴더 표: 엄격하게 읽히고, 이름과 폴더가 비지 않으며 이름이 겹치지 않는다(nogpu).
#include "pch.h"

#include "Core/Container/unordered_set.h"

#include "Editor/Base/Config/EditorDefaultAssets.h"
#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserFavorite.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestContentBrowserFavorite )

using namespace sw;
using namespace sw::editor;

/** @brief [ContentBrowserFavoriteTest] 배포된 표가 읽히고, 이름마다 폴더가 있으며 엔진 팩의 줄도 있다 */
SW_TEST_CASE( ContentBrowserFavoriteTest, ShippedTableIsReadable )
{
    EditorDefaultAssets assets;
    SW_REQUIRE_TRUE( EditorDefaultAssets::load( assets ) );
    ContentBrowserFavoriteTable table;
    SW_REQUIRE_TRUE( ReflectedXMLFile::loadDesc( AssetID{ assets._contentBrowserFavorites.get() }, table ) );
    SW_EXPECT_TRUE( table._listFavorite.empty() == false );
    unordered_set<string> uniqueLabel;
    bool                  bEngineListed{ false };
    for ( const ContentBrowserFavorite& favorite : table._listFavorite )
    {
        SW_EXPECT_FALSE( favorite._folder.empty() );
        SW_EXPECT_TRUE( uniqueLabel.insert( favorite._label ).second );
        bEngineListed = bEngineListed || favorite._pack == ContentBrowserFavoritePack::Engine;
    }
    SW_EXPECT_TRUE( bEngineListed );
}

SW_TEST_FILE_END()

#include "pch.h"

#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserViewModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestContentBrowserViewModel )

using namespace sw;
using namespace sw::editor;

// ContentBrowserViewModelTest — 보이는 항목 목록은 입력(항목 · 펼침 · 종류 필터 · 검색어)이 같으면 다시 짓지 않는다. 결함: 검색 중 하위 폴더 전체 목록을 프레임마다 걸렀다.

/** @brief [ContentBrowserViewModelTest] 종류 필터의 개정 번호는 목록을 다시 만들거나 다른 필터를 고를 때만 오른다 */
SW_TEST_CASE( ContentBrowserViewModelTest, TypeFilterRevisionTracksChanges, ._pTags = "editorApp" )
{
    ContentBrowserViewModel::TypeFilter filter;
    filter.sync();
    SW_REQUIRE_TRUE( filter.getFilters().size() >= 2 );
    const uint64 built = filter.getRevision();

    filter.sync(); // 종류 등록이 그대로면 목록을 다시 만들지 않는다
    SW_EXPECT_EQUAL( built, filter.getRevision() );

    filter.select( 1 );
    SW_EXPECT_TRUE( filter.getRevision() > built );

    const uint64 selected = filter.getRevision();
    filter.select( static_cast<uint32>( filter.getFilters().size() ) ); // 범위 밖은 무시한다
    SW_EXPECT_EQUAL( selected, filter.getRevision() );
}

/** @brief [ContentBrowserViewModelTest] 저장 검색을 걸면 그 종류 필터로 바뀌고, 라벨이 비면 All, 없는 라벨이면 그대로다 */
SW_TEST_CASE( ContentBrowserViewModelTest, SavedSearchRestoresTypeFilter, ._pTags = "editorApp" )
{
    ContentBrowserViewModel              model;
    ContentBrowserViewModel::TypeFilter& filter = model.getTypeFilter();
    filter.sync();
    SW_REQUIRE_TRUE( filter.getFilters().size() >= 2 );

    ContentBrowserCollectionStore::SavedSearch search{ "Crates", filter.getFilters()[1]._pLabel, "crate", false };
    model.applySavedSearch( search );
    SW_EXPECT_EQUAL( uint32{ 1 }, filter.getSelectedIndex() );

    search._typeFilterLabel = "NoSuchType"; // 내려간 플러그인의 종류
    model.applySavedSearch( search );
    SW_EXPECT_EQUAL( uint32{ 1 }, filter.getSelectedIndex() );

    search._typeFilterLabel.clear();
    model.applySavedSearch( search );
    SW_EXPECT_EQUAL( uint32{ 0 }, filter.getSelectedIndex() );
}

/** @brief [ContentBrowserViewModelTest] 항목이 없으면 보이는 목록도 비고, 같은 입력의 다시 부름은 같은 목록을 돌려준다 */
SW_TEST_CASE( ContentBrowserViewModelTest, VisibleEntriesAreReusedForTheSameInput, ._pTags = "editorApp" )
{
    ContentBrowserViewModel          model;
    const vector<const EditorFolderListingEntry*>& listFirst = model.collectVisibleEntries( "abc" );
    SW_EXPECT_TRUE( listFirst.empty() );
    SW_EXPECT_EQUAL( uint32{ 0 }, model.getVisibleSubAssetCount() );
    SW_EXPECT_TRUE( &model.collectVisibleEntries( "abc" ) == &listFirst );
    SW_EXPECT_TRUE( model.collectVisibleEntries( "" ).empty() );
}

SW_TEST_FILE_END()

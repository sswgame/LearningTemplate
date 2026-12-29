// 콘텐츠 브라우저 저장 검색 · 컬렉션 — 줄 텍스트 왕복, 범위(로컬 · 공유) 분리, 같은 이름 덮기, 중복 에셋 거절, GUID 참조, 밖에서 바뀐 파일.
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Panels/Asset/ContentBrowser/Model/ContentBrowserCollectionStore.h"

#include "Engine/Data/Content/AssetIndex.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestContentBrowserCollectionStore )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct ContentBrowserCollectionStoreTestAccess @brief `ContentBrowserCollectionStore` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ContentBrowserCollectionStoreTestAccess
    {
        static constexpr const utf8* kRemoveSearch = "removeSearch";
        static constexpr const utf8* kToText = "toText";
        static constexpr const utf8* kFromText = "fromText";

        static bool   removeSearch( ContentBrowserCollectionStore& self, string_view name, bool bShared ) { return test::ReflectedMethod<bool( string_view, bool )>::call( self, kRemoveSearch, name, bShared ); }
        static string toText( const ContentBrowserCollectionStore& self, bool bShared ) { return test::ReflectedMethod<string( bool )>::call( self, kToText, bShared ); }
        static bool   fromText( ContentBrowserCollectionStore& self, string_view text, bool bShared ) { return test::ReflectedMethod<bool( string_view, bool )>::call( self, kFromText, text, bShared ); }
    };
} // namespace

/**
 * @brief [ContentBrowserCollectionStoreTest] 저장 검색과 컬렉션(빈 것 포함)이 줄 텍스트로 돌아오고, 범위마다 따로 읽힌다
 */
SW_TEST_CASE( ContentBrowserCollectionStoreTest, RoundTripKeepsScopes )
{
    ContentBrowserCollectionStore source;
    SW_EXPECT_TRUE( source.saveSearch( ContentBrowserCollectionStore::SavedSearch{ "Crates", "Mesh", "crate", false } ) );
    SW_EXPECT_TRUE( source.saveSearch( ContentBrowserCollectionStore::SavedSearch{ "Team Materials", "Material", "stone", true } ) );
    SW_EXPECT_TRUE( source.createCollection( "Level Kit", false ) );
    SW_EXPECT_TRUE( source.addToCollection( "Level Kit", false, "game/models/hub/crate_medium.mesh" ) );
    SW_EXPECT_FALSE( source.addToCollection( "Level Kit", false, "game/models/hub/crate_medium.mesh" ) ); // 같은 에셋은 한 번
    SW_EXPECT_TRUE( source.createCollection( "Empty Shared", true ) );
    SW_EXPECT_FALSE( source.createCollection( "Empty Shared", true ) ); // 같은 범위 · 같은 이름

    ContentBrowserCollectionStore loaded;
    SW_EXPECT_TRUE( ContentBrowserCollectionStoreTestAccess::fromText( loaded, ContentBrowserCollectionStoreTestAccess::toText( source, false ), false ) );
    SW_EXPECT_TRUE( ContentBrowserCollectionStoreTestAccess::fromText( loaded, ContentBrowserCollectionStoreTestAccess::toText( source, true ), true ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), loaded.getSavedSearches().size() );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), loaded.getCollections().size() );
    const ContentBrowserCollection* pKit = loaded.findCollection( "Level Kit", false );
    SW_REQUIRE_NOT_NULL( pKit );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), pKit->getAssetCount() );
    SW_EXPECT_EQUAL( string( "game/models/hub/crate_medium.mesh" ), pKit->getAssetID( 0 ) );
    const ContentBrowserCollection* pShared = loaded.findCollection( "Empty Shared", true );
    SW_REQUIRE_NOT_NULL( pShared );
    SW_EXPECT_EQUAL( static_cast<size_t>( 0 ), pShared->getAssetCount() );
    SW_EXPECT_TRUE( loaded.findCollection( "Empty Shared", false ) == nullptr );

    // 한 범위를 다시 읽으면 그 범위만 바뀐다
    SW_EXPECT_TRUE( ContentBrowserCollectionStoreTestAccess::fromText( loaded, "", true ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), loaded.getSavedSearches().size() );
    SW_EXPECT_TRUE( loaded.findCollection( "Level Kit", false ) != nullptr );
}

/**
 * @brief [ContentBrowserCollectionStoreTest] 같은 이름으로 다시 저장하면 바꾸고, 지우면 빠진다. 칸 안의 탭은 공백이 되어 줄 형식이 깨지지 않는다
 */
SW_TEST_CASE( ContentBrowserCollectionStoreTest, OverwriteRemoveAndSanitize )
{
    ContentBrowserCollectionStore collections;
    SW_EXPECT_TRUE( collections.saveSearch( ContentBrowserCollectionStore::SavedSearch{ "Rocks", "", "rock", false } ) );
    SW_EXPECT_TRUE( collections.saveSearch( ContentBrowserCollectionStore::SavedSearch{ "Rocks", "Mesh", "rock\tbig", false } ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), collections.getSavedSearches().size() );
    SW_EXPECT_EQUAL( string( "Mesh" ), collections.getSavedSearches()[0]._typeFilterLabel );

    ContentBrowserCollectionStore loaded;
    SW_EXPECT_TRUE( ContentBrowserCollectionStoreTestAccess::fromText( loaded, ContentBrowserCollectionStoreTestAccess::toText( collections, false ), false ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), loaded.getSavedSearches().size() );
    SW_EXPECT_EQUAL( string( "rock big" ), loaded.getSavedSearches()[0]._searchText );

    SW_EXPECT_TRUE( ContentBrowserCollectionStoreTestAccess::removeSearch( collections, "Rocks", false ) );
    SW_EXPECT_FALSE( ContentBrowserCollectionStoreTestAccess::removeSearch( collections, "Rocks", false ) );
    SW_EXPECT_FALSE( collections.saveSearch( ContentBrowserCollectionStore::SavedSearch{ "", "", "x", false } ) );

    // 이름의 탭도 같은 규칙으로 다듬어, 만든 이름 그대로 다시 부른다
    SW_EXPECT_TRUE( collections.createCollection( "Tab\tKit", false ) );
    SW_EXPECT_FALSE( collections.createCollection( "Tab Kit", false ) );
    SW_EXPECT_TRUE( collections.addToCollection( "Tab\tKit", false, "a.mesh" ) );
    SW_EXPECT_TRUE( collections.removeCollection( "Tab\tKit", false ) );
}

/**
 * @brief [ContentBrowserCollectionStoreTest] 뺀 에셋은 다시 더할 수 있고(목록과 색인이 함께 바뀐다), 파일에 겹쳐 적힌 줄은 한 번만 남는다
 */
SW_TEST_CASE( ContentBrowserCollectionStoreTest, RemovedAssetCanBeAddedAgain )
{
    ContentBrowserCollectionStore collections;
    SW_EXPECT_TRUE( ContentBrowserCollectionStoreTestAccess::fromText( collections, "collection\tKit\t\ncollection\tKit\ta.mesh\ncollection\tKit\tb.mesh\ncollection\tKit\ta.mesh\n", false ) );
    const ContentBrowserCollection* pKit = collections.findCollection( "Kit", false );
    SW_REQUIRE_NOT_NULL( pKit );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), pKit->getAssetCount() );

    SW_EXPECT_TRUE( collections.removeFromCollection( "Kit", false, "a.mesh" ) );
    SW_EXPECT_FALSE( collections.removeFromCollection( "Kit", false, "a.mesh" ) );
    SW_EXPECT_TRUE( collections.addToCollection( "Kit", false, "a.mesh" ) );
    SW_EXPECT_FALSE( collections.addToCollection( "Kit", false, "b.mesh" ) );
    pKit = collections.findCollection( "Kit", false );
    SW_REQUIRE_NOT_NULL( pKit );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), pKit->getAssetCount() );
    SW_EXPECT_EQUAL( string( "b.mesh" ), pKit->getAssetID( 0 ) );
    SW_EXPECT_EQUAL( string( "a.mesh" ), pKit->getAssetID( 1 ) );
}

/**
 * @brief [ContentBrowserCollectionStoreTest] 컬렉션은 에셋을 GUID 로 적는다 — 옛 경로 줄은 읽을 때 GUID 가 되고, 옮긴 에셋은 새 자리로 보이며, 색인에 없는 GUID 줄은 지우지 않고 그대로 쓴다
 * @details 프로세스 색인(`AssetIndex`)을 이 테스트의 표로 잠시 바꾼다. 옮기기는 에디터의 옮기기가 부르는 `AssetIndex::move` 다.
 */
SW_TEST_CASE( ContentBrowserCollectionStoreTest, AssetsAreReferencedByGUID )
{
    const test::ScopedAssetIndex scope{ AssetIndex{} };
    const AssetGUID              crateGUID = AssetGUID::create();
    AssetIndex::record( crateGUID, "game/kit/crate.mesh" );
    const string crateReference = AssetIndex::makeReferenceText( crateGUID );
    const string lostReference  = AssetIndex::makeReferenceText( AssetGUID::create() ); // 색인에 없다(지운 에셋)

    ContentBrowserCollectionStore collections;
    SW_EXPECT_TRUE( ContentBrowserCollectionStoreTestAccess::fromText( collections, "collection\tKit\tgame/kit/crate.mesh\n", false ) ); // 옛 판의 경로 줄
    SW_EXPECT_FALSE( collections.addToCollection( "Kit", false, crateReference ) );                                                      // 같은 에셋이다
    SW_EXPECT_TRUE( collections.addToCollection( "Kit", false, lostReference ) );
    const string text = ContentBrowserCollectionStoreTestAccess::toText( collections, false );
    SW_EXPECT_TRUE( text.find( crateReference ) != string::npos );
    SW_EXPECT_TRUE( text.find( "game/kit/crate.mesh" ) == string::npos );
    SW_EXPECT_TRUE( text.find( lostReference ) != string::npos );

    SW_REQUIRE_TRUE( AssetIndex::move( "game/kit/crate.mesh", "game/kit/props/crate.mesh" ) );
    const ContentBrowserCollection* pKit = collections.findCollection( "Kit", false );
    SW_REQUIRE_NOT_NULL( pKit );
    SW_EXPECT_EQUAL( string( "game/kit/props/crate.mesh" ), pKit->getAssetID( 0 ) );
    SW_EXPECT_EQUAL( lostReference, pKit->getAssetID( 1 ) ); // 빠진 에셋으로 보이고 뺄 수 있다
    SW_EXPECT_TRUE( collections.removeFromCollection( "Kit", false, pKit->getAssetID( 1 ) ) );
    SW_EXPECT_TRUE( collections.removeFromCollection( "Kit", false, "game/kit/props/crate.mesh" ) );
}

/**
 * @brief [ContentBrowserCollectionStoreTest] 다 읽지 못한 파일(모르는 줄)은 덮지 않고, 고친 뒤 다시 읽으면 쓴다. 다른 범위와 없는 파일은 쓴다
 */
SW_TEST_CASE( ContentBrowserCollectionStoreTest, PartlyReadFileIsNotOverwritten )
{
    const AbsolutePath root   = test::TestRunner::makeScratchPath( "CollectionsUnread" );
    const AbsolutePath local  = root.join( "local.txt" );
    const AbsolutePath shared = root.join( "shared.txt" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    constexpr string_view kConflicted = "collection\tKit\ta.mesh\n<<<<<<< HEAD\ncollection\tKit\tb.mesh\n";
    SW_REQUIRE_TRUE( FileUtil::writeFile( shared, kConflicted ).has_value() );

    ContentBrowserCollectionStore collections;
    SW_EXPECT_LOG( "ContentBrowserCollectionStore.NotRead" );
    collections.loadFiles( local, shared );
    SW_EXPECT_TRUE( collections.createCollection( "Mine", false ) );
    SW_EXPECT_TRUE( collections.saveFile( local, false ) );
    SW_EXPECT_LOG( "ContentBrowserCollectionStore.NotOverwritten" );
    SW_EXPECT_FALSE( collections.saveFile( shared, true ) );
    string text;
    SW_EXPECT_TRUE( FileUtil::readTextFile( shared, text ).has_value() && text == kConflicted );

    SW_REQUIRE_TRUE( FileUtil::writeFile( shared, "collection\tKit\ta.mesh\n\n" ).has_value() );
    collections.loadFiles( local, shared );
    SW_EXPECT_TRUE( collections.saveFile( shared, true ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [ContentBrowserCollectionStoreTest] 읽은 뒤 밖에서 바뀐 공유 파일은 바꾼 컬렉션만 얹어 쓰고(밖에서 더한 컬렉션은 남는다), 같은 컬렉션을 밖에서도 고쳤으면 덮지 않고 거절한다
 */
SW_TEST_CASE( ContentBrowserCollectionStoreTest, OutsideChangesAreMergedOrRefused )
{
    const AbsolutePath root   = test::TestRunner::makeScratchPath( "CollectionsOutside" );
    const AbsolutePath local  = root.join( "local.txt" );
    const AbsolutePath shared = root.join( "shared.txt" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( shared, "collection\tKit\t\ncollection\tKit\ta.mesh\n" ).has_value() );

    ContentBrowserCollectionStore collections;
    collections.loadFiles( local, shared );
    SW_REQUIRE_TRUE( FileUtil::writeFile( shared, "collection\tKit\t\ncollection\tKit\ta.mesh\ncollection\tTheirs\t\ncollection\tTheirs\tt.mesh\n" ).has_value() ); // 다른 사람의 커밋
    SW_EXPECT_TRUE( collections.addToCollection( "Kit", true, "c.mesh" ) );
    SW_EXPECT_TRUE( collections.saveFile( shared, true ) );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( shared, text ).has_value() );
    SW_EXPECT_TRUE( text.find( "Theirs\tt.mesh" ) != string::npos ); // 밖에서 더한 컬렉션을 지우지 않았다
    SW_EXPECT_TRUE( text.find( "Kit\tc.mesh" ) != string::npos );
    SW_EXPECT_TRUE( collections.findCollection( "Theirs", true ) != nullptr ); // 메모리도 밖의 판을 받아들였다

    constexpr string_view kTheirKit = "collection\tKit\t\ncollection\tKit\ta.mesh\ncollection\tKit\td.mesh\n";
    SW_REQUIRE_TRUE( FileUtil::writeFile( shared, kTheirKit ).has_value() ); // 같은 컬렉션을 밖에서도 고쳤다
    SW_EXPECT_TRUE( collections.addToCollection( "Kit", true, "e.mesh" ) );
    SW_EXPECT_LOG( "ContentBrowserCollectionStore.ChangedOnDisk" );
    SW_EXPECT_FALSE( collections.saveFile( shared, true ) );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( shared, text ).has_value() );
    SW_EXPECT_TRUE( text == kTheirKit );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

SW_TEST_FILE_END()

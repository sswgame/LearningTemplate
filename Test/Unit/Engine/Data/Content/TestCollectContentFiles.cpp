#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCollectContentFiles )

using namespace sw;

SW_TEST_CASE( CollectContentFilesTest, LeavesTheScratchDomainOut )
{
    const AbsolutePath root          = test::makeScratchPath( "Content" );
    const string_view  scratchDomain = AssetPaths::getDomainName( AssetDomainRole::Scratch );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "game/hub/maps" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( scratchDomain ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "game/hub/maps/a.scene.xml" ), "<Scene/>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( scratchDomain ).join( "left.scene.xml" ), "<broken" ).has_value() );

    vector<AbsolutePath> listFile;
    SW_REQUIRE_TRUE( AssetPaths::collectContentFiles( root, ".xml", listFile ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFile.size() );
    SW_EXPECT_TRUE( StringUtil::endsWith( PathText::normalizeSeparators( listFile[0].str() ), "game/hub/maps/a.scene.xml" ) );
}

SW_TEST_CASE( CollectContentFilesTest, DomainlessFolderListsEveryDomain )
{
    // 도메인 없는 폴더 나열은 검색 순서의 모든 도메인을 합친다 — 팩 나열과 같은 답(예전엔 이긴 도메인 폴더 하나만 나열했다).
    vector<AssetID> listID;
    SW_REQUIRE_TRUE( AssetIO::collectAssets( AssetID{ "materials" }, ".material", listID ) == AssetFolderListing::Listed );
    bool bEngine = false;
    bool bCommon = false;
    for ( const AssetID& id : listID )
    {
        bEngine = bEngine || id.view() == "materials/defaultmaterial.material";
        bCommon = bCommon || id.view() == "materials/blaster_palette.material";
    }
    SW_EXPECT_TRUE( bEngine );
    SW_EXPECT_TRUE( bCommon );
}

SW_TEST_CASE( CollectContentFilesTest, GamePackDomainsAreListedByName )
{
    // 게임 팩 나열 하나 — 이름 순 `game/<팩>`, game/ 이 없으면 빈 목록(실패가 아니다).
    const AbsolutePath root = test::makeScratchPath( "Content" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "game/zeta" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "game/alpha" ) ).has_value() );
    vector<string> listDomain;
    SW_REQUIRE_TRUE( AssetPaths::collectGamePackDomains( root, listDomain ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listDomain.size() );
    SW_EXPECT_EQUAL( string( "game/alpha" ), listDomain[0] );
    SW_EXPECT_EQUAL( string( "game/zeta" ), listDomain[1] );

    vector<string> listNone;
    SW_EXPECT_TRUE( AssetPaths::collectGamePackDomains( root.join( "game/alpha" ), listNone ) );
    SW_EXPECT_TRUE( listNone.empty() );
}

SW_TEST_CASE( CollectContentFilesTest, AssetIDsAreRootRelativeWithSlashes )
{
    // 에셋 id 목록은 루트 상대 · `/` 구분이고, 루트가 없으면 빈 목록이다(실패가 아니다).
    const AbsolutePath root = test::makeScratchPath( "Content" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "game/hub/materials" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "game/hub/materials/a.matgraph" ), "{}" ).has_value() );
    vector<string> listID;
    SW_REQUIRE_TRUE( AssetPaths::collectContentAssetIDs( root, ".matgraph", listID ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listID.size() );
    SW_EXPECT_EQUAL( string( "game/hub/materials/a.matgraph" ), listID[0] );

    vector<string> listNone;
    SW_EXPECT_TRUE( AssetPaths::collectContentAssetIDs( root.join( "missing" ), ".matgraph", listNone ) );
    SW_EXPECT_TRUE( listNone.empty() );
}

SW_TEST_FILE_END()

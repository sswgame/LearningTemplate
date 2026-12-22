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
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "game/maps/hub" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( scratchDomain ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "game/maps/hub/a.scene.xml" ), "<Scene/>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( scratchDomain ).join( "left.scene.xml" ), "<broken" ).has_value() );

    vector<AbsolutePath> listFile;
    SW_REQUIRE_TRUE( AssetPaths::collectContentFiles( root, ".xml", listFile ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFile.size() );
    SW_EXPECT_TRUE( StringUtil::endsWith( PathText::normalizeSeparators( listFile[0].str() ), "game/maps/hub/a.scene.xml" ) );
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
        bEngine = bEngine || id.view() == "materials/default_material.material";
        bCommon = bCommon || id.view() == "materials/blaster_palette.material";
    }
    SW_EXPECT_TRUE( bEngine );
    SW_EXPECT_TRUE( bCommon );
}

SW_TEST_CASE( CollectContentFilesTest, ProjectDomainsAreTheOnesWithAFolder )
{
    // 게임 도메인은 팩 하나다. 폴더가 없는 도메인은 나열에 없다(실패가 아니다).
    const AbsolutePath root = test::makeScratchPath( "Content" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "game/maps/alpha" ) ).has_value() );
    const vector<string> listDomain = AssetPaths::collectProjectDomains( root );
    SW_REQUIRE_EQUAL( size_t( 1 ), listDomain.size() );
    SW_EXPECT_EQUAL( string( "game" ), listDomain[0] );
    SW_EXPECT_TRUE( AssetPaths::collectProjectDomains( root.join( "game/maps" ) ).empty() );
}

// 개발 전용 뿌리(`Content_Dev`)는 콘텐츠 뿌리의 이웃이고 id 는 `dev/…` 다 — 콘텐츠 전체를 훑는 쪽이 이 뿌리를 빠뜨리면 자동화 콘텐츠가 쿠킹 · 검사에서 사라진다.
SW_TEST_CASE( CollectContentFilesTest, DevelopmentRootIsPartOfTheContent )
{
    const AbsolutePath root = test::makeScratchPath( "Content" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root ).has_value() );
    const AbsolutePath devFile = AssetPaths::joinContentPath( root, "dev/maps/a.scene.xml" );
    SW_EXPECT_TRUE( devFile == test::makeScratchPath( "Content_Dev/maps/a.scene.xml" ) );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( devFile.getParent() ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( devFile, "<Scene/>" ).has_value() );

    vector<string> listID;
    SW_REQUIRE_TRUE( AssetPaths::collectContentAssetIDs( root, ".xml", listID ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listID.size() );
    SW_EXPECT_EQUAL( string( "dev/maps/a.scene.xml" ), listID[0] );
}

SW_TEST_CASE( CollectContentFilesTest, AssetIDsAreRootRelativeWithSlashes )
{
    // 에셋 id 목록은 루트 상대 · `/` 구분이고, 루트가 없으면 빈 목록이다(실패가 아니다).
    const AbsolutePath root = test::makeScratchPath( "Content" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "game/materials/hub" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "game/materials/hub/a.matgraph" ), "{}" ).has_value() );
    vector<string> listID;
    SW_REQUIRE_TRUE( AssetPaths::collectContentAssetIDs( root, ".matgraph", listID ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listID.size() );
    SW_EXPECT_EQUAL( string( "game/materials/hub/a.matgraph" ), listID[0] );

    vector<string> listNone;
    SW_EXPECT_TRUE( AssetPaths::collectContentAssetIDs( root.join( "missing" ), ".matgraph", listNone ) );
    SW_EXPECT_TRUE( listNone.empty() );
}

SW_TEST_FILE_END()

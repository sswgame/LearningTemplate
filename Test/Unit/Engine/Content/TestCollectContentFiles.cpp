#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

SW_TEST_CASE( CollectContentFilesTest, LeavesTheScratchDomainOut )
{
    const AbsolutePath root = test::makeScratchPath( "Content" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "game/playground/maps" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( AssetPaths::kScratchDomain ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "game/playground/maps/a.scene.xml" ), "<Scene/>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( AssetPaths::kScratchDomain ).join( "left.scene.xml" ), "<broken" ).has_value() );

    vector<AbsolutePath> listFile;
    SW_REQUIRE_TRUE( AssetPaths::collectContentFiles( root, ".xml", listFile ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFile.size() );
    SW_EXPECT_TRUE( StringUtil::endsWith( PathText::normalizeSeparators( listFile[0].str() ), "game/playground/maps/a.scene.xml" ) );
}

/**
 * @brief [CollectContentFilesTest] 결함: 쿠커 · 상속 자식 찾기가 콘텐츠 루트만 훑어 파생 뿌리의 임포트 산출물(모델 머티리얼 · 프리팹)을 굽지 · 찾지 않았다
 *        — 콘텐츠와 파생 뿌리를 함께 모으고 원본 뿌리는 뺀다. 산출물의 id 는 `imported/…` 다
 */
SW_TEST_CASE( CollectContentFilesTest, AuthoredAndDerivedRootsAreListedButNotTheSourceRoot )
{
    const AbsolutePath root = test::makeScratchPath( "Content" );
    vector<AbsolutePath> listSiblingRoot;
    AssetPaths::collectSiblingRoots( root, listSiblingRoot ); // 원본 · 파생 뿌리(뿌리 표 차례)
    SW_REQUIRE_EQUAL( size_t( 2 ), listSiblingRoot.size() );
    for ( const AbsolutePath& folder : { root.join( "common/materials" ), listSiblingRoot[0].join( "common/models" ), listSiblingRoot[1].join( "common/models/rock" ) } )
    {
        SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    }
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "common/materials/a.material" ), "<Material/>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( listSiblingRoot[0].join( "common/models/raw.material" ), "<Material/>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( listSiblingRoot[1].join( "common/models/rock/stone.material" ), "<Material/>" ).has_value() );

    vector<AbsolutePath> listFile;
    SW_REQUIRE_TRUE( AssetPaths::collectAuthoredAndDerivedFiles( root, ".material", listFile ) );
    vector<string> listID;
    for ( const AbsolutePath& file : listFile )
    {
        listID.push_back( AssetPaths::normalizeAssetID( AssetPaths::toContentAssetID( root, file.str() ) ) );
    }
    VectorUtil::sort( listID );
    SW_REQUIRE_EQUAL( size_t( 2 ), listID.size() );
    SW_EXPECT_EQUAL( string( "common/materials/a.material" ), listID[0] );
    SW_EXPECT_EQUAL( string( "imported/common/models/rock/stone.material" ), listID[1] );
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

#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCollectContentFiles )

using namespace sw;

/** @brief [CollectContentFilesTest] 콘텐츠 훑기는 배포 · 개발 전용 폴더만 본다 — 임포트 원본(`raw`) · 작업 도메인 · 종류 폴더 밖의 파일은 들지 않는다 */
SW_TEST_CASE( CollectContentFilesTest, ListsOnlyAuthoredAndDevelopmentFolders )
{
    const AbsolutePath root          = test::TestRunner::makeScratchPath( "Content" );
    const string_view  scratchDomain = AssetPaths::getDomainName( AssetDomainRole::Scratch );
    for ( const string_view path : { "game/hub/resource/maps/hub/a.scene.xml", "game/hub/dlc/winter/resource/maps/b.scene.xml", "engine/dev/maps/c.scene.xml",
                                     "engine/raw/maps/source.scene.xml", "engine/maps/typeless.scene.xml" } )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( path ), "<Scene/>" ).has_value() );
    }
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( scratchDomain ).join( "left.scene.xml" ), "<broken" ).has_value() );

    vector<string> listID;
    SW_REQUIRE_TRUE( AssetPaths::collectContentAssetIDs( root, ".xml", listID ) );
    SW_EXPECT_TRUE( ( listID == vector<string>{ "game/maps/hub/a.scene.xml", "dev/engine/maps/c.scene.xml", "dlc/winter/maps/b.scene.xml" } ) );
}

SW_TEST_CASE( CollectContentFilesTest, DomainlessFolderListsEveryDomain )
{
    // 도메인 없는 폴더 나열은 검색 순서의 모든 도메인을 합친다 — 팩 나열과 같은 답(예전엔 이긴 도메인 폴더 하나만 나열했다).
    vector<AssetID> listID;
    SW_REQUIRE_TRUE( AssetIO::collectAssets( AssetID{ "materials/gimmick" }, ".material", listID ) == ReadResult::Read );
    bool bEngine = false;
    bool bCommon = false;
    for ( const AssetID& id : listID )
    {
        bEngine = bEngine || id.view() == "materials/gimmick/gimmick_surface.material";
        bCommon = bCommon || id.view() == "materials/gimmick/conveyor_belt.material";
    }
    SW_EXPECT_TRUE( bEngine );
    SW_EXPECT_TRUE( bCommon );
}

SW_TEST_CASE( CollectContentFilesTest, ProjectDomainsAreTheOnesWithAFolder )
{
    // 공용 팩(engine · common · editor) 밖의 도메인만이고, 폴더가 없는 도메인은 나열에 없다(실패가 아니다).
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Content" );
    for ( const string_view folder : { "game/hub/resource/maps/alpha", "game/hub/dlc/winter/dev/maps", "engine/resource/maps", "engine/dev/maps", "game/other/resource/maps" } )
    {
        SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( folder ) ).has_value() );
    }
    SW_EXPECT_TRUE( ( AssetPaths::collectProjectDomains( root ) == vector<string>{ "game", "dev/engine", "dev/dlc/winter" } ) ); // 고르지 않은 게임(other)은 없다
    SW_EXPECT_TRUE( AssetPaths::collectProjectDomains( root.join( "game/hub" ) ).empty() );
}

/** @brief [CollectContentFilesTest] DLC 의 배포 · 개발 전용 · 원본 id 는 같은 DLC 를 답하고, 이름이 없거나 DLC 가 아니면 빈 글이다 */
SW_TEST_CASE( CollectContentFilesTest, DLCDomainCoversItsDevelopmentAndSourceIDs )
{
    for ( const string_view assetID : { "dlc/winter", "DLC/Winter/maps/a.xml", "dev/dlc/winter/maps/a.xml", "raw/dlc/winter/a.png" } )
    {
        SW_EXPECT_EQUAL( string( "dlc/winter" ), AssetPaths::findDLCDomain( assetID ) );
    }
    for ( const string_view assetID : { "", "dlc", "dev/dlc", "game/dlc/a.xml", "dev/game/a.xml", "maps/a.xml" } )
    {
        SW_EXPECT_TRUE( AssetPaths::findDLCDomain( assetID ).empty() );
    }
}

/** @brief [CollectContentFilesTest] 파는 DLC 팩은 도메인 `dlc/<이름>` 자신뿐이다(대소문자 · 끝 `/` 무시) — 그 개발 전용 · 원본 도메인, 팩 안의 에셋, 도메인 없는 패치 팩은 아니다 */
SW_TEST_CASE( CollectContentFilesTest, OnlyTheDLCDomainItselfIsADLCPack )
{
    for ( const string_view packRoot : { "dlc/winter", "DLC/Winter", "dlc/winter/" } )
    {
        SW_EXPECT_TRUE( AssetPaths::isDLCPack( packRoot ) );
    }
    for ( const string_view packRoot : { "", "dlc", "dev/dlc/winter", "raw/dlc/winter", "dlc/winter/maps/a.xml", "game", "engine" } )
    {
        SW_EXPECT_FALSE( AssetPaths::isDLCPack( packRoot ) );
    }
}

/** @brief [CollectContentFilesTest] 에셋 id 와 디스크 자리는 종류 · 도메인마다 서로 되돌아오고, 도메인이 빠졌거나 종류 폴더 밖이면 짝이 없다 */
SW_TEST_CASE( CollectContentFilesTest, AssetIDAndDiskPlaceRoundTrip )
{
    struct Place
    {
        const utf8* _pAssetID;
        const utf8* _pRelative; ///< 콘텐츠 뿌리 기준
    };
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Content" );
    const Place        arrPlace[]{
        {        "engine/maps/a.xml",              "engine/resource/maps/a.xml"},
        {    "dev/engine/maps/a.xml",                   "engine/dev/maps/a.xml"},
        {    "raw/common/maps/a.xml",                   "common/raw/maps/a.xml"},
        {"raw/dev/editor/maps/a.xml",               "editor/raw/dev/maps/a.xml"},
        {          "game/maps/a.xml",            "game/hub/resource/maps/a.xml"},
        {      "raw/game/maps/a.xml",                 "game/hub/raw/maps/a.xml"},
        {    "dlc/winter/maps/a.xml", "game/hub/dlc/winter/resource/maps/a.xml"},
        {"dev/dlc/winter/maps/a.xml",      "game/hub/dlc/winter/dev/maps/a.xml"},
    };
    for ( const Place& place : arrPlace )
    {
        const AbsolutePath diskPath = AssetPaths::joinContentPath( root, place._pAssetID );
        SW_EXPECT_TRUE_MSG( diskPath == root.join( place._pRelative ), place._pAssetID );
        SW_EXPECT_EQUAL( string( place._pAssetID ), AssetPaths::toContentAssetID( root, diskPath.str() ) );
        const optional<AbsolutePath> found = AssetPaths::findContentRoot( diskPath, place._pAssetID );
        SW_EXPECT_TRUE_MSG( found.has_value() && *found == root, place._pAssetID );
    }
    for ( const string_view assetID : { "maps/a.xml", "dev/maps/a.xml", "raw/maps/a.xml", "dev", "raw", "dlc" } )
    {
        SW_EXPECT_TRUE( AssetPaths::joinContentPath( root, assetID ).empty() );
    }
    for ( const string_view relative : { "engine/maps/a.xml", "game/other/resource/maps/a.xml", "game/hub/maps/a.xml", "game/hub/dlc/winter/maps/a.xml" } )
    {
        SW_EXPECT_TRUE( AssetPaths::toContentAssetID( root, root.join( relative ).str() ).empty() );
    }
}

SW_TEST_CASE( CollectContentFilesTest, AssetIDsAreRootRelativeWithSlashes )
{
    // 에셋 id 목록은 루트 상대 · `/` 구분이고, 루트가 없으면 빈 목록이다(실패가 아니다).
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Content" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( AssetPaths::joinContentPath( root, "game/materials/hub/a.materialgraph" ), "{}" ).has_value() );
    vector<string> listID;
    SW_REQUIRE_TRUE( AssetPaths::collectContentAssetIDs( root, ".materialgraph", listID ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listID.size() );
    SW_EXPECT_EQUAL( string( "game/materials/hub/a.materialgraph" ), listID[0] );

    vector<string> listNone;
    SW_EXPECT_TRUE( AssetPaths::collectContentAssetIDs( root.join( "missing" ), ".materialgraph", listNone ) );
    SW_EXPECT_TRUE( listNone.empty() );
}

SW_TEST_FILE_END()

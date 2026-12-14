#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Cook/VertexAnimationCookList.h"

#include "Engine/Content/AssetCookPath.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Localization/LocalizationProject.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCollectFilesToCook )

using namespace sw;

SW_TEST_CASE( CollectFilesToCookTest, LeavesInactiveGamePacksOutForEveryCooker )
{
    // 다섯 쿠커(씬 · 내비 · VAT · 프리팹 · 로컬라이제이션)가 모두 이 훑기로 소스를 받는다. 쿠커마다의 접미사로 불러 다른 게임 팩의 파일이 빠지는지 본다.
    const AbsolutePath root        = test::makeScratchPath( "Content" );
    const string_view  arrSuffix[] = { ".scene.xml", VertexAnimationCookList::kExtension, ".prefab.xml", ".prefab.json", LocalizationProject::kExtension };
    for ( const string_view pack : { string_view( "game/active" ), string_view( "game/minigame" ), string_view( "game/other" ), string_view( "common" ) } )
    {
        SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( pack ) ).has_value() );
        for ( const string_view suffix : arrSuffix )
        {
            string name{ "a" };
            name.append( suffix.data(), suffix.size() );
            SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( pack ).join( name ), "<x/>" ).has_value() );
        }
    }

    const auto expectCookerSources = [&root]( const vector<string_view>& listSuffix )
    {
        vector<CookSourceFile> listSource;
        // 활성 게임이 싣는 팩(게임 팩 + 의존 팩)이 목록으로 온다.
        SW_REQUIRE_TRUE( AssetCookPath::collectFilesToCook( root, vector<string>{ "game/active/", "game/minigame" }, listSuffix, listSource ) );
        SW_EXPECT_EQUAL( listSuffix.size() * 3, listSource.size() ); // 활성 게임의 두 팩과 common 의 것만
        for ( const CookSourceFile& source : listSource )
        {
            SW_EXPECT_TRUE_MSG( StringUtil::startsWith( source.getAssetID(), "game/other/" ) == false, source.getAssetID().c_str() );
        }
        // 활성 게임이 없으면(빈 목록) 모든 게임 팩을 굽는다.
        SW_REQUIRE_TRUE( AssetCookPath::collectFilesToCook( root, vector<string>{}, listSuffix, listSource ) );
        SW_EXPECT_EQUAL( listSuffix.size() * 4, listSource.size() );
    };
    expectCookerSources( { ".scene.xml" } ); // 씬 · 내비
    expectCookerSources( { VertexAnimationCookList::kExtension } );
    expectCookerSources( { ".prefab.xml", ".prefab.json" } );
    expectCookerSources( { LocalizationProject::kExtension } );
}

SW_TEST_CASE( CollectFilesToCookTest, AssetIDMatchesPackCookerID )
{
    // 쿠커 훑기와 팩 쿠커(`CookJob::collectFiles` 목록 + 도메인)는 목록을 다르게 얻는다. 같은 파일이면 id 는 같아야 쿠킹본과 팩 항목이 서로를 찾는다.
    const AbsolutePath root = test::makeScratchPath( "Content" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "game/active/maps" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "game/active/maps/a.scene.xml" ), "<x/>" ).has_value() );

    vector<CookSourceFile> listSource;
    SW_REQUIRE_TRUE( AssetCookPath::collectFilesToCook( root, vector<string>{ "game/active" }, { ".scene.xml" }, listSource ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSource.size() );
    SW_EXPECT_EQUAL( AssetPaths::makeAssetID( "game/active/", "maps\\a.scene.xml" ), listSource[0].getAssetID() );
    SW_EXPECT_EQUAL( string( "game/active/maps/a.scene.xml" ), listSource[0].getAssetID() );
}

SW_TEST_FILE_END()

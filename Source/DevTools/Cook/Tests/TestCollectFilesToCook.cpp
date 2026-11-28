#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Animation/Scene/VertexAnimationCookList.h"
#include "Engine/Asset/AssetCookPath.h"
#include "Engine/Localization/LocalizationProject.h"

using namespace sw;

SW_TEST_CASE( CollectFilesToCookTest, LeavesInactiveGamePacksOutForEveryCooker )
{
    // 다섯 쿠커(씬 · 내비 · VAT · 프리팹 · 로컬라이제이션)가 모두 이 훑기로 소스를 받는다. 쿠커마다의 접미사로 불러 다른 게임 팩의 파일이 빠지는지 본다.
    const AbsolutePath root        = test::makeScratchPath( "Content" );
    const string_view  arrSuffix[] = { ".scene.xml", VertexAnimationCookList::kExtension, ".prefab.xml", ".prefab.json", LocalizationProject::kExtension };
    for ( const string_view pack : { string_view( "game/active" ), string_view( "game/other" ), string_view( "common" ) } )
    {
        SW_REQUIRE_TRUE( FileUtil::ensureDirectoryExists( root.join( pack ) ).has_value() );
        for ( const string_view suffix : arrSuffix )
        {
            string name{ "a" };
            name.append( suffix.data(), suffix.size() );
            SW_REQUIRE_TRUE( FileUtil::writeTextFile( root.join( pack ).join( name ), "<x/>" ).has_value() );
        }
    }

    const auto expectCookerSources = [&root]( std::initializer_list<string_view> listSuffix )
    {
        vector<CookSourceFile> listSource;
        SW_REQUIRE_TRUE( AssetCookPath::collectFilesToCook( root, "game/active/", listSuffix, listSource ) );
        SW_EXPECT_EQUAL( listSuffix.size() * 2, listSource.size() ); // 활성 팩과 common 의 것만
        for ( const CookSourceFile& source : listSource )
        {
            SW_EXPECT_TRUE_MSG( StringUtil::startsWith( source.getAssetID(), "game/other/" ) == false, source.getAssetID().c_str() );
        }
        // 활성 게임이 비면 모든 게임 팩을 굽는다.
        SW_REQUIRE_TRUE( AssetCookPath::collectFilesToCook( root, "", listSuffix, listSource ) );
        SW_EXPECT_EQUAL( listSuffix.size() * 3, listSource.size() );
    };
    expectCookerSources( { ".scene.xml" } ); // 씬 · 내비
    expectCookerSources( { VertexAnimationCookList::kExtension } );
    expectCookerSources( { ".prefab.xml", ".prefab.json" } );
    expectCookerSources( { LocalizationProject::kExtension } );
}

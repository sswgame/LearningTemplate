#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Cook/CookSourceRules.h"
#include "Dev/Tools/Cook/VertexAnimationCookList.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Text/Localization/LocalizationProject.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCollectFilesToCook )

using namespace sw;

SW_TEST_CASE( CollectFilesToCookTest, EveryCookerSeesEveryDomain )
{
    // 다섯 쿠커(씬 · 내비 · VAT · 프리팹 · 로컬라이제이션)가 모두 이 훑기로 소스를 받는다. 쿠커마다의 접미사로 불러 도메인마다 하나씩 나오고 다른 접미사가 섞이지 않는지 본다.
    const AbsolutePath root        = test::TestRunner::makeScratchPath( "Content" );
    const string_view  arrSuffix[] = { ".scene.xml", VertexAnimationCookList::kExtension, ".prefab.xml", LocalizationProject::kExtension };
    for ( const string_view domain : { string_view( "engine" ), string_view( "common" ), string_view( "game" ), string_view( "dev/engine" ) } )
    {
        const AbsolutePath folder = AssetPaths::joinContentPath( root, domain );
        SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
        for ( const string_view suffix : arrSuffix )
        {
            string name{ "a" };
            name.append( suffix.data(), suffix.size() );
            SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( name ), "<x/>" ).has_value() );
        }
    }
    for ( const string_view suffix : arrSuffix )
    {
        vector<CookSourceFile> listSource;
        SW_REQUIRE_TRUE( CookSourceRules::collectFilesToCook( root, { suffix }, listSource ) );
        SW_EXPECT_EQUAL( size_t{ 4 }, listSource.size() );
    }
}

SW_TEST_CASE( CollectFilesToCookTest, AssetIDMatchesPackCookerID )
{
    // 쿠커 훑기와 팩 쿠커(`CookJob::collectFiles` 목록 + 도메인)는 목록을 다르게 얻는다. 같은 파일이면 id 는 같아야 쿠킹본과 팩 항목이 서로를 찾는다.
    const AbsolutePath root = test::TestRunner::makeScratchPath( "Content" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( AssetPaths::joinContentPath( root, "game/maps/hub/a.scene.xml" ), "<x/>" ).has_value() );

    vector<CookSourceFile> listSource;
    SW_REQUIRE_TRUE( CookSourceRules::collectFilesToCook( root, { ".scene.xml" }, listSource ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listSource.size() );
    SW_EXPECT_EQUAL( AssetPaths::makeAssetID( "game/", "maps\\hub\\a.scene.xml" ), listSource[0].getAssetID() );
    SW_EXPECT_EQUAL( string( "game/maps/hub/a.scene.xml" ), listSource[0].getAssetID() );
}

/** @brief [CollectFilesToCookTest] 대상 플랫폼의 전용 파일이 있는 소스는 같은 id 로 그 파일을 읽고, 다른 플랫폼의 것은 보지 않는다 */
SW_TEST_CASE( CollectFilesToCookTest, PlatformFileIsReadInPlaceOfItsBase )
{
    const AbsolutePath root           = test::TestRunner::makeScratchPath( "Content" );
    const string&      targetPlatform = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getTargetPlatform();
    const AbsolutePath platformRoot   = root.join( "engine/platform" );
    const AbsolutePath covered        = platformRoot.join( targetPlatform ).join( "resource/a.scene.xml" );
    for ( const AbsolutePath& path : { root.join( "engine/resource/a.scene.xml" ), root.join( "engine/resource/b.scene.xml" ), covered, platformRoot.join( "otherplatform/resource/b.scene.xml" ) } )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<x/>" ).has_value() );
    }

    vector<CookSourceFile> listSource;
    SW_REQUIRE_TRUE( CookSourceRules::collectFilesToCook( root, { ".scene.xml" }, listSource ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listSource.size() );
    SW_EXPECT_EQUAL( string( "engine/a.scene.xml" ), listSource[0].getAssetID() );
    SW_EXPECT_TRUE( listSource[0].getPath().isSamePath( covered ) );
    SW_EXPECT_EQUAL( string( "engine/b.scene.xml" ), listSource[1].getAssetID() );
    SW_EXPECT_TRUE( listSource[1].getPath().isSamePath( root.join( "engine/resource/b.scene.xml" ) ) );
}

SW_TEST_FILE_END()

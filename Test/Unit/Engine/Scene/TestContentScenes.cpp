#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Scene/SceneDocument.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestContentScenes )

using namespace sw;

// 엔진과 활성 게임의 씬 파일(하위 폴더 포함)이 모두 지금 형식으로 읽힌다 — 시나리오가 여는 씬은 시나리오를 돌려야 깨진 줄 알았다(옛 <WorldSettings> 가 남은 씬 다섯).
// 게임 팩은 모두 활성 게임(허브 팩이 `<Depends>` 로 싣는다)의 것이라 팩마다 본다 — 이름으로 지은 `game/<게임>` 폴더 하나는 팩을 나눈 뒤 없는 자리였다(ScenarioFilesTest 와 같은 범위).
SW_TEST_CASE( ContentScenesTest, EngineAndActiveGameScenesLoad )
{
    const AbsolutePath& contentRoot = engine::getSubsystem<AssetPaths>().getRootFolderPath();
    vector<string>      listDomain{ "engine" };
    SW_REQUIRE_TRUE( AssetPaths::collectGamePackDomains( contentRoot, listDomain ) );
    vector<AbsolutePath> listFolder;
    for ( const string& domain : listDomain )
    {
        listFolder.push_back( AssetPaths::joinContentPath( contentRoot, domain ) );
    }
    uint32 sceneCount = 0;
    for ( const AbsolutePath& folder : listFolder )
    {
        vector<AbsolutePath> listPath;
        SW_EXPECT_TRUE( FileUtil::collectFiles( folder, ".scene.xml", listPath, ScanDepth::Recursive ) );
        for ( const AbsolutePath& path : listPath )
        {
            SceneDocument                            document;
            const bool                               bLoaded = document.loadFromDiskFile( path );
            StringBuilder<constant::buffer::kMax512> failure;
            if ( bLoaded == false )
                failure.appendFormat( "%#: could not be loaded (see the log)", path.str() );
            SW_EXPECT_EQUAL( string(), string( failure.view() ) );
            ++sceneCount;
        }
    }
    SW_EXPECT_TRUE( sceneCount > 0 );
}

SW_TEST_FILE_END()

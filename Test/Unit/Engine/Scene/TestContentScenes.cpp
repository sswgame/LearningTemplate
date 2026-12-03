#include "pch.h"
#include "Core/String/fixed_string.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/GameSelection.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Scene/SceneDocument.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

// 엔진과 활성 게임의 씬 파일(하위 폴더 포함)이 모두 지금 형식으로 읽힌다 — 시나리오가 여는 씬은 시나리오를 돌려야 깨진 줄 알았다(옛 <WorldSettings> 가 남은 씬 다섯).
// 다른 게임의 씬은 그 게임의 키트 컴포넌트를 쓰므로 그 게임이 활성일 때 본다(ScenarioFilesTest 와 같은 범위).
SW_TEST_CASE( ContentScenesTest, EngineAndActiveGameScenesLoad )
{
    const AbsolutePath&                     contentRoot = engine::getSubsystem<AssetPaths>().getRootFolderPath();
    fixed_string<constant::buffer::kMax256> gameFolder;
    formatstring( gameFolder.data(), gameFolder.capacity(), "game/%#", StringUtil::toLower( GameSelection::getName().c_str() ) );
    const AbsolutePath listFolder[] = { contentRoot.join( "engine" ), contentRoot.join( gameFolder ) };
    uint32             sceneCount   = 0;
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

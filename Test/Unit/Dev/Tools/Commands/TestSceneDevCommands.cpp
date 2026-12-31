// SceneDevCommandsTest — `scene.open` · `prefab.spawn` 이 에디터 없이도 등록돼 있고, 없는 에셋과 콘텐츠 밖의 파일을 거절한다(nogpu).
#include "pch.h"

#include "Core/File/ProcessRoots.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSceneDevCommands )

using namespace sw;

/** @brief [SceneDevCommandsTest] 두 명령은 DevTools 에 등록돼 게임 실행 파일에서도 찾히고, 에셋이 아닌 인자를 실패로 답한다 */
SW_TEST_CASE( SceneDevCommandsTest, OpenAndSpawnRefuseWhatIsNotAnAsset )
{
    const string outsidePath = ProcessRoots::get()._project.join( "CMakeLists.txt" ).str();
    for ( const utf8* const pName : { "scene.open", "prefab.spawn" } )
    {
        const DevCommandRegistration* const pCommand = engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().findCommand( pName );
        SW_REQUIRE_NOT_NULL( pCommand );
        SW_EXPECT_FALSE( DevCommandRegistrySubsystem::runTokens( *pCommand, { pName, "game/no_such_asset.xml" } ).has_value() );
        SW_EXPECT_FALSE( DevCommandRegistrySubsystem::runTokens( *pCommand, { pName, outsidePath } ).has_value() );
        SW_EXPECT_FALSE( DevCommandRegistrySubsystem::runTokens( *pCommand, { pName } ).has_value() );
    }
}

SW_TEST_FILE_END()

// StaticGameModuleLoaderTest — 정적 링크 적재기의 기동 답(nogpu): 게임 표를 받지 못하면 기동이 실패로 끝난다(배포 호스트가 게임 없이 서지 않는다).
#include "pch.h"

#include "Core/Base/BuildConfig.h"

#include "Host/ModuleManager/GameHostLoop.h"
#include "Host/ModuleManager/StaticGameModuleLoader.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Host/ModuleManager/ScopedHostLoopState.h"

SW_TEST_FILE_BEGIN( TestStaticGameModuleLoader )

using namespace sw;

/** @brief [StaticGameModuleLoaderTest] 표를 받지 못한 기동은 false 다 — 예전에는 늘 true 라 배포 호스트가 게임 인스턴스 없이 메인 루프에 들었다 */
SW_TEST_CASE( StaticGameModuleLoaderTest, StartFailsWithoutGameInstance )
{
    if constexpr ( build::kStaticModules )
    {
        SW_TEST_SKIP( "a static-module build links the real game table - the failing bind exists only with dynamic modules" );
    }
    else
    {
        SW_EXPECT_LOG( "StaticGameModuleLoader.LinkedGameAPIMissing" );
        SW_EXPECT_LOG( "StaticGameModuleLoader.GameNotStarted" );
        const test::ScopedHostLoopState restore;
        unique_ptr<GameHostLoop>        pLoop = GameHostLoop::makeStatic(); // `initialize` 를 부르지 않는다 — 루프가 씬 매니저의 비동기 로드를 멈추지 않게
        StaticGameModuleLoader          loader{ *pLoop };
        SW_EXPECT_FALSE( loader.startGameInstance() );
    }
}

SW_TEST_FILE_END()

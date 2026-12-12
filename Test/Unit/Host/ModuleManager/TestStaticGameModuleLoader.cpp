// StaticGameModuleLoaderTest — 정적 링크 적재기의 기동 답(nogpu): 게임 표를 받지 못하면 기동이 실패로 끝난다(배포 호스트가 게임 없이 서지 않는다).
#include "pch.h"

#include "Core/Base/BuildConfig.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Host/ModuleManager/GameHostLoop.h"
#include "Host/ModuleManager/StaticGameModuleLoader.h"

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
        {
            unique_ptr<GameHostLoop> pLoop = GameHostLoop::makeStatic(); // `initialize` 를 부르지 않는다 — 하네스의 씬 매니저를 루프에 물리지 않는다
            StaticGameModuleLoader   loader{ *pLoop };
            SW_EXPECT_FALSE( loader.startGameInstance() );
        }
        // 루프 소멸의 종료 내리기는 리로드용 씬 저장 막기를 건다 — 하네스의 씬 매니저에 남기지 않는다.
        if ( engine::isEveryEngineSubsystemBound() )
            engine::getSubsystem<SceneSubsystem>().setSaveBlockReason( {} );
    }
}

// StaticGameModuleLoaderTest — 정적 링크 적재기의 기동 답(nogpu): 게임 표를 받지 못하면 기동이 실패로 끝난다(배포 호스트가 게임 없이 서지 않는다).
#include "pch.h"

#include "Core/Base/BuildConfig.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Host/ModuleManager/GameHostLoop.h"
#include "Host/ModuleManager/StaticGameModuleLoader.h"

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
        // 루프 소멸의 종료 내리기는 하네스의 씬 매니저에 월드 멈춤 · 리로드용 저장 막기를 건다 — 바뀐 것만 되돌린다.
        SceneSubsystem* const pScenes       = engine::isEveryEngineSubsystemBound() ? engine::findSubsystem<SceneSubsystem>() : nullptr;
        const bool            bWasPlaying   = pScenes != nullptr && pScenes->isWorldPlaying();
        const bool            bWasSaveBlock = pScenes != nullptr && pScenes->isSaveBlocked();
        {
            unique_ptr<GameHostLoop> pLoop = GameHostLoop::makeStatic(); // `initialize` 를 부르지 않는다 — 루프가 씬 매니저의 비동기 로드를 멈추지 않게
            StaticGameModuleLoader   loader{ *pLoop };
            SW_EXPECT_FALSE( loader.startGameInstance() );
        }
        if ( bWasPlaying && pScenes->isWorldPlaying() == false ) // bWasPlaying 이 참이면 pScenes 는 널이 아니다
            pScenes->setScenePlaying( true );
        if ( pScenes != nullptr && bWasSaveBlock == false )
            pScenes->setSaveBlockReason( {} );
    }
}

SW_TEST_FILE_END()

// RendererSubsystemsWithoutRHITest: RHI 장치가 서지 않았을 때(헤드리스 · 장치 생성 실패) 장치를 쓰는 렌더러 서브시스템은 오류로 멈춘다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"
#include "Engine/Rendering/Renderer/RenderThreadSubsystem.h"
#include "Engine/Rendering/Renderer/SceneRHISubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRendererSubsystemsWithoutRHI )

using namespace sw;

/**
 * @brief [RendererSubsystemsWithoutRHITest] 시작하지 않은 RHI(`findRHI` 가 nullptr)로 씬 장치 연결 · 렌더 스레드를 세우면 Failed 를 돌려준다
 * @details 변이: `findRHI()->getDevice()` 를 검사 없이 부르면 여기서 널 역참조로 죽는다. 실패한 렌더 스레드 단계는 종료도 견딘다.
 */
SW_TEST_CASE( RendererSubsystemsWithoutRHITest, InitializeFailsWithoutReadyRHI )
{
    const RHISubsystem rhiSubsystem;
    SW_REQUIRE_TRUE( rhiSubsystem.findRHI() == nullptr );

    SW_EXPECT_LOG( "SceneRHI.NoRHIDevice" );
    SceneRHISubsystem sceneRHI{ rhiSubsystem };
    SW_EXPECT_TRUE( sceneRHI.initializeSubsystem() == SubsystemInitResult::Failed );

    SW_EXPECT_LOG( "RenderThread.NoRHIDevice" );
    const FrameRendererSubsystem frameRendererSubsystem{ make_unique<FrameRenderer>(), rhiSubsystem };
    RenderThreadSubsystem        renderThread{ rhiSubsystem, frameRendererSubsystem };
    SW_EXPECT_TRUE( renderThread.initializeSubsystem() == SubsystemInitResult::Failed );
    SW_EXPECT_FALSE( renderThread.getRenderThread().isAttached() );
    renderThread.shutdownSubsystem();
}

SW_TEST_FILE_END()

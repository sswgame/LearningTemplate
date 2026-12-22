// FrameRendererSubsystemWithoutRHITest: RHI 장치가 서지 않았을 때(헤드리스 · 장치 생성 실패) 렌더러 서브시스템은 오류로 멈춘다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestFrameRendererSubsystemWithoutRHI )

using namespace sw;

/**
 * @brief [FrameRendererSubsystemWithoutRHITest] 시작하지 않은 RHI(`findRHI` 가 nullptr)로 렌더러를 세우면 Failed 를 돌려준다
 * @details 변이: `findRHI()->getDevice()` 를 검사 없이 부르면 여기서 널 역참조로 죽는다.
 */
SW_TEST_CASE( FrameRendererSubsystemWithoutRHITest, InitializeFailsWithoutReadyRHI )
{
    const RHISubsystem rhiSubsystem;
    SW_REQUIRE_TRUE( rhiSubsystem.findRHI() == nullptr );

    SW_EXPECT_LOG( "FrameRenderer.NoRHIDevice" );
    FrameRendererSubsystem frameRendererSubsystem{ make_unique<FrameRenderer>(), rhiSubsystem };
    SW_EXPECT_TRUE( frameRendererSubsystem.initializeSubsystem() == SubsystemInitResult::Failed );
}

SW_TEST_FILE_END()

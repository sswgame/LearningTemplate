#include "pch.h"

#include "Engine/System/Config/OcclusionCullingSettings.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ScopedFakeShaderBytecode.h"
#include "Unit/Engine/Rendering/Renderer/Pipeline/RenderPipelineTestUtil.h"

SW_TEST_FILE_BEGIN( TestOffscreenSceneRenderers )

using namespace sw;

/**
 * @brief [OffscreenSceneRenderersTest] 화면 밖 렌더러는 세울 때 화면 크기의 풀을 잡지 않는다 — 크기는 첫 패킷이 정한다
 * @details 변이: `rebuildPipeline` 이 화면 밖 렌더러에도 `ensureTransientResources` 를 부르면 풀 너비가 화면 너비라 진다(그 크기의 노출 기록은 첫 패킷이 버린다).
 */
SW_TEST_CASE( OffscreenSceneRenderersTest, SetupDoesNotSizeThePoolToTheScreen )
{
    test::FakeRHIDevice device;
    RHICapabilities     startup  = device.getCapabilities();
    startup._bGeometryStage      = SW_TRUE; // 표의 선택 스테이지 패스가 앞단에서 거절되지 않게(그리지 않는 장치다)
    startup._bTessellationStages = SW_TRUE;
    device.bindResourceFront( RHIBackend::Vulkan, startup );

    const shared_ptr<RenderPipelineAsset> pPipeline = make_shared<RenderPipelineAsset>();
    SW_REQUIRE_TRUE( test::RenderPipelineTestUtil::loadMeshState( *pPipeline, test::RenderPipelineTestUtil::kOpaqueState ) );
    RenderPipelineRequest request{};
    request._path  = "test/minimalpipeline.xml";
    request._asset = pPipeline;

    const test::ScopedFakeShaderBytecode shaders; // 렌더러보다 먼저 선다 — 렌더러가 먼저 내려가며 PSO 를 놓는다
    FrameRenderer                       mainRenderer;
    SW_REQUIRE_TRUE( mainRenderer.initialize( &device, nullptr, RenderFrameSettings{}, request, OcclusionCullingSettings{} ) );
    FrameRenderer offscreenRenderer; // 주 렌더러의 PSO 저장소를 빌리므로 먼저 내려간다
    SW_REQUIRE_TRUE( offscreenRenderer.initializeOffscreen( &device, mainRenderer, RenderPipelineRequest{} ) );

    SW_EXPECT_NOT_EQUAL( mainRenderer.getWatchValues()._viewPoolWidth.load(), 0u );
    SW_EXPECT_EQUAL( offscreenRenderer.getWatchValues()._viewPoolWidth.load(), 0u );
}

/** @brief [OffscreenSceneRenderersTest] 함께 열린 미리보기 둘은 프레임마다 한 걸음만 나아가고, 이미 그리는 렌더러는 걸음을 쓰지 않는다 */
SW_TEST_CASE( OffscreenSceneRenderersTest, NewPreviewsStartOneStepPerFrame )
{
    using Stage = OffscreenSceneRenderers::StartStage;

    Stage  first      = Stage::NotCreated;
    Stage  second     = Stage::NotCreated;
    uint32 frameCount = 0;
    while ( second != Stage::Running && frameCount < 16u )
    {
        const Stage firstBefore  = first;
        const Stage secondBefore = second;
        uint32      stepCount    = 1;
        first                    = OffscreenSceneRenderers::advanceStart( first, stepCount );
        second                   = OffscreenSceneRenderers::advanceStart( second, stepCount );
        SW_EXPECT_EQUAL( stepCount, 0u );
        SW_EXPECT_TRUE( ( first != firstBefore ) != ( second != secondBefore ) ); // 한 프레임에 하나만
        ++frameCount;
    }
    SW_EXPECT_TRUE( first == Stage::Running );
    SW_EXPECT_EQUAL( frameCount, 8u ); // 세우기 · 업로드 · 첨부 · 그리기 × 둘
}

/** @brief [OffscreenSceneRenderersTest] 상한이 없으면(결정적 실행) 새 렌더러를 만든 프레임에 바로 그린다 */
SW_TEST_CASE( OffscreenSceneRenderersTest, UnlimitedStartDrawsAtOnce )
{
    using Stage = OffscreenSceneRenderers::StartStage;

    uint32 stepCount = UINT32_MAX;
    SW_EXPECT_TRUE( OffscreenSceneRenderers::advanceStart( Stage::NotCreated, stepCount ) == Stage::Running );
    SW_EXPECT_TRUE( OffscreenSceneRenderers::advanceStart( Stage::Uploaded, stepCount ) == Stage::Running );
    SW_EXPECT_EQUAL( stepCount, UINT32_MAX );
}

SW_TEST_FILE_END()

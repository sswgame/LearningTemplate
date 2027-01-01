#include "pch.h"

#include "Engine/System/Config/OcclusionCullingSettings.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/OffscreenSceneRenderers.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ScopedFakeShaderBytecode.h"
#include "Unit/Engine/Rendering/Renderer/Pipeline/RenderPipelineTestUtil.h"

SW_TEST_FILE_BEGIN( TestOffscreenSceneRenderers )

using namespace sw;

namespace
{
    /** @brief 그리지 않는 장치 @p device 에 최소 파이프라인을 세울 요청을 @p outRequest 에 채웁니다. */
    [[nodiscard]] bool makePipelineRequest( test::FakeRHIDevice& device, RenderPipelineRequest& outRequest )
    {
        RHICapabilities startup      = device.getCapabilities();
        startup._bGeometryStage      = SW_TRUE; // 표의 선택 스테이지 패스가 앞단에서 거절되지 않게(그리지 않는 장치다)
        startup._bTessellationStages = SW_TRUE;
        device.bindResourceFront( RHIBackend::Vulkan, startup );

        const shared_ptr<RenderPipelineAsset> pPipeline = make_shared<RenderPipelineAsset>();
        if ( test::RenderPipelineTestUtil::loadMeshState( *pPipeline, test::RenderPipelineTestUtil::kOpaqueState ) == false )
            return false;
        outRequest._path  = "test/minimalpipeline.xml";
        outRequest._asset = pPipeline;
        return true;
    }
} // namespace

/**
 * @brief [OffscreenSceneRenderersTest] 화면 밖 렌더러는 세울 때 화면 크기의 풀을 잡지 않는다 — 크기는 첫 패킷이 정한다
 * @details 변이: `rebuildPipeline` 이 화면 밖 렌더러에도 `ensureTransientResources` 를 부르면 풀 너비가 화면 너비라 진다(그 크기의 노출 기록은 첫 패킷이 버린다).
 */
SW_TEST_CASE( OffscreenSceneRenderersTest, SetupDoesNotSizeThePoolToTheScreen )
{
    test::FakeRHIDevice   device;
    RenderPipelineRequest request{};
    SW_REQUIRE_TRUE( makePipelineRequest( device, request ) );

    const test::ScopedFakeShaderBytecode shaders; // 렌더러보다 먼저 선다 — 렌더러가 먼저 내려가며 PSO 를 놓는다
    FrameRenderer                       mainRenderer;
    SW_REQUIRE_TRUE( mainRenderer.initialize( &device, nullptr, RenderFrameSettings{}, request, OcclusionCullingSettings{} ) );
    FrameRenderer offscreenRenderer; // 주 렌더러의 PSO 저장소를 빌리므로 먼저 내려간다
    SW_REQUIRE_TRUE( offscreenRenderer.initializeOffscreen( &device, mainRenderer, RenderPipelineRequest{} ) );

    SW_EXPECT_NOT_EQUAL( mainRenderer.getWatchValues()._viewPoolWidth.load(), 0u );
    SW_EXPECT_EQUAL( offscreenRenderer.getWatchValues()._viewPoolWidth.load(), 0u );
}

/**
 * @brief [OffscreenSceneRenderersTest] 첫 그리기 앞 걸음이 주 시점 컬링 상수 · 라이트 · 그림자 타일 버퍼를 만들고, 같은 씬을 다시 갖추면 새로 만들지 않는다
 * @details 변이: `prepareFirstDraw` 에서 `ensureViewCullBuffers` 를 빼면 상수 버퍼 수가, 기능 단계를 빼면 구조 버퍼 수가 진다 — 그 버퍼를 첫 그리기 프레임이 다시 떠안는다.
 */
SW_TEST_CASE( OffscreenSceneRenderersTest, FirstDrawBuffersAreMadeBeforeTheFirstDraw )
{
    test::FakeRHIDevice   device;
    RenderPipelineRequest request{};
    SW_REQUIRE_TRUE( makePipelineRequest( device, request ) );
    RenderFrameSettings settings{};
    settings._diagnostics._lightGridProducer = LightGridProducer::None; // 최소 파이프라인에는 그리드 컴퓨트가 없어도 된다

    const test::ScopedFakeShaderBytecode shaders;
    FrameRenderer                        mainRenderer;
    SW_REQUIRE_TRUE( mainRenderer.initialize( &device, nullptr, settings, request, OcclusionCullingSettings{} ) );
    FrameRenderer offscreenRenderer;
    SW_REQUIRE_TRUE( offscreenRenderer.initializeOffscreen( &device, mainRenderer, RenderPipelineRequest{} ) );

    const auto prepare = [&]
    {
        RenderFramePacket packet;
        packet._bValid = SW_TRUE;
        packet.setMainView( float4x4::Identity, float3{} );
        packet._listLight.push_back( GPULight{} );
        offscreenRenderer.prepareFirstDraw( &device, packet );
    };
    const size_t constantBefore   = device._listLiveConstantBuffer.size();
    const uint32 structuredBefore = device._structuredCreateCount;
    prepare();
    SW_EXPECT_EQUAL( device._listLiveConstantBuffer.size(), constantBefore + 3u ); // 컬링 · 정렬 · 그림자 컬링
    SW_EXPECT_TRUE( device._structuredCreateCount >= structuredBefore + 2u );      // 라이트 목록 · 그림자 타일 표
    const size_t constantAfter   = device._listLiveConstantBuffer.size();
    const uint32 structuredAfter = device._structuredCreateCount;
    prepare();
    SW_EXPECT_EQUAL( device._listLiveConstantBuffer.size(), constantAfter );
    SW_EXPECT_EQUAL( device._structuredCreateCount, structuredAfter );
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
    SW_EXPECT_EQUAL( frameCount, 10u ); // 세우기 · 업로드 · 첨부 · 버퍼 · 그리기 × 둘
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

#include "pch.h"

#include "Engine/System/Config/OcclusionCullingSettings.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameDisplayEncode.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ScopedFakeShaderBytecode.h"
#include "Unit/Engine/Rendering/Renderer/Frame/FrameRendererTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Frame/Resource/FramePSOManagerTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Pipeline/RenderPipelineTestUtil.h"

SW_TEST_FILE_BEGIN( TestFrameDisplayEncode )

using namespace sw;

/**
 * @brief [FrameDisplayEncodeTest] HDR 프레임에 만든 RT 가 남아도, 셋업 없이 백버퍼가 SDR 로 바뀌면 HDR 출력이 아니다.
 *        결함이면 그리지 않은 프레임이 지난 RT 로 HDR10 인코딩 PSO(R10G10B10A2)를 SDR 백버퍼(RGBA8)에 그린다(D3D12 디버그 층 613).
 */
SW_TEST_CASE( FrameDisplayEncodeTest, StaleTargetsAreInactiveAfterBackBufferTurnsSDR )
{
    test::FakeRHIDevice device;
    device._displayOutputSupport = static_cast<uint8>( RHICapabilities::makeColorSpaceBit( RHIColorSpace::SRGBNonLinear ) | RHICapabilities::makeColorSpaceBit( RHIColorSpace::HDR10ST2084 ) );
    IRHIDevice*         pDevice  = &device;
    RenderPipelineAsset pipeline;
    GPUScene            gpuScene;
    RenderFrameSettings settings{};
    FramePSOManager     psoManager{ pDevice, pipeline, gpuScene, settings };
    FrameDisplayEncode  encode{ pDevice, psoManager };

    SW_REQUIRE_TRUE( device.setBackBufferColorSpace( RHIColorSpace::HDR10ST2084, RHIDisplayMetadata{} ) );
    encode.prepare( 64, 64, DisplayOutputDesc{} );
    SW_EXPECT_TRUE( encode.isActive() );
    SW_EXPECT_TRUE( encode.getUITarget() != nullptr );

    // 셋업(`prepare`) 없이 SDR 로 돌아온 프레임 — RT 는 남았지만 화면 대상은 백버퍼다.
    SW_REQUIRE_TRUE( device.setBackBufferColorSpace( RHIColorSpace::SRGBNonLinear, RHIDisplayMetadata{} ) );
    SW_EXPECT_FALSE( encode.isActive() );
    SW_EXPECT_TRUE( encode.getUITarget() == nullptr );
    SW_EXPECT_TRUE( encode.getSceneTarget() == nullptr );
    encode.release();
}

namespace
{
    /** @brief HDR10 을 받는 모니터의 가짜 장치를 PSO 앞단까지 묶습니다(셰이더는 `test::ScopedFakeShaderBytecode` 의 SPIR-V 머리). */
    void bindHDRCapableDevice( test::FakeRHIDevice& device )
    {
        device._displayOutputSupport = static_cast<uint8>( RHICapabilities::makeColorSpaceBit( RHIColorSpace::SRGBNonLinear ) | RHICapabilities::makeColorSpaceBit( RHIColorSpace::HDR10ST2084 ) );
        RHICapabilities startup      = device.getCapabilities();
        startup._bGeometryStage      = SW_TRUE; // 표의 선택 스테이지 패스가 앞단에서 거절되지 않게(그리지 않는 장치다)
        startup._bTessellationStages = SW_TRUE;
        device.bindResourceFront( RHIBackend::Vulkan, startup );
    }

    /** @brief 가짜 장치가 기억한 @p pso 의 첫 컬러 대상 포맷입니다. 장치가 만든 PSO 가 아니면 Unknown 입니다. */
    RHIFormat findTargetFormat( const test::FakeRHIDevice& device, RHIPipelineStateHandle pso )
    {
        const test::FakeRHIDevice::FakePipelineState* const pState = device.findPipelineState( pso );
        return pState != nullptr && pState->_renderTargetCount > 0 ? pState->_arrRTVFormat[0] : RHIFormat::Unknown;
    }
} // namespace

/**
 * @brief [FrameDisplayEncodeTest] 기동부터 HDR10 백버퍼면 셋업이 만든 인코딩 PSO 의 대상 포맷이 그 백버퍼 포맷이다(UI 합성은 장면 출력 RT 포맷)
 * @details 4426a5749f 의 결함은 그리지 않은 첫 프레임이 이 PSO 없이 인코딩한 것이다. 변이: 표의 HDR10 포맷을 바꾸거나 능력 검사(`collectMissingOutputFormats`)가 HDR 패스를 빼면 진다.
 */
SW_TEST_CASE( FrameDisplayEncodeTest, EncodePSOTargetsTheHDR10BackBufferFromStartup )
{
    test::FakeRHIDevice device;
    bindHDRCapableDevice( device );
    SW_REQUIRE_TRUE( device.setBackBufferColorSpace( RHIColorSpace::HDR10ST2084, RHIDisplayMetadata{} ) );
    IRHIDevice*         pDevice = &device;
    RenderPipelineAsset pipeline;
    GPUScene            gpuScene;
    RenderFrameSettings settings{};
    FramePSOManager     psoManager{ pDevice, pipeline, gpuScene, settings };
    {
        const test::ScopedFakeShaderBytecode shaders;
        psoManager.createPassPSOs();
    }

    const RHIPipelineStateHandle encodePSO = psoManager.getEnginePSO( "DisplayEncodeHDR10" );
    SW_REQUIRE_TRUE( encodePSO != nullptr );
    SW_EXPECT_TRUE( findTargetFormat( device, encodePSO ) == device.getBackBufferFormat() );
    SW_EXPECT_TRUE( findTargetFormat( device, psoManager.getEnginePSO( "DisplayCompositeUI" ) ) == FrameDisplayEncode::getSceneFormat() );
    psoManager.release();
}

/**
 * @brief [FrameDisplayEncodeTest] HDR 프레임 뒤 셋업 없이 SDR 로 바뀐 그리지 않은 프레임은 인코딩하지 않고, 화면 쓰기가 고르는 출력 PSO 의 대상 포맷이 지금 백버퍼 포맷이다
 * @details D3D12 디버그 층 613(렌더 타깃 포맷 어긋남)의 음성 대조다. HDR10 인코딩 PSO 의 포맷은 SDR 백버퍼와 다르다 — 그 PSO 를 고르면 613 이다.
 *          변이: `isActive` 가 셋업 때의 색 공간을 들고 있거나 출력 PSO 를 HDR 셋업의 UI 포맷 말고 다른 포맷으로 만들면 진다.
 */
SW_TEST_CASE( FrameDisplayEncodeTest, UndrawnSDRFramePicksPSOOfTheCurrentBackBufferFormat )
{
    test::FakeRHIDevice device;
    bindHDRCapableDevice( device );
    SW_REQUIRE_TRUE( device.setBackBufferColorSpace( RHIColorSpace::HDR10ST2084, RHIDisplayMetadata{} ) );
    IRHIDevice*         pDevice = &device;
    RenderPipelineAsset pipeline;
    GPUScene            gpuScene;
    RenderFrameSettings settings{};
    FramePSOManager     psoManager{ pDevice, pipeline, gpuScene, settings };
    FrameDisplayEncode  encode{ pDevice, psoManager };
    {
        const test::ScopedFakeShaderBytecode shaders;
        psoManager.createPassPSOs();
    }
    encode.prepare( 64, 64, DisplayOutputDesc{} );
    SW_REQUIRE_TRUE( encode.isActive() );

    SW_REQUIRE_TRUE( device.setBackBufferColorSpace( RHIColorSpace::SRGBNonLinear, RHIDisplayMetadata{} ) );
    SW_EXPECT_FALSE( encode.isActive() ); // recordToSwapchain 은 인코딩 PSO 를 고르지 않는다
    const RHIFormat              backBufferFormat = device.getBackBufferFormat();
    const RHIPipelineStateHandle presentPSO       = psoManager.findOutputPSO( "Present", device.getUITargetFormat() );
    SW_EXPECT_TRUE( findTargetFormat( device, presentPSO ) == backBufferFormat );
    SW_EXPECT_TRUE( findTargetFormat( device, psoManager.getEnginePSO( "DisplayEncodeHDR10" ) ) != backBufferFormat );
    encode.release();
    psoManager.release();
}

/**
 * @brief [FrameDisplayEncodeTest] HDR 로 선 렌더러가 그리지 않은 프레임에 SDR 로 돌아오면, 화면 쓰기 준비(`prepareScreenOutput`)가 인코딩을 끄고 지금 백버퍼 포맷의 출력 PSO 를 갖춘다
 * @details HDR 인 동안 표면을 다시 만들어 SDR 포맷이 BGRA8 로 바뀐 경우다(Vulkan 표면이 BGRA8 만 줄 때). 셋업의 출력 포맷(UI · 오프스크린 · 캡처)은 모두 RGBA8 이라
 *          화면 쓰기 앞의 `updateOutputPSOs` 가 BGRA8 변형을 더해야 한다. 변이: `prepareScreenOutput` 에서 `updateOutputPSOs` 를 빼거나 백버퍼 포맷 비교를 지우면 BGRA8 PSO 가 없어 진다.
 */
SW_TEST_CASE( FrameDisplayEncodeTest, ScreenOutputOfUndrawnSDRFrameHasPSOOfTheCurrentBackBufferFormat )
{
    test::FakeRHIDevice device;
    bindHDRCapableDevice( device );
    SW_REQUIRE_TRUE( device.setBackBufferColorSpace( RHIColorSpace::HDR10ST2084, RHIDisplayMetadata{} ) );
    const shared_ptr<RenderPipelineAsset> pPipeline = make_shared<RenderPipelineAsset>();
    SW_REQUIRE_TRUE( test::RenderPipelineTestUtil::loadMeshState( *pPipeline, test::RenderPipelineTestUtil::kOpaqueState ) ); // 포워드 메시 패스 하나
    RenderPipelineRequest request{};
    request._path  = "test/minimalpipeline.xml";
    request._asset = pPipeline;

    const test::ScopedFakeShaderBytecode shaders; // 렌더러보다 먼저 선다 — 렌더러가 먼저 내려가며 PSO 를 놓는다
    FrameRenderer                       renderer;
    SW_REQUIRE_TRUE( renderer.initialize( &device, nullptr, RenderFrameSettings{}, request, OcclusionCullingSettings{} ) );
    SW_REQUIRE_TRUE( FrameRendererTestAccess::getDisplayEncode( renderer ).isActive() );

    device._sdrBackBufferFormatForTest = RHIFormat::B8G8R8A8_UNORM;
    SW_REQUIRE_TRUE( device.setBackBufferColorSpace( RHIColorSpace::SRGBNonLinear, RHIDisplayMetadata{} ) );
    test::FakeRHICommandList cmd{ 0 };
    renderer.prepareScreenOutput( cmd );

    SW_EXPECT_FALSE( FrameRendererTestAccess::getDisplayEncode( renderer ).isActive() );
    RHIPipelineStateHandle presentPSO{ 0 };
    SW_REQUIRE_TRUE( FramePSOManagerTestAccess::getCache( FrameRendererTestAccess::getPSOManager( renderer ) ).tryGetOutputPSO( "Present", RHIFormat::B8G8R8A8_UNORM, presentPSO ) );
    SW_EXPECT_TRUE( findTargetFormat( device, presentPSO ) == RHIFormat::B8G8R8A8_UNORM );
}

SW_TEST_FILE_END()

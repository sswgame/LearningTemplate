#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Graphics/RHI/Tests/FakeRHIDevice.h"
#include "Engine/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Renderer/Frame/Screen/FrameDisplayEncode.h"
#include "Engine/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Renderer/Scene/GPUScene.h"

using namespace sw;

/**
 * @brief [FrameDisplayEncodeTest] HDR 프레임에 만든 RT 가 남아도, 셋업 없이 백버퍼가 SDR 로 바뀌면 HDR 출력이 아니다.
 *        결함이면 그리지 않은 프레임이 지난 RT 로 HDR10 인코딩 PSO(R10G10B10A2)를 SDR 백버퍼(RGBA8)에 그린다(D3D12 디버그 층 613).
 */
SW_TEST_CASE( FrameDisplayEncodeTest, StaleTargetsAreInactiveAfterBackBufferTurnsSDR )
{
    test::FakeRHIDevice device;
    device._nextTexture          = 1;
    device._displayOutputSupport = static_cast<uint8>( makeColorSpaceBit( RHIColorSpace::SRGBNonLinear ) | makeColorSpaceBit( RHIColorSpace::HDR10ST2084 ) );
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

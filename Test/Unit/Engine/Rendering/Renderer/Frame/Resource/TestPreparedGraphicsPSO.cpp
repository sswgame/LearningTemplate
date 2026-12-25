// PreparedGraphicsPSO — 앞단(prepare)과 생성(create)을 나눠 부르는 길: 묶이지 않은 장치는 앞단이 지고 만들지 않으며, 묶인 장치는 PSO 와 레이아웃을 낸다. nogpu.
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/RHIPipelineState.h"
#include "Engine/Rendering/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"
#include "Engine/Rendering/Renderer/Frame/Resource/PreparedGraphicsPSO.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/FakeShaderBytecodeScope.h"

SW_TEST_FILE_BEGIN( TestPreparedGraphicsPSO )

using namespace sw;

/** @brief [PreparedGraphicsPSOTest] 앞단이 진 서술은 레이아웃 없이 컴파일 실패로 남고, 생성은 빈 PSO 를 낸다 */
SW_TEST_CASE( PreparedGraphicsPSOTest, UnboundFrontLeavesAnEmptyResult )
{
    SW_EXPECT_LOG( "RHI.PipelineFrontUnbound" );
    test::FakeRHIDevice      device;
    ShaderBindingLayoutCache layoutCache;
    RHIPipelineStateDesc     desc;
    desc._vertexShaderPath = "engine/shaders/surface/forward_lit.hlsl";
    PreparedGraphicsPSO prepared;
    prepared.prepare( device, desc, layoutCache );
    SW_EXPECT_FALSE( prepared._bCompiled );
    SW_EXPECT_NULL( prepared._pLayout );
    const RHIPipelineState pso = prepared.create( device );
    SW_EXPECT_FALSE( pso.isValid() );
    SW_EXPECT_NULL( prepared.findLayout( pso ) );
}

/** @brief [PreparedGraphicsPSOTest] 묶인 장치는 앞단 → 생성으로 PSO 가 서고, 레이아웃은 캐시가 소유한 같은 것이며, 빈 PSO 의 레이아웃은 없다 */
SW_TEST_CASE( PreparedGraphicsPSOTest, PrepareThenCreateBuildsThePipelineAndLayout )
{
    const test::FakeShaderBytecodeScope shaders;
    test::FakeRHIDevice                 device;
    device.bindResourceFront( RHIBackend::Vulkan, device.getCapabilities() );
    ShaderBindingLayoutCache layoutCache;
    RHIPipelineStateDesc     desc;
    desc._vertexShaderPath = "engine/shaders/surface/forward_lit.hlsl";
    PreparedGraphicsPSO prepared;
    prepared.prepare( device, desc, layoutCache );
    SW_REQUIRE_TRUE( prepared._bCompiled );
    SW_REQUIRE_NOT_NULL( prepared._pLayout );
    SW_EXPECT_EQUAL( desc.computeHash(), prepared._stages._desc.computeHash() );
    SW_EXPECT_TRUE( prepared._pLayout == &layoutCache.getOrCreate( desc, device.getBackendType() ) );
    const RHIPipelineState pso = prepared.create( device );
    SW_REQUIRE_TRUE( pso.isValid() );
    SW_EXPECT_TRUE( prepared.findLayout( pso ) == prepared._pLayout );
    SW_EXPECT_NULL( prepared.findLayout( RHIPipelineState{} ) );
}

SW_TEST_FILE_END()

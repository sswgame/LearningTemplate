// PreparedGraphicsPSO — 앞단(prepare)과 생성(create)을 나눠 부르는 길: 묶이지 않은 장치는 앞단이 지고 만들지 않으며, 묶인 장치는 PSO 와 레이아웃을 낸다. nogpu.
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineState.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Frame/Resource/PreparedGraphicsPSO.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Binding/ShaderTestReflection.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/ScopedFakeShaderBytecode.h"

SW_TEST_FILE_BEGIN( TestPreparedGraphicsPSO )

using namespace sw;

namespace
{
    /** @brief 컴파일은 되고 정점 리플렉션만 지는 셰이더입니다. 픽셀은 머티리얼 버퍼를 선언한다. */
    class VertexReflectionFailProvider final : public IShaderBytecodeProvider
    {
    public:
        [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& ) const override
        {
            ShaderCompileResult result;
            result._bytecode = { 0x03, 0x02, 0x23, 0x07 };
            result._bSuccess = true;
            return result;
        }
        [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult&, const ShaderCompileDesc& ) const override { return true; }
        [[nodiscard]] shared_ptr<const ShaderReflectionData> acquireReflection( ShaderCacheSubsystem&, const ShaderCompileDesc& desc ) const override
        {
            if ( desc._stage != ShaderStage::Pixel )
                return nullptr;
            shared_ptr<ShaderReflectionData> pReflection = sw::make_shared<ShaderReflectionData>();
            test::ShaderTestReflection::addResource( *pReflection, shaderslot::kEngineStructuredBufferNames[EngineStructuredBuffer::Materials], ShaderBindingKind::StructuredBuffer, 0,
                                                     shaderslot::kMaterialBuffer, 1 );
            return pReflection;
        }
    };
} // namespace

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
    const test::ScopedFakeShaderBytecode shaders;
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
    SW_EXPECT_TRUE( prepared._pLayout == &layoutCache.getOrCreate( desc, device.getBackendType(), device.getCapabilities() ) );
    const RHIPipelineState pso = prepared.create( device );
    SW_REQUIRE_TRUE( pso.isValid() );
    SW_EXPECT_TRUE( prepared.findLayout( pso ) == prepared._pLayout );
    SW_EXPECT_NULL( prepared.findLayout( RHIPipelineState{} ) );
}

/**
 * @brief [PreparedGraphicsPSOTest] 스테이지가 컴파일된 뒤에 진 앞단은 PSO 를 만들지 않지만 새 셰이더의 레이아웃은 싣는다(핫 리로드가 옛 PSO 로 되돌려도 되는지 견준다)
 * @details 변이: 앞단이 섰을 때만 레이아웃을 구하면(예전) `_pLayout` 이 비어 진다.
 */
SW_TEST_CASE( PreparedGraphicsPSOTest, FrontFailingAfterCompileKeepsTheLayout )
{
    SW_EXPECT_LOG( "RHI.PipelineVertexReflectionFailed" );
    const test::ScopedFakeShaderBytecode shaders{ make_unique<VertexReflectionFailProvider>() };
    test::FakeRHIDevice                 device;
    device.bindResourceFront( RHIBackend::Vulkan, device.getCapabilities() );
    ShaderBindingLayoutCache layoutCache;
    RHIPipelineStateDesc     desc;
    desc._vertexShaderPath = "engine/shaders/surface/forward_lit.hlsl";
    desc._pixelShaderPath  = "engine/shaders/surface/forward_lit.hlsl";
    desc._renderTargetCount = 1;
    PreparedGraphicsPSO prepared;
    prepared.prepare( device, desc, layoutCache );
    SW_EXPECT_FALSE( prepared._bCompiled );
    SW_REQUIRE_NOT_NULL( prepared._pLayout );
    SW_EXPECT_NOT_NULL( prepared._pLayout->find( EngineStructuredBuffer::Materials ) );
    const RHIPipelineState pso = prepared.create( device );
    SW_EXPECT_FALSE( pso.isValid() );
    SW_EXPECT_NULL( prepared.findLayout( pso ) );
}

SW_TEST_FILE_END()

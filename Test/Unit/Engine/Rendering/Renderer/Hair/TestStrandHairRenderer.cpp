#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Renderer/Hair/StrandHairRenderer.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStrandHairRenderer )
using namespace sw;

// 가닥 깊이 PSO 는 깊이 패스의 서술에서 셰이더만 바꾼다 — 깊이 형식 · 깊이 쓰기는 패스 것이어야 프리패스 · 그림자 맵에 그려진다. 그림은 시나리오 testbed.strand_hair 가 본다.
SW_TEST_CASE( StrandHairRendererTest, DepthPSOKeepsPassDepthState )
{
    RHIPipelineStateDesc passDesc{};
    passDesc._listShaderDefine                = { "SW_PASS_SHADOW" };
    passDesc._renderTargetCount                = 0;
    passDesc._renderState._bEnableDepthTest   = SW_TRUE;
    passDesc._renderState._bEnableDepthWrite  = SW_TRUE;
    passDesc._renderState._cullMode           = CullMode::Back;

    const RHIPipelineStateDesc desc = StrandHairRenderer::makeDepthPSODesc( passDesc, "engine/shaders/surface/strand_hair_depth.hlsl" );

    SW_EXPECT_TRUE( desc._vertexShaderPath == "engine/shaders/surface/strand_hair_depth.hlsl" );
    SW_EXPECT_TRUE( desc._pixelShaderPath.empty() );
    SW_EXPECT_TRUE( desc._listShaderDefine.empty() );
    SW_EXPECT_EQUAL( desc._renderTargetCount, 0u );
    SW_EXPECT_TRUE( desc._depthStencilFormat == passDesc._depthStencilFormat );
    SW_EXPECT_TRUE( desc._renderState._bEnableDepthWrite == SW_TRUE );
    SW_EXPECT_TRUE( desc._renderState._cullMode == CullMode::None );
}

SW_TEST_FILE_END()

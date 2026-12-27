#include "pch.h"

#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMaterialStateScope )

using namespace sw;

/** @brief [MaterialRenderStateTest] 머티리얼에 내주는 범위는 패스 종류의 표가 정한다 */
SW_TEST_CASE( MaterialRenderStateTest, ScopeComesFromThePassTable )
{
    using Scope = RenderStateOverride::Scope;
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "Transparent" ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "ForwardOpaque" ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "ForwardOpaqueNoDepthWrite" ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "ForwardOnlyOpaque" ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "GBuffer" ).getMaterialStateScope() == Scope::FixedState );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "Shadow" ).getMaterialStateScope() == Scope::CullOnly );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "DepthPrepass" ).getMaterialStateScope() == Scope::CullOnly );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "MeshOutline" ).getMaterialStateScope() == Scope::CullOnly );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( "MeshOutlineDepth" ).getMaterialStateScope() == Scope::CullOnly );
}

SW_TEST_FILE_END()

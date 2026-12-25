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
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Transparent ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::ForwardOpaque ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::ForwardOpaqueNoDepthWrite ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::ForwardOnlyOpaque ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::GBuffer ).getMaterialStateScope() == Scope::FixedState );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::Shadow ).getMaterialStateScope() == Scope::CullOnly );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::DepthPrepass ).getMaterialStateScope() == Scope::CullOnly );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::MeshOutline ).getMaterialStateScope() == Scope::CullOnly );
    SW_EXPECT_TRUE( RenderPassKindInfo::find( RenderPassKind::MeshOutlineDepth ).getMaterialStateScope() == Scope::CullOnly );
}

SW_TEST_FILE_END()

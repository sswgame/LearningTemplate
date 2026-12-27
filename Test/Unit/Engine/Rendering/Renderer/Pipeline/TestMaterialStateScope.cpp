#include "pch.h"

#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestMaterialStateScope )

using namespace sw;

/** @brief [MaterialStateScopeTest] 머티리얼에 내주는 범위는 패스 종류의 표가 정한다 */
SW_TEST_CASE( MaterialStateScopeTest, ScopeComesFromThePassTable )
{
    using Scope = RenderStateOverride::Scope;
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Transparent" ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "ForwardOpaque" ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "ForwardOpaqueNoDepthWrite" ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "ForwardOnlyOpaque" ).getMaterialStateScope() == Scope::FixedAndBlend );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "GBuffer" ).getMaterialStateScope() == Scope::FixedState );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "Shadow" ).getMaterialStateScope() == Scope::CullOnly );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "DepthPrepass" ).getMaterialStateScope() == Scope::CullOnly );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "MeshOutline" ).getMaterialStateScope() == Scope::CullOnly );
    SW_EXPECT_TRUE( RenderPassTypeInfo::find( "MeshOutlineDepth" ).getMaterialStateScope() == Scope::CullOnly );
}

SW_TEST_FILE_END()

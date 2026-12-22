#include "pch.h"

#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Renderer/Scene/GPUMaterialRegistry.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGPUMaterialRegistry )

using namespace sw;

/**
 * @brief [GPUMaterialRegistryTest] 머티리얼은 있는데 그룹 번호가 범위 밖이면 원소 0 번(다른 머티리얼)이 아니라 `kInvalidMaterialElement` 를 돌려준다.
 * @details 변이: 범위 밖에서 0 을 돌려주면 첫 단언이 지고, 범위 검사를 빼면 그룹 상태 목록을 범위 밖으로 읽는다. 있는 그룹은 그대로 원소 0 을 받는다.
 */
SW_TEST_CASE( GPUMaterialRegistryTest, MissingGroupGivesInvalidElement )
{
    GPUMaterialRegistry        registry;
    GPUSceneSnapshot           snapshot;
    const shared_ptr<Material> material   = Material::create();
    const uint32               groupIndex = registry.getOrCreateMaterialGroup( material.get(), snapshot );
    SW_REQUIRE_EQUAL( 0u, groupIndex );
    SW_EXPECT_LOG( "GPUMaterialRegistry.InvalidMaterialGroup" );
    SW_EXPECT_EQUAL( kInvalidMaterialElement, registry.assignMaterialElement( material, shared_ptr<MaterialInstance>{}, groupIndex + 1, snapshot ) );
    SW_EXPECT_EQUAL( 0u, registry.assignMaterialElement( material, shared_ptr<MaterialInstance>{}, groupIndex, snapshot ) );
}

/** @brief [GPUMaterialRegistryTest] 머티리얼이 없으면 `kInvalidMaterialElement` 를 돌려준다. */
SW_TEST_CASE( GPUMaterialRegistryTest, MissingMaterialGivesInvalidElement )
{
    GPUMaterialRegistry registry;
    GPUSceneSnapshot    snapshot;
    SW_EXPECT_LOG( "GPUMaterialRegistry.InvalidMaterialGroup" );
    SW_EXPECT_EQUAL( kInvalidMaterialElement, registry.assignMaterialElement( shared_ptr<Material>{}, shared_ptr<MaterialInstance>{}, 0u, snapshot ) );
}

SW_TEST_FILE_END()

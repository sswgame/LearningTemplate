#include "pch.h"

#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Material/MaterialInstance.h"
#include "Engine/Renderer/Scene/GPUMaterialRegistry.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

/** @brief [GPUMaterialRegistryTest] 머티리얼이나 그룹이 없으면 원소 0 번(다른 머티리얼)이 아니라 `kInvalidMaterialElement` 를 돌려준다. */
SW_TEST_CASE( GPUMaterialRegistryTest, MissingGroupGivesInvalidElement )
{
    GPUMaterialRegistry registry;
    GPUSceneSnapshot    snapshot;
    SW_EXPECT_LOG( "GPUMaterialRegistry.InvalidMaterialGroup" );
    SW_EXPECT_EQUAL( kInvalidMaterialElement, registry.assignMaterialElement( shared_ptr<Material>{}, shared_ptr<MaterialInstance>{}, 0u, snapshot ) );
}

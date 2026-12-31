#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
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

/**
 * @brief [GPUMaterialRegistryTest] 한 머티리얼의 원소 여럿이 한 번에 회수되면 쓰는 원소만 남고, 회수한 칸은 다시 나간다
 * @details 변이: 회수가 쓰는 원소까지 비우면 남는 원소 단언이 지고, 비운 칸을 돌려주지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( GPUMaterialRegistryTest, UnusedElementsOfOneMaterialAreFreedTogether )
{
    constexpr uint32           kInstanceCount = 4;
    constexpr uint32           kKept          = 1;
    GPUMaterialRegistry        registry;
    GPUSceneSnapshot           snapshot;
    const shared_ptr<Material> material   = Material::create();
    const uint32               groupIndex = registry.getOrCreateMaterialGroup( material.get(), snapshot );

    vector<shared_ptr<MaterialInstance>> listInstance;
    registry.beginBuild();
    for ( uint32 index = 0; index < kInstanceCount; ++index )
    {
        listInstance.push_back( MaterialInstance::create( material.get() ) );
        SW_REQUIRE_EQUAL( index, registry.assignMaterialElement( material, listInstance[index], groupIndex, snapshot ) );
    }

    // 원소 1 만 계속 쓰는 빌드를 회수 지연(렌더 큐 깊이)보다 많이 돌린다.
    vector<GPUMeshBatch> listBatch( 1 );
    listBatch[0]._materialGroup = groupIndex;
    const vector<GPUInstanceDirtyRange> listRange{
        GPUInstanceDirtyRange{ 0u, 1u }
    };
    const vector<uint32> listElement{ kKept };
    for ( uint32 build = 0; build <= constant::render::kRenderFrameQueueDepth; ++build )
    {
        registry.markBatchElements( listBatch, listRange, listElement );
    }
    registry.freeUnusedMaterialElements( snapshot );

    for ( uint32 index = 0; index < kInstanceCount; ++index )
    {
        const GPUMaterialElementKey& key = snapshot.getMaterialGroups()[groupIndex]._listEntry[index]._key;
        if ( index == kKept )
            SW_EXPECT_TRUE( key._pInstance == listInstance[kKept].get() );
        else
            SW_EXPECT_TRUE( key._pMaterial == nullptr );
    }
    const uint32 reused = registry.assignMaterialElement( material, listInstance[0], groupIndex, snapshot );
    SW_EXPECT_TRUE( reused < kInstanceCount && reused != kKept );
}

/**
 * @brief [GPUMaterialRegistryTest] 표지만 다른 머티리얼의 두 변형은 PSO 키 해시가 같고, 셰이더가 읽는 define · 렌더 상태 · 경로가 다르면 다르다.
 * @details 변이: `_psoHash` 에 표지를 섞으면(머티리얼의 `_permutationHash` 를 그대로 쓰면) 첫 단언이 지고, define · 렌더 상태 · 경로 가운데 하나를 빼면 그 칸의 단언이 진다.
 */
SW_TEST_CASE( GPUMaterialRegistryTest, TagOnlyVariantsSharePSOHash )
{
    MaterialPSOWarmEntry entry;
    entry._shaderPath      = "engine/shaders/mesh.hlsl";
    entry._listDefine         = { "MATERIAL_TEXTURE_SLOTS=4" };
    entry._permutationHash = 1;
    const uint64 psoHash   = GPUMaterialRegistry::makeShaderPermutation( entry, false )._psoHash;

    MaterialPSOWarmEntry tagged = entry;
    tagged._listDefine.push_back( kMaterialOutlineDefine );
    tagged._permutationHash = 2; // 배치 키는 표지로 갈린다
    SW_EXPECT_EQUAL( psoHash, GPUMaterialRegistry::makeShaderPermutation( tagged, false )._psoHash );

    MaterialPSOWarmEntry switched = entry;
    switched._listDefine.push_back( "USE_EMISSIVE=1" );
    SW_EXPECT_NOT_EQUAL( psoHash, GPUMaterialRegistry::makeShaderPermutation( switched, false )._psoHash );

    MaterialPSOWarmEntry overridden                    = entry;
    overridden._renderStateOverride._blendTargetCount = 1; // 블렌드를 덮는다
    SW_EXPECT_NOT_EQUAL( psoHash, GPUMaterialRegistry::makeShaderPermutation( overridden, false )._psoHash );

    MaterialPSOWarmEntry otherShader = entry;
    otherShader._shaderPath          = "engine/shaders/other.hlsl";
    SW_EXPECT_NOT_EQUAL( psoHash, GPUMaterialRegistry::makeShaderPermutation( otherShader, false )._psoHash );

    SW_EXPECT_NOT_EQUAL( psoHash, GPUMaterialRegistry::makeShaderPermutation( entry, true )._psoHash ); // 등장 디더는 셰이더가 읽는다
}

SW_TEST_FILE_END()

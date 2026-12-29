/**
 * @file TestGPUSceneBuilderPartition.cpp
 * @brief 불투명 나누기 정렬(`GPUSceneBuilder::rebuildPartitionTables`)의 동률 순서, 후보 배치 키 · 내용의 경계, 구성원 고치기가 새로 지은 것과 같은지입니다. 씬 없이 후보를 직접 채워 돌린다.
 * @details 띠 · 차례 · 퍼뮤테이션이 같은 후보는 머티리얼 · 메시의 에셋 id 해시로 줄 서고, 해시가 같은 다른 주소(절차 메시)만 그 주소를 처음 쓴 칸 번호로 가른다.
 *          힙 주소 순서로 서면 같은 장면이 프로세스마다 다른 그리기 순서를 낸다.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DualQuaternion.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Animation/Scene/AnimationCrowd.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUInstanceHighlight.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneBuilder.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Binding/GPUInstanceHighlightTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUSceneBuilderTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUTestBatch.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @struct MeshTestAccess @brief `Mesh` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshTestAccess
    {
        static shared_ptr<Mesh> createForAsset( const AssetID& sourceAsset, MeshCPUAccess cpuAccess ) { return Mesh::createForAsset( sourceAsset, cpuAccess ); }
    };

} // namespace sw

SW_TEST_FILE_BEGIN( TestGPUSceneBuilderPartition )

using namespace sw;

/**
 * @brief [GPUSceneBuilderPartitionTest] 구성원 고치기의 결과는 처음부터 지은 것과 같고, 배치 강조 비트는 강조 있는 칸이 드나들 때만 다시 센다
 * @details 변이: 배치에 강조가 있다는 이유로 다시 세면 첫 고치기의 `SW_EXPECT_FALSE` 가 지고, 빠지는 칸의 강조를 안 보면 둘째 고치기 뒤 강조 비트가 남는다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, MembershipPatchMatchesFreshBuild )
{
    using Access                        = GPUSceneBuilderTestAccess;
    const shared_ptr<Mesh>     pMesh    = Mesh::create( MeshCPUAccess::Keep );
    const shared_ptr<Material> material = Material::create();
    const uint32               outline  = GPUInstanceHighlightTestAccess::pack( InstanceHighlightStyle::Outline, float3{ 1.0f, 0.5f, 0.0f } );
    constexpr uint32           kAbsent  = Access::kAbsent;

    GPUSceneBuilder builder;
    Access::populateSlots( builder, pMesh, material, vector<uint32>{ 0u, 0u, outline, 0u }, false );

    // 강조 없는 칸 1 이 빠지고 칸 4 가 들어온다.
    const vector<uint32> firstList{ 0u, kAbsent, outline, 0u, 0u };
    GPUSceneSnapshot previous = Access::capture( builder );
    SW_EXPECT_FALSE( Access::populateSlots( builder, pMesh, material, firstList, true, vector<uint32>{ 4u }, vector<uint32>{ 1u } ) );
    SW_EXPECT_TRUE( Access::isOrderPublishedOver( previous, Access::capture( builder ) ) );
    SW_EXPECT_TRUE( Access::isPartialUpload( builder ) );
    SW_EXPECT_TRUE( Access::isSameAsFreshBuild( builder, pMesh, material, firstList ) );

    // 강조한 칸 2 가 빠진다.
    const vector<uint32> seconds{ 0u, kAbsent, kAbsent, 0u, 0u };
    previous = Access::capture( builder );
    SW_EXPECT_TRUE( Access::populateSlots( builder, pMesh, material, seconds, true, vector<uint32>{}, vector<uint32>{ 2u } ) );
    SW_EXPECT_TRUE( Access::isOrderPublishedOver( previous, Access::capture( builder ) ) );
    SW_EXPECT_TRUE( Access::isPartialUpload( builder ) );
    SW_EXPECT_TRUE( Access::isSameAsFreshBuild( builder, pMesh, material, seconds ) );

    // 처음부터 다시 나눠도(고치기 아님) 새 목록의 기준은 앞 발행본이다.
    previous = Access::capture( builder );
    (void)Access::populateSlots( builder, pMesh, material, firstList, false );
    SW_EXPECT_TRUE( Access::isOrderPublishedOver( previous, Access::capture( builder ) ) );
}

/** @brief [GPUSceneBuilderPartitionTest] 원소 표는 배치마다 원소를 한 번씩만 든다 — 칸 순이라 원소가 번갈아 와도 같다 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, BatchElementTableKeepsEachElementOncePerBatch )
{
    GPUSceneBuilder::BatchElementTable table;
    table.beginBatch();
    for ( const uint32 elementIndex : { 4u, 7u, 4u, 7u } )
    {
        table.appendElement( elementIndex );
    }
    table.beginBatch();
    table.appendElement( 4u );

    SW_EXPECT_TRUE( table.getElementIndices() == ( vector<uint32>{ 4u, 7u, 4u } ) );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( table.getBatchRanges().size() ) );
    SW_EXPECT_EQUAL( 2u, table.getBatchRanges()[0]._count );
    SW_EXPECT_EQUAL( 1u, table.getBatchRanges()[1]._count );
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 다른 키가 모두 같으면 메시를 처음 쓴 칸 순서로 서고, 같은 메시는 칸 번호 순으로 이웃한다
 * @details 주소가 큰 메시를 앞 칸에 둔다. 포인터 값으로 줄 세우면 칸 1(주소가 작은 메시)이 먼저 와 이 테스트가 진다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, TiesFollowFirstSlotNotAddress )
{
    shared_ptr<Mesh> meshA = Mesh::create( MeshCPUAccess::Keep );
    shared_ptr<Mesh> meshB = Mesh::create( MeshCPUAccess::Keep );
    if ( std::less<const Mesh*>{}( meshA.get(), meshB.get() ) )
        std::swap( meshA, meshB ); // meshA 가 주소가 큰 쪽이다
    GPUSceneBuilder      builder;
    const vector<uint32> orders = GPUSceneBuilderTestAccess::partitionOpaque( builder, vector<shared_ptr<Mesh>>{ meshA, meshB, meshA } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), orders.size() );
    SW_EXPECT_EQUAL( 0u, orders[0] );
    SW_EXPECT_EQUAL( 2u, orders[1] );
    SW_EXPECT_EQUAL( 1u, orders[2] );
    // 절차 메시 둘은 에셋 해시(0)가 같아 순위가 갈랐다 — 구성원 고치기는 이 메시들의 칸이 드나들면 다시 나눈다.
    SW_EXPECT_TRUE( GPUSceneBuilderTestAccess::isRankTieMesh( builder, meshA.get() ) );
    SW_EXPECT_TRUE( GPUSceneBuilderTestAccess::isRankTieMesh( builder, meshB.get() ) );
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 에셋 메시는 칸에 들어온 차례 · 할당 주소와 무관하게 같은 차례로 선다
 * @details 같은 구성원(에셋 A 둘, B 둘)을 한 번은 A 부터, 한 번은 새로 만든(주소가 다른) 메시로 B 부터 싣는다. 변이: 메시 순위(처음 쓴 칸)를 에셋 해시보다 앞에 두면
 *          두 차례가 A A B B 와 B B A A 로 갈려 진다. 순위가 갈라야 하는 주소가 없으므로 구성원 고치기가 이 메시들의 드나듦을 받는다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, AssetMeshOrderIgnoresArrivalAndAddress )
{
    const AssetID   idA{ "test/partition_a.mesh" };
    const AssetID   idB{ "test/partition_b.mesh" };
    GPUSceneBuilder builder;
    auto            orderAssets = [&builder]( const vector<shared_ptr<Mesh>>& meshesPerSlot )
    {
        const vector<uint32> orders = GPUSceneBuilderTestAccess::partitionOpaque( builder, meshesPerSlot );
        vector<string>       assets;
        for ( const uint32 slot : orders )
        {
            assets.push_back( meshesPerSlot[slot]->getSourceAsset().str() );
        }
        return assets;
    };
    const shared_ptr<Mesh> meshA1     = MeshTestAccess::createForAsset( idA, MeshCPUAccess::Keep );
    const shared_ptr<Mesh> meshB1     = MeshTestAccess::createForAsset( idB, MeshCPUAccess::Keep );
    const vector<string>   firstList  = orderAssets( vector<shared_ptr<Mesh>>{ meshA1, meshB1, meshA1, meshB1 } );
    const shared_ptr<Mesh> meshA2     = MeshTestAccess::createForAsset( idA, MeshCPUAccess::Keep );
    const shared_ptr<Mesh> meshB2     = MeshTestAccess::createForAsset( idB, MeshCPUAccess::Keep );
    const vector<string>   seconds = orderAssets( vector<shared_ptr<Mesh>>{ meshB2, meshA2, meshB2, meshA2 } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), seconds.size() );
    SW_EXPECT_TRUE( firstList == seconds );
    SW_EXPECT_TRUE( seconds[0] == seconds[1] ); // 같은 메시는 이웃한다
    SW_EXPECT_FALSE( GPUSceneBuilderTestAccess::isRankTieMesh( builder, meshA2.get() ) );
    SW_EXPECT_FALSE( GPUSceneBuilderTestAccess::isRankTieMesh( builder, meshB2.get() ) );
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 같은 칸 배치를 주소 순서가 반대인 메시로 두 번 나눠도 그리기 순서가 같다
 * @details 프로세스마다 힙 주소가 다른 것을 한 프로세스 안에서 흉내 낸다. 첫 번째는 칸 0 의 메시 주소가 크고, 두 번째는 작다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, SameSlotsGiveSameOrderWhateverTheAddresses )
{
    shared_ptr<Mesh> meshHigh = Mesh::create( MeshCPUAccess::Keep );
    shared_ptr<Mesh> meshLow  = Mesh::create( MeshCPUAccess::Keep );
    if ( std::less<const Mesh*>{}( meshHigh.get(), meshLow.get() ) )
        std::swap( meshHigh, meshLow );
    GPUSceneBuilder      builderHighFirst;
    GPUSceneBuilder      builderLowFirst;
    const vector<uint32> highFirstList = GPUSceneBuilderTestAccess::partitionOpaque( builderHighFirst, vector<shared_ptr<Mesh>>{ meshHigh, meshLow, meshLow, meshHigh } );
    const vector<uint32> lowFirstList  = GPUSceneBuilderTestAccess::partitionOpaque( builderLowFirst, vector<shared_ptr<Mesh>>{ meshLow, meshHigh, meshHigh, meshLow } );
    const vector<uint32> expectedList{ 0u, 3u, 1u, 2u };
    SW_REQUIRE_EQUAL( expectedList.size(), highFirstList.size() );
    SW_REQUIRE_EQUAL( expectedList.size(), lowFirstList.size() );
    for ( size_t index = 0; index < expectedList.size(); ++index )
    {
        SW_EXPECT_EQUAL( expectedList[index], highFirstList[index] );
        SW_EXPECT_EQUAL( expectedList[index], lowFirstList[index] );
    }
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 메시 바꾸기는 새 메시로 처음부터 나눈 차례가 지금 차례와 같을 때만 배치 자리를 지킨다
 * @details 같은 에셋의 새 메시(해시가 같다)는 자리가 그대로라 바꾼다. 첫 항목을 끝 항목의 에셋으로 바꾸면 해시로 뒤로 가므로 다시 나눈다.
 *          변이: 이웃 차례 확인(`canSwapMeshInPlace`)을 빼면 둘째 경우가 true 를 내 진다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, MeshSwapKeepsOrderOnlyWhenFreshPartitionAgrees )
{
    const vector<AssetID>    ids{ AssetID{ "test/swap_a.mesh" }, AssetID{ "test/swap_b.mesh" }, AssetID{ "test/swap_c.mesh" } };
    vector<shared_ptr<Mesh>> meshes;
    for ( const AssetID& id : ids )
    {
        meshes.push_back( MeshTestAccess::createForAsset( id, MeshCPUAccess::Keep ) );
    }
    GPUSceneBuilder      builder;
    const vector<uint32> orders = GPUSceneBuilderTestAccess::partitionOpaque( builder, meshes );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), orders.size() );

    bool bFreshKeeps = false;
    // 가운데 항목을 같은 에셋의 다른 메시로 — 해시가 같아 자리가 그대로다.
    const shared_ptr<Mesh> sameAsset = MeshTestAccess::createForAsset( ids[orders[1]], MeshCPUAccess::Keep );
    SW_EXPECT_TRUE( GPUSceneBuilderTestAccess::canSwapMeshInPlace( builder, meshes, 1u, sameAsset, bFreshKeeps ) );
    SW_EXPECT_TRUE( bFreshKeeps );
    // 첫 항목을 끝 항목의 에셋으로 — 해시가 가운데보다 커 뒤로 간다.
    const shared_ptr<Mesh> lastAsset = MeshTestAccess::createForAsset( ids[orders[2]], MeshCPUAccess::Keep );
    SW_EXPECT_FALSE( GPUSceneBuilderTestAccess::canSwapMeshInPlace( builder, meshes, 0u, lastAsset, bFreshKeeps ) );
    SW_EXPECT_FALSE( bFreshKeeps );
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 그림자 · 레이어를 바꾼 후보는 배치 키가 같아 배치를 다시 나누지 않고, 바뀐 플래그가 인스턴스 칸에 실린다
 * @details 변이: 플래그를 배치 키(`hasSameBatchKeyExceptMesh`)에 넣으면 그림자 토글마다 다시 나누고, `operator==` 에서 빼면 칸을 올리지 않아 GPU 가 옛 플래그로 거른다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, InstanceFlagChangeIsPayloadOnly )
{
    const uint32 noShadow = GPUInstance::makeFlags( true, false, true, GPUInstance::kDefaultLayerMask, shaderslot::kLightingChannelDefaultMask );
    uint32       uploaded = 0;
    SW_EXPECT_TRUE( GPUSceneBuilderTestAccess::isPayloadOnlyChange( GPUInstance::kDefaultFlags, noShadow, uploaded ) );
    SW_EXPECT_EQUAL( noShadow, uploaded );
    const uint32 layer5 = GPUInstance::makeFlags( true, true, true, 1u << 5, shaderslot::kLightingChannelDefaultMask );
    SW_EXPECT_TRUE( GPUSceneBuilderTestAccess::isPayloadOnlyChange( GPUInstance::kDefaultFlags, layer5, uploaded ) );
    SW_EXPECT_EQUAL( layer5, uploaded );
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 스킨 팔레트를 잡으로 나눠 채워도 항목 · 행 · 모프 가중이 원천 차례로 이어 붙인 것과 같다
 * @details 원천 수가 곧바로 나누는 문턱(4096) 이상이다. 변이: 자리를 누적합으로 정하지 않거나 항목 번호가 어긋나면 첫 행과 내용이 달라진다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, ParallelSkinPalettePublishMatchesSerial )
{
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() ); // 거짓이면 `FrameJob` 이 그 자리에서 돌려 합류를 빼도 통과한다
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() > 0 ); // 워커가 없으면 직렬끼리 견주게 된다

    constexpr uint32         kSourceCount = 6000u;
    vector<vector<float4x4>> palettes( kSourceCount );
    vector<vector<float32>>  weights( kSourceCount );
    for ( uint32 index = 0; index < kSourceCount; ++index )
    {
        palettes[index].resize( 1u + index % 3u );
        for ( size_t bone = 0; bone < palettes[index].size(); ++bone )
        {
            palettes[index][bone]._41 = static_cast<float32>( index );
            palettes[index][bone]._42 = static_cast<float32>( bone );
        }
        if ( index % 5u == 0u )
            weights[index] = vector<float32>{ -0.5f, 0.25f + static_cast<float32>( index ) * 0.00001f, 2.0f }; // 원본마다 다른 값
    }

    vector<GPUSkinPaletteCollector::PaletteSource> sources( kSourceCount );
    vector<float4>                                 expectedRows;
    vector<float32>                                expectedWeights;
    vector<uint32>                                 expectedFirstRows;
    vector<uint32>                                 expectedFirstWeights;
    for ( uint32 index = 0; index < kSourceCount; ++index )
    {
        GPUSkinPaletteCollector::PaletteSource& source = sources[index];
        source._pPalette                               = &palettes[index];
        source._pMorphWeights                           = &weights[index];
        source._pOwner                                 = nullptr;
        source._method                                 = index % 7u == 0u ? SkinningMethod::DualQuaternion : SkinningMethod::Linear;
        expectedFirstRows.push_back( static_cast<uint32>( expectedRows.size() ) );
        for ( const float4x4& bone : palettes[index] )
        {
            if ( source._method == SkinningMethod::DualQuaternion )
            {
                float3               scale{};
                const DualQuaternion dq = DualQuaternion::fromMatrix( bone, scale );
                expectedRows.push_back( float4{ dq._real._x, dq._real._y, dq._real._z, dq._real._w } );
                expectedRows.push_back( float4{ dq._dual._x, dq._dual._y, dq._dual._z, dq._dual._w } );
                expectedRows.push_back( float4{ scale._x, scale._y, scale._z, 0.0f } );
                continue;
            }
            for ( uint32 column = 0; column < 3u; ++column )
            {
                expectedRows.push_back( bone.getColumn( column ) );
            }
        }
        expectedFirstWeights.push_back( weights[index].empty() ? 0u : static_cast<uint32>( expectedWeights.size() ) );
        for ( const float32 weight : weights[index] )
        {
            expectedWeights.push_back( MathUtil::clamp( weight, 0.0f, 1.0f ) );
        }
    }

    GPUSkinPaletteCollector                        collector;
    GPUSceneSnapshot                               firstSnapshot;
    GPUSceneSnapshot                               snapshot;
    vector<GPUSkinPaletteCollector::PaletteSource> firstSources = sources;
    // 앞 채우기를 마치기 전에 다시 넘긴다. 변이: `publish` 가 앞 채우기를 기다리지 않으면 워커가 읽는 원본 목록이 바뀐다.
    test::ReflectedMethod<void( vector<GPUSkinPaletteCollector::PaletteSource>&, GPUSceneSnapshot& )>::call( collector, GPUSceneBuilderTestAccess::kPublishPalettes, firstSources, firstSnapshot );
    test::ReflectedMethod<void( vector<GPUSkinPaletteCollector::PaletteSource>&, GPUSceneSnapshot& )>::call( collector, GPUSceneBuilderTestAccess::kPublishPalettes, sources, snapshot );
    collector.finishPublish(); // 변이: 기다리지 않고 돌아오면 아래 행이 덜 채워져 있다
    collector.finishPublish(); // 두 번째는 아무 일도 하지 않는다

    SW_REQUIRE_TRUE( firstSnapshot._pSkinPaletteRows != nullptr );
    SW_REQUIRE_EQUAL( expectedRows.size(), firstSnapshot._pSkinPaletteRows->size() );
    SW_EXPECT_EQUAL( 0, Memory::compare( expectedRows.data(), firstSnapshot._pSkinPaletteRows->data(), expectedRows.size() * sizeof( float4 ) ) );

    SW_REQUIRE_TRUE( snapshot._pSkinPaletteRows != nullptr );
    SW_REQUIRE_TRUE( snapshot._pMorphWeights != nullptr );
    SW_REQUIRE_EQUAL( static_cast<size_t>( kSourceCount ), snapshot._skinPalettes.size() );
    SW_REQUIRE_EQUAL( expectedRows.size(), snapshot._pSkinPaletteRows->size() );
    SW_REQUIRE_EQUAL( expectedWeights.size(), snapshot._pMorphWeights->size() );
    SW_EXPECT_EQUAL( 0, Memory::compare( expectedRows.data(), snapshot._pSkinPaletteRows->data(), expectedRows.size() * sizeof( float4 ) ) );
    SW_EXPECT_EQUAL( 0, Memory::compare( expectedWeights.data(), snapshot._pMorphWeights->data(), expectedWeights.size() * sizeof( float32 ) ) );
    uint32 mismatchCount = 0;
    for ( uint32 index = 0; index < kSourceCount; ++index )
    {
        const GPUSkinPalette& entry = snapshot._skinPalettes[index];
        mismatchCount += entry._firstRow != expectedFirstRows[index] ? 1u : 0u;
        mismatchCount += entry._firstMorphWeight != expectedFirstWeights[index] ? 1u : 0u;
        mismatchCount += entry._morphWeightCount != static_cast<uint32>( weights[index].size() ) ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 0u, mismatchCount );
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 정적 그림자 세대는 정적 메시가 들어오고 빠질 때만 오른다
 * @details 움직이는 메시가 생기고 사라져도 그대로다. 변이: 지난 정적 기록(`_staticPrimitives`)을 빼면 정적을 끄거나 지운 칸이 세대를 올리지 않아 진다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, StaticShadowGenerationFollowsStaticSlotsOnly )
{
    GameObjectManager manager;
    GameObject*       pStaticObject = manager.createGameObject( hashed_string( "StaticShadow" ) );
    GameObject*       pMovingObject = manager.createGameObject( hashed_string( "MovingShadow" ) );
    SW_REQUIRE_NOT_NULL( pStaticObject );
    SW_REQUIRE_NOT_NULL( pMovingObject );
    MeshComponent* pStatic = pStaticObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pStatic );
    SW_REQUIRE_NOT_NULL( pMovingObject->addComponent<MeshComponent>() );
    pStatic->setStatic( true );
    manager.mergePendingAdds();
    PrimitiveRegistry& registry = manager.getPrimitiveRegistry();

    GPUSceneBuilder builder;
    const uint64    first = GPUSceneBuilderTestAccess::readStaticShadowGeneration( builder, registry );
    manager.destroyGameObject( pMovingObject );
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_EQUAL( first, GPUSceneBuilderTestAccess::readStaticShadowGeneration( builder, registry ) );

    pStatic->setStatic( false );
    SW_EXPECT_EQUAL( first + 1, GPUSceneBuilderTestAccess::readStaticShadowGeneration( builder, registry ) );
    pStatic->setStatic( true );
    SW_EXPECT_EQUAL( first + 2, GPUSceneBuilderTestAccess::readStaticShadowGeneration( builder, registry ) );
    manager.destroyGameObject( pStaticObject );
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_EQUAL( first + 3, GPUSceneBuilderTestAccess::readStaticShadowGeneration( builder, registry ) );
}

SW_TEST_FILE_END()

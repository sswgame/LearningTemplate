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
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUInstanceHighlight.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneBuilder.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUTestBatch.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGPUSceneBuilderPartition )

using namespace sw;

/** @brief 안을 보는 테스트 창구입니다(`PROPERTY( Transient )` 칸을 읽고 `FUNCTION( DevOnly )` 를 부른다). */
struct GPUSceneBuilderTestAccess
{
    static constexpr const utf8* kScratchCandidateField   = "_listScratchCandidate";
    static constexpr const utf8* kPrimitiveToCandidate    = "_listPrimitiveToCandidate";
    static constexpr const utf8* kScratchOpaqueIndexField = "_listScratchOpaqueIndex";
    static constexpr const utf8* kRebuildPartitionTables  = "rebuildPartitionTables";
    static constexpr const utf8* kCanSwapMeshInPlace      = "canSwapMeshInPlace";
    static constexpr const utf8* kIsRankTieKey            = "isRankTieKey";
    static constexpr const utf8* kFillPayload             = "fillPayload";
    static constexpr const utf8* kDirtyPrimitiveField     = "_listDirtyPrimitive";
    static constexpr const utf8* kUpdateStaticShadow      = "updateStaticShadowGeneration";
    static constexpr const utf8* kFillPayloads            = "fillPayloadsAndPartition";
    static constexpr const utf8* kRebuildBatches          = "rebuildBatches";
    static constexpr const utf8* kPublishInstances        = "publishInstances";
    static constexpr const utf8* kMembershipEnter         = "_listMembershipEnter";
    static constexpr const utf8* kMembershipLeave         = "_listMembershipLeave";
    static constexpr const utf8* kHighlightStale          = "_bBatchHighlightStale";
    static constexpr const utf8* kPublishPalettes         = "publish"; ///< `GPUSkinPaletteCollector`

    /** @brief `populateSlots` 의 칸 값 — 실리지 않은 칸입니다. 그 밖의 값은 그 칸 후보의 `_highlight` 입니다. */
    static constexpr uint32 kAbsent = constant::invalid_index::kUint32;

    /**
     * @brief 메시 · 머티리얼 하나를 쓰는 후보를 칸마다 싣고 한 빌드를 돌립니다.
     * @param bPatch 참이면 @p listEnter · @p listLeave 를 드나든 칸으로 알려 구성원 고치기를 해 봅니다.
     * @return 발행 직전에 배치 강조 비트를 다시 세야 했으면 true 입니다.
     */
    static bool populateSlots( GPUSceneBuilder& builder, const shared_ptr<Mesh>& pMesh, const shared_ptr<Material>& pMaterial, const vector<uint32>& listSlot, bool bPatch,
                            const vector<uint32>& listEnter = {}, const vector<uint32>& listLeave = {} )
    {
        auto& listCandidate          = test::ReflectedFieldRead::edit<vector<GPUSceneBuilder::DrawCandidate>>( builder, kScratchCandidateField );
        auto& listPrimitiveCandidate = test::ReflectedFieldRead::edit<vector<uint32>>( builder, kPrimitiveToCandidate );
        listCandidate.clear();
        listPrimitiveCandidate.clear();
        for ( uint32 slot = 0; slot < static_cast<uint32>( listSlot.size() ); ++slot )
        {
            const bool                     bIncluded = listSlot[slot] != kAbsent;
            GPUSceneBuilder::DrawCandidate candidate;
            if ( bIncluded )
            {
                candidate._mesh      = pMesh;
                candidate._material  = pMaterial;
                candidate._blendMode = static_cast<uint32>( BlendMode::Opaque );
                candidate._highlight = listSlot[slot];
            }
            listCandidate.push_back( std::move( candidate ) );
            listPrimitiveCandidate.push_back( bIncluded ? slot : kAbsent );
        }
        test::ReflectedFieldRead::edit<vector<uint32>>( builder, kMembershipEnter ) = listEnter;
        test::ReflectedFieldRead::edit<vector<uint32>>( builder, kMembershipLeave ) = listLeave;
        test::ReflectedMethod<void( bool, bool )>::call( builder, kFillPayloads, false, bPatch );
        test::ReflectedMethod<void( const float3&, bool, bool, bool )>::call( builder, kRebuildBatches, float3{}, false, bPatch, bPatch );
        const bool bHighlightStale = test::ReflectedFieldRead::edit<uint8>( builder, kHighlightStale ) != SW_FALSE;
        test::ReflectedMethod<void()>::call( builder, kPublishInstances );
        return bHighlightStale;
    }

    /** @brief 고친 빌더의 인스턴스 칸 · 차례 · 배치 수 · 강조 비트가 처음부터 지은 빌더와 같으면 true 입니다. */
    static bool isSameAsFreshBuild( GPUSceneBuilder& patched, const shared_ptr<Mesh>& pMesh, const shared_ptr<Material>& pMaterial, const vector<uint32>& listSlot )
    {
        GPUSceneBuilder fresh;
        populateSlots( fresh, pMesh, pMaterial, listSlot, false );
        GPUSceneSnapshot patchedSnapshot;
        GPUSceneSnapshot freshSnapshot;
        patched.exportCPUSnapshot( patchedSnapshot );
        fresh.exportCPUSnapshot( freshSnapshot );

        const vector<GPUInstance>& listPatched = patchedSnapshot.getInstances();
        const vector<GPUInstance>& listFresh   = freshSnapshot.getInstances();
        const bool                 bSameSize   = listPatched.size() == listFresh.size() && patchedSnapshot.getAllBatches().size() == 1 && freshSnapshot.getAllBatches().size() == 1;
        const bool bHasOrder = patchedSnapshot._pListInstanceSlot != nullptr && freshSnapshot._pListInstanceSlot != nullptr;
        if ( bSameSize == false || bHasOrder == false )
            return false;
        const GPUMeshBatch& patchedBatch = patchedSnapshot.getAllBatches()[0];
        const GPUMeshBatch& freshBatch   = freshSnapshot.getAllBatches()[0];
        return Memory::compare( listPatched.data(), listFresh.data(), listFresh.size() * sizeof( GPUInstance ) ) == 0 &&
               *patchedSnapshot._pListInstanceSlot == *freshSnapshot._pListInstanceSlot && patchedBatch._instanceCount == freshBatch._instanceCount &&
               patchedBatch._highlightStyleMask == freshBatch._highlightStyleMask && patchedSnapshot._highlightStyleMask == freshSnapshot._highlightStyleMask;
    }
    /** @brief 지금까지 빌드한 결과를 내보낸 스냅샷입니다. 쥐고 있는 동안 그 차례 목록은 다시 쓰이지 않습니다. */
    static GPUSceneSnapshot capture( GPUSceneBuilder& builder )
    {
        GPUSceneSnapshot snapshot;
        builder.exportCPUSnapshot( snapshot );
        return snapshot;
    }
    /** @brief @p current 가 새 차례 목록을 싣고 @p previous 의 목록을 기준으로 삼았으며, 바뀐 구간만 덮으면 새 목록이 되면 true 입니다. */
    static bool isOrderPublishedOver( const GPUSceneSnapshot& previous, const GPUSceneSnapshot& current )
    {
        const bool bNewList  = previous._pListInstanceSlot != nullptr && current._pListInstanceSlot != previous._pListInstanceSlot;
        const bool bSameBase = current._pListInstanceSlotBase == previous._pListInstanceSlot;
        if ( bNewList == false || bSameBase == false )
            return false;
        return test::GPUTestBatch::isSameAfterRanges( *previous._pListInstanceSlot, *current._pListInstanceSlot, current._listDirtyOrderRange );
    }
    /** @brief 마지막 빌드가 전체 방출이 아니라 바뀐 칸 구간만 실었으면 true 입니다(구성원 고치기가 됐다). */
    static bool isPartialUpload( GPUSceneBuilder& builder )
    {
        GPUSceneSnapshot snapshot;
        builder.exportCPUSnapshot( snapshot );
        return snapshot._bAllInstancesDirty == SW_FALSE;
    }

    /** @brief 레지스트리의 더티 칸을 가져와 정적 그림자 세대를 맞추고 그 값을 돌려줍니다. */
    static uint64 readStaticShadowGeneration( GPUSceneBuilder& builder, PrimitiveRegistry& registry )
    {
        vector<uint32> listTransformDirty;
        registry.consumeDirty( test::ReflectedFieldRead::edit<vector<uint32>>( builder, kDirtyPrimitiveField ), listTransformDirty );
        test::ReflectedMethod<void( const PrimitiveRegistry& )>::call( builder, kUpdateStaticShadow, registry );
        GPUSceneSnapshot snapshot;
        builder.exportCPUSnapshot( snapshot );
        return snapshot._staticShadowGeneration;
    }

    /** @brief 칸마다 메시 하나인 불투명 후보(머티리얼 없음)를 싣고 나누기를 돌린 뒤, 정렬된 후보 칸 번호를 돌려줍니다. */
    static vector<uint32> partitionOpaque( GPUSceneBuilder& builder, const vector<shared_ptr<Mesh>>& listMeshPerSlot )
    {
        auto& listCandidate          = test::ReflectedFieldRead::edit<vector<GPUSceneBuilder::DrawCandidate>>( builder, kScratchCandidateField );
        auto& listPrimitiveCandidate = test::ReflectedFieldRead::edit<vector<uint32>>( builder, kPrimitiveToCandidate );
        listCandidate.clear();
        listPrimitiveCandidate.clear();
        for ( uint32 slot = 0; slot < static_cast<uint32>( listMeshPerSlot.size() ); ++slot )
        {
            GPUSceneBuilder::DrawCandidate candidate;
            candidate._mesh      = listMeshPerSlot[slot];
            candidate._blendMode = static_cast<uint32>( BlendMode::Opaque );
            listCandidate.push_back( std::move( candidate ) );
            listPrimitiveCandidate.push_back( slot );
        }
        test::ReflectedMethod<void()>::call( builder, kRebuildPartitionTables );
        return test::ReflectedFieldRead::edit<vector<uint32>>( builder, kScratchOpaqueIndexField );
    }
    /**
     * @brief @p listMeshPerSlot 을 나눈 뒤 정렬 항목 @p entryIndex 의 후보 메시를 @p pNewMesh 로 바꾸고, 메시 바꾸기가 차례를 지킨다고 보는지 돌려줍니다.
     * @param outbFreshKeepsOrder 바꾼 후보로 처음부터 다시 나눈 차례가 바꾸기 전 차례와 같으면 true 입니다.
     */
    static bool canSwapMeshInPlace( GPUSceneBuilder& builder, const vector<shared_ptr<Mesh>>& listMeshPerSlot, uint32 entryIndex, const shared_ptr<Mesh>& pNewMesh,
                                    bool& outbFreshKeepsOrder )
    {
        const vector<uint32> listBefore                                                                                               = partitionOpaque( builder, listMeshPerSlot );
        test::ReflectedFieldRead::edit<vector<GPUSceneBuilder::DrawCandidate>>( builder, kScratchCandidateField )[listBefore[entryIndex]]._mesh = pNewMesh;
        const bool bKeeps                                                                                                             = test::ReflectedMethod<bool( uint32 )>::call( builder, kCanSwapMeshInPlace, entryIndex );
        test::ReflectedMethod<void()>::call( builder, kRebuildPartitionTables );
        outbFreshKeepsOrder = test::ReflectedFieldRead::edit<vector<uint32>>( builder, kScratchOpaqueIndexField ) == listBefore;
        return bKeeps;
    }
    /** @brief 지난 나누기에서 순위가 차례를 가른 주소(`_uniqueRankTieAddress`)에 @p pMesh 가 있으면 true 입니다. 구성원 고치기는 이 메시의 칸이 드나들면 다시 나눈다. */
    static bool isRankTieMesh( const GPUSceneBuilder& builder, Mesh* pMesh )
    {
        GPUSceneBuilder::SortKey key;
        key._pMesh = pMesh;
        return test::ReflectedMethod<bool( const GPUSceneBuilder::SortKey& )>::call( builder, kIsRankTieKey, key );
    }
    /**
     * @brief 패스 · 레이어 플래그만 다른 두 후보가 배치 키는 같고 내용만 다른지(제자리 갱신 길), 그리고 칸에 실리는 플래그를 돌려줍니다.
     * @details 배치 키가 같으면 빌더는 배치를 다시 나누지 않고 바뀐 칸만 올린다(`refreshInstancesInPlace`).
     */
    static bool isPayloadOnlyChange( uint32 flagsBefore, uint32 flagsAfter, uint32& outUploadedFlags )
    {
        GPUSceneBuilder::DrawCandidate before;
        before._mesh                         = Mesh::create( MeshCPUAccess::Keep );
        before._blendMode                    = static_cast<uint32>( BlendMode::Opaque );
        before._instanceFlags                = flagsBefore;
        GPUSceneBuilder::DrawCandidate after = before;
        after._instanceFlags                 = flagsAfter;
        GPUInstance uploaded;
        test::ReflectedMethod<void( const GPUSceneBuilder::DrawCandidate&, GPUInstance& )>::callStatic<GPUSceneBuilder>( kFillPayload, after, uploaded );
        outUploadedFlags = uploaded._instanceFlags;
        return before.hasSameBatchKey( after ) && before != after;
    }
};

/**
 * @brief [GPUSceneBuilderPartitionTest] 구성원 고치기의 결과는 처음부터 지은 것과 같고, 배치 강조 비트는 강조 있는 칸이 드나들 때만 다시 센다
 * @details 변이: 배치에 강조가 있다는 이유로 다시 세면 첫 고치기의 `SW_EXPECT_FALSE` 가 지고, 빠지는 칸의 강조를 안 보면 둘째 고치기 뒤 강조 비트가 남는다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, MembershipPatchMatchesFreshBuild )
{
    using Access                        = GPUSceneBuilderTestAccess;
    const shared_ptr<Mesh>     pMesh    = Mesh::create( MeshCPUAccess::Keep );
    const shared_ptr<Material> material = Material::create();
    const uint32               outline  = GPUInstanceHighlight::pack( InstanceHighlightStyle::Outline, float3{ 1.0f, 0.5f, 0.0f } );
    constexpr uint32           kAbsent  = Access::kAbsent;

    GPUSceneBuilder builder;
    Access::populateSlots( builder, pMesh, material, vector<uint32>{ 0u, 0u, outline, 0u }, false );

    // 강조 없는 칸 1 이 빠지고 칸 4 가 들어온다.
    const vector<uint32> listFirst{ 0u, kAbsent, outline, 0u, 0u };
    GPUSceneSnapshot previous = Access::capture( builder );
    SW_EXPECT_FALSE( Access::populateSlots( builder, pMesh, material, listFirst, true, vector<uint32>{ 4u }, vector<uint32>{ 1u } ) );
    SW_EXPECT_TRUE( Access::isOrderPublishedOver( previous, Access::capture( builder ) ) );
    SW_EXPECT_TRUE( Access::isPartialUpload( builder ) );
    SW_EXPECT_TRUE( Access::isSameAsFreshBuild( builder, pMesh, material, listFirst ) );

    // 강조한 칸 2 가 빠진다.
    const vector<uint32> listSecond{ 0u, kAbsent, kAbsent, 0u, 0u };
    previous = Access::capture( builder );
    SW_EXPECT_TRUE( Access::populateSlots( builder, pMesh, material, listSecond, true, vector<uint32>{}, vector<uint32>{ 2u } ) );
    SW_EXPECT_TRUE( Access::isOrderPublishedOver( previous, Access::capture( builder ) ) );
    SW_EXPECT_TRUE( Access::isPartialUpload( builder ) );
    SW_EXPECT_TRUE( Access::isSameAsFreshBuild( builder, pMesh, material, listSecond ) );

    // 처음부터 다시 나눠도(고치기 아님) 새 목록의 기준은 앞 발행본이다.
    previous = Access::capture( builder );
    (void)Access::populateSlots( builder, pMesh, material, listFirst, false );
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
    const vector<uint32> listOrder = GPUSceneBuilderTestAccess::partitionOpaque( builder, vector<shared_ptr<Mesh>>{ meshA, meshB, meshA } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listOrder.size() );
    SW_EXPECT_EQUAL( 0u, listOrder[0] );
    SW_EXPECT_EQUAL( 2u, listOrder[1] );
    SW_EXPECT_EQUAL( 1u, listOrder[2] );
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
    auto            orderAssets = [&builder]( const vector<shared_ptr<Mesh>>& listMeshPerSlot )
    {
        const vector<uint32> listOrder = GPUSceneBuilderTestAccess::partitionOpaque( builder, listMeshPerSlot );
        vector<string>       listAsset;
        for ( const uint32 slot : listOrder )
        {
            listAsset.push_back( listMeshPerSlot[slot]->getSourceAsset().str() );
        }
        return listAsset;
    };
    const shared_ptr<Mesh> meshA1     = Mesh::createForAsset( idA, MeshCPUAccess::Keep );
    const shared_ptr<Mesh> meshB1     = Mesh::createForAsset( idB, MeshCPUAccess::Keep );
    const vector<string>   listFirst  = orderAssets( vector<shared_ptr<Mesh>>{ meshA1, meshB1, meshA1, meshB1 } );
    const shared_ptr<Mesh> meshA2     = Mesh::createForAsset( idA, MeshCPUAccess::Keep );
    const shared_ptr<Mesh> meshB2     = Mesh::createForAsset( idB, MeshCPUAccess::Keep );
    const vector<string>   listSecond = orderAssets( vector<shared_ptr<Mesh>>{ meshB2, meshA2, meshB2, meshA2 } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), listSecond.size() );
    SW_EXPECT_TRUE( listFirst == listSecond );
    SW_EXPECT_TRUE( listSecond[0] == listSecond[1] ); // 같은 메시는 이웃한다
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
    const vector<uint32> listHighFirst = GPUSceneBuilderTestAccess::partitionOpaque( builderHighFirst, vector<shared_ptr<Mesh>>{ meshHigh, meshLow, meshLow, meshHigh } );
    const vector<uint32> listLowFirst  = GPUSceneBuilderTestAccess::partitionOpaque( builderLowFirst, vector<shared_ptr<Mesh>>{ meshLow, meshHigh, meshHigh, meshLow } );
    const vector<uint32> listExpected{ 0u, 3u, 1u, 2u };
    SW_REQUIRE_EQUAL( listExpected.size(), listHighFirst.size() );
    SW_REQUIRE_EQUAL( listExpected.size(), listLowFirst.size() );
    for ( size_t index = 0; index < listExpected.size(); ++index )
    {
        SW_EXPECT_EQUAL( listExpected[index], listHighFirst[index] );
        SW_EXPECT_EQUAL( listExpected[index], listLowFirst[index] );
    }
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 메시 바꾸기는 새 메시로 처음부터 나눈 차례가 지금 차례와 같을 때만 배치 자리를 지킨다
 * @details 같은 에셋의 새 메시(해시가 같다)는 자리가 그대로라 바꾼다. 첫 항목을 끝 항목의 에셋으로 바꾸면 해시로 뒤로 가므로 다시 나눈다.
 *          변이: 이웃 차례 확인(`canSwapMeshInPlace`)을 빼면 둘째 경우가 true 를 내 진다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, MeshSwapKeepsOrderOnlyWhenFreshPartitionAgrees )
{
    const vector<AssetID>    listID{ AssetID{ "test/swap_a.mesh" }, AssetID{ "test/swap_b.mesh" }, AssetID{ "test/swap_c.mesh" } };
    vector<shared_ptr<Mesh>> listMesh;
    for ( const AssetID& id : listID )
    {
        listMesh.push_back( Mesh::createForAsset( id, MeshCPUAccess::Keep ) );
    }
    GPUSceneBuilder      builder;
    const vector<uint32> listOrder = GPUSceneBuilderTestAccess::partitionOpaque( builder, listMesh );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listOrder.size() );

    bool bFreshKeeps = false;
    // 가운데 항목을 같은 에셋의 다른 메시로 — 해시가 같아 자리가 그대로다.
    const shared_ptr<Mesh> sameAsset = Mesh::createForAsset( listID[listOrder[1]], MeshCPUAccess::Keep );
    SW_EXPECT_TRUE( GPUSceneBuilderTestAccess::canSwapMeshInPlace( builder, listMesh, 1u, sameAsset, bFreshKeeps ) );
    SW_EXPECT_TRUE( bFreshKeeps );
    // 첫 항목을 끝 항목의 에셋으로 — 해시가 가운데보다 커 뒤로 간다.
    const shared_ptr<Mesh> lastAsset = Mesh::createForAsset( listID[listOrder[2]], MeshCPUAccess::Keep );
    SW_EXPECT_FALSE( GPUSceneBuilderTestAccess::canSwapMeshInPlace( builder, listMesh, 0u, lastAsset, bFreshKeeps ) );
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
    vector<vector<float4x4>> listPalette( kSourceCount );
    vector<vector<float32>>  listWeight( kSourceCount );
    for ( uint32 index = 0; index < kSourceCount; ++index )
    {
        listPalette[index].resize( 1u + index % 3u );
        for ( size_t bone = 0; bone < listPalette[index].size(); ++bone )
        {
            listPalette[index][bone]._41 = static_cast<float32>( index );
            listPalette[index][bone]._42 = static_cast<float32>( bone );
        }
        if ( index % 5u == 0u )
            listWeight[index] = vector<float32>{ -0.5f, 0.25f + static_cast<float32>( index ) * 0.00001f, 2.0f }; // 원본마다 다른 값
    }

    vector<GPUSkinPaletteCollector::PaletteSource> listSource( kSourceCount );
    vector<float4>                                 listExpectedRow;
    vector<float32>                                listExpectedWeight;
    vector<uint32>                                 listExpectedFirstRow;
    vector<uint32>                                 listExpectedFirstWeight;
    for ( uint32 index = 0; index < kSourceCount; ++index )
    {
        GPUSkinPaletteCollector::PaletteSource& source = listSource[index];
        source._pPalette                               = &listPalette[index];
        source._pListMorphWeight                           = &listWeight[index];
        source._pOwner                                 = nullptr;
        source._method                                 = index % 7u == 0u ? SkinningMethod::DualQuaternion : SkinningMethod::Linear;
        listExpectedFirstRow.push_back( static_cast<uint32>( listExpectedRow.size() ) );
        for ( const float4x4& bone : listPalette[index] )
        {
            if ( source._method == SkinningMethod::DualQuaternion )
            {
                float3               scale{};
                const DualQuaternion dq = DualQuaternion::fromMatrix( bone, scale );
                listExpectedRow.push_back( float4{ dq._real._x, dq._real._y, dq._real._z, dq._real._w } );
                listExpectedRow.push_back( float4{ dq._dual._x, dq._dual._y, dq._dual._z, dq._dual._w } );
                listExpectedRow.push_back( float4{ scale._x, scale._y, scale._z, 0.0f } );
                continue;
            }
            for ( uint32 column = 0; column < 3u; ++column )
            {
                listExpectedRow.push_back( bone.getColumn( column ) );
            }
        }
        listExpectedFirstWeight.push_back( listWeight[index].empty() ? 0u : static_cast<uint32>( listExpectedWeight.size() ) );
        for ( const float32 weight : listWeight[index] )
        {
            listExpectedWeight.push_back( MathUtil::clamp( weight, 0.0f, 1.0f ) );
        }
    }

    GPUSkinPaletteCollector                        collector;
    GPUSceneSnapshot                               firstSnapshot;
    GPUSceneSnapshot                               snapshot;
    vector<GPUSkinPaletteCollector::PaletteSource> listFirstSource = listSource;
    // 앞 채우기를 마치기 전에 다시 넘긴다. 변이: `publish` 가 앞 채우기를 기다리지 않으면 워커가 읽는 원본 목록이 바뀐다.
    test::ReflectedMethod<void( vector<GPUSkinPaletteCollector::PaletteSource>&, GPUSceneSnapshot& )>::call( collector, GPUSceneBuilderTestAccess::kPublishPalettes, listFirstSource, firstSnapshot );
    test::ReflectedMethod<void( vector<GPUSkinPaletteCollector::PaletteSource>&, GPUSceneSnapshot& )>::call( collector, GPUSceneBuilderTestAccess::kPublishPalettes, listSource, snapshot );
    collector.finishPublish(); // 변이: 기다리지 않고 돌아오면 아래 행이 덜 채워져 있다
    collector.finishPublish(); // 두 번째는 아무 일도 하지 않는다

    SW_REQUIRE_TRUE( firstSnapshot._pListSkinPaletteRow != nullptr );
    SW_REQUIRE_EQUAL( listExpectedRow.size(), firstSnapshot._pListSkinPaletteRow->size() );
    SW_EXPECT_EQUAL( 0, Memory::compare( listExpectedRow.data(), firstSnapshot._pListSkinPaletteRow->data(), listExpectedRow.size() * sizeof( float4 ) ) );

    SW_REQUIRE_TRUE( snapshot._pListSkinPaletteRow != nullptr );
    SW_REQUIRE_TRUE( snapshot._pListMorphWeight != nullptr );
    SW_REQUIRE_EQUAL( static_cast<size_t>( kSourceCount ), snapshot._listSkinPalette.size() );
    SW_REQUIRE_EQUAL( listExpectedRow.size(), snapshot._pListSkinPaletteRow->size() );
    SW_REQUIRE_EQUAL( listExpectedWeight.size(), snapshot._pListMorphWeight->size() );
    SW_EXPECT_EQUAL( 0, Memory::compare( listExpectedRow.data(), snapshot._pListSkinPaletteRow->data(), listExpectedRow.size() * sizeof( float4 ) ) );
    SW_EXPECT_EQUAL( 0, Memory::compare( listExpectedWeight.data(), snapshot._pListMorphWeight->data(), listExpectedWeight.size() * sizeof( float32 ) ) );
    uint32 mismatchCount = 0;
    for ( uint32 index = 0; index < kSourceCount; ++index )
    {
        const GPUSkinPalette& entry = snapshot._listSkinPalette[index];
        mismatchCount += entry._firstRow != listExpectedFirstRow[index] ? 1u : 0u;
        mismatchCount += entry._firstMorphWeight != listExpectedFirstWeight[index] ? 1u : 0u;
        mismatchCount += entry._morphWeightCount != static_cast<uint32>( listWeight[index].size() ) ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 0u, mismatchCount );
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 정적 그림자 세대는 정적 메시가 들어오고 빠질 때만 오른다
 * @details 움직이는 메시가 생기고 사라져도 그대로다. 변이: 지난 정적 기록(`_listStaticPrimitive`)을 빼면 정적을 끄거나 지운 칸이 세대를 올리지 않아 진다.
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

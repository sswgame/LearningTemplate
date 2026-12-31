/**
 * @file TestGPUSceneBuilderPartition.cpp
 * @brief 불투명 나누기 정렬(`GPUSceneBuilder::rebuildPartitionTables`)의 동률 순서, 후보 배치 키 · 내용의 경계, 구성원 고치기가 새로 지은 것과 같은지입니다. 씬 없이 후보를 직접 채워 돌린다.
 * @details 띠 · 차례 · 퍼뮤테이션이 같은 후보는 머티리얼 · 메시의 에셋 id 해시로 줄 서고, 해시가 같은 다른 주소(절차 메시)만 그 주소를 처음 쓴 칸 번호로 가른다.
 *          힙 주소 순서로 서면 같은 장면이 프로세스마다 다른 그리기 순서를 낸다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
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
#include "Engine/Rendering/Renderer/Scene/GPUInstanceHighlight.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneBuilder.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshTestShapes.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUSceneBuilderTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUTestBatch.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGPUSceneBuilderPartition )

using namespace sw;

namespace
{
    /** @struct MeshTestAccess @brief `Mesh` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshTestAccess
    {
        static constexpr const utf8* kCreateForAsset = "createForAsset";

        static shared_ptr<Mesh> createForAsset( const AssetID& sourceAsset, MeshCPUAccess cpuAccess ) { return test::ReflectedMethod<shared_ptr<Mesh>( const AssetID&, MeshCPUAccess )>::callStatic<Mesh>( kCreateForAsset, sourceAsset, cpuAccess ); }
    };

    /** @struct StaticShadowFixture @brief 레지스트리의 더티 칸을 가져와 정적 그림자 세대를 맞추는 기록과 스냅샷입니다. */
    struct StaticShadowFixture
    {
        GPUSceneBuilder::StaticShadowTracker _tracker;
        GPUSceneSnapshot                     _snapshot;

        uint64 update( PrimitiveRegistry& registry )
        {
            vector<uint32> listDirty;
            vector<uint32> listTransformDirty;
            registry.consumeDirty( listDirty, listTransformDirty );
            _tracker.updatePrimitives( registry, listDirty, listTransformDirty, _snapshot );
            return _snapshot._staticShadowGeneration;
        }
    };

    /** @struct KeyChangeFixture @brief 칸의 메시를 바꿔 가며 구성원 고치기를 돌리고, 단계마다 처음부터 지은 빌더와 견줍니다. */
    struct KeyChangeFixture
    {
        using Access = GPUSceneBuilderTestAccess;

        GPUSceneBuilder          _builder;
        shared_ptr<Material>     _material{ Material::create() };
        vector<shared_ptr<Mesh>> _listMeshPerSlot;

        explicit KeyChangeFixture( vector<shared_ptr<Mesh>> listMeshPerSlot )
            : _listMeshPerSlot{ std::move( listMeshPerSlot ) }
        {
            Access::populateMeshes( _builder, _listMeshPerSlot, _material, Access::kAbsent );
        }

        /** @brief 칸 @p slot 의 메시를 @p pMesh(널이면 뺀다)로 바꾸고 고친 결과가 전체 재분할과 같은지, 다시 나누지 않았는지 봅니다. 끝 다음 칸이면 새로 붙입니다. */
        void replace( uint32 slot, const shared_ptr<Mesh>& pMesh )
        {
            const bool bWasIncluded = slot < _listMeshPerSlot.size() && _listMeshPerSlot[slot] != nullptr;
            if ( slot >= _listMeshPerSlot.size() )
                _listMeshPerSlot.resize( slot + 1u );
            _listMeshPerSlot[slot]          = pMesh;
            const GPUSceneSnapshot previous = Access::capture( _builder );
            Access::populateMeshes( _builder, _listMeshPerSlot, _material, Access::kAbsent, true, pMesh != nullptr ? vector<uint32>{ slot } : vector<uint32>{},
                                    bWasIncluded ? vector<uint32>{ slot } : vector<uint32>{} );
            const GPUSceneSnapshot current = Access::capture( _builder );
            GPUSceneBuilder        fresh;
            Access::populateMeshes( fresh, _listMeshPerSlot, _material, Access::kAbsent );
            SW_EXPECT_TRUE( current._bAllInstancesDirty == SW_FALSE );
            SW_EXPECT_TRUE( Access::isSameScene( current, Access::capture( fresh ) ) );
            SW_EXPECT_TRUE( Access::isSameAfterDirtyRanges( previous, current ) );
            SW_EXPECT_TRUE( current._pListInstanceSlot == previous._pListInstanceSlot || Access::isOrderPublishedOver( previous, current ) );
        }
    };

    /** @brief 낮은 단계 하나(사각형의 인덱스 @p indexCount 개)를 메시에 둡니다. 부를 때마다 내용 토큰이 바뀝니다. */
    void setSingleLOD( Mesh& mesh, uint32 indexCount )
    {
        MeshLODLevel level{};
        level._listVertex = test::MeshTestShapes::makeQuadVertices();
        level._listIndex  = vector<uint32>{ 0, 1, 2, 0, 2, 3 };
        level._listIndex.resize( indexCount );
        level._error = 0.1f;
        SW_EXPECT_TRUE( mesh.setLODs( vector<MeshLODLevel>{ level } ) );
    }
} // namespace

/**
 * @brief [GPUSceneBuilderPartitionTest] 칸의 메시가 바뀌어 배치가 생기고 비고 자리를 바꿔도, 다시 나누지 않고 고친 결과가 전체 재분할과 같다
 * @details 캐릭터 외형 교체의 모양이다 — 합친 메시는 에셋 해시가 0 이라 순위(처음 쓴 칸)가 차례를 정하고, 새 메시마다 배치가 하나 생기고 옛 배치가 빈다.
 *          변이: 배치를 다시 줄 세우지 않으면 첫 단계의 차례가 갈리고, 번호가 바뀐 배치의 칸을 다시 쓰지 않으면 인스턴스 바이트가 갈린다. 전체 재분할로 떨어지면 `_bAllInstancesDirty` 가 선다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, KeyChangePatchMatchesFullRepartition )
{
    vector<shared_ptr<Mesh>> listMerged;
    for ( uint32 index = 0; index < 5u; ++index )
    {
        listMerged.push_back( Mesh::create( MeshCPUAccess::Keep ) );
    }
    vector<shared_ptr<Mesh>> listAsset;
    for ( const utf8* pPath : { "test/key_a.mesh", "test/key_b.mesh", "test/key_c.mesh" } )
    {
        listAsset.push_back( MeshTestAccess::createForAsset( AssetID{ pPath }, MeshCPUAccess::Keep ) );
    }
    KeyChangeFixture fixture{
        vector<shared_ptr<Mesh>>{ listMerged[0], listAsset[0], listMerged[1], listMerged[0], listAsset[0], listAsset[2] }
    };

    fixture.replace( 0u, listMerged[2] ); // 남은 listMerged[0] 의 처음 쓴 칸이 0 → 3 으로 밀려 순위가 뒤집힌다
    fixture.replace( 2u, listMerged[3] ); // 옛 배치가 비고 새 배치가 그 자리에 든다
    fixture.replace( 4u, listAsset[1] );  // 해시가 정한 자리(가운데일 수 있다)에 새 배치가 낀다
    fixture.replace( 5u, listAsset[1] );  // 있던 배치로 옮기고 옛 배치가 빈다
    fixture.replace( 3u, nullptr );       // 지우기만 해도 배치가 빈다
    fixture.replace( 3u, listMerged[4] ); // 구멍에 새 키가 든다
    fixture.replace( 6u, listMerged[2] ); // 끝에 붙은 칸이 순위로 갈린 배치에 든다
}

/**
 * @brief [GPUSceneBuilderPartitionTest] GPU LOD 그룹이 드나들거나 메시가 제자리에서 다시 읽혀도 단계 배치가 전체 재분할과 같다
 * @details 변이: 나누기 키에서 LOD 내용 토큰을 빼면 셋째 단계가 옛 단계 구간의 배치에 다시 들어가 `_indexCount` 가 갈린다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, KeyChangePatchRebuildsLODLevelBatches )
{
    const shared_ptr<Mesh> pLODMesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( pLODMesh->setGeometry( test::MeshTestShapes::makeQuadVertices(), vector<uint32>{ 0, 1, 2, 0, 2, 3 } ) );
    setSingleLOD( *pLODMesh, 3u );
    const shared_ptr<Mesh> pFirst  = Mesh::create( MeshCPUAccess::Keep );
    const shared_ptr<Mesh> pSecond = Mesh::create( MeshCPUAccess::Keep );
    KeyChangeFixture       fixture{
        vector<shared_ptr<Mesh>>{ pFirst, pSecond, pSecond }
    };

    fixture.replace( 1u, pLODMesh ); // 그룹이 가운데에 끼고 뒤 배치의 번호가 단계 배치까지 둘 밀린다
    fixture.replace( 0u, pSecond );  // 그룹 앞 배치가 비고 뒤 배치가 앞으로 온다
    setSingleLOD( *pLODMesh, 6u );
    fixture.replace( 1u, pLODMesh ); // 같은 메시의 단계가 바뀌었다
    fixture.replace( 1u, pFirst );   // 그룹이 단계 배치와 함께 사라진다
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 구성원 고치기의 결과는 처음부터 지은 것과 같고, 배치 강조 비트는 강조 있는 칸이 드나들 때만 다시 센다
 * @details 변이: 배치에 강조가 있다는 이유로 다시 세면 첫 고치기의 `SW_EXPECT_FALSE` 가 지고, 빠지는 칸의 강조를 안 보면 둘째 고치기 뒤 강조 비트가 남는다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, MembershipPatchMatchesFreshBuild )
{
    using Access                        = GPUSceneBuilderTestAccess;
    const shared_ptr<Mesh>     pMesh    = Mesh::create( MeshCPUAccess::Keep );
    const shared_ptr<Material> material = Material::create();
    const uint32               outline  = GPUInstanceHighlight::pack( InstanceHighlight{
        InstanceHighlightStyle::Outline, float3{ 1.0f, 0.5f, 0.0f }
    } );
    constexpr uint32           kAbsent  = Access::kAbsent;

    GPUSceneBuilder builder;
    Access::populateSlots( builder, pMesh, material, vector<uint32>{ 0u, 0u, outline, 0u }, false );

    // 강조 없는 칸 1 이 빠지고 칸 4 가 들어온다.
    const vector<uint32> listFirst{ 0u, kAbsent, outline, 0u, 0u };
    GPUSceneSnapshot     previous = Access::capture( builder );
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

/**
 * @brief [GPUSceneBuilderPartitionTest] 투명이 드나들거나 불투명과 서로 바뀌어도 다시 나누지 않고 고친 결과가 처음부터 지은 것과 같다
 * @details 더티 칸만 고치는 길과 모든 칸을 새로 쓰는 길을 함께 본다. 변이: 투명 인덱스를 고치지 않으면 빠진 칸이 되살아나고, 들어온 투명 칸을 표시하지 않으면
 *          전체 재분할로 떨어지며(`isPartialUpload`), 꼬리 몫을 뺄 때 드나든 칸을 건너뛰지 않으면 투명에서 불투명이 된 칸의 회전 수가 사라진다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, TransparentMembershipPatchMatchesFreshBuild )
{
    using Access                        = GPUSceneBuilderTestAccess;
    const shared_ptr<Mesh>     pMesh    = Mesh::create( MeshCPUAccess::Keep );
    const shared_ptr<Material> material = Material::create();
    const uint32               outline  = GPUInstanceHighlight::pack( InstanceHighlight{
        InstanceHighlightStyle::Outline, float3{ 1.0f, 0.5f, 0.0f }
    } );
    constexpr uint32           kAbsent  = Access::kAbsent;
    constexpr uint32           kClear   = Access::kTransparent;

    for ( const bool bSweepAll : { false, true } )
    {
        GPUSceneBuilder builder;
        Access::populateSlots( builder, pMesh, material, vector<uint32>{ 0u, kClear, 0u, kClear, kAbsent }, false );
        const auto patchSlots = [&]( const vector<uint32>& listSlot, const vector<uint32>& listEnter, const vector<uint32>& listLeave )
        {
            vector<uint32> listDirty;
            for ( uint32 slot = 0; bSweepAll && slot < static_cast<uint32>( listSlot.size() ); ++slot )
            {
                listDirty.push_back( slot );
            }
            const GPUSceneSnapshot previous = Access::capture( builder );
            (void)Access::populateSlots( builder, pMesh, material, listSlot, true, listEnter, listLeave, listDirty );
            SW_EXPECT_TRUE( Access::isPartialUpload( builder ) );
            SW_EXPECT_TRUE( Access::isSameAsFreshBuild( builder, pMesh, material, listSlot ) );
            SW_EXPECT_TRUE( Access::isSameAfterDirtyRanges( previous, Access::capture( builder ) ) );
        };

        patchSlots( vector<uint32>{ 0u, kAbsent, 0u, kClear, kClear }, vector<uint32>{ 4u }, vector<uint32>{ 1u } );                     // 투명 하나가 빠지고 하나가 든다
        patchSlots( vector<uint32>{ kClear, kAbsent, 0u, outline, kClear }, vector<uint32>{ 0u, 3u }, vector<uint32>{ 0u, 3u } );        // 불투명과 투명이 서로 바뀐다
        patchSlots( vector<uint32>{ kClear, kClear, 0u, outline, kClear, kClear }, vector<uint32>{ 1u, 5u }, vector<uint32>{} );         // 구멍과 끝에 붙은 칸에 든다
        patchSlots( vector<uint32>{ kClear, kClear, 0u, outline, kClear, kClear }, vector<uint32>{ 4u }, vector<uint32>{ 4u } );         // 투명인 채로 키만 바뀐다
        patchSlots( vector<uint32>{ kAbsent, kAbsent, 0u, outline, kAbsent, kAbsent }, vector<uint32>{}, vector<uint32>{ 0u, 1u, 4u, 5u } ); // 꼬리가 빈다
        patchSlots( vector<uint32>{ kClear, kAbsent, kAbsent, kAbsent, kAbsent, kAbsent }, vector<uint32>{ 0u }, vector<uint32>{ 2u, 3u } ); // 투명만 남는다
    }
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 나누기 키와 정렬을 워커에 나눠도 불투명 차례가 직렬과 같다
 * @details 절차 메시라 에셋 해시가 모두 같아 "처음 쓴 칸" 순위가 가른다. 칸 수는 정렬 구간(512) 여럿에 걸치고 나누어떨어지지 않는다.
 *          변이: 순위 매기기를 워커로 옮기거나 합치기가 짝 없는 끝 구간을 빠뜨리면 차례가 갈린다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, ParallelPartitionMatchesSerial )
{
    constexpr uint32         kSlotCount = 3001;
    vector<shared_ptr<Mesh>> listMesh;
    for ( uint32 index = 0; index < 7u; ++index )
    {
        listMesh.push_back( Mesh::create( MeshCPUAccess::Keep ) );
    }
    vector<shared_ptr<Mesh>> listMeshPerSlot;
    for ( uint32 slot = 0; slot < kSlotCount; ++slot )
    {
        listMeshPerSlot.push_back( listMesh[( slot * 5u + slot / 11u ) % 7u] );
    }

    GPUSceneBuilder serialBuilder;
    GPUSceneBuilder parallelBuilder;
    vector<uint32>  listSerial;
    vector<uint32>  listParallel;
    {
        const ScopedParallelForWrapper wrapper{ &ParallelForTestUtil::runSerially };
        listSerial = GPUSceneBuilderTestAccess::partitionOpaque( serialBuilder, listMeshPerSlot );
    }
    {
        const ScopedParallelForWrapper wrapper{ &ParallelForTestUtil::runOnWorkers };
        listParallel = GPUSceneBuilderTestAccess::partitionOpaque( parallelBuilder, listMeshPerSlot );
    }
    SW_REQUIRE_EQUAL( static_cast<size_t>( kSlotCount ), listSerial.size() );
    SW_EXPECT_TRUE( listParallel == listSerial );
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 구성원이 드나든 프레임에 바뀐 칸이 거의 전부(모든 칸을 새로 쓴다)든 일부(더티 칸만 고친다)든, 워커에 나눠도 직렬 · 새로 지은 것과 같다
 * @details 바뀐 칸 사이에 그대로인 칸을 둬 더티 구간이 여럿이고, 회전이 꺼지는 칸과 투명 칸이 섞여 있다. 변이: 결과를 워커가 끝난 차례로 접으면 구간이 갈리고, 드나든 칸을
 *          건너뛰지 않으면 빠진 칸이 되살아나며, 회전 수를 0 부터 다시 세지 않거나, 들어온 칸의 몫을 빠뜨리거나, 투명 칸을 청크도 세면 회전 수가 갈린다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, ParallelDirtyRefreshMatchesSerial )
{
    using Access                           = GPUSceneBuilderTestAccess;
    constexpr uint32           kSlotCount  = 3000;
    constexpr uint32           kLeaveSlot  = 700;
    constexpr uint32           kStableStep = 97; // 이 간격의 칸은 값이 그대로다
    constexpr uint32           kStillStep  = 90; // 이 간격의 칸은 회전 · 강조가 꺼진다
    const shared_ptr<Mesh>     pMesh       = Mesh::create( MeshCPUAccess::Keep );
    const shared_ptr<Material> material    = Material::create();
    const uint32               outline     = GPUInstanceHighlight::pack( InstanceHighlight{
        InstanceHighlightStyle::Outline, float3{ 1.0f, 0.5f, 0.0f }
    } );
    const uint32               sense       = GPUInstanceHighlight::pack( InstanceHighlight{
        InstanceHighlightStyle::Sense, float3{ 0.0f, 0.5f, 1.0f }
    } );

    vector<uint32> listBefore( kSlotCount, outline );
    for ( uint32 slot = 1000u; slot < 1010u; ++slot )
    {
        listBefore[slot] = Access::kTransparent;
    }
    for ( const uint32 dirtyStep : { 1u, 15u } ) // 모든 칸 · 15 칸마다 하나(4분의 1 미만)
    {
        vector<uint32> listAfter = listBefore;
        vector<uint32> listDirty;
        for ( uint32 slot = 0; slot < kSlotCount; ++slot )
        {
            if ( slot % dirtyStep != 0u && slot != kLeaveSlot )
                continue;
            listDirty.push_back( slot ); // 그대로인 칸도 더티로 온다(신호가 왔다고 값이 달라진 것은 아니다)
            if ( slot % kStableStep != 0u && listBefore[slot] != Access::kTransparent )
                listAfter[slot] = slot % kStillStep == 0u ? 0u : sense;
        }
        listAfter[kLeaveSlot] = Access::kAbsent;
        listAfter.push_back( sense );
        listDirty.push_back( kSlotCount );

        GPUSceneBuilder serialBuilder;
        GPUSceneBuilder parallelBuilder;
        Access::populateSlots( serialBuilder, pMesh, material, listBefore, false );
        Access::populateSlots( parallelBuilder, pMesh, material, listBefore, false );
        {
            const ScopedParallelForWrapper wrapper{ &ParallelForTestUtil::runSerially };
            Access::populateSlots( serialBuilder, pMesh, material, listAfter, true, vector<uint32>{ kSlotCount }, vector<uint32>{ kLeaveSlot }, listDirty );
        }
        {
            const ScopedParallelForWrapper wrapper{ &ParallelForTestUtil::runOnWorkers };
            Access::populateSlots( parallelBuilder, pMesh, material, listAfter, true, vector<uint32>{ kSlotCount }, vector<uint32>{ kLeaveSlot }, listDirty );
        }

        SW_EXPECT_TRUE( Access::isPartialUpload( serialBuilder ) );
        SW_EXPECT_TRUE( Access::isPartialUpload( parallelBuilder ) );
        SW_EXPECT_TRUE( Access::isSameAsFreshBuild( serialBuilder, pMesh, material, listAfter ) );
        SW_EXPECT_TRUE( Access::isSameAsFreshBuild( parallelBuilder, pMesh, material, listAfter ) );
        const GPUSceneSnapshot serial   = Access::capture( serialBuilder );
        const GPUSceneSnapshot parallel = Access::capture( parallelBuilder );
        SW_EXPECT_TRUE( serial._listDirtyInstanceRange.size() > 1u );
        SW_REQUIRE_EQUAL( serial._listDirtyInstanceRange.size(), parallel._listDirtyInstanceRange.size() );
        SW_EXPECT_EQUAL( 0, Memory::compare( serial._listDirtyInstanceRange.data(), parallel._listDirtyInstanceRange.data(), serial._listDirtyInstanceRange.size() * sizeof( GPUInstanceDirtyRange ) ) );
    }
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 움직이기만 한 칸은 행렬을 옮길 때 페이로드의 월드 · 바운드도 함께 바뀌어, 후보로 다시 채운 것과 같다
 * @details 채우기는 렌더 상태가 바뀐 칸만 돈다. 변이: `copyCandidateTransforms` 가 raw 를 쓰지 않으면 월드가 원점에 남아 진다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, TransformCopyRefreshesPayloadLikeFill )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "TransformCopy" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* pMesh = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    manager.mergePendingAdds();
    const PrimitiveRegistry&      registry      = manager.getPrimitiveRegistry();
    const vector<MeshComponent*>& listPrimitive = registry.getAll();
    uint32                        slot          = 0;
    while ( slot < static_cast<uint32>( listPrimitive.size() ) && listPrimitive[slot] != pMesh )
    {
        ++slot;
    }
    SW_REQUIRE_TRUE( slot < static_cast<uint32>( listPrimitive.size() ) );

    GPUInstance raw;
    GPUInstance expected;
    const auto  moveObject = [&manager, pMesh]()
    {
        pMesh->setLocalPosition( float3{ 5.0f, 0.0f, 0.0f } );
        pMesh->setLocalScale( float3{ 2.0f, 2.0f, 2.0f } );
        manager.flushSceneTransforms();
    };
    SW_EXPECT_FALSE( GPUSceneBuilderTestAccess::copyMovedTransform( registry, slot, moveObject, raw, expected ) );
    SW_EXPECT_NEAR( 5.0f, raw._world._41, 0.0f );
    SW_EXPECT_NEAR( 6.0f, raw._boundsCenter._x, 0.0001f );
    SW_EXPECT_NEAR( 2.0f, raw._boundsRadius, 0.0001f );
    SW_EXPECT_EQUAL( 3u, raw._spinSeed );
    SW_EXPECT_EQUAL( 0, Memory::compare( &expected, &raw, sizeof( GPUInstance ) ) );
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 내보낸 동적 메시 벌은 메시마다 하나이고 배치에 처음 실린 차례이며, 메시로 찾으면 그 원소다. 같은 스냅샷에 다시 내보내도 같다
 * @details 변이: 이미 실은 메시를 거르지 않으면 개수 단언이 지고, 지난 내보내기의 메시 → 번호 표가 남으면 둘째 내보내기의 목록이 빈다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, ExportedDynamicMeshesAreUniqueInBatchOrderAndFoundByMesh )
{
    using Access               = GPUSceneBuilderTestAccess;
    const auto makeDynamicMesh = []()
    {
        shared_ptr<Mesh>   pMesh = Mesh::create( MeshCPUAccess::Keep );
        vector<MeshVertex> listVertex( 3 );
        listVertex[1]._arrPosition[0] = 1.0f;
        listVertex[2]._arrPosition[1] = 1.0f;
        SW_EXPECT_TRUE( pMesh->setDynamicVertices( std::move( listVertex ) ) );
        return pMesh;
    };
    const shared_ptr<Mesh>     dynamicFirst  = makeDynamicMesh();
    const shared_ptr<Mesh>     dynamicSecond = makeDynamicMesh();
    const shared_ptr<Mesh>     staticMesh    = Mesh::create( MeshCPUAccess::Keep );
    const shared_ptr<Material> material      = Material::create();

    // 칸 3 은 칸 0 과 같은 메시지만 정적 그림자라 다른 배치다 — 한 메시를 두 배치가 쓴다.
    GPUSceneBuilder builder;
    Access::populateMeshes( builder, vector<shared_ptr<Mesh>>{ dynamicFirst, staticMesh, dynamicSecond, dynamicFirst }, material, 3u );

    GPUSceneSnapshot snapshot;
    for ( uint32 exportIndex = 0; exportIndex < 2u; ++exportIndex ) // 패킷처럼 같은 스냅샷 객체에 다시 내보낸다
    {
        builder.exportCPUSnapshot( snapshot );
        SW_REQUIRE_EQUAL( size_t{ 4 }, snapshot.getAllBatches().size() );
        vector<const Mesh*> listExpected;
        for ( const GPUMeshBatch& batch : snapshot.getAllBatches() )
        {
            if ( batch._mesh->isDynamic() )
                (void)VectorUtil::addUnique( listExpected, static_cast<const Mesh*>( batch._mesh.get() ) );
        }
        const vector<GPUDynamicMesh>& listDynamic = snapshot.getDynamicMeshes();
        SW_REQUIRE_EQUAL( size_t{ 2 }, listExpected.size() );
        SW_REQUIRE_EQUAL( size_t{ 2 }, listDynamic.size() );
        for ( size_t index = 0; index < listDynamic.size(); ++index )
        {
            SW_EXPECT_TRUE( listDynamic[index]._pMesh == listExpected[index] );
            SW_EXPECT_TRUE( listDynamic[index]._pVertices == listExpected[index]->getDynamicVertices() );
            SW_EXPECT_TRUE( snapshot.findDynamicMesh( listExpected[index] ) == &listDynamic[index] );
        }
        SW_EXPECT_TRUE( snapshot.findDynamicMesh( staticMesh.get() ) == nullptr );
    }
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
    // 절차 메시 둘은 에셋 해시(0)가 같아 순위가 갈랐다 — 구성원 고치기는 이 메시들의 칸이 드나들면 배치를 다시 줄 세운다.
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
    const shared_ptr<Mesh> meshA1     = MeshTestAccess::createForAsset( idA, MeshCPUAccess::Keep );
    const shared_ptr<Mesh> meshB1     = MeshTestAccess::createForAsset( idB, MeshCPUAccess::Keep );
    const vector<string>   listFirst  = orderAssets( vector<shared_ptr<Mesh>>{ meshA1, meshB1, meshA1, meshB1 } );
    const shared_ptr<Mesh> meshA2     = MeshTestAccess::createForAsset( idA, MeshCPUAccess::Keep );
    const shared_ptr<Mesh> meshB2     = MeshTestAccess::createForAsset( idB, MeshCPUAccess::Keep );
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
        listMesh.push_back( MeshTestAccess::createForAsset( id, MeshCPUAccess::Keep ) );
    }
    GPUSceneBuilder      builder;
    const vector<uint32> listOrder = GPUSceneBuilderTestAccess::partitionOpaque( builder, listMesh );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 3 ), listOrder.size() );

    bool bFreshKeeps = false;
    // 가운데 항목을 같은 에셋의 다른 메시로 — 해시가 같아 자리가 그대로다.
    const shared_ptr<Mesh> sameAsset = MeshTestAccess::createForAsset( listID[listOrder[1]], MeshCPUAccess::Keep );
    SW_EXPECT_TRUE( GPUSceneBuilderTestAccess::canSwapMeshInPlace( builder, listMesh, 1u, sameAsset, bFreshKeeps ) );
    SW_EXPECT_TRUE( bFreshKeeps );
    // 첫 항목을 끝 항목의 에셋으로 — 해시가 가운데보다 커 뒤로 간다.
    const shared_ptr<Mesh> lastAsset = MeshTestAccess::createForAsset( listID[listOrder[2]], MeshCPUAccess::Keep );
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
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::isEveryEngineSubsystemBound() );                      // 거짓이면 `FrameJob` 이 그 자리에서 돌려 합류를 빼도 통과한다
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
        source._pListPalette                           = &listPalette[index];
        source._pListMorphWeight                       = &listWeight[index];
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
 * @brief [GPUSceneBuilderPartitionTest] 정적 그림자 세대는 정적 메시가 들어오고 빠지고 움직일 때만 오른다
 * @details 움직이는 메시가 생기고 사라져도 그대로다. 변이: 지난 정적 기록(`_listStaticPrimitive`)을 빼면 정적을 끄거나 지운 칸이 세대를 올리지 않아 진다.
 *          월드 행렬만 바뀐 칸은 그 기록으로 가른다 — 트랜스폼 목록을 보지 않으면 옮긴 정적 메시의 그림자가 옛 자리에 남는다.
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, StaticShadowGenerationFollowsStaticSlotsOnly )
{
    GameObjectManager manager;
    GameObject*       pStaticObject = manager.createGameObject( hashed_string( "StaticShadow" ) );
    GameObject*       pMovingObject = manager.createGameObject( hashed_string( "MovingShadow" ) );
    SW_REQUIRE_NOT_NULL( pStaticObject );
    SW_REQUIRE_NOT_NULL( pMovingObject );
    MeshComponent* pStatic = pStaticObject->addComponent<MeshComponent>();
    MeshComponent* pMoving = pMovingObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pStatic );
    SW_REQUIRE_NOT_NULL( pMoving );
    pStatic->setStatic( true );
    manager.mergePendingAdds();
    PrimitiveRegistry& registry = manager.getPrimitiveRegistry();

    StaticShadowFixture fixture;
    const uint64        first = fixture.update( registry );
    registry.markTransformDirty( pMoving->getPrimitiveIndex() );
    SW_EXPECT_EQUAL( first, fixture.update( registry ) );
    manager.destroyGameObject( pMovingObject );
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_EQUAL( first, fixture.update( registry ) );

    pStatic->setStatic( false );
    SW_EXPECT_EQUAL( first + 1, fixture.update( registry ) );
    pStatic->setStatic( true );
    SW_EXPECT_EQUAL( first + 2, fixture.update( registry ) );
    registry.markTransformDirty( pStatic->getPrimitiveIndex() );
    SW_EXPECT_EQUAL( first + 3, fixture.update( registry ) );
    manager.destroyGameObject( pStaticObject );
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_EQUAL( first + 4, fixture.update( registry ) );
}

/**
 * @brief [GPUSceneBuilderPartitionTest] 추가 뷰의 입자 순서는 주 구간 뒤를 다시 쓰고, 비운 뒤에는 주 구간이 되살아나지 않는다
 * @details 변이: `truncateToMain` 을 빼면 둘째 바퀴에 순서가 쌓이고, `clear` 가 주 구간 길이를 남기면 마지막 자르기가 빈 정렬 일을 되살린다(씬이 사라진 프레임의 추가 뷰).
 */
SW_TEST_CASE( GPUSceneBuilderPartitionTest, ParticleViewOrdersRewriteTheTailAfterMain )
{
    constexpr uint32                kNearPoolSize = 3;
    constexpr uint32                kFarPoolSize  = 8;
    constexpr uint32                kOrderCount   = kNearPoolSize + kFarPoolSize;
    const float3                    eye{ 0.0f, 0.0f, -10.0f };
    GPUSceneBuilder::ParticleSorter sorter;
    GPUSceneSnapshot::Particles     particles;
    sorter.clear( particles );

    // 방출기 둘 다 뷰마다 순서를 만든다. 나중에 넣은 먼 쪽이 앞에 선다.
    const auto addBatch = [&particles]( uint32 poolSize, float32 depth )
    {
        shared_ptr<VFXEmitterDef> pDef = make_shared<VFXEmitterDef>();
        pDef->_maxParticles            = poolSize;
        GPUParticleBatch& batch        = particles._listBatch.emplace_back();
        batch._request._pDef           = pDef;
        batch._sortMode                = VFXSortMode::ViewDepth;
        batch._sortPosition            = float3{ 0.0f, 0.0f, depth };
    };
    addBatch( kNearPoolSize, 0.0f );
    addBatch( kFarPoolSize, 5.0f );

    sorter.sortMain( particles, vector_reference<const GPUTransparentSortKey>{}, eye, float3{}, 0u );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), particles._listBatch.size() );
    SW_EXPECT_EQUAL( kFarPoolSize, particles._listBatch[0]._request._pDef->_maxParticles );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), particles._listGPUSort.size() );
    SW_EXPECT_EQUAL( kOrderCount, particles._gpuOrderCount );

    for ( uint32 pass = 0; pass < 2; ++pass )
    {
        sorter.truncateToMain( particles );
        vector<GPUTransparentParticleSlot> listViewSlot = particles._listSlot;
        sorter.assignOrders( particles, listViewSlot, float3{ 0.0f, 0.0f, 10.0f }, float3{} );
        SW_EXPECT_EQUAL( static_cast<size_t>( 4 ), particles._listGPUSort.size() );
        SW_EXPECT_EQUAL( kOrderCount * 2, particles._gpuOrderCount );
        SW_EXPECT_EQUAL( kOrderCount, listViewSlot[0]._order._first );
        SW_EXPECT_EQUAL( kOrderCount + kFarPoolSize, listViewSlot[1]._order._first );
    }

    sorter.clear( particles );
    sorter.truncateToMain( particles );
    SW_EXPECT_TRUE( particles._listGPUSort.empty() );
    SW_EXPECT_EQUAL( 0u, particles._gpuOrderCount );
}

SW_TEST_FILE_END()

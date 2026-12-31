/**
 * @file GPUSceneBuilderTestAccess.h
 * @brief 테스트가 `GPUSceneBuilder` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneBuilder.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "Unit/Engine/Rendering/Renderer/Scene/GPUTestBatch.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "GPUSceneBuilderTestAccess.h is test-only"
#endif

namespace sw
{
    /** @brief 안을 보는 테스트 창구입니다(`PROPERTY( Transient )` 칸을 읽고 `FUNCTION( TestCallable )` 를 부른다). */
    struct GPUSceneBuilderTestAccess
    {
        static constexpr const utf8* kComputeBatchHighlightMasks = "computeBatchHighlightMasks";

        static constexpr const utf8* kScratchCandidateField   = "_listScratchCandidate";
        static constexpr const utf8* kPrimitiveToCandidate    = "_listPrimitiveToCandidate";
        static constexpr const utf8* kScratchOpaqueIndexField = "_listScratchOpaqueIndex";
        static constexpr const utf8* kRebuildPartitionTables  = "rebuildPartitionTables";
        static constexpr const utf8* kCanSwapMeshInPlace      = "canSwapMeshInPlace";
        static constexpr const utf8* kIsRankTieKey            = "isRankTieKey";
        static constexpr const utf8* kFillPayload             = "fillPayload";
        static constexpr const utf8* kFillPayloads            = "fillPayloadsAndPartition";
        static constexpr const utf8* kRebuildBatches          = "rebuildBatches";
        static constexpr const utf8* kPublishInstances        = "publishInstances";
        static constexpr const utf8* kMembershipEnter         = "_listMembershipEnter";
        static constexpr const utf8* kMembershipLeave         = "_listMembershipLeave";
        static constexpr const utf8* kDirtyPrimitive          = "_listDirtyPrimitive";
        static constexpr const utf8* kHighlightStale          = "_bBatchHighlightStale";
        static constexpr const utf8* kPublishPalettes         = "publish"; ///< `GPUSkinPaletteCollector`

        static constexpr const utf8* kTransformDirtyPrimitive = "_listTransformDirtyPrimitive";
        static constexpr const utf8* kScratchRaw              = "_listScratchRaw";
        static constexpr const utf8* kCopyCandidateTransforms = "copyCandidateTransforms";

        /** @brief `populateSlots` 의 칸 값 — 실리지 않은 칸입니다. 그 밖의 값은 그 칸 후보의 `_highlight` 와 회전 시드입니다(0 이면 둘 다 없다). */
        static constexpr uint32 kAbsent = constant::InvalidIndex::kUint32;
        /** @brief `populateSlots` 의 칸 값 — 강조 없이 도는 투명 후보입니다. */
        static constexpr uint32 kTransparent = kAbsent - 1u;

        /**
         * @brief 메시 · 머티리얼 하나를 쓰는 후보를 칸마다 싣고 한 빌드를 돌립니다.
         * @param bPatch 참이면 @p listEnter · @p listLeave 를 드나든 칸으로 알려 구성원 고치기를 해 봅니다.
         * @param listDirty 값이 바뀐 칸입니다(드나든 칸이 섞여 있어도 된다). 구성원 고치기가 이 칸들을 제자리에서 갱신합니다.
         * @return 발행 직전에 배치 강조 비트를 다시 세야 했으면 true 입니다.
         */
        static bool populateSlots( GPUSceneBuilder& builder, const shared_ptr<Mesh>& pMesh, const shared_ptr<Material>& pMaterial, const vector<uint32>& listSlot, bool bPatch,
                                   const vector<uint32>& listEnter = {}, const vector<uint32>& listLeave = {}, const vector<uint32>& listDirty = {} )
        {
            auto& candidates          = test::ReflectedFieldRead::edit<vector<GPUSceneBuilder::DrawCandidate>>( builder, kScratchCandidateField );
            auto& primitiveCandidates = test::ReflectedFieldRead::edit<vector<uint32>>( builder, kPrimitiveToCandidate );
            candidates.clear();
            primitiveCandidates.clear();
            for ( uint32 slot = 0; slot < static_cast<uint32>( listSlot.size() ); ++slot )
            {
                const bool                     bIncluded = listSlot[slot] != kAbsent;
                GPUSceneBuilder::DrawCandidate candidate;
                if ( bIncluded )
                {
                    const bool bTransparent = listSlot[slot] == kTransparent;
                    candidate._mesh         = pMesh;
                    candidate._material     = pMaterial;
                    candidate._blendMode    = static_cast<uint32>( bTransparent ? BlendMode::Transparent : BlendMode::Opaque );
                    candidate._highlight    = bTransparent ? 0u : listSlot[slot];
                    candidate._spinSeed     = listSlot[slot];
                }
                candidates.push_back( std::move( candidate ) );
                primitiveCandidates.push_back( bIncluded ? slot : kAbsent );
            }
            return runBuild( builder, bPatch, listEnter, listLeave, listDirty );
        }

        /** @brief 채운 후보로 채우기 · 배치 · 발행을 돌립니다(`populateSlots` 의 인자와 같다). 발행 직전에 배치 강조 비트를 다시 세야 했으면 true 입니다. */
        static bool runBuild( GPUSceneBuilder& builder, bool bPatch, const vector<uint32>& listEnter, const vector<uint32>& listLeave, const vector<uint32>& listDirty )
        {
            test::ReflectedFieldRead::edit<vector<uint32>>( builder, kMembershipEnter ) = listEnter;
            test::ReflectedFieldRead::edit<vector<uint32>>( builder, kMembershipLeave ) = listLeave;
            test::ReflectedFieldRead::edit<vector<uint32>>( builder, kDirtyPrimitive )  = listDirty;
            test::ReflectedMethod<void( bool, bool )>::call( builder, kFillPayloads, false, bPatch );
            test::ReflectedMethod<void( const float3&, bool, bool, bool )>::call( builder, kRebuildBatches, float3{}, false, bPatch, bPatch );
            const bool bHighlightStale = test::ReflectedFieldRead::edit<uint8>( builder, kHighlightStale ) != SW_FALSE;
            test::ReflectedMethod<void()>::call( builder, kPublishInstances );
            return bHighlightStale;
        }

        /**
         * @brief 칸마다 그 메시의 불투명 후보(머티리얼 하나)를 싣고 한 빌드를 돌립니다. 널 메시는 실리지 않은 칸이고, LOD 가 있는 메시는 GPU LOD 그룹입니다.
         * @param staticCasterSlot 정적 그림자 후보로 싣는 칸입니다. 같은 메시여도 다른 배치입니다.
         * @param bPatch 참이면 @p listEnter · @p listLeave 를 드나든 칸으로 알려 구성원 고치기를 해 봅니다.
         */
        static void populateMeshes( GPUSceneBuilder& builder, const vector<shared_ptr<Mesh>>& listMeshPerSlot, const shared_ptr<Material>& pMaterial, uint32 staticCasterSlot, bool bPatch = false,
                                    const vector<uint32>& listEnter = {}, const vector<uint32>& listLeave = {} )
        {
            auto& candidates          = test::ReflectedFieldRead::edit<vector<GPUSceneBuilder::DrawCandidate>>( builder, kScratchCandidateField );
            auto& primitiveCandidates = test::ReflectedFieldRead::edit<vector<uint32>>( builder, kPrimitiveToCandidate );
            candidates.clear();
            primitiveCandidates.clear();
            for ( uint32 slot = 0; slot < static_cast<uint32>( listMeshPerSlot.size() ); ++slot )
            {
                const bool                     bIncluded = listMeshPerSlot[slot] != nullptr;
                GPUSceneBuilder::DrawCandidate candidate;
                if ( bIncluded )
                {
                    candidate._mesh                = listMeshPerSlot[slot];
                    candidate._material            = pMaterial;
                    candidate._blendMode           = static_cast<uint32>( BlendMode::Opaque );
                    candidate._bStaticShadowCaster = slot == staticCasterSlot ? SW_TRUE : SW_FALSE;
                    if ( candidate._mesh->getLODCount() > 1u )
                        candidate._lodContentID = candidate._mesh->getContentID();
                }
                candidates.push_back( std::move( candidate ) );
                primitiveCandidates.push_back( bIncluded ? slot : kAbsent );
            }
            (void)runBuild( builder, bPatch, listEnter, listLeave, {} );
        }

        /** @brief 고친 빌더의 결과가 @p listSlot 으로 처음부터 지은 빌더와 같으면 true 입니다(`isSameScene`). */
        static bool isSameAsFreshBuild( GPUSceneBuilder& patched, const shared_ptr<Mesh>& pMesh, const shared_ptr<Material>& pMaterial, const vector<uint32>& listSlot )
        {
            GPUSceneBuilder fresh;
            populateSlots( fresh, pMesh, pMaterial, listSlot, false );
            return isSameScene( capture( patched ), capture( fresh ) );
        }
        /** @brief 두 스냅샷이 배치를 하나 이상 가졌고 인스턴스 칸 · 차례 · 회전 수 · 배치(메시 · 구간 · LOD · 머리 원소 · 강조 비트)가 같으면 true 입니다. */
        static bool isSameScene( const GPUSceneSnapshot& snapshotA, const GPUSceneSnapshot& snapshotB )
        {
            const vector<GPUInstance>& listInstanceA = snapshotA.getInstances();
            const vector<GPUInstance>& listInstanceB = snapshotB.getInstances();
            const bool                 bHasOrder     = snapshotA._pListInstanceSlot != nullptr && snapshotB._pListInstanceSlot != nullptr;
            const bool                 bSameSize     = listInstanceA.size() == listInstanceB.size() && snapshotA.getAllBatches().empty() == false &&
                                                       snapshotA.getAllBatches().size() == snapshotB.getAllBatches().size() && snapshotA.getOpaqueBatchCount() == snapshotB.getOpaqueBatchCount();
            if ( bHasOrder == false || bSameSize == false )
                return false;
            for ( size_t batchIndex = 0; batchIndex < snapshotA.getAllBatches().size(); ++batchIndex )
            {
                if ( isSameBatch( snapshotA.getAllBatches()[batchIndex], snapshotB.getAllBatches()[batchIndex] ) == false )
                    return false;
            }
            return Memory::compare( listInstanceA.data(), listInstanceB.data(), listInstanceB.size() * sizeof( GPUInstance ) ) == 0 &&
                 *snapshotA._pListInstanceSlot == *snapshotB._pListInstanceSlot && snapshotA._spinInstanceCount == snapshotB._spinInstanceCount &&
                   snapshotA._highlightStyleMask == snapshotB._highlightStyleMask;
        }
        static bool isSameBatch( const GPUMeshBatch& batchA, const GPUMeshBatch& batchB )
        {
            const bool bSameRange = batchA._instanceBase == batchB._instanceBase && batchA._instanceCount == batchB._instanceCount && batchA._visibleBase == batchB._visibleBase &&
                                    batchA._visibleCapacity == batchB._visibleCapacity;
            const bool bSameMesh = batchA._mesh == batchB._mesh && batchA._indexCount == batchB._indexCount && batchA._sectionFirstIndex == batchB._sectionFirstIndex &&
                                   batchA._lodLevelCount == batchB._lodLevelCount && batchA._lodError == batchB._lodError;
            return bSameRange && bSameMesh && batchA._materialIndex == batchB._materialIndex && batchA._materialGroup == batchB._materialGroup &&
                   batchA._shaderPermutation == batchB._shaderPermutation && batchA._bStaticShadowCaster == batchB._bStaticShadowCaster && batchA._highlightStyleMask == batchB._highlightStyleMask;
        }
        /** @brief @p previous 의 인스턴스 칸에 @p current 의 바뀐 칸 구간만 덮으면 @p current 의 칸이 되면 true 입니다(받는 쪽의 부분 업로드). */
        static bool isSameAfterDirtyRanges( const GPUSceneSnapshot& previous, const GPUSceneSnapshot& current )
        {
            vector<GPUInstance>        listUpload  = previous.getInstances();
            const vector<GPUInstance>& listCurrent = current.getInstances();
            const size_t               keptCount   = listUpload.size();
            listUpload.resize( listCurrent.size() );
            for ( size_t slot = keptCount; slot < listCurrent.size(); ++slot )
            {
                listUpload[slot] = listCurrent[slot]; // 받는 쪽은 늘어난 칸을 통째로 받는다
            }
            for ( const GPUInstanceDirtyRange& range : current._listDirtyInstanceRange )
            {
                for ( uint32 slot = range._start; slot < range._start + range._count; ++slot )
                {
                    listUpload[slot] = listCurrent[slot];
                }
            }
            return Memory::compare( listUpload.data(), listCurrent.data(), listCurrent.size() * sizeof( GPUInstance ) ) == 0;
        }

        /**
         * @brief 칸 @p slot 에만 후보가 있는 빌더에서 @p moveTransform 이 그 칸의 물체를 움직인 뒤 트랜스폼만 옮깁니다(`copyCandidateTransforms`).
         * @param outExpected 옮긴 후보로 다시 채운 페이로드입니다(칸 값은 @p outRaw 와 같아야 한다).
         * @return 컬 반전이 바뀌었으면 true 입니다.
         */
        template <class TMove>
        static bool copyMovedTransform( const PrimitiveRegistry& registry, uint32 slot, TMove&& moveTransform, GPUInstance& outRaw, GPUInstance& outExpected )
        {
            GPUSceneBuilder                builder;
            GPUSceneBuilder::DrawCandidate candidate;
            candidate._localBoundsCenter = float3{ 0.5f, 0.0f, 0.0f };
            candidate._spinSeed          = 3u;
            auto& candidates             = test::ReflectedFieldRead::edit<vector<GPUSceneBuilder::DrawCandidate>>( builder, kScratchCandidateField );
            candidates.resize( slot + 1u );
            candidates[slot] = candidate;
            auto& slotMap    = test::ReflectedFieldRead::edit<vector<uint32>>( builder, kPrimitiveToCandidate );
            slotMap.assign( slot + 1u, kAbsent );
            slotMap[slot] = slot;
            test::ReflectedMethod<void( bool, bool )>::call( builder, kFillPayloads, false, true );

            moveTransform();
            test::ReflectedFieldRead::edit<vector<uint32>>( builder, kTransformDirtyPrimitive ) = vector<uint32>{ slot };
            const bool bReversed = test::ReflectedMethod<bool( const PrimitiveRegistry& )>::call( builder, kCopyCandidateTransforms, registry );
            outRaw               = test::ReflectedFieldRead::edit<vector<GPUInstance>>( builder, kScratchRaw )[slot];
            outExpected          = outRaw;
            test::ReflectedMethod<void( const GPUSceneBuilder::DrawCandidate&, GPUInstance& )>::callStatic<GPUSceneBuilder>( kFillPayload, candidates[slot], outExpected );
            return bReversed;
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

        /** @brief 칸마다 메시 하나인 불투명 후보(머티리얼 없음)를 싣고 나누기를 돌린 뒤, 정렬된 후보 칸 번호를 돌려줍니다. */
        static vector<uint32> partitionOpaque( GPUSceneBuilder& builder, const vector<shared_ptr<Mesh>>& listMeshPerSlot )
        {
            auto& candidates          = test::ReflectedFieldRead::edit<vector<GPUSceneBuilder::DrawCandidate>>( builder, kScratchCandidateField );
            auto& primitiveCandidates = test::ReflectedFieldRead::edit<vector<uint32>>( builder, kPrimitiveToCandidate );
            candidates.clear();
            primitiveCandidates.clear();
            for ( uint32 slot = 0; slot < static_cast<uint32>( listMeshPerSlot.size() ); ++slot )
            {
                GPUSceneBuilder::DrawCandidate candidate;
                candidate._mesh      = listMeshPerSlot[slot];
                candidate._blendMode = static_cast<uint32>( BlendMode::Opaque );
                candidates.push_back( std::move( candidate ) );
                primitiveCandidates.push_back( slot );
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
            const vector<uint32> listBefore                                                                                                         = partitionOpaque( builder, listMeshPerSlot );
            test::ReflectedFieldRead::edit<vector<GPUSceneBuilder::DrawCandidate>>( builder, kScratchCandidateField )[listBefore[entryIndex]]._mesh = pNewMesh;
            const bool bKeeps                                                                                                                       = test::ReflectedMethod<bool( uint32 )>::call( builder, kCanSwapMeshInPlace, entryIndex );
            test::ReflectedMethod<void()>::call( builder, kRebuildPartitionTables );
            outbFreshKeepsOrder = test::ReflectedFieldRead::edit<vector<uint32>>( builder, kScratchOpaqueIndexField ) == listBefore;
            return bKeeps;
        }
        /** @brief 지난 나누기에서 순위가 차례를 가른 주소(`_uniqueRankTieAddress`)에 @p pMesh 가 있으면 true 입니다. 구성원 고치기는 이 메시의 칸이 드나들면 배치를 다시 줄 세운다. */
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
        static uint8 computeBatchHighlightMasks( vector_reference<const GPUMeshBatch> listOpaqueBatch, const vector<GPUInstance>& listInstance, vector<uint8>& outMasks ) { return test::ReflectedMethod<uint8( vector_reference<const GPUMeshBatch>, const vector<GPUInstance>&, vector<uint8>& )>::callStatic<GPUSceneBuilder>( kComputeBatchHighlightMasks, listOpaqueBatch, listInstance, outMasks ); }
    };
} // namespace sw

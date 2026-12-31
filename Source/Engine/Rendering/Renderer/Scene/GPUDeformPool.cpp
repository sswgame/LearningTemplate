#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUDeformPool.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw
{
    namespace
    {
        struct GPUDeformPoolInternal
        {
            /// @brief 버퍼 원소는 float4 / uint4 다. 셰이더 선언과 stride 가 같아야 DX11 이 SRV 를 받는다.
            static constexpr uint32 kElementStride = static_cast<uint32>( sizeof( float4 ) );

            /** @brief 정점의 위치 · 노멀 · 탄젠트를 float4 셋으로 담습니다(레스트). */
            static GPUMorphVertex makeRestVertex( const MeshVertex& vertex )
            {
                GPUMorphVertex restVertex{};
                restVertex._position = float4{ vertex.getPosition(), 1.0f };
                // 레스트 노멀도 함께 올린다. 컴퓨트가 변형된 노멀을 만들려면 원래 노멀이 있어야 한다.
                restVertex._normal = float4{ vertex.getNormal(), 0.0f };
                // 탄젠트도 — 컴퓨트가 노멀과 같은 행렬로 돌린다. w(바이탄젠트 부호)는 변형으로 바뀌지 않는다.
                restVertex._tangent = float4{ vertex._arrTangent[0], vertex._arrTangent[1], vertex._arrTangent[2], vertex._arrTangent[3] };
                return restVertex;
            }

            /**
             * @brief 정점 구간 [begin, end) 를 레스트 배치로 @p pRest 의 같은 번호에 씁니다. 레스트 노멀의 w 는 칸 번호 + 1 이다 — 컴퓨트가 프로그램 버퍼의 칸 표에서 그 메시의 변형 프로그램을 찾는다(updateDeformPrograms).
             * @details @p mesh 가 `isGPUNormalRebuild` 면 컴퓨트가 노멀 · 탄젠트를 위치에서 다시 구하므로 노멀 자리에 UV 를 싣는다(위치 w = u, 노멀 x = v).
             *          목록에 없는 칸은 0 을 쓴다(`fillSkinRests` 와 같은 까닭 — 받는 메모리가 비어 있지 않다).
             */
            static void writeRestVertices( const Mesh& mesh, const vector<MeshVertex>& listVertex, uint32 begin, uint32 end, uint32 slot, GPUMorphVertex* pRest )
            {
                const bool    bRebuildNormals = mesh.isGPUNormalRebuild();         // 부르는 곳이 정하지 않는다 — 올리는 길이 셋이라 하나가 어긋나면 노멀 자리에 UV 가 실린다
                const float32 slotTag         = static_cast<float32>( slot + 1u ); // float 로 정확한 정수(2^24 미만) - 비트 재해석은 비정규 수로 지워질 수 있다
                for ( uint32 index = begin; index < end; ++index )
                {
                    if ( index >= listVertex.size() )
                    {
                        pRest[index] = GPUMorphVertex{};
                        continue;
                    }
                    const MeshVertex& vertex     = listVertex[index];
                    GPUMorphVertex    restVertex = makeRestVertex( vertex );
                    if ( bRebuildNormals )
                    {
                        restVertex._position._w = vertex._arrUV[0];
                        restVertex._normal      = float4{ vertex._arrUV[1], 0.0f, 0.0f, 0.0f };
                    }
                    restVertex._normal._w = slotTag;
                    pRest[index]          = restVertex;
                }
            }

            /** @brief 스킨 정점 하나의 가중치 원소 셋(가중치 · 본 번호 · 모프 차이 구간 시작과 수)을 @p pOut 부터 씁니다(mesh_skin.hlsl 와 같은 차례). */
            static void writeSkinWeight( const MeshSkinVertex& skin, uint32 deltaStart, uint32 deltaCount, float4* pOut )
            {
                pOut[0] = float4{ skin._arrWeight[0], skin._arrWeight[1], skin._arrWeight[2], skin._arrWeight[3] };
                pOut[1] = float4{ static_cast<float32>( skin._arrJoint[0] ), static_cast<float32>( skin._arrJoint[1] ), static_cast<float32>( skin._arrJoint[2] ),
                                  static_cast<float32>( skin._arrJoint[3] ) };
                pOut[2] = float4{ static_cast<float32>( deltaStart ), static_cast<float32>( deltaCount ), 0.0f, 0.0f };
            }

            /**
             * @brief 스킨 원본의 모프 차이를 정점별로 모으는 카운팅 정렬의 1 단계입니다. 그릴 정점 구간 [begin, end) 의 차이 수를 `pStart[정점 + 1]` 에 셉니다.
             * @details 구간마다 제 정점의 칸만 쓰므로 구간끼리 병렬로 돌려도 된다. 구간은 모든 차이를 훑고 제 정점 것만 센다(구간 수가 `GPUSkinSourcePool::kFillMaxChunks` 이하라 훑는 양이 그 배를 넘지 않는다).
             * @param pStart 정점 수 + 1 칸이고 0 으로 채워져 있어야 한다.
             */
            static void countSkinDeltas( const Mesh& mesh, uint32 begin, uint32 end, uint32* pStart )
            {
                if ( begin >= mesh.getVertexCount() )
                    return;
                for ( const MeshMorphTarget& target : mesh.getMorphTargets() )
                {
                    for ( const MeshMorphTarget::Delta& delta : target._listDelta )
                    {
                        if ( begin <= delta._vertexIndex && delta._vertexIndex < end )
                            ++pStart[delta._vertexIndex + 1u];
                    }
                }
            }

            /** @brief 2 단계: 센 수를 정점별 시작 번호로 누적합합니다. 앞 정점의 합이 필요해 원본 하나를 한 스레드가 돈다(정점마다 덧셈 하나라 레스트 · 가중치 쓰기보다 한참 싸다). */
            static void computeSkinDeltaPrefixSum( uint32 vertexCount, uint32* pStart )
            {
                for ( uint32 vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex )
                {
                    pStart[vertexIndex + 1u] += pStart[vertexIndex];
                }
            }

            /**
             * @brief 3 단계(누적합 뒤): 그릴 정점 구간 [begin, end)(LOD 0 뒤에 낮은 단계 정점이 이어진 흐름의 번호)의 가중치를 @p pWeight 에 씁니다. 구간끼리 쓰는 칸이 겹치지 않는다.
             * @details 셋째 원소는 이 정점의 차이 구간이다. `pStart` 는 아직 밀리지 않은 시작 번호라 `[v]` 가 시작, `[v + 1] - [v]` 가 수다(원본의 차이 구간 시작에 대한 상대 번호라 다른 원본이 들고 나도 바뀌지 않는다).
             *          차이가 없는 원본(@p pStart 가 nullptr)과 낮은 단계(모프와 LOD 는 같이 둘 수 없다, `Mesh::setLODs`)는 시작 0 · 수 0 이다. 본 번호는 원본 스켈레톤의 번호 그대로다(팔레트 시작은 인스턴스 표가 더한다).
             *          받는 메모리는 업로드 메모리라 0 으로 비어 있지 않다. 칸 수는 메시가 센 정점 수라 목록보다 길 수 있고, 목록에 없는 칸은 0 을 쓴다.
             */
            static void fillSkinWeights( const Mesh& mesh, uint32 begin, uint32 end, const uint32* pStart, float4* pWeight )
            {
                static_assert( shaderslot::kSkinFloat4PerVertex == 3, "아래 가중치 쓰기는 정점마다 float4 셋(가중치 · 본 번호 · 차이 구간)을 쓴다 — 상수를 바꾸면 쓰기도 함께 바꾼다" );
                const uint32 vertexCount = mesh.getVertexCount();
                for ( uint32 index = begin; index < end; ++index )
                {
                    const bool                    bLOD0      = index < vertexCount;
                    const vector<MeshSkinVertex>& listSkin   = bLOD0 ? mesh.getSkinVertices() : mesh.getLODSkinVertices();
                    const uint32                  listIndex  = bLOD0 ? index : index - vertexCount;
                    const bool                    bHasDelta  = bLOD0 && pStart != nullptr;
                    const uint32                  deltaStart = bHasDelta ? pStart[index] : 0u;
                    const uint32                  deltaCount = bHasDelta ? pStart[index + 1u] - deltaStart : 0u;
                    float4* const                 pOut       = pWeight + static_cast<size_t>( index ) * shaderslot::kSkinFloat4PerVertex;
                    if ( listIndex < listSkin.size() )
                    {
                        writeSkinWeight( listSkin[listIndex], deltaStart, deltaCount, pOut );
                        continue;
                    }
                    for ( uint32 element = 0; element < shaderslot::kSkinFloat4PerVertex; ++element )
                    {
                        pOut[element] = float4{};
                    }
                }
            }

            /**
             * @brief 그릴 정점 구간 [begin, end) 의 레스트를 @p pRest 에 씁니다. 구간끼리 쓰는 칸이 겹치지 않는다.
             * @details 놓은 메시(`MeshCPUAccess` 가 Keep 아님)는 정점 목록이 비어 있다(`getCPUView` 가 오류를 남겼다). 목록에 없는 칸은 0 을 쓴다(`fillSkinWeights` 와 같은 까닭).
             */
            static void fillSkinRests( const Mesh& mesh, uint32 begin, uint32 end, GPUMorphVertex* pRest )
            {
                const Mesh::CPUView       cpuView        = mesh.getCPUView();
                const vector<MeshVertex>& listVertexLOD0 = cpuView.getVertices();
                const vector<MeshVertex>& listVertexLow  = cpuView.getLODVertices();
                const uint32              vertexCount    = mesh.getVertexCount();
                for ( uint32 index = begin; index < end; ++index )
                {
                    const bool                bLOD0      = index < vertexCount;
                    const vector<MeshVertex>& listVertex = bLOD0 ? listVertexLOD0 : listVertexLow;
                    const uint32              listIndex  = bLOD0 ? index : index - vertexCount;
                    pRest[index]                         = listIndex < listVertex.size() ? makeRestVertex( listVertex[listIndex] ) : GPUMorphVertex{};
                }
            }

            /**
             * @brief 4 단계: 정점 구간 [begin, end) 의 차이를 제자리에 씁니다(타깃 → 차이 순으로 돌아 정점 안 순서는 타깃 번호 · 차이 번호 차례). 쓰고 나면 `pStart[v]` 는 정점 v 의 끝이다.
             * @details 3 단계가 끝난 뒤에 돌아야 한다(3 단계는 밀리기 전 시작 번호를 읽는다). 구간마다 제 정점의 시작 칸만 밀어 겹치지 않는다. 차이의 정점 번호는 `Mesh::setMorphTargets` 가 봤으므로 차이 칸은 모두 한 번씩 쓰인다.
             */
            static void scatterSkinDeltas( const Mesh& mesh, uint32 begin, uint32 end, GPUMorphVertex* pDelta, uint32* pStart )
            {
                if ( begin >= mesh.getVertexCount() )
                    return;
                const vector<MeshMorphTarget>& listTarget = mesh.getMorphTargets();
                for ( uint32 targetIndex = 0; targetIndex < static_cast<uint32>( listTarget.size() ); ++targetIndex )
                {
                    for ( const MeshMorphTarget::Delta& delta : listTarget[targetIndex]._listDelta )
                    {
                        if ( delta._vertexIndex < begin || end <= delta._vertexIndex )
                            continue;
                        // 차이의 탄젠트 칸은 0 이다(탄젠트 차이는 없다). 받는 메모리가 업로드 메모리라 0 도 함께 쓴다.
                        GPUMorphVertex packed{};
                        packed._position                   = float4{ delta._position._x, delta._position._y, delta._position._z, static_cast<float32>( targetIndex ) };
                        packed._normal                     = float4{ delta._normal._x, delta._normal._y, delta._normal._z, 0.0f };
                        pDelta[pStart[delta._vertexIndex]] = packed;
                        ++pStart[delta._vertexIndex];
                    }
                }
            }

            /// @brief 모프 레스트 · 스킨 원본 구간의 단위(바이트)입니다. 레스트 · 차이는 레스트 정점 하나, 가중치는 정점마다 float4 `kSkinFloat4PerVertex` 개이고 둘의 크기가 같다.
            static constexpr uint32 kSkinSourceStride = static_cast<uint32>( sizeof( GPUMorphVertex ) );
            static_assert( kSkinSourceStride == shaderslot::kSkinFloat4PerVertex * sizeof( float4 ), "가중치 구간의 보폭이 레스트와 다르면 조각 · 복사의 오프셋을 버퍼마다 따로 센다" );

            /**
             * @brief 버퍼의 구간 [@p base, @p base + @p count) 를 채울 조각을 붙입니다(`IRHIDevice::fillBufferRegions`). @p stride 는 원소 하나의 바이트이고 목록 하나에는 한 보폭만 담는다.
             * @return 채우는 본문이 그 구간을 쓸 첫 원소 번호입니다(앞 조각들 바로 뒤).
             */
            static uint32 appendFillRegion( vector<RHIBufferCopyRegion>& inoutListRegion, uint32 base, uint32 count, uint32 stride = kSkinSourceStride )
            {
                const uint32 filledBytes = inoutListRegion.empty() ? 0u : inoutListRegion.back()._sourceOffset + inoutListRegion.back()._sizeBytes;
                RHIBufferCopyRegion::append( inoutListRegion, RHIBufferCopyRegion{ filledBytes, base * stride, count * stride } );
                return filledBytes / stride;
            }

            /** @brief 동적 메시의 위치 구간에 실을 위치 수입니다. 원천이 있으면 그 수, 없으면 정점 수다. */
            static uint32 getPositionCount( const MeshDynamicVertices& vertices )
            {
                return static_cast<uint32>( vertices.hasSourcePositions() ? vertices._listSourcePosition.size() : vertices._listVertex.size() );
            }

            /** @brief 동적 메시의 위치 구간 하나(머리 + 위치)를 @p pOut 에 씁니다. 배치는 binding_slots.hlsli `SW_DYNAMIC_POSITION_HEADER_FLOAT4` 설명이다. 원천이 없는 벌은 정점 위치를 단위 행렬과 함께 싣는다. */
            static void writeDynamicPositions( const MeshDynamicVertices& vertices, float4* pOut )
            {
                static_assert( shaderslot::kDynamicPositionHeaderFloat4 == 4u, "머리는 행렬의 세 열과 위치 수다" );
                const bool     bSource      = vertices.hasSourcePositions();
                const float4x4 sourceToMesh = bSource ? vertices._sourceToMesh : float4x4::Identity;
                const uint32   count        = getPositionCount( vertices );
                pOut[0]                     = sourceToMesh.getColumn( 0 );
                pOut[1]                     = sourceToMesh.getColumn( 1 );
                pOut[2]                     = sourceToMesh.getColumn( 2 );
                pOut[3]                     = float4{ static_cast<float32>( count ), 0.0f, 0.0f, 0.0f }; // float 로 정확한 정수(2^24 미만)
                float4* const pPosition     = pOut + shaderslot::kDynamicPositionHeaderFloat4;
                for ( uint32 index = 0; index < count; ++index )
                {
                    pPosition[index] = float4{ bSource ? vertices._listSourcePosition[index] : vertices._listVertex[index].getPosition(), 0.0f };
                }
            }

            /** @brief 내용을 담아 용량을 맞추고 올립니다. 결과는 마지막 갱신의 것이다(놓았거나 만들지 못했으면 `Accepted` · `Rejected`). */
            [[nodiscard]] static RHISubmitResult uploadAll( const RHIUploadPhase& phase, RHIStructuredBuffer& slot, const void* pData, uint32 elementCount )
            {
                IRHIDevice* const pDevice = &phase.getDevice();
                if ( elementCount == 0 )
                {
                    slot.release( pDevice );
                    return RHISubmitResult::Accepted;
                }
                // 못 만들면 오류다 — 그 버퍼를 읽는 구간은 디스패치되지 않고(isDispatchable · isSkinDispatchable) 그 메시들은 그리지 않는다(getBaseOf).
                // 첫 내용은 넘기지 않는다. 바로 아래에서 올리므로 넘기면 같은 내용을 두 번 올린다.
                if ( slot.ensureCapacity( pDevice, kElementStride, elementCount, kRHIStructuredReadUsage, true, false, nullptr ) == false )
                {
                    SW_LOG_ERROR_ID( "GPUDeformPool.CouldNotCreateMesh", "Could not create a mesh deform buffer (%# float4) - the meshes that need it are not drawn", elementCount );
                    return RHISubmitResult::Rejected;
                }
                return slot.upload( phase, pData, elementCount * kElementStride );
            }

            /**
             * @brief 갱신 결과를 @p uploadRetry 에 적습니다. `Busy` 면 다음 `GPUDeformPool::update` 가 모프 · 스킨 원본 구간을 처음부터 다시 꾸려 통째로 올린다. 어느 구간을 못 올렸는지는 따로 들지 않는다.
             * @details `Rejected` 는 오류를 한 번 남기고 다시 꾸리지 않는다. 같은 요청은 다시 내도 거절된다(`RHISubmitResult`). 다시 꾸리면 프레임마다 버퍼를 새로 만든다.
             */
            static void recordUploadResult( RHIBusyRetry& uploadRetry, RHISubmitResult result )
            {
                if ( result == RHISubmitResult::Rejected )
                    SW_LOG_ERROR_ONCE_ID( "GPUDeformPool.UploadRejected", "A mesh deform buffer upload was rejected - the meshes it holds deform wrongly until the mesh set changes" );
                uploadRetry.record( result );
            }
        };
    } // namespace

    bool GPUDeformPool::isDispatchable() const
    {
        return getMorphVertexCount() > 0 && _morphRests.getRestBuffer()._srv != kInvalidDescriptorIndex && _morph._uav != kInvalidDescriptorIndex;
    }

    uint32 GPUDeformPool::getBaseOf( const Mesh* pMesh ) const
    {
        // 결과 구간은 디스패치가 채울 때만 내준다. 버퍼를 못 만들어 디스패치되지 않는 구간을 내주면 정점 셰이더가 비어 있는 결과를 읽는다 —
        // kInvalidPoolBase 를 받은 배치는 그리지 않는다(GPUMeshBatchBinding::_bDeformRefused). 레스트 포즈로 대신 그리지 않는다.
        const bool bCanRead = pMesh != nullptr && isDispatchable();
        return bCanRead ? _morphRests.findBase( *pMesh ) : kInvalidPoolBase;
    }

    bool GPUDeformPool::isSkinDispatchable() const
    {
        const bool bSourceReadable = _skinSources.getRestBuffer()._srv != kInvalidDescriptorIndex && _skinSources.getWeightBuffer()._srv != kInvalidDescriptorIndex;
        const bool bHasTarget      = getSkinVertexCount() > 0 && _morph._uav != kInvalidDescriptorIndex;
        return bHasTarget && bSourceReadable && _skinInstances.isReadable();
    }

    void GPUSkinSourcePool::update( IRHIDevice* pDevice, const vector<Mesh*>& listSkinMesh, RHIBusyRetry& uploadRetry )
    {
        // 원본 = 스킨 데이터 번호. 같은 메시를 그리는 칸들은 구간 한 벌을 나눠 쓴다(`_markCount` 가 나눠 쓰는 수).
        // 이번 목록에 없는 원본은 구간을 미뤄 돌려준다. 앞 프레임들이 아직 읽는 중일 수 있어 이번 갱신의 펜스 값이 끝나야 다시 나간다.
        _spans.beginUpdate( *pDevice );
        for ( Mesh* pMesh : listSkinMesh )
        {
            const bool bSkipSkinMesh = pMesh == nullptr || pMesh->hasSkin() == false || pMesh->getVertexCount() == 0;
            if ( bSkipSkinMesh )
                continue;
            uint32 arrCount[SpanPolicy::kSpanCount]{};
            arrCount[kRestSpan]   = pMesh->getDrawVertexCount();
            arrCount[kWeightSpan] = pMesh->getDrawVertexCount();
            for ( const MeshMorphTarget& target : pMesh->getMorphTargets() )
            {
                arrCount[kDeltaSpan] += static_cast<uint32>( target._listDelta.size() );
            }
            Entry& source          = _spans.mark( pMesh->getContentID(), arrCount );
            source._payload._pMesh = pMesh;
        }
        // 나간 원본의 구간은 다른 원본이 받아 곧바로 채울 수 있다. 아직 기록하지 않은 복사(그리지 않는 프레임이 남긴 것)가 뒤늦게 덮지 않게 버린다.
        const bool bChanged = _spans.sweep( [this]( const Entry& source )
        {
            for ( uint32 span = 0; span < SpanPolicy::kSpanCount; ++span )
            {
                if ( source._arrCount[span] > 0 ) // 크기 0 인 구간의 시작 0 은 남의 구간 시작이다
                    GPUPendingCopy::drop( _listPendingCopy, getBufferOf( span )._buffer, source._arrBase[span] );
            }
        } );

        const bool bBuffersReady = _restBuffer.isValid() && _weightBuffer.isValid();
        if ( _spans.isEmpty() )
        {
            releaseBuffers( pDevice );
            _spans.clear();
            _vertexCount = 0;
            return;
        }
        if ( bChanged == false && bBuffersReady )
            return;

        // 구간 갱신 구간이다. 이 시간이 이 풀의 스킨 원본 갱신 비용이다(집합이 바뀐 프레임에만 찍힌다). 예산 때문에 못 들어간 원본도 여기서만 다시 시도한다(`placeAdded`).
        SW_PROFILE_SCOPE( "RT.Deform.rebuildSkinSources" );
        clearUploadScratch();
        const bool bPlaced = bBuffersReady && _spans.placeAdded( [this]( const IdentityToken&, const Entry& source )
        { queueSource( source ); } );
        if ( bPlaced )
            flushUpload( pDevice, uploadRetry );
        else
            repack( pDevice, uploadRetry );

        _vertexCount = 0;
        for ( const auto& [dataID, source] : _spans.getEntries() )
        {
            if ( source.isPlaced() )
                _vertexCount += source._arrCount[kRestSpan];
        }
    }

    void GPUSkinSourcePool::clearUploadScratch()
    {
        _listScratchRestRegion.clear();
        _listScratchWeightRegion.clear();
        _listScratchDeltaStart.clear();
        _listScratchFillJob.clear();
        _listScratchFillChunk.clear();
    }

    void GPUSkinSourcePool::queueSource( const Entry& source )
    {
        const Mesh&  mesh       = *source._payload._pMesh;
        const uint32 restCount  = source._arrCount[kRestSpan];
        const uint32 deltaCount = source._arrCount[kDeltaSpan];
        FillJob      job{};
        job._pMesh       = &mesh;
        job._vertexCount = mesh.getVertexCount();
        job._deltaCount  = deltaCount;
        // 레스트 구간: LOD 0 뒤에 낮은 상세 단계 정점이 이어진다(그릴 정점 흐름과 같은 순서라 단계의 범위가 그대로 변형 결과의 범위다).
        job._restFirst   = GPUDeformPoolInternal::appendFillRegion( _listScratchRestRegion, source._arrBase[kRestSpan], restCount );
        job._weightFirst = GPUDeformPoolInternal::appendFillRegion( _listScratchWeightRegion, source._arrBase[kWeightSpan], restCount );
        if ( deltaCount > 0 )
        {
            // 차이 시작 칸은 정점 수 + 1 개다(카운팅 정렬). 세기가 0 에서 시작한다.
            job._deltaFirst = GPUDeformPoolInternal::appendFillRegion( _listScratchRestRegion, source._arrBase[kDeltaSpan], deltaCount );
            job._startFirst = static_cast<uint32>( _listScratchDeltaStart.size() );
            _listScratchDeltaStart.resize( job._startFirst + job._vertexCount + 1u );
        }
        // 원본 하나를 그릴 정점 구간으로 자른다. 거대 원본 하나가 한 프레임에 몰려도 워커가 나눠 채운다. 구간 크기는 원본 크기로만 정해 워커 수와 무관하다(결과 · 순서가 같다).
        const uint32 chunkSize = MathUtil::max( kPoolFillChunkVertices, MathUtil::divideAndRoundUp( restCount, kFillMaxChunks ) );
        const uint32 jobIndex  = static_cast<uint32>( _listScratchFillJob.size() );
        for ( uint32 begin = 0; begin < restCount; begin += chunkSize )
        {
            _listScratchFillChunk.push_back( FillChunk{ jobIndex, begin, MathUtil::min( restCount, begin + chunkSize ) } );
        }
        _listScratchFillJob.push_back( job );
    }

    void GPUSkinSourcePool::computeDeltaStarts()
    {
        if ( _listScratchDeltaStart.empty() )
            return; // 차이가 있는 원본이 없다
        uint32* const        pStart = _listScratchDeltaStart.data();
        const FillJob* const pJob   = _listScratchFillJob.data();
        // 읽는 것: 일 목록 · 메시의 모프 차이. 쓰는 것: 구간의 제 정점 시작 칸(구간끼리 겹치지 않는다). 공유 쓰기는 없다.
        EngineThreadAccess::parallelFor( span<FillChunk>( _listScratchFillChunk ), ParallelSchedule::byCost(), [pJob, pStart]( uint32, FillChunk& chunk )
        {
            const FillJob& job = pJob[chunk._job];
            if ( job._deltaCount > 0 )
                GPUDeformPoolInternal::countSkinDeltas( *job._pMesh, chunk._begin, chunk._end, pStart + job._startFirst );
        } );
        // 쓰는 것: 원본의 제 시작 칸. 공유 쓰기는 없다.
        EngineThreadAccess::parallelFor( span<FillJob>( _listScratchFillJob ), ParallelSchedule::byCost(), [pStart]( uint32, FillJob& job )
        {
            if ( job._deltaCount > 0 )
                GPUDeformPoolInternal::computeSkinDeltaPrefixSum( job._vertexCount, pStart + job._startFirst );
        } );
    }

    void GPUSkinSourcePool::flushUpload( IRHIDevice* pDevice, RHIBusyRetry& uploadRetry )
    {
        if ( _listScratchFillJob.empty() )
            return;
        // 채우기는 정점 구간 단위로 병렬이고(구간 = `queueSource` 가 자른 원본의 그릴 정점 범위) 업로드 메모리에 바로 쓴다. 메인 메모리에 모았다가 렌더 스레드가 다시 복사하지 않는다.
        // 차이가 있으면 카운팅 정렬이라 단계 사이에 막이 있다: 세기 → 누적합 → 가중치 → 레스트 · 차이. 가중치가 밀리기 전 시작 번호를 읽어서 차이를 쓰는 레스트 버퍼가 뒤다.
        // `byCost` 는 앞 구간을 직접 재어 남은 일이 디스패치보다 싸면 직렬로 돈다. 구간 하나가 디스패치보다 커서(`kPoolFillChunkVertices`) 거대 원본 하나도 구간 수만큼 나뉜다.
        computeDeltaStarts();
        uint32* const               pStart = _listScratchDeltaStart.data();
        const FillJob* const        pJob   = _listScratchFillJob.data();
        const span<FillChunk>       listChunk{ _listScratchFillChunk };
        const RHIBufferFillDelegate fillWeight = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [pJob, pStart, listChunk]( void* pDestination )
        {
            float4* const pWeight = static_cast<float4*>( pDestination );
            // 읽는 것: 일 목록 · 메시의 스킨 정점 · 차이 시작. 쓰는 것: 구간의 제 가중치 칸. 공유 쓰기는 없다.
            EngineThreadAccess::parallelFor( listChunk, ParallelSchedule::byCost(), [pJob, pStart, pWeight]( uint32, FillChunk& chunk )
            {
                const FillJob&      job       = pJob[chunk._job];
                const uint32* const pJobStart = job._deltaCount > 0 ? pStart + job._startFirst : nullptr;
                GPUDeformPoolInternal::fillSkinWeights( *job._pMesh, chunk._begin, chunk._end, pJobStart, pWeight + static_cast<size_t>( job._weightFirst ) * shaderslot::kSkinFloat4PerVertex );
            } );
        } );
        const RHIBufferFillDelegate fillRest   = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [pJob, pStart, listChunk]( void* pDestination )
        {
            GPUMorphVertex* const pRest = static_cast<GPUMorphVertex*>( pDestination );
            // 읽는 것: 일 목록 · 메시의 정점과 모프 차이. 쓰는 것: 구간의 제 레스트 칸 · 제 정점의 차이 칸 · 제 정점의 시작 칸. 공유 쓰기는 없다.
            EngineThreadAccess::parallelFor( listChunk, ParallelSchedule::byCost(), [pJob, pStart, pRest]( uint32, FillChunk& chunk )
            {
                const FillJob& job = pJob[chunk._job];
                GPUDeformPoolInternal::fillSkinRests( *job._pMesh, chunk._begin, chunk._end, pRest + job._restFirst );
                if ( job._deltaCount > 0 )
                    GPUDeformPoolInternal::scatterSkinDeltas( *job._pMesh, chunk._begin, chunk._end, pRest + job._deltaFirst, pStart + job._startFirst );
            } );
        } );
        GPUDeformPoolInternal::recordUploadResult( uploadRetry, pDevice->fillBufferRegions( _weightBuffer._buffer, _listScratchWeightRegion.data(), static_cast<uint32>( _listScratchWeightRegion.size() ), fillWeight ) );
        GPUDeformPoolInternal::recordUploadResult( uploadRetry, pDevice->fillBufferRegions( _restBuffer._buffer, _listScratchRestRegion.data(), static_cast<uint32>( _listScratchRestRegion.size() ), fillRest ) );
    }

    void GPUSkinSourcePool::queueOldPoolCopies( RHIBufferHandle oldRestBuffer, RHIBufferHandle oldWeightBuffer )
    {
        // 구간 종류(레스트 · 차이 · 가중치)를 바깥에서 돌아 같은 버퍼 쌍의 복사가 잇따른다. 복사는 쌍마다 전이 한 쌍만 낸다(`GPUPendingCopy::record`).
        for ( uint32 span = 0; span < SpanPolicy::kSpanCount; ++span )
        {
            const RHIBufferHandle oldBuffer = span == kWeightSpan ? oldWeightBuffer : oldRestBuffer;
            for ( const auto& [contentID, source] : _spans.getEntries() )
            {
                const uint32 oldBase = source._payload._arrOldBase[span];
                const bool   bCopied = source.isPlaced() && oldBase != kInvalidPoolBase;
                if ( bCopied == false || source._arrCount[span] == 0 )
                    continue;
                constexpr uint64 kStride = GPUDeformPoolInternal::kSkinSourceStride;
                _listPendingCopy.push_back( GPUPendingCopy{ getBufferOf( span )._buffer, source._arrBase[span] * kStride, oldBuffer, oldBase * kStride, source._arrCount[span] * kStride, source._arrBase[span] } );
            }
        }
    }

    void GPUSkinSourcePool::recordPendingCopies( IRHICommandList& cmd, IRHIDevice& device )
    {
        GPUPendingCopy::record( _listPendingCopy, cmd, RHIBufferState::ShaderResource );
        releaseRetiredBuffers( &device ); // 옛 버퍼를 읽는 복사를 방금 기록했다. 장치가 이 프레임이 끝난 뒤에 놓는다
    }

    void GPUSkinSourcePool::repack( IRHIDevice* pDevice, RHIBusyRetry& uploadRetry )
    {
        // 새 버퍼는 아무 프레임도 읽지 않는다 — 구간 풀이 대기 중인 반납까지 버리고 살아 있는 원본을 앞에서부터 잇는다. 두 할당기(레스트 · 가중치)의 최소 · 상한은 같다.
        constexpr uint32 kRestAllocator                          = SpanPolicy::getAllocatorOf( kRestSpan );
        constexpr uint32 kWeightAllocator                        = SpanPolicy::getAllocatorOf( kWeightSpan );
        constexpr uint32 arrMinimum[SpanPolicy::kAllocatorCount] = { kMinElements, kMinElements };
        constexpr uint32 arrMaximum[SpanPolicy::kAllocatorCount] = { kMaxElements, kMaxElements };

        // 옛 버퍼에 내용이 있는 원본은 CPU 정점을 다시 읽지 않고 새 버퍼로 GPU 복사한다(정점 풀 `GPUMeshVertexPool::repack` 과 같다). 올리는 것은 새 원본뿐이다.
        // 가중치 안의 차이 시작은 원본 안 상대 번호라 자리가 옮겨도 바이트가 그대로다. 옛 자리는 아래에서 새 자리로 덮이므로 먼저 적어 둔다.
        const RHIBufferHandle oldRestBuffer   = _restBuffer._buffer;
        const RHIBufferHandle oldWeightBuffer = _weightBuffer._buffer;
        const bool            bHasOldPool     = _restBuffer.isValid() && _weightBuffer.isValid();
        for ( auto& [contentID, source] : _spans.getEntries() )
        {
            for ( uint32 span = 0; span < SpanPolicy::kSpanCount; ++span )
            {
                source._payload._arrOldBase[span] = bHasOldPool ? source._arrBase[span] : kInvalidPoolBase;
            }
        }
        const auto create = [&]( const uint32( &arrCapacity )[SpanPolicy::kAllocatorCount] )
        {
            const uint32 restCapacity   = arrCapacity[kRestAllocator];
            const uint32 weightCapacity = arrCapacity[kWeightAllocator];
            if ( bHasOldPool )
            {
                // 복사를 기록한 뒤에 놓는다. 아직 기록하지 않은 앞 복사(더 옛 버퍼 → 이 버퍼)도 남아 새 복사보다 먼저 기록된다.
                _listRetiredBuffer.push_back( std::exchange( _restBuffer, RHIStructuredBuffer{} ) );
                _listRetiredBuffer.push_back( std::exchange( _weightBuffer, RHIStructuredBuffer{} ) );
            }
            else
            {
                releaseBuffers( pDevice );
            }
            const bool bCreated = _restBuffer.ensureCapacity( pDevice, GPUDeformPoolInternal::kElementStride, restCapacity * shaderslot::kMorphFloat4PerVertex,
                                                              kRHIStructuredReadUsage, true, false, nullptr ) &&
                                  _weightBuffer.ensureCapacity( pDevice, GPUDeformPoolInternal::kElementStride, weightCapacity * shaderslot::kSkinFloat4PerVertex,
                                                                kRHIStructuredReadUsage, true, false, nullptr );
            if ( bCreated )
                return true;
            // 못 만들면 오류다 — 그 버퍼를 읽는 구간은 디스패치되지 않고(isSkinDispatchable) 스킨 메시들은 그리지 않는다(getBaseOf).
            SW_LOG_ERROR_ID( "GPUDeformPool.CouldNotCreateSkin", "Could not create the skin source buffers (%# / %# elements) - skinned meshes are not drawn", restCapacity, weightCapacity );
            releaseBuffers( pDevice );
            return false;
        };

        clearUploadScratch();
        const uint32 unplacedCount = _spans.repack( arrMinimum, arrMaximum, create, [&]( const IdentityToken&, const Entry& source, bool bPlaced )
        {
            if ( bPlaced && source._payload._arrOldBase[kRestSpan] == kInvalidPoolBase )
                queueSource( source );
        } );
        if ( _restBuffer.isValid() == false )
            return;
        queueOldPoolCopies( oldRestBuffer, oldWeightBuffer );
        // 상한 초과는 오류다 — 그 원본은 풀에 없고(그 인스턴스는 getBaseOf = kInvalidPoolBase) 그 배치는 그리지 않는다(바인드 포즈로 대신 그리지 않는다).
        if ( unplacedCount > 0 )
            SW_LOG_ERROR_ID( "GPUDeformPool.SkinSourceBufferLimit", "Skin source buffer limit exceeded (%# elements) - the remaining skinned meshes are not drawn", kMaxElements );
        flushUpload( pDevice, uploadRetry );
    }

    void GPUSkinSourcePool::releaseBuffers( IRHIDevice* pDevice )
    {
        _restBuffer.release( pDevice );
        _weightBuffer.release( pDevice );
        _listPendingCopy.clear(); // 도착 버퍼가 없다
        releaseRetiredBuffers( pDevice );
    }

    void GPUSkinSourcePool::releaseRetiredBuffers( IRHIDevice* pDevice )
    {
        for ( RHIStructuredBuffer& retired : _listRetiredBuffer )
        {
            retired.release( pDevice );
        }
        _listRetiredBuffer.clear();
    }

    void GPUSkinSourcePool::release( IRHIDevice* pDevice )
    {
        releaseBuffers( pDevice );
        _spans.clear();
        _vertexCount = 0;
    }

    const GPUSkinSourcePool::Entry* GPUSkinSourcePool::findPlaced( const Mesh& mesh ) const
    {
        const Entry* const pEntry = _spans.find( mesh.getContentID() );
        return pEntry != nullptr && pEntry->isPlaced() ? pEntry : nullptr;
    }

    void GPUDeformPool::update( const RHIUploadPhase& phase, const vector<Mesh*>& listMorphMesh, const vector<Mesh*>& listSkinMesh, const vector<AnimationSkinAllocationKey>& listSkinSlot,
                                const vector<uint32>& listSkinLOD, const vector<uint8>& listSkinOptional, uint32 maxVertexCount )
    {
        IRHIDevice* const pDevice = &phase.getDevice();

        // 지난 update 의 갱신이 `Busy` 였다. 모프는 처음부터 다시 꾸리고, 스킨 원본은 버퍼를 놓아 다시 꾸리게 하고, 인스턴스 표는 집합 비교를 지워 다시 짓는다.
        const bool bRepack = _uploadRetry.consumeRetry();
        if ( bRepack )
        {
            _skinSources.releaseBuffers( pDevice );
            _skinInstances.invalidateRequest();
        }

        // 모프 구간은 바뀐 메시만 올린다. 레스트 포즈 · 스킨 가중치는 변하지 않으므로 한 번만 올린다 — 매 프레임 올리면 이 클래스가 없애려던
        // 바로 그 비용(정점 재업로드)을 다시 치르게 된다.
        bool bMorphChanged = false;
        {
            SW_PROFILE_SCOPE( "RT.Deform.updateMorphMeshes" );
            bMorphChanged = _morphRests.update( phase, listMorphMesh, maxVertexCount, bRepack, _uploadRetry );
        }
        const GPUSkinInstanceTable::Request request{ listSkinMesh, listSkinSlot, listSkinLOD, listSkinOptional };
        if ( bMorphChanged == false && _skinInstances.isSameRequest( request ) )
            return;
        // 여기부터는 배치가 바뀐 프레임뿐이다. 안쪽 `RT.Deform.rebuildSkinSources` 와의 차이가 인스턴스 표 · 결과 버퍼 몫이다(캐릭터 하나의 LOD 만 바뀌어도 온다).
        SW_PROFILE_SCOPE( "RT.Deform.rebuildSkinLayout" );

        // 스킨 구간은 모프 용량 뒤에서 시작한다 — 모프 메시가 들고 나도 용량이 그대로면 스킨 인스턴스의 시작이 그대로다.
        _skinVertexBase = _morphRests.getCapacity();

        // 스킨 원본(바뀐 때만 올린다)과 인스턴스 — 인스턴스는 칸마다 하나이고 결과 구간 · 원본 구간 · 팔레트 시작을 표에 한 줄씩 갖는다.
        _skinSources.update( pDevice, listSkinMesh, _uploadRetry );
        _skinInstances.rebuild( request, _skinSources, _morphRests, _skinVertexBase, maxVertexCount );

        if ( _skinVertexBase + getSkinVertexCount() == 0 )
        {
            _morph.release( pDevice );
            _skinInstances.releaseBuffers( pDevice );
            return;
        }

        ensureDeformBuffers( phase );
    }

    void GPUSkinInstanceTable::advanceHistory()
    {
        // 바꾸기 전 이번 벌이 다음 프레임의 지난 벌이다 — 배치가 그대로이고 그 벌에 디스패치했을 때만 지난 위치로 믿는다.
        _bHistoryValid           = ( _bLayoutChanged == SW_FALSE && _bDispatchedSinceAdvance != SW_FALSE ) ? SW_TRUE : SW_FALSE;
        _parity                  = 1u - _parity;
        _bLayoutChanged          = SW_FALSE;
        _bDispatchedSinceAdvance = SW_FALSE;
    }

    bool GPUSkinInstanceTable::isSameRequest( const Request& request ) const
    {
        const bool bSameList = Mesh::isSameContentList( request._listMesh, _listBuiltContentID ) && request._listSlot == _listBuiltSlot && request._listLOD == _listBuiltLOD;
        // 다 들던 배치는 표시가 바뀌어도(유닛이 뷰 경계를 넘나들어도) 그대로다.
        return bSameList && ( _bOverflowed == SW_FALSE || request._listOptional == _listBuiltOptional );
    }

    void GPUSkinInstanceTable::clearRows()
    {
        _listResultOffset.clear();
        _listMesh.clear();
        _listSlot.clear();
        _listRow.clear();
        _boneCount       = 0;
        _frameValueCount = 0;
    }

    uint32 GPUSkinInstanceTable::place( const Mesh* pMesh, uint32 skinSlot, uint32 lodIndex, Placement& placement )
    {
        const bool bInMorph  = pMesh != nullptr && placement._morphs.findBase( *pMesh ) != kInvalidPoolBase;
        const bool bSeenSlot = skinSlot < _listResultOffset.size() && _listResultOffset[skinSlot]._resultStart != kInvalidPoolBase;
        const bool bSkipMesh = pMesh == nullptr || pMesh->hasSkin() == false || pMesh->getVertexCount() == 0 || bInMorph || bSeenSlot || skinSlot == kInvalidPoolBase;
        if ( bSkipMesh )
            return 0;
        const GPUSkinSourcePool::Entry* const pSource = placement._sources.findPlaced( *pMesh );
        if ( pSource == nullptr )
            return 0; // 원본이 상한을 넘어 풀에 못 들어갔다(오류는 갱신에서 남겼다)
        // 칸이 그리는 단계 하나만 변형한다 — LOD 0 은 [0, 정점 수), 낮은 단계 k 는 그 단계의 정점 흐름 범위, 무효(군중 묶음)는 모든 단계다.
        const vector<MeshLOD>& listLOD    = pMesh->getLODs();
        const bool             bAllLevels = lodIndex == kInvalidPoolBase;
        const MeshLOD*         pLower     = ( bAllLevels == false && lodIndex > 0 && listLOD.empty() == false ) ? &listLOD[MathUtil::min( static_cast<size_t>( lodIndex ), listLOD.size() ) - 1] : nullptr;
        const uint32           first      = pLower != nullptr ? pLower->_firstVertex : 0u;
        const uint32           count      = pLower != nullptr ? pLower->_vertexCount : ( bAllLevels ? pMesh->getDrawVertexCount() : pMesh->getVertexCount() );
        // 자리가 없으면 이 메시는 풀에 없고(getBaseOf = kInvalidPoolBase) 그 배치는 그리지 않는다(바인드 포즈로 대신 그리지 않는다). 오류로 볼지는 부른 쪽이 정한다.
        if ( placement._vertexBase + placement._nextResult + count > placement._maxVertexCount )
            return count;
        GPUSkinInstanceRow row{};
        row._resultOffset     = placement._nextResult;
        row._sourceBase       = pSource->_arrBase[GPUSkinSourcePool::kWeightSpan] + first;
        row._restBase         = pSource->_arrBase[GPUSkinSourcePool::kRestSpan] + first;
        row._deltaBase        = pSource->_arrBase[GPUSkinSourcePool::kDeltaSpan];
        row._vertexCount      = count;
        row._paletteBase      = _boneCount;
        row._morphTargetCount = pLower != nullptr ? 0u : pMesh->getMorphTargetCount(); // 낮은 단계 정점은 모프 차이가 없다(`Mesh::setLODs`)
        row._frameValueBase   = _frameValueCount;                                      // 팔레트 뒤 구간 기준 — 팔레트 본 수가 정해진 뒤 `rebuild` 가 절대 위치로 옮긴다
        if ( skinSlot >= _listResultOffset.size() )
            _listResultOffset.resize( static_cast<size_t>( skinSlot ) + 1u, GPUSkinResultOffset{} );
        // 정점 셰이더는 정점 흐름 번호(낮은 단계면 그 단계 첫 정점부터)에서 첫 정점을 빼고 결과 시작에 더한다.
        _listResultOffset[skinSlot] = GPUSkinResultOffset{ placement._vertexBase + placement._nextResult, first };
        _listMesh.push_back( pMesh );
        _listSlot.push_back( skinSlot );
        _listRow.push_back( row );
        _boneCount += pMesh->getSkinBoneCount();
        _frameValueCount += shaderslot::kSkinFrameHeaderFloats + row._morphTargetCount;
        placement._nextResult += count;
        return 0;
    }

    void GPUSkinInstanceTable::rebuild( const Request& request, const GPUSkinSourcePool& sources, const GPUMorphRestPool& morphs, uint32 vertexBase, uint32 maxVertexCount )
    {
        _listBuiltSlot     = request._listSlot;
        _listBuiltLOD      = request._listLOD;
        _listBuiltOptional = request._listOptional;
        _bLayoutChanged    = SW_TRUE; // 결과 자리나 칸의 주인(세대)이 바뀐다 — 지난 벌은 이 배치의 지난 프레임이 아니다
        Mesh::collectContentIDs( request._listMesh, _listBuiltContentID );

        const size_t skinCount = request._listMesh.size();
        SW_ASSERT( request._listOptional.size() == skinCount );
        // 받은 차례로 놓아 본다. 모두 들면 없어도 되는 칸 표시를 보지 않는다 — 유닛이 뷰 경계를 넘나들어도 배치(와 지난 벌)가 흔들리지 않는다.
        clearRows();
        Placement placement{ sources, morphs, vertexBase, maxVertexCount };
        uint32    droppedCount       = 0;
        uint64    droppedVertexCount = 0;
        for ( size_t skinIndex = 0; skinIndex < skinCount; ++skinIndex )
        {
            const uint32 missingCount = place( request._listMesh[skinIndex], request._listSlot[skinIndex]._slot, request._listLOD[skinIndex], placement );
            droppedCount += missingCount > 0 ? 1u : 0u;
            droppedVertexCount += missingCount;
        }
        _bOverflowed = droppedCount > 0 ? SW_TRUE : SW_FALSE;
        if ( _bOverflowed == SW_TRUE )
        {
            // 모자란다 — 처음부터 다시 놓는다. 꼭 그리는 칸을 먼저, 없어도 되는 칸(어느 뷰의 절두체에도 없는 유닛)은 남는 자리에만. 못 든 없어도 되는 칸은 오류가 아니다.
            clearRows();
            placement._nextResult = 0;
            droppedCount          = 0;
            droppedVertexCount    = 0;
            for ( size_t skinIndex = 0; skinIndex < skinCount; ++skinIndex )
            {
                if ( request._listOptional[skinIndex] == SW_TRUE )
                    continue;
                const uint32 missingCount = place( request._listMesh[skinIndex], request._listSlot[skinIndex]._slot, request._listLOD[skinIndex], placement );
                droppedCount += missingCount > 0 ? 1u : 0u;
                droppedVertexCount += missingCount;
            }
            for ( size_t skinIndex = 0; skinIndex < skinCount; ++skinIndex )
            {
                if ( request._listOptional[skinIndex] == SW_TRUE )
                    (void)place( request._listMesh[skinIndex], request._listSlot[skinIndex]._slot, request._listLOD[skinIndex], placement );
            }
        }
        // 배치가 바뀐 재구성마다 한 줄이다. 몇 명이 빠졌고 얼마나 모자란지가 있어야 LOD 표 · 인원을 맞출 수 있다(메시마다 찍으면 같은 줄이 수백 번 나온다).
        if ( droppedCount > 0 )
        {
            SW_LOG_ERROR_ID( "GPUDeformPool.MeshDeformPoolLimit", "Mesh deform pool limit exceeded (%# vertices, %# in use) - %# skinned meshes needing %# more vertices are not drawn", maxVertexCount,
                             vertexBase + placement._nextResult, droppedCount, droppedVertexCount );
        }
        // 프레임 값(스키닝 방식 + 모프 가중치)은 팔레트 버퍼의 본 행 뒤에 float4 로 싣는다 — 셰이더는 그 버퍼를 float 배열로 본다(float4 셋 × 본 수 = float 열둘 × 본 수).
        for ( GPUSkinInstanceRow& row : _listRow )
        {
            row._frameValueBase += _boneCount * shaderslot::kSkinFloat4PerBone * 4u;
        }
        _vertexCount = placement._nextResult;
    }

    void GPUSkinInstanceRow::populateInstanceBuffer( const vector<GPUSkinInstanceRow>& listRow, uint32 skinVertexCount, vector<uint32>& outListWord )
    {
        outListWord.clear();
        if ( listRow.empty() )
            return;
        const size_t rowWordCount = listRow.size() * ( sizeof( GPUSkinInstanceRow ) / sizeof( uint32 ) );
        const uint32 groupCount   = ( skinVertexCount + shaderslot::kSkinVerticesPerGroup - 1u ) / shaderslot::kSkinVerticesPerGroup;
        outListWord.resize( rowWordCount + ( static_cast<size_t>( groupCount ) + 3u ) / 4u * 4u, 0u ); // 버퍼 원소가 uint4 라 표도 넷씩이다
        Memory::copy( outListWord.data(), listRow.data(), rowWordCount * sizeof( uint32 ) );
        size_t rowIndex = 0;
        for ( uint32 groupIndex = 0; groupIndex < groupCount; ++groupIndex )
        {
            const uint32 firstVertex = groupIndex * shaderslot::kSkinVerticesPerGroup;
            while ( rowIndex + 1u < listRow.size() && listRow[rowIndex + 1u]._resultOffset <= firstVertex )
            {
                ++rowIndex;
            }
            outListWord[rowWordCount + groupIndex] = static_cast<uint32>( rowIndex );
        }
    }

    void GPUSkinInstanceRow::writePalette( float4* pPalette, uint32 boneCount, const GPUSkinPalette* pEntry, const vector<float4>* pListRow, const vector<float32>* pListMorphWeight ) const
    {
        static_assert( shaderslot::kSkinFrameHeaderFloats == 1u, "프레임 값 머리는 스키닝 방식 하나다" );
        float4* const pBone           = pPalette + static_cast<size_t>( _paletteBase ) * shaderslot::kSkinFloat4PerBone;
        const bool    bDualQuaternion = pEntry != nullptr && pEntry->_bDualQuaternion != 0;
        uint32        copiedBoneCount = 0;
        const bool    bHasRowList     = pEntry != nullptr && pListRow != nullptr;
        if ( bHasRowList && pEntry->_firstRow < pListRow->size() )
        {
            const size_t listedBoneCount = ( pListRow->size() - pEntry->_firstRow ) / shaderslot::kSkinFloat4PerBone;
            copiedBoneCount              = static_cast<uint32>( MathUtil::min( static_cast<size_t>( MathUtil::min( boneCount, pEntry->_boneCount ) ), listedBoneCount ) );
            Memory::copy( pBone, pListRow->data() + pEntry->_firstRow, static_cast<size_t>( copiedBoneCount ) * shaderslot::kSkinFloat4PerBone * sizeof( float4 ) );
        }
        // 팔레트에 없는 본은 단위 변환 — 그 인스턴스의 본 행 방식으로 적는다.
        for ( uint32 boneIndex = copiedBoneCount; boneIndex < boneCount; ++boneIndex )
        {
            float4* const pRow = pBone + static_cast<size_t>( boneIndex ) * shaderslot::kSkinFloat4PerBone;
            if ( bDualQuaternion )
            {
                pRow[0] = float4{ 0.0f, 0.0f, 0.0f, 1.0f }; // 실수부 — 회전 없음
                pRow[1] = float4{ 0.0f, 0.0f, 0.0f, 0.0f }; // 허수부 — 이동 없음
                pRow[2] = float4{ 1.0f, 1.0f, 1.0f, 0.0f }; // 스케일 1
                continue;
            }
            pRow[0] = float4{ 1.0f, 0.0f, 0.0f, 0.0f };
            pRow[1] = float4{ 0.0f, 1.0f, 0.0f, 0.0f };
            pRow[2] = float4{ 0.0f, 0.0f, 1.0f, 0.0f };
        }
        // 프레임 값 — 머리(스키닝 방식), 뒤로 모프 가중치를 타깃 수만큼. 이웃 인스턴스와 float4 를 나눠 쓰므로 float 단위로만 쓴다.
        float32* const pValue         = reinterpret_cast<float32*>( pPalette ) + _frameValueBase;
        pValue[0]                     = bDualQuaternion ? shaderslot::kSkinMethodDualQuaternion : shaderslot::kSkinMethodLinear;
        float32* const pWeight        = pValue + shaderslot::kSkinFrameHeaderFloats;
        uint32         copiedCount    = 0;
        const bool     bHasWeightList = pEntry != nullptr && pListMorphWeight != nullptr;
        if ( bHasWeightList && pEntry->_firstMorphWeight < pListMorphWeight->size() )
        {
            const size_t listedCount = pListMorphWeight->size() - pEntry->_firstMorphWeight;
            copiedCount              = static_cast<uint32>( MathUtil::min( static_cast<size_t>( MathUtil::min( _morphTargetCount, pEntry->_morphWeightCount ) ), listedCount ) );
            Memory::copy( pWeight, pListMorphWeight->data() + pEntry->_firstMorphWeight, static_cast<size_t>( copiedCount ) * sizeof( float32 ) );
        }
        for ( uint32 targetIndex = copiedCount; targetIndex < _morphTargetCount; ++targetIndex )
        {
            pWeight[targetIndex] = 0.0f;
        }
    }

    GPUDeformResult GPUDeformResult::fromVertex( const MeshVertex& vertex )
    {
        GPUDeformResult result{};
        result._arrPosition[0] = vertex._arrPosition[0];
        result._arrPosition[1] = vertex._arrPosition[1];
        result._arrPosition[2] = vertex._arrPosition[2];
        result._normal         = OctahedralNormal::fromNormal( vertex.getNormal() );
        result._tangent        = OctahedralNormal::fromNormal( vertex.getTangent() );
        return result;
    }

    void GPUDeformPool::ensureDeformBuffers( const RHIUploadPhase& phase )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // 결과는 컴퓨트가 채우므로 초기값이 필요 없어 구간이 바뀌어도 올릴 것이 없다(용량만 맞춘다). 스킨 구간은 두 벌이다(지난 프레임 결과, 머리말 참고).
        const bool bMorphBuffer = _morph.ensureCapacity( pDevice, static_cast<uint32>( sizeof( uint32 ) ), getResultVertexCapacity() * shaderslot::kMorphResultWordsPerVertex,
                                                         kRHIStructuredReadWriteUsage, true, true, nullptr );
        _skinInstances.ensureBuffers( phase, _uploadRetry );

        // 버퍼나 UAV 를 못 받으면(장치 메모리 부족 · 드라이버 거절) 디스패치가 돌지 않고 getBaseOf 가 kInvalidPoolBase 를 내 변형 메시는 그리지 않는다.
        // 레스트 포즈로 대신 그리지 않는다. 백엔드가 GPU 변형을 아예 못 하면 능력 질의(_bGPUMeshMorph)가 풀을 만들지 않는다 — 그쪽은 실패가 아니다.
        if ( bMorphBuffer == false )
            SW_LOG_ERROR_ID( "GPUDeformPool.FailedCreateMorphResult", "Failed to create the morph result buffer (%# vertices) - deformed meshes are not drawn", _skinVertexBase + getSkinVertexCount() );
        else if ( _morph._uav == kInvalidDescriptorIndex )
            SW_LOG_ERROR_ID( "GPUDeformPool.FailedBindUAVMorph", "Failed to bind a UAV to the morph result buffer - deformed meshes are not drawn" );
    }

    void GPUSkinInstanceTable::ensureBuffers( const RHIUploadPhase& phase, RHIBusyRetry& uploadRetry )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        GPUSkinInstanceRow::populateInstanceBuffer( _listRow, _vertexCount, _listScratchRowWord );
        GPUDeformPoolInternal::recordUploadResult( uploadRetry, GPUDeformPoolInternal::uploadAll( phase, _rowBuffer, _listScratchRowWord.data(), static_cast<uint32>( _listScratchRowWord.size() / 4u ) ) );
        // 칸 표 — 원소가 uint2 라 셰이더 선언(StructuredBuffer<uint2>)과 같은 stride 로 만든다. 못 만들면 표가 걸리지 않아 스킨 메시는 그리지 않는다(셰이더가 NaN 위치로 버린다).
        const uint32 skinResultOffsetCount = static_cast<uint32>( _listResultOffset.size() );
        if ( skinResultOffsetCount == 0 )
            _resultOffsetBuffer.release( pDevice );
        else if ( _resultOffsetBuffer.ensureCapacity( pDevice, static_cast<uint32>( sizeof( GPUSkinResultOffset ) ), skinResultOffsetCount, kRHIStructuredReadUsage, true, false, nullptr ) == false )
            SW_LOG_ERROR_ID( "GPUDeformPool.FailedCreateSkinResultOffset", "Failed to create the skin slot table (%# slots) - skinned meshes are not drawn", skinResultOffsetCount );
        else
            GPUDeformPoolInternal::recordUploadResult( uploadRetry, _resultOffsetBuffer.upload( phase, _listResultOffset.data(), skinResultOffsetCount * static_cast<uint32>( sizeof( GPUSkinResultOffset ) ) ) );
        if ( _boneCount > 0 )
        {
            if ( _paletteBuffer.ensureCapacity( pDevice, GPUDeformPoolInternal::kElementStride, getPaletteElementCount(),
                                                kRHIStructuredReadUsage, true, false, nullptr ) == false )
                SW_LOG_ERROR_ID( "GPUDeformPool.FailedCreateSkinPalette", "Failed to create the skin palette buffer (%# bones) - skinned meshes are not drawn", _boneCount );
        }
        else
        {
            _paletteBuffer.release( pDevice );
        }
    }

    bool GPUMorphRestPool::update( const RHIUploadPhase& phase, const vector<Mesh*>& listMorphMesh, uint32 maxVertexCount, bool bRepack, RHIBusyRetry& uploadRetry )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // 돌려받은 구간의 키는 이번 호출이 낸 펜스 값이고, GPU 가 끝냈다고 알린 값까지만 다시 나간다(GPUMeshVertexPool::update 와 같은 규칙).
        _spans.beginUpdate( *pDevice );
        // 표시: 처음 보는 내용 토큰은 새 구간이 필요하다. 지워진 자리의 새 메시 · setVertices 는 새 토큰이라 여기로 오고, 옛 토큰의 항목은 쓸기가 돌려준다.
        for ( Mesh* pMesh : listMorphMesh )
        {
            if ( pMesh == nullptr || pMesh->getVertexCount() == 0 )
                continue;
            const uint32 arrCount[SpanPolicy::kSpanCount] = { pMesh->getVertexCount() };
            Entry&       entry                            = _spans.mark( pMesh->getContentID(), arrCount );
            entry._payload._pMesh                         = pMesh;
        }
        // 쓸기: 이번 목록에 없는 메시의 칸을 돌려준다(구간은 구간 풀이 펜스 뒤에 돌려받는다). 메시는 따라가지 않는다.
        const auto onRemove = [this]( const Entry& entry )
        {
            if ( entry._payload._slot != kInvalidPoolBase )
                (void)_freeSlot.release( _listMesh, entry._payload._slot ); // 비우기 전 값(메시)은 쓰지 않는다
        };
        const bool bChanged = _spans.sweep( onRemove );
        if ( _spans.isEmpty() )
        {
            // 모프 메시가 없다 — 모프 구간을 통째로 놓는다. 스킨 구간은 0 에서 시작한다.
            const bool bHadMorph = _restBuffer.isValid() || getCapacity() > 0;
            _restBuffer.release( pDevice );
            _spans.clear();
            _listMesh.clear();
            _freeSlot.clear();
            _listProgramGeneration.clear();
            _listSlotUploaded.clear();
            return bChanged || bHadMorph;
        }
        if ( bChanged == false && bRepack == false )
            return false;

        // 칸이 바뀌었을 수 있다 — 다음 updatePrograms 가 프로그램 표를 다시 올린다(같은 칸에 다른 메시가 들어와 번호가 우연히 같을 수 있다).
        _listProgramGeneration.clear();
        _listSlotUploaded.clear(); // 새로 올린 레스트는 처음 정점이다 — 동적 메시는 지금 벌을 다시 올린다

        // 들어온 메시(예산 때문에 못 들어간 메시의 다시 시도 포함)에 구간과 칸을 준다. 하나라도 자리가 없으면 새 버퍼로 다시 채운다.
        const bool bNeedsRepack = bRepack || _restBuffer.isValid() == false;
        if ( bNeedsRepack || placeAdded( pDevice, uploadRetry ) == false )
            repack( phase, maxVertexCount, uploadRetry );
        return true;
    }

    bool GPUMorphRestPool::placeAdded( IRHIDevice* pDevice, RHIBusyRetry& uploadRetry )
    {
        _listScratchRegion.clear();
        _listScratchFillChunk.clear();
        // 자리가 모자라면 이번에 받은 구간은 지워지고 칸은 남는다. 다시 꾸리기가 남은 칸을 그대로 쓴다.
        const bool bPlaced = _spans.placeAdded( [this]( const IdentityToken&, Entry& entry )
        {
            const Mesh* const pMesh = entry._payload._pMesh;
            if ( entry._payload._slot == kInvalidPoolBase )
                entry._payload._slot = _freeSlot.allocate( _listMesh, pMesh );
            const uint32 restFirst = GPUDeformPoolInternal::appendFillRegion( _listScratchRegion, entry._arrBase[0], entry._arrCount[0] );
            queueRests( *pMesh, pMesh->getCPUView().getVertices(), entry._arrCount[0], entry._payload._slot, restFirst );
        } );
        if ( bPlaced == false )
            return false;
        flushRests( *pDevice, uploadRetry );
        return true;
    }

    void GPUMorphRestPool::repack( const RHIUploadPhase& phase, uint32 maxVertexCount, RHIBusyRetry& uploadRetry )
    {
        // 살아 있는 메시를 앞에서부터 잇는다. 칸 번호는 그대로 둔다. 레스트 버퍼는 다 모은 뒤 아래에서 새로 만든다(만들기 단계는 모을 자리만 잡는다).
        const uint32 arrMinimum[SpanPolicy::kAllocatorCount] = { kMinVertices };
        const uint32 arrMaximum[SpanPolicy::kAllocatorCount] = { maxVertexCount };
        const auto   create                                  = [this]( const uint32( &arrCapacity )[SpanPolicy::kAllocatorCount] )
        {
            // 빈 자리는 0(노멀 w = 0 → 칸 없음)으로 둔다. 컴퓨트는 빈 자리도 돌지만 그 결과는 아무도 읽지 않는다.
            _listScratchRest.assign( arrCapacity[0], GPUMorphVertex{} );
            return true;
        };
        _listScratchFillChunk.clear(); // 자리가 모자랐던 `placeAdded` 가 쌓은 일은 버린다
        const uint32 unplacedCount = _spans.repack( arrMinimum, arrMaximum, create, [&]( const IdentityToken&, Entry& entry, bool bPlaced )
        {
            if ( bPlaced == false )
            {
                // 상한 초과는 오류다. 이 메시는 풀에 넣지 않는다 — `getBaseOf` 가 kInvalidPoolBase 를 반환하고 그 배치는 그리지 않는다(레스트 포즈로 대신 그리지 않는다).
                if ( entry._payload._slot != kInvalidPoolBase )
                {
                    (void)_freeSlot.release( _listMesh, entry._payload._slot ); // 비우기 전 값(메시)은 쓰지 않는다
                    entry._payload._slot = kInvalidPoolBase;
                }
                return;
            }
            // 맵의 메시는 모두 이번 update 에서 본 것이라 살아 있다(못 본 것은 쓸기에서 지웠다).
            const Mesh* const pMesh = entry._payload._pMesh;
            if ( entry._payload._slot == kInvalidPoolBase )
                entry._payload._slot = _freeSlot.allocate( _listMesh, pMesh );
            queueRests( *pMesh, pMesh->getCPUView().getVertices(), entry._arrCount[0], entry._payload._slot, entry._arrBase[0] );
        } );
        fillRests( _listScratchRest.data() );
        if ( unplacedCount > 0 )
            SW_LOG_ERROR_ID( "GPUDeformPool.MeshDeformPoolLimit2", "Mesh deform pool limit exceeded (%# vertices) - the remaining morph meshes are not drawn", maxVertexCount );
        const uint32 capacity = getCapacity();
        // 늘 새 버퍼에 올린다(옛 버퍼는 장치가 프레임 지연으로 놓는다). 옛 버퍼가 충분히 크다고 그대로 쓰면, 펜스를 기다리던 반납 구간을 앞 프레임이 아직 읽는 동안
        // 0 번부터 덮는다. 평소 길(`placeAdded`)은 그 구간을 펜스가 지난 뒤에만 다시 쓴다. 정점 애니메이션 풀(`GPUVertexAnimationPool::repack`)과 같은 규칙이다.
        _restBuffer.release( &phase.getDevice() );
        GPUDeformPoolInternal::recordUploadResult( uploadRetry, GPUDeformPoolInternal::uploadAll( phase, _restBuffer, _listScratchRest.data(), capacity * shaderslot::kMorphFloat4PerVertex ) );
    }

    void GPUMorphRestPool::queueRests( const Mesh& mesh, const vector<MeshVertex>& listVertex, uint32 vertexCount, uint32 slot, uint32 restFirst )
    {
        for ( uint32 begin = 0; begin < vertexCount; begin += kPoolFillChunkVertices )
        {
            _listScratchFillChunk.push_back( FillChunk{ &mesh, &listVertex, slot, restFirst, begin, MathUtil::min( vertexCount, begin + kPoolFillChunkVertices ) } );
        }
    }

    void GPUMorphRestPool::fillRests( GPUMorphVertex* pRest )
    {
        // 읽는 것: 메시의 처음 정점 · 스냅샷이 붙든 동적 정점 벌. 쓰는 것: 구간의 제 레스트 칸. 공유 쓰기는 없다.
        EngineThreadAccess::parallelFor( span<FillChunk>( _listScratchFillChunk ), ParallelSchedule::byCost(), [pRest]( uint32, FillChunk& chunk )
        {
            GPUDeformPoolInternal::writeRestVertices( *chunk._pMesh, *chunk._pListVertex, chunk._begin, chunk._end, chunk._slot, pRest + chunk._restFirst );
        } );
    }

    void GPUMorphRestPool::flushRests( IRHIDevice& device, RHIBusyRetry& uploadRetry )
    {
        if ( _listScratchRegion.empty() )
            return;
        const RHIBufferFillDelegate fill = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [this]( void* pDestination )
        { fillRests( static_cast<GPUMorphVertex*>( pDestination ) ); } );
        GPUDeformPoolInternal::recordUploadResult( uploadRetry, device.fillBufferRegions( _restBuffer._buffer, _listScratchRegion.data(), static_cast<uint32>( _listScratchRegion.size() ), fill ) );
    }

    void GPUMorphRestPool::updatePrograms( const RHIUploadPhase& phase )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        if ( _listMesh.empty() )
        {
            _programBuffer.release( pDevice );
            _dynamicPositionBuffer.release( pDevice );
            _listSlotPositionBase.clear();
            _listProgramGeneration.clear();
            return;
        }
        // 칸마다 번호만 본다(프로그램을 바꾸지 않는 프레임은 잠금도 없다). 하나라도 다르면 표와 프로그램을 통째로 다시 올린다 - 미리보기 몇 개 규모다.
        bool bSame = _listProgramGeneration.size() == _listMesh.size() && _programBuffer.isValid();
        // 나간 메시의 칸은 nullptr 이다 - 번호 대신 kUint64 를 둔다(그 칸의 표 값은 -1, 프로그램 없음).
        for ( size_t slot = 0; slot < _listMesh.size() && bSame; ++slot )
        {
            const Mesh*  pMesh      = _listMesh[slot];
            const uint64 generation = ( pMesh != nullptr ) ? pMesh->getGPUDeformProgramGeneration() : constant::InvalidIndex::kUint64;
            bSame                   = _listProgramGeneration[slot] == generation;
        }
        if ( bSame )
            return;

        _listProgramGeneration.resize( _listMesh.size() );
        _listScratchProgram.assign( _listMesh.size(), float4{ -1.0f, 0.0f, 0.0f, 0.0f } );
        _listSlotPositionBase.assign( _listMesh.size(), 0u );
        uint32 positionElementCount = 0;
        // 이웃 표는 위상만의 값이라 인덱스가 같은 동적 메시는 한 벌을 나눠 쓴다(같은 격자의 천 여러 벌). 나눠 쓰지 않으면 집합이 바뀌는 프레임마다 모두의 표를 다시 만들어 올린다.
        vector<pair<const Mesh*, float32>> listNeighborTable;
        for ( size_t slot = 0; slot < _listMesh.size(); ++slot )
        {
            const Mesh* pMesh = _listMesh[slot];
            if ( pMesh == nullptr )
            {
                _listProgramGeneration[slot] = constant::InvalidIndex::kUint64;
                continue;
            }
            _listProgramGeneration[slot]                      = pMesh->getGPUDeformProgramGeneration(); // 사본보다 먼저 읽는다 - 사이에 바뀌면 다음 프레임에 다시 올린다
            const shared_ptr<const vector<float4>> program    = pMesh->getGPUDeformProgram();
            const bool                             bNoProgram = program == nullptr || program->empty();
            if ( pMesh->isGPUNormalRebuild() == false && bNoProgram )
                continue;
            const Mesh* pShared = nullptr;
            if ( pMesh->isGPUNormalRebuild() )
            {
                for ( const auto& [pOther, tableStart] : listNeighborTable )
                {
                    if ( pOther->getVertexCount() == pMesh->getVertexCount() && pOther->getIndices() == pMesh->getIndices() )
                    {
                        pShared                      = pOther;
                        _listScratchProgram[slot]._x = tableStart;
                        break;
                    }
                }
            }
            if ( pShared == nullptr )
                _listScratchProgram[slot]._x = static_cast<float32>( _listScratchProgram.size() );
            // y = 이 메시 구간의 풀 안 시작 정점 - 컴퓨트의 정점 번호는 풀 전체 번호라, 메시별 표(정점 UV 등)를 읽는 프로그램이 메시 안 번호를 구하는 데 쓴다.
            // 구간이 바뀌는 때(`update` 의 집합 변경)는 세대 표를 비워 이 표가 다시 올라간다. 정확한 정수(2^24 미만)라 float 로 싣는다.
            const Entry* const pEntry = _spans.find( pMesh->getContentID() );
            if ( pEntry != nullptr && pEntry->isPlaced() )
                _listScratchProgram[slot]._y = static_cast<float32>( pEntry->_arrBase[0] );
            if ( pMesh->isGPUNormalRebuild() )
            {
                // z = 1 이면 "프로그램" 은 이웃 삼각형 표다 — 컴퓨트가 위치에서 노멀 · 탄젠트를 다시 구한다.
                _listScratchProgram[slot]._z = 1.0f;
                // w = 이 메시의 원천 위치 구간이 시작하는 원소. 구간은 정점 수만큼 잡는다(원천 수는 그 약수라 넘지 않는다).
                _listScratchProgram[slot]._w = static_cast<float32>( positionElementCount );
                _listSlotPositionBase[slot]  = positionElementCount;
                positionElementCount += shaderslot::kDynamicPositionHeaderFloat4 + pMesh->getVertexCount();
                if ( pShared == nullptr )
                {
                    listNeighborTable.emplace_back( pMesh, _listScratchProgram[slot]._x );
                    appendNeighborTable( pMesh->getIndices(), pMesh->getVertexCount(), _listScratchProgram );
                }
            }
            else
            {
                _listScratchProgram.insert( _listScratchProgram.end(), program->begin(), program->end() );
            }
        }
        // 동적 메시가 없어도 머리만큼은 만들어 둔다 — 모프 컴퓨트가 늘 이 버퍼를 걸고, 빈 디스크립터를 읽으면 장치가 멈추는 백엔드가 있다.
        const uint64 positionGeneration = _dynamicPositionBuffer._generation;
        if ( _dynamicPositionBuffer.ensureCapacity( pDevice, GPUDeformPoolInternal::kElementStride, MathUtil::max( positionElementCount, shaderslot::kDynamicPositionHeaderFloat4 ), kRHIStructuredReadUsage, true, false,
                                                    nullptr ) == false )
            SW_LOG_ERROR_ID( "GPUDeformPool.FailedCreateDynamicPosition", "Failed to create the dynamic mesh position buffer (%# float4) - morph meshes are not deformed", positionElementCount );
        else if ( _dynamicPositionBuffer._generation != positionGeneration )
            _listSlotUploaded.clear(); // 새 버퍼는 비어 있다 — 지금 벌을 다시 올린다
        // 못 올렸으면 세대 표를 비운다. 다음 호출이 표와 프로그램을 다시 올린다.
        if ( GPUDeformPoolInternal::uploadAll( phase, _programBuffer, _listScratchProgram.data(), static_cast<uint32>( _listScratchProgram.size() ) ) != RHISubmitResult::Accepted )
            _listProgramGeneration.clear();
    }

    void GPUMorphRestPool::appendNeighborTable( const vector<uint32>& listIndex, uint32 vertexCount, vector<float4>& inoutListElement )
    {
        const size_t   tableStart  = inoutListElement.size();
        const size_t   cornerCount = listIndex.size() - listIndex.size() % 3;
        vector<uint32> listCount( vertexCount, 0u );
        for ( size_t corner = 0; corner < cornerCount; ++corner )
        {
            ++listCount[listIndex[corner]]; // 번호는 `Mesh::setGeometry` 가 정점 범위 안임을 확인했다
        }
        uint32 offset = vertexCount;
        inoutListElement.resize( tableStart + vertexCount + cornerCount, float4{ 0.0f, 0.0f, 0.0f, 0.0f } );
        for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
        {
            inoutListElement[tableStart + vertex]._x = static_cast<float32>( offset ); // 표 시작에서의 거리
            offset += listCount[vertex];
        }
        // 정점 칸의 y 를 채운 수로 쓰며 모서리를 넣는다 — 다 넣으면 그 정점의 삼각형 수다.
        for ( size_t triangle = 0; triangle < cornerCount; triangle += 3 )
        {
            for ( size_t corner = 0; corner < 3; ++corner )
            {
                float4&      head    = inoutListElement[tableStart + listIndex[triangle + corner]];
                const size_t element = tableStart + static_cast<size_t>( head._x + head._y );
                // 자기를 첫 꼭짓점으로 돌린 나머지 둘(감김 그대로)
                inoutListElement[element]._x = static_cast<float32>( listIndex[triangle + ( corner + 1 ) % 3] );
                inoutListElement[element]._y = static_cast<float32>( listIndex[triangle + ( corner + 2 ) % 3] );
                head._y += 1.0f;
            }
        }
    }

    void GPUMorphRestPool::uploadDynamicRests( IRHIDevice& device, const vector<GPUDynamicMesh>& listDynamicMesh, RHIBusyRetry& uploadRetry )
    {
        if ( _restBuffer.isValid() == false )
            return;
        _listScratchRegion.clear();
        _listScratchFillChunk.clear();
        _listScratchPositionRegion.clear();
        _listScratchPositionFill.clear();
        _listSlotUploaded.resize( _listMesh.size() );
        for ( const GPUDynamicMesh& dynamicMesh : listDynamicMesh )
        {
            const Entry* const pEntry = _spans.find( dynamicMesh._pMesh->getContentID() );
            const bool         bHeld  = pEntry != nullptr && pEntry->isPlaced() && pEntry->_payload._slot != kInvalidPoolBase;
            if ( bHeld == false || _listSlotUploaded[pEntry->_payload._slot] == dynamicMesh._pVertices )
                continue;
            const MeshDynamicVertices& vertices = *dynamicMesh._pVertices;
            const uint32               slot     = pEntry->_payload._slot;
            if ( dynamicMesh._pMesh->isGPUNormalRebuild() && _dynamicPositionBuffer.isValid() )
            {
                const uint32 elementCount = shaderslot::kDynamicPositionHeaderFloat4 + GPUDeformPoolInternal::getPositionCount( vertices );
                const uint32 first        = GPUDeformPoolInternal::appendFillRegion( _listScratchPositionRegion, _listSlotPositionBase[slot], elementCount, GPUDeformPoolInternal::kElementStride );
                _listScratchPositionFill.push_back( PositionFill{ &vertices, first } );
            }
            // 원천 위치만 든 벌은 레스트(UV · 칸 번호)가 첫 기하 그대로다. 정점이 온 벌은 UV · 색도 바뀌었을 수 있다.
            if ( vertices.hasSourcePositions() == false )
            {
                SW_ASSERT( vertices._listVertex.size() == pEntry->_arrCount[0] ); // `Mesh::setDynamicVertices` 가 수를 지킨다
                const uint32 restFirst = GPUDeformPoolInternal::appendFillRegion( _listScratchRegion, pEntry->_arrBase[0], pEntry->_arrCount[0] );
                queueRests( *dynamicMesh._pMesh, vertices._listVertex, pEntry->_arrCount[0], slot, restFirst );
            }
            _listSlotUploaded[slot] = dynamicMesh._pVertices;
        }
        flushRests( device, uploadRetry );
        if ( _listScratchPositionFill.empty() )
            return;
        const RHIBufferFillDelegate fill = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [this]( void* pDestination )
        {
            float4* const pElement = static_cast<float4*>( pDestination );
            // 읽는 것: 스냅샷이 붙든 벌. 쓰는 것: 업로드 메모리에서 그 메시의 구간. 공유 쓰기는 없다.
            EngineThreadAccess::parallelFor( span<PositionFill>( _listScratchPositionFill ), ParallelSchedule::byCost(), [pElement]( uint32, PositionFill& positionFill )
            { GPUDeformPoolInternal::writeDynamicPositions( *positionFill._pVertices, pElement + positionFill._first ); } );
        } );
        GPUDeformPoolInternal::recordUploadResult(
            uploadRetry, device.fillBufferRegions( _dynamicPositionBuffer._buffer, _listScratchPositionRegion.data(), static_cast<uint32>( _listScratchPositionRegion.size() ), fill ) );
    }

    uint32 GPUMorphRestPool::findBase( const Mesh& mesh ) const
    {
        const Entry* const pEntry = _spans.find( mesh.getContentID() );
        return pEntry != nullptr && pEntry->isPlaced() ? pEntry->_arrBase[0] : kInvalidPoolBase;
    }

    void GPUMorphRestPool::release( IRHIDevice* pDevice )
    {
        _restBuffer.release( pDevice );
        _programBuffer.release( pDevice );
        _dynamicPositionBuffer.release( pDevice );
        _listSlotPositionBase.clear();
        _listMesh.clear();
        _listProgramGeneration.clear();
        _listSlotUploaded.clear();
        _freeSlot.clear();
        _spans.clear();
    }

    uint32 GPUSkinInstanceTable::getPaletteElementCount() const
    {
        return _boneCount * shaderslot::kSkinFloat4PerBone + ( _frameValueCount + 3u ) / 4u;
    }

    void GPUSkinInstanceTable::uploadPalettes( const RHIUploadPhase& phase, const vector<GPUSkinPalette>& listPalette, const vector<float4>* pListRow,
                                               const vector<float32>* pListMorphWeight )
    {
        const bool bNothingToUploadPalette = _boneCount == 0 || _paletteBuffer.isValid() == false;
        if ( bNothingToUploadPalette )
            return;

        // 칸 → 팔레트 항목 표를 한 번 짓는다 — 인스턴스마다 목록을 훑으면 캐릭터 천 명에서 백만 번 비교다.
        _listScratchPaletteIndex.assign( _listResultOffset.size(), kInvalidPoolBase );
        for ( uint32 paletteIndex = 0; paletteIndex < static_cast<uint32>( listPalette.size() ); ++paletteIndex )
        {
            const uint32 skinSlot = listPalette[paletteIndex]._skinSlot._slot;
            if ( skinSlot < _listScratchPaletteIndex.size() )
                _listScratchPaletteIndex[skinSlot] = paletteIndex;
        }

        // 풀 순서로 다시 모아 업로드 메모리에 바로 쓴다(`RHIStructuredBuffer::fill`). 인스턴스마다 제 자리를 모두 쓰고, 마지막 float4 의 남는 칸만 아래에서 0 이다.
        // 받는 메모리는 쓰기 결합일 수 있어 읽지 않는다.
        const RHIBufferFillDelegate fillPalette = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [this, &listPalette, pListRow, pListMorphWeight]( void* pDestination )
        {
            SW_PROFILE_SCOPE( "RT.Deform.uploadSkinPalettes.gather" );
            float4* const            pPalette      = static_cast<float4*>( pDestination );
            const Mesh* const* const pSkinMesh     = _listMesh.data();
            const uint32* const      pSkinSlot     = _listSlot.data();
            const uint32* const      pPaletteIndex = _listScratchPaletteIndex.data();
            // 읽기: 인스턴스 메시 · 칸 · 팔레트. 쓰기: 팔레트 버퍼의 그 인스턴스 본 행 · 프레임 값(인스턴스끼리 겹치지 않는다).
            EngineThreadAccess::parallelFor( span<GPUSkinInstanceRow>( _listRow ), ParallelSchedule::byCost(), [&, pPalette, pSkinMesh, pSkinSlot, pPaletteIndex]( uint32 skinIndex, GPUSkinInstanceRow& row )
            {
                const uint32          found  = pPaletteIndex[pSkinSlot[skinIndex]];
                const GPUSkinPalette* pFound = ( found != kInvalidPoolBase ) ? &listPalette[found] : nullptr;
                row.writePalette( pPalette, pSkinMesh[skinIndex]->getSkinBoneCount(), pFound, pListRow, pListMorphWeight );
            } );
            const size_t   paletteElementCount = static_cast<size_t>( _boneCount ) * shaderslot::kSkinFloat4PerBone;
            float32* const pFrameValue         = reinterpret_cast<float32*>( pPalette + paletteElementCount );
            const size_t   frameFloatCount     = ( getPaletteElementCount() - paletteElementCount ) * 4u;
            for ( size_t valueIndex = _frameValueCount; valueIndex < frameFloatCount; ++valueIndex )
            {
                pFrameValue[valueIndex] = 0.0f;
            }
        } );
        // 프레임마다 통째로 올리므로 다시 낼 표시는 필요 없다. 못 올린 프레임은 지난 팔레트로 스키닝한다.
        SW_PROFILE_SCOPE( "RT.Deform.uploadSkinPalettes.upload" );
        if ( _paletteBuffer.fill( phase, getPaletteElementCount() * static_cast<uint32>( sizeof( float4 ) ), fillPalette ) != RHISubmitResult::Accepted )
            SW_LOG_WARNING_ONCE_ID( "GPUDeformPool.PaletteUploadFailed", "Skin palette upload failed - skinned meshes use the previous frame's bones this frame" );
    }

    void GPUSkinInstanceTable::releaseBuffers( IRHIDevice* pDevice )
    {
        _rowBuffer.release( pDevice );
        _paletteBuffer.release( pDevice );
        _resultOffsetBuffer.release( pDevice );
    }

    void GPUSkinInstanceTable::release( IRHIDevice* pDevice )
    {
        releaseBuffers( pDevice );
        clearRows();
        _listBuiltSlot.clear();
        _listBuiltLOD.clear();
        _listBuiltOptional.clear();
        _listBuiltContentID.clear();
        _vertexCount    = 0;
        _bLayoutChanged = SW_TRUE;
        _bHistoryValid  = SW_FALSE;
        _bOverflowed    = SW_FALSE;
    }

    void GPUDeformPool::uploadSkinPalettes( const RHIUploadPhase& phase, const vector<GPUSkinPalette>& listPalette, const vector<float4>* pListRow,
                                            const vector<float32>* pListMorphWeight )
    {
        _skinInstances.uploadPalettes( phase, listPalette, pListRow, pListMorphWeight );
    }

    void GPUDeformPool::release( IRHIDevice* pDevice )
    {
        _morph.release( pDevice );
        _morphRests.release( pDevice );
        _skinSources.release( pDevice );
        _skinInstances.release( pDevice );
        _skinVertexBase = 0;
        _uploadRetry.reset();
    }
} // namespace sw

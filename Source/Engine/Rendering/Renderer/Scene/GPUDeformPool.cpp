#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUDeformPool.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/IDAllocator.h"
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

            /** @brief 모프 메시 @p mesh 의 레스트 정점(LOD 0)을 @p pOut 부터 정점 수만큼 씁니다. 레스트 노멀의 w 는 칸 번호 + 1 이다 — 컴퓨트가 프로그램 버퍼의 칸 표에서 그 메시의 변형 프로그램을 찾는다(updateDeformPrograms). */
            static void writeRestVertices( const Mesh& mesh, uint32 slot, GPUMorphVertex* pOut )
            {
                const float32 slotTag = static_cast<float32>( slot + 1u ); // float 로 정확한 정수(2^24 미만) - 비트 재해석은 비정규 수로 지워질 수 있다
                for ( const MeshVertex& vertex : mesh.getCPUView().getVertices() )
                {
                    GPUMorphVertex restVertex = makeRestVertex( vertex );
                    restVertex._normal._w     = slotTag;
                    *pOut                     = restVertex;
                    ++pOut;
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
             * @details 구간마다 제 정점의 칸만 쓰므로 구간끼리 병렬로 돌려도 된다. 구간은 모든 차이를 훑고 제 정점 것만 센다(구간 수가 `kSkinFillMaxChunks` 이하라 훑는 양이 그 배를 넘지 않는다).
             * @param pStart 정점 수 + 1 칸이고 0 으로 채워져 있어야 한다.
             */
            static void countSkinDeltas( const Mesh& mesh, uint32 begin, uint32 end, uint32* pStart )
            {
                if ( begin >= mesh.getVertexCount() )
                    return;
                for ( const MeshMorphTarget& target : mesh.getMorphTargets() )
                {
                    for ( const MeshMorphDelta& delta : target._listDelta )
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
             * @brief 3 단계(누적합 뒤): 그릴 정점 구간 [begin, end)(LOD 0 뒤에 낮은 단계 정점이 이어진 흐름의 번호)의 레스트와 가중치를 씁니다. 구간끼리 쓰는 칸이 겹치지 않는다.
             * @details 가중치의 셋째 원소는 이 정점의 차이 구간이다. `pStart` 는 아직 밀리지 않은 시작 번호라 `[v]` 가 시작, `[v + 1] - [v]` 가 수다(원본의 차이 구간 시작에 대한 상대 번호라 다른 원본이 들고 나도 바뀌지 않는다).
             *          낮은 단계의 스킨은 차이 구간이 없다(모프와 LOD 는 같이 둘 수 없어 `Mesh::setLODs` 시작 0 · 수 0). 본 번호는 원본 스켈레톤의 번호 그대로다(팔레트 시작은 인스턴스 표가 더한다).
             */
            static void fillSkinRestWeight( const Mesh& mesh, uint32 begin, uint32 end, GPUMorphVertex* pRest, float4* pWeight, const uint32* pStart )
            {
                constexpr uint32 kWeightPerVertex = shaderslot::kSkinFloat4PerVertex;
                static_assert( kWeightPerVertex == 3, "아래 가중치 쓰기는 정점마다 float4 셋(가중치 · 본 번호 · 차이 구간)을 쓴다 — 상수를 바꾸면 쓰기도 함께 바꾼다" );
                const MeshCPUView             cpuView     = mesh.getCPUView();
                const vector<MeshVertex>&     listVertex  = cpuView.getVertices();
                const vector<MeshVertex>&     listLOD     = cpuView.getLODVertices();
                const vector<MeshSkinVertex>& listSkin    = mesh.getSkinVertices();
                const vector<MeshSkinVertex>& listLODSkin = mesh.getLODSkinVertices();
                const uint32                  vertexCount = mesh.getVertexCount();
                // 칸 수는 메시가 센 정점 수라 목록 길이와 다를 수 있다 — 놓은 메시(`MeshCPUAccess` 가 Keep 아님)는 정점 목록이 비어 있다(`getCPUView` 가 오류를 남겼다).
                // 목록에 있는 칸만 쓰고 나머지는 스크래치를 잡을 때의 값으로 둔다(범위 밖을 읽지 않는다).
                for ( uint32 index = begin; index < end; ++index )
                {
                    float4* const pOut = pWeight + static_cast<size_t>( index ) * kWeightPerVertex;
                    if ( index < vertexCount )
                    {
                        if ( index < listVertex.size() )
                            pRest[index] = makeRestVertex( listVertex[index] );
                        if ( index < listSkin.size() )
                            writeSkinWeight( listSkin[index], pStart[index], pStart[index + 1u] - pStart[index], pOut );
                    }
                    else
                    {
                        // 낮은 단계 정점 수는 `Mesh` 가 `getDrawVertexCount() - getVertexCount()` 로 정한 것과 같다(가중치 칸도 그만큼 잡혀 있다).
                        const size_t lodIndex = index - vertexCount;
                        if ( lodIndex < listLOD.size() )
                            pRest[index] = makeRestVertex( listLOD[lodIndex] );
                        if ( lodIndex < listLODSkin.size() )
                            writeSkinWeight( listLODSkin[lodIndex], 0u, 0u, pOut );
                    }
                }
            }

            /**
             * @brief 4 단계: 정점 구간 [begin, end) 의 차이를 제자리에 씁니다(타깃 → 차이 순으로 돌아 정점 안 순서는 타깃 번호 · 차이 번호 차례). 쓰고 나면 `pStart[v]` 는 정점 v 의 끝이다.
             * @details 3 단계가 끝난 뒤에 돌아야 한다(3 단계는 밀리기 전 시작 번호를 읽는다). 구간마다 제 정점의 시작 칸만 밀어 겹치지 않는다.
             */
            static void scatterSkinDeltas( const Mesh& mesh, uint32 begin, uint32 end, GPUMorphVertex* pDelta, uint32* pStart )
            {
                if ( begin >= mesh.getVertexCount() )
                    return;
                const vector<MeshMorphTarget>& listTarget = mesh.getMorphTargets();
                for ( uint32 targetIndex = 0; targetIndex < static_cast<uint32>( listTarget.size() ); ++targetIndex )
                {
                    for ( const MeshMorphDelta& delta : listTarget[targetIndex]._listDelta )
                    {
                        if ( delta._vertexIndex < begin || end <= delta._vertexIndex )
                            continue;
                        // 차이의 탄젠트 칸은 비어 있다(탄젠트 차이는 없다).
                        GPUMorphVertex& packed = pDelta[pStart[delta._vertexIndex]];
                        ++pStart[delta._vertexIndex];
                        packed._position = float4{ delta._position._x, delta._position._y, delta._position._z, static_cast<float32>( targetIndex ) };
                        packed._normal   = float4{ delta._normal._x, delta._normal._y, delta._normal._z, 0.0f };
                    }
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
        };
    } // namespace

    bool GPUDeformPool::isDispatchable() const
    {
        return getMorphVertexCount() > 0 && _rest._srv != kInvalidDescriptorIndex && _morph._uav != kInvalidDescriptorIndex;
    }

    uint32 GPUDeformPool::getBaseOf( const Mesh* pMesh ) const
    {
        // 결과 구간은 디스패치가 채울 때만 내준다. 버퍼를 못 만들어 디스패치되지 않는 구간을 내주면 정점 셰이더가 비어 있는 결과를 읽는다 —
        // kInvalidPoolBase 를 받은 배치는 그리지 않는다(GPUMeshBatchBinding::_bDeformRefused). 레스트 포즈로 대신 그리지 않는다.
        if ( pMesh == nullptr )
            return kInvalidPoolBase;
        const MorphEntry* const pEntry = _morphSpans.find( pMesh->getContentID() );
        if ( pEntry != nullptr && pEntry->isPlaced() )
            return isDispatchable() ? pEntry->_arrBase[0] : kInvalidPoolBase;
        return kInvalidPoolBase;
    }

    uint32 GPUDeformPool::getSkinResultStartOf( uint32 skinSlot ) const
    {
        const bool bResult = skinSlot < _listSkinResultOffset.size() && isSkinDispatchable() && _listSkinResultOffset[skinSlot]._resultStart != kInvalidPoolBase;
        return bResult ? _listSkinResultOffset[skinSlot]._resultStart + getSkinCurrentShift() : kInvalidPoolBase;
    }

    void GPUDeformPool::advanceSkinHistory()
    {
        // 바꾸기 전 이번 벌이 다음 프레임의 지난 벌이다 — 배치가 그대로이고 그 벌에 디스패치했을 때만 지난 위치로 믿는다.
        _bSkinHistoryValid           = ( _bSkinLayoutChanged == SW_FALSE && _bSkinDispatchedSinceAdvance != SW_FALSE ) ? SW_TRUE : SW_FALSE;
        _skinParity                  = 1u - _skinParity;
        _bSkinLayoutChanged          = SW_FALSE;
        _bSkinDispatchedSinceAdvance = SW_FALSE;
    }

    bool GPUDeformPool::isSkinDispatchable() const
    {
        return getSkinVertexCount() > 0 && _skinBoneCount > 0 && _morph._uav != kInvalidDescriptorIndex && _skinRest._srv != kInvalidDescriptorIndex &&
               _skinWeight._srv != kInvalidDescriptorIndex && _skinInstance._srv != kInvalidDescriptorIndex && _skinPalette._srv != kInvalidDescriptorIndex;
    }

    void GPUDeformPool::rebuildSkinSources( IRHIDevice* pDevice, const vector<Mesh*>& listSkinMesh )
    {
        // 원본 = 스킨 데이터 번호. 같은 메시를 그리는 칸들은 구간 한 벌을 나눠 쓴다(`_markCount` 가 나눠 쓰는 수).
        // 이번 목록에 없는 원본은 구간을 미뤄 돌려준다. 앞 프레임들이 아직 읽는 중일 수 있어 이번 갱신의 펜스 값이 끝나야 다시 나간다.
        _skinSources.beginUpdate( *pDevice );
        for ( Mesh* pMesh : listSkinMesh )
        {
            const bool bSkipSkinMesh = pMesh == nullptr || pMesh->hasSkin() == false || pMesh->getVertexCount() == 0;
            if ( bSkipSkinMesh )
                continue;
            uint32 arrCount[SkinSourcePolicy::kSpanCount]{};
            arrCount[kSkinRestSpan]   = pMesh->getDrawVertexCount();
            arrCount[kSkinWeightSpan] = pMesh->getDrawVertexCount();
            for ( const MeshMorphTarget& target : pMesh->getMorphTargets() )
            {
                arrCount[kSkinDeltaSpan] += static_cast<uint32>( target._listDelta.size() );
            }
            SkinSourceEntry& source = _skinSources.mark( pMesh->getContentID(), arrCount );
            source._payload._pMesh  = pMesh;
        }
        const bool bChanged = _skinSources.sweep( []( const SkinSourceEntry& ) {} );

        const bool bBuffersReady = _skinRest.isValid() && _skinWeight.isValid();
        if ( _skinSources.isEmpty() )
        {
            _skinRest.release( pDevice );
            _skinWeight.release( pDevice );
            _skinSources.clear();
            _skinSourceVertexCount = 0;
            return;
        }
        if ( bChanged == false && bBuffersReady )
            return;

        // 구간 갱신 구간이다. 이 시간이 이 풀의 스킨 원본 갱신 비용이다(집합이 바뀐 프레임에만 찍힌다). 예산 때문에 못 들어간 원본도 여기서만 다시 시도한다(`placeAdded`).
        SW_PROFILE_SCOPE( "RT.Deform.rebuildSkinSources" );
        clearSkinUploadScratch();
        const bool bPlaced = bBuffersReady && _skinSources.placeAdded( [this]( const IdentityToken&, const SkinSourceEntry& source )
        { queueSkinSourceData( source ); } );
        if ( bPlaced )
            flushSkinSourceUpload( pDevice );
        else
            repackSkinSources( pDevice );

        _skinSourceVertexCount = 0;
        for ( const auto& [dataID, source] : _skinSources.getEntries() )
        {
            if ( source.isPlaced() )
                _skinSourceVertexCount += source._arrCount[kSkinRestSpan];
        }
    }

    void GPUDeformPool::clearSkinUploadScratch()
    {
        _listScratchSkinRest.clear();
        _listScratchSkinWeight.clear();
        _listScratchSkinRestRegion.clear();
        _listScratchSkinWeightRegion.clear();
        _listScratchSkinDeltaStart.clear();
        _listScratchSkinFillJob.clear();
        _listScratchSkinFillChunk.clear();
    }

    void GPUDeformPool::queueSkinSourceData( const SkinSourceEntry& source )
    {
        const Mesh&  mesh       = *source._payload._pMesh;
        const uint32 restFirst  = static_cast<uint32>( _listScratchSkinRest.size() );
        const uint32 restBase   = source._arrBase[kSkinRestSpan];
        const uint32 restCount  = source._arrCount[kSkinRestSpan];
        const uint32 deltaBase  = source._arrBase[kSkinDeltaSpan];
        const uint32 deltaCount = source._arrCount[kSkinDeltaSpan];
        const uint32 weightBase = source._arrBase[kSkinWeightSpan];
        // 구간은 그 버퍼의 원소 보폭으로 잰다 — 레스트 · 차이는 모프 정점, 가중치는 정점마다 float4 `kSkinFloat4PerVertex` 개(버퍼 크기 `repackSkinSources` · 셰이더 mesh_skin.hlsl 와 같은 상수).
        constexpr uint32 kStride       = static_cast<uint32>( sizeof( GPUMorphVertex ) );
        constexpr uint32 kWeightStride = shaderslot::kSkinFloat4PerVertex * static_cast<uint32>( sizeof( float4 ) );
        static_assert( shaderslot::kSkinFloat4PerVertex == 3, "아래 가중치 쓰기는 정점마다 float4 셋(가중치 · 본 번호 · 차이 구간)을 쓴다 — 상수를 바꾸면 쓰기도 함께 바꾼다" );
        // 레스트 구간: LOD 0 뒤에 낮은 상세 단계 정점이 이어진다(그릴 정점 흐름과 같은 순서라 단계의 범위가 그대로 변형 결과의 범위다).
        RHIBufferCopyRegion restRegion{};
        restRegion._sourceOffset      = static_cast<uint32>( _listScratchSkinRest.size() ) * kStride;
        restRegion._destinationOffset = restBase * kStride;
        restRegion._sizeBytes         = restCount * kStride;
        RHIBufferCopyRegion::append( _listScratchSkinRestRegion, restRegion );
        SkinFillJob job{};
        job._pMesh       = &mesh;
        job._restFirst   = restFirst;
        job._vertexCount = mesh.getVertexCount();
        job._deltaCount  = deltaCount;
        _listScratchSkinRest.resize( restFirst + restCount );
        if ( deltaCount > 0 )
        {
            RHIBufferCopyRegion deltaRegion{};
            deltaRegion._sourceOffset      = static_cast<uint32>( _listScratchSkinRest.size() ) * kStride;
            deltaRegion._destinationOffset = deltaBase * kStride;
            deltaRegion._sizeBytes         = deltaCount * kStride;
            RHIBufferCopyRegion::append( _listScratchSkinRestRegion, deltaRegion );
        }
        job._deltaFirst = static_cast<uint32>( _listScratchSkinRest.size() );
        _listScratchSkinRest.resize( job._deltaFirst + deltaCount );

        // 가중치 구간. 차이 시작 칸은 정점 수 + 1 개다(카운팅 정렬).
        RHIBufferCopyRegion weightRegion{};
        weightRegion._sourceOffset      = static_cast<uint32>( _listScratchSkinWeight.size() * sizeof( float4 ) );
        weightRegion._destinationOffset = weightBase * kWeightStride;
        weightRegion._sizeBytes         = restCount * kWeightStride;
        RHIBufferCopyRegion::append( _listScratchSkinWeightRegion, weightRegion );
        job._weightFirst = static_cast<uint32>( _listScratchSkinWeight.size() );
        _listScratchSkinWeight.resize( job._weightFirst + restCount * shaderslot::kSkinFloat4PerVertex );
        job._startFirst = static_cast<uint32>( _listScratchSkinDeltaStart.size() );
        _listScratchSkinDeltaStart.resize( job._startFirst + mesh.getVertexCount() + 1u );
        // 원본 하나를 그릴 정점 구간으로 자른다. 거대 원본 하나가 한 프레임에 몰려도 워커가 나눠 채운다. 구간 크기는 원본 크기로만 정해 워커 수와 무관하다(결과 · 순서가 같다).
        const uint32 chunkSize = MathUtil::max( kSkinFillChunkVertices, MathUtil::divideAndRoundUp( restCount, kSkinFillMaxChunks ) );
        const uint32 jobIndex  = static_cast<uint32>( _listScratchSkinFillJob.size() );
        for ( uint32 begin = 0; begin < restCount; begin += chunkSize )
        {
            _listScratchSkinFillChunk.push_back( SkinFillChunk{ jobIndex, begin, MathUtil::min( restCount, begin + chunkSize ) } );
        }
        _listScratchSkinFillJob.push_back( job );
    }

    void GPUDeformPool::fillSkinSources()
    {
        // 정점 구간 단위로 병렬이다(구간 = `queueSkinSourceData` 가 자른 원본의 그릴 정점 범위. 자리는 그 함수가 정했고 구간끼리 겹치지 않는다).
        // 차이가 있으면 카운팅 정렬이라 단계 사이에 막이 있다: 세기 → 누적합 → 레스트 · 가중치 → 차이 쓰기. 가중치가 밀리기 전 시작 번호를 읽어서 차이 쓰기가 맨 뒤다.
        // `byCost` 는 앞 구간을 직접 재어 남은 일이 디스패치보다 싸면 직렬로 돈다. 구간 하나가 디스패치보다 커서(`kSkinFillChunkVertices`) 거대 원본 하나도 구간 수만큼 나뉜다.
        GPUMorphVertex* const     pRest   = _listScratchSkinRest.data();
        float4* const             pWeight = _listScratchSkinWeight.data();
        uint32* const             pStart  = _listScratchSkinDeltaStart.data();
        const SkinFillJob* const  pJob    = _listScratchSkinFillJob.data();
        const span<SkinFillChunk> listChunk( _listScratchSkinFillChunk );
        bool                      bAnyDelta = false;
        for ( const SkinFillJob& job : _listScratchSkinFillJob )
        {
            bAnyDelta = bAnyDelta || job._deltaCount > 0;
        }
        if ( bAnyDelta )
        {
            EngineThreadAccess::parallelFor( listChunk, ParallelSchedule::byCost(), [pJob, pStart]( uint32, SkinFillChunk& chunk )
            {
                const SkinFillJob& job = pJob[chunk._job];
                if ( job._deltaCount > 0 )
                    GPUDeformPoolInternal::countSkinDeltas( *job._pMesh, chunk._begin, chunk._end, pStart + job._startFirst );
            } );
            EngineThreadAccess::parallelFor( span<SkinFillJob>( _listScratchSkinFillJob ), ParallelSchedule::byCost(), [pStart]( uint32, SkinFillJob& job )
            {
                if ( job._deltaCount > 0 )
                    GPUDeformPoolInternal::computeSkinDeltaPrefixSum( job._vertexCount, pStart + job._startFirst );
            } );
        }
        EngineThreadAccess::parallelFor( listChunk, ParallelSchedule::byCost(), [pJob, pRest, pWeight, pStart]( uint32, SkinFillChunk& chunk )
        {
            const SkinFillJob& job = pJob[chunk._job];
            GPUDeformPoolInternal::fillSkinRestWeight( *job._pMesh, chunk._begin, chunk._end, pRest + job._restFirst, pWeight + job._weightFirst, pStart + job._startFirst );
        } );
        if ( bAnyDelta )
        {
            EngineThreadAccess::parallelFor( listChunk, ParallelSchedule::byCost(), [pJob, pRest, pStart]( uint32, SkinFillChunk& chunk )
            {
                const SkinFillJob& job = pJob[chunk._job];
                if ( job._deltaCount > 0 )
                    GPUDeformPoolInternal::scatterSkinDeltas( *job._pMesh, chunk._begin, chunk._end, pRest + job._deltaFirst, pStart + job._startFirst );
            } );
        }
        _listScratchSkinFillJob.clear();
        _listScratchSkinFillChunk.clear();
    }

    void GPUDeformPool::flushSkinSourceUpload( IRHIDevice* pDevice )
    {
        fillSkinSources();
        if ( _listScratchSkinRestRegion.empty() )
            return;
        recordUploadResult( pDevice->updateBufferRegions( _skinRest._buffer, _listScratchSkinRest.data(), _listScratchSkinRest.size() * sizeof( _listScratchSkinRest[0] ), _listScratchSkinRestRegion.data(),
                                                          static_cast<uint32>( _listScratchSkinRestRegion.size() ) ) );
        recordUploadResult( pDevice->updateBufferRegions( _skinWeight._buffer, _listScratchSkinWeight.data(), _listScratchSkinWeight.size() * sizeof( _listScratchSkinWeight[0] ),
                                                          _listScratchSkinWeightRegion.data(),
                                                          static_cast<uint32>( _listScratchSkinWeightRegion.size() ) ) );
    }

    void GPUDeformPool::recordUploadResult( RHISubmitResult result )
    {
        if ( result == RHISubmitResult::Rejected )
            SW_LOG_ERROR_ONCE_ID( "GPUDeformPool.UploadRejected", "A mesh deform buffer upload was rejected - the meshes it holds deform wrongly until the mesh set changes" );
        _uploadRetry.record( result );
    }

    void GPUDeformPool::repackSkinSources( IRHIDevice* pDevice )
    {
        // 새 버퍼는 아무 프레임도 읽지 않는다 — 구간 풀이 대기 중인 반납까지 버리고 살아 있는 원본을 앞에서부터 잇는다. 두 할당기(레스트 · 가중치)의 최소 · 상한은 같다.
        constexpr uint32 kRestAllocator                                = SkinSourcePolicy::getAllocatorOf( kSkinRestSpan );
        constexpr uint32 kWeightAllocator                              = SkinSourcePolicy::getAllocatorOf( kSkinWeightSpan );
        constexpr uint32 arrMinimum[SkinSourcePolicy::kAllocatorCount] = { kMinSkinSourceElements, kMinSkinSourceElements };
        constexpr uint32 arrMaximum[SkinSourcePolicy::kAllocatorCount] = { kMaxSkinSourceElements, kMaxSkinSourceElements };
        const auto       create                                        = [&]( const uint32( &arrCapacity )[SkinSourcePolicy::kAllocatorCount] )
        {
            const uint32 restCapacity   = arrCapacity[kRestAllocator];
            const uint32 weightCapacity = arrCapacity[kWeightAllocator];
            _skinRest.release( pDevice );
            _skinWeight.release( pDevice );
            const bool bCreated = _skinRest.ensureCapacity( pDevice, GPUDeformPoolInternal::kElementStride, restCapacity * shaderslot::kMorphFloat4PerVertex,
                                                            kRHIStructuredReadUsage, true, false, nullptr ) &&
                                  _skinWeight.ensureCapacity( pDevice, GPUDeformPoolInternal::kElementStride, weightCapacity * shaderslot::kSkinFloat4PerVertex,
                                                              kRHIStructuredReadUsage, true, false, nullptr );
            if ( bCreated )
                return true;
            // 못 만들면 오류다 — 그 버퍼를 읽는 구간은 디스패치되지 않고(isSkinDispatchable) 스킨 메시들은 그리지 않는다(getBaseOf).
            SW_LOG_ERROR_ID( "GPUDeformPool.CouldNotCreateSkin", "Could not create the skin source buffers (%# / %# elements) - skinned meshes are not drawn", restCapacity, weightCapacity );
            _skinRest.release( pDevice );
            _skinWeight.release( pDevice );
            return false;
        };

        clearSkinUploadScratch();
        const uint32 unplacedCount = _skinSources.repack( arrMinimum, arrMaximum, create, [&]( const IdentityToken&, const SkinSourceEntry& source, bool bPlaced )
        {
            if ( bPlaced )
                queueSkinSourceData( source );
        } );
        if ( _skinRest.isValid() == false )
            return;
        // 상한 초과는 오류다 — 그 원본은 풀에 없고(그 인스턴스는 getBaseOf = kInvalidPoolBase) 그 배치는 그리지 않는다(바인드 포즈로 대신 그리지 않는다).
        if ( unplacedCount > 0 )
            SW_LOG_ERROR_ID( "GPUDeformPool.SkinSourceBufferLimit", "Skin source buffer limit exceeded (%# elements) - the remaining skinned meshes are not drawn", kMaxSkinSourceElements );
        flushSkinSourceUpload( pDevice );
    }

    void GPUDeformPool::update( const RHIUploadPhase& phase, const vector<Mesh*>& listMorphMesh, const vector<Mesh*>& listSkinMesh, const vector<AnimationSkinAllocationKey>& listSkinSlot,
                                const vector<uint32>& listSkinLOD, const vector<uint8>& listSkinOptional, uint32 maxVertexCount )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        _maxVertexCount           = maxVertexCount;

        // 지난 update 의 갱신이 `Busy` 였다. 모프는 처음부터 다시 꾸리고, 스킨 원본은 버퍼를 놓아 다시 꾸리게 하고, 인스턴스 표는 집합 비교를 지워 다시 짓는다.
        const bool bRepack = _uploadRetry.consumeRetry();
        if ( bRepack )
        {
            _skinRest.release( pDevice );
            _skinWeight.release( pDevice );
            _listBuiltSkinContentID.clear();
        }

        // 모프 구간은 바뀐 메시만 올린다. 레스트 포즈 · 스킨 가중치는 변하지 않으므로 한 번만 올린다 — 매 프레임 올리면 이 클래스가 없애려던
        // 바로 그 비용(정점 재업로드)을 다시 치르게 된다.
        bool bMorphChanged = false;
        {
            SW_PROFILE_SCOPE( "RT.Deform.updateMorphMeshes" );
            bMorphChanged = updateMorphMeshes( phase, listMorphMesh, bRepack );
        }
        const bool bSameSkinList = Mesh::isSameContentList( listSkinMesh, _listBuiltSkinContentID ) && listSkinSlot == _listBuiltSkinSlot && listSkinLOD == _listBuiltSkinLOD;
        // 없어도 되는 칸 표시는 지난 배치가 모자랐을 때만 배치를 정한다 — 다 들던 배치는 표시가 바뀌어도(유닛이 뷰 경계를 넘나들어도) 그대로다.
        const bool bSameSkin = bSameSkinList && ( _bSkinOverflowed == SW_FALSE || listSkinOptional == _listBuiltSkinOptional );
        if ( bMorphChanged == false && bSameSkin )
            return;
        // 여기부터는 배치가 바뀐 프레임뿐이다. 안쪽 `RT.Deform.rebuildSkinSources` 와의 차이가 인스턴스 표 · 결과 버퍼 몫이다(캐릭터 하나의 LOD 만 바뀌어도 온다).
        SW_PROFILE_SCOPE( "RT.Deform.rebuildSkinLayout" );

        _listBuiltSkinSlot     = listSkinSlot;
        _listBuiltSkinLOD      = listSkinLOD;
        _listBuiltSkinOptional = listSkinOptional;
        _bSkinLayoutChanged    = SW_TRUE; // 결과 자리나 칸의 주인(세대)이 바뀐다 — 지난 벌은 이 배치의 지난 프레임이 아니다
        Mesh::collectContentIDs( listSkinMesh, _listBuiltSkinContentID );

        // 스킨 구간은 모프 용량 뒤에서 시작한다 — 모프 메시가 들고 나도 용량이 그대로면 스킨 인스턴스의 시작이 그대로다.
        _skinVertexBase = _morphSpans.getAllocator( 0 ).getCapacity();

        rebuildSkinInstanceRows( pDevice, listSkinMesh, listSkinSlot, listSkinLOD, listSkinOptional );

        if ( _vertexCount == 0 )
        {
            _morph.release( pDevice );
            _skinInstance.release( pDevice );
            _skinPalette.release( pDevice );
            _skinResultOffsetBuffer.release( pDevice );
            return;
        }

        ensureDeformBuffers( phase );
    }

    void GPUDeformPool::clearSkinInstanceRows()
    {
        _listSkinResultOffset.clear();
        _listSkinMesh.clear();
        _listSkinSlot.clear();
        _listSkinRow.clear();
        _skinBoneCount       = 0;
        _skinFrameValueCount = 0;
    }

    uint32 GPUDeformPool::placeSkinInstance( Mesh* pMesh, uint32 skinSlot, uint32 lodIndex, uint32& inoutResultOffset )
    {
        const MorphEntry* const pMorph    = ( pMesh != nullptr ) ? _morphSpans.find( pMesh->getContentID() ) : nullptr;
        const bool              bInMorph  = pMorph != nullptr && pMorph->isPlaced();
        const bool              bSeenSlot = skinSlot < _listSkinResultOffset.size() && _listSkinResultOffset[skinSlot]._resultStart != kInvalidPoolBase;
        const bool              bSkipMesh = pMesh == nullptr || pMesh->hasSkin() == false || pMesh->getVertexCount() == 0 || bInMorph || bSeenSlot || skinSlot == kInvalidPoolBase;
        if ( bSkipMesh )
            return 0;
        const SkinSourceEntry* const pSource = _skinSources.find( pMesh->getContentID() );
        if ( pSource == nullptr || pSource->isPlaced() == false )
            return 0; // 원본이 상한을 넘어 풀에 못 들어갔다(오류는 갱신에서 남겼다)
        // 칸이 그리는 단계 하나만 변형한다 — LOD 0 은 [0, 정점 수), 낮은 단계 k 는 그 단계의 정점 흐름 범위, 무효(군중 묶음)는 모든 단계다.
        const vector<MeshLOD>& listLOD    = pMesh->getLODs();
        const bool             bAllLevels = lodIndex == kInvalidPoolBase;
        const MeshLOD*         pLower     = ( bAllLevels == false && lodIndex > 0 && listLOD.empty() == false ) ? &listLOD[MathUtil::min( static_cast<size_t>( lodIndex ), listLOD.size() ) - 1] : nullptr;
        const uint32           first      = pLower != nullptr ? pLower->_firstVertex : 0u;
        const uint32           count      = pLower != nullptr ? pLower->_vertexCount : ( bAllLevels ? pMesh->getDrawVertexCount() : pMesh->getVertexCount() );
        // 자리가 없으면 이 메시는 풀에 없고(getBaseOf = kInvalidPoolBase) 그 배치는 그리지 않는다(바인드 포즈로 대신 그리지 않는다). 오류로 볼지는 부른 쪽이 정한다.
        if ( _skinVertexBase + inoutResultOffset + count > _maxVertexCount )
            return count;
        GPUSkinInstanceRow row{};
        row._resultOffset     = inoutResultOffset;
        row._sourceBase       = pSource->_arrBase[kSkinWeightSpan] + first;
        row._restBase         = pSource->_arrBase[kSkinRestSpan] + first;
        row._deltaBase        = pSource->_arrBase[kSkinDeltaSpan];
        row._vertexCount      = count;
        row._paletteBase      = _skinBoneCount;
        row._morphTargetCount = pLower != nullptr ? 0u : pMesh->getMorphTargetCount(); // 낮은 단계 정점은 모프 차이가 없다(`Mesh::setLODs`)
        row._frameValueBase   = _skinFrameValueCount;                                  // 팔레트 뒤 구간 기준 — 팔레트 본 수가 정해진 뒤 `rebuildSkinInstanceRows` 가 절대 위치로 옮긴다
        if ( skinSlot >= _listSkinResultOffset.size() )
            _listSkinResultOffset.resize( static_cast<size_t>( skinSlot ) + 1u, GPUSkinResultOffset{} );
        // 정점 셰이더는 정점 흐름 번호(낮은 단계면 그 단계 첫 정점부터)에서 첫 정점을 빼고 결과 시작에 더한다.
        _listSkinResultOffset[skinSlot] = GPUSkinResultOffset{ _skinVertexBase + inoutResultOffset, first };
        _listSkinMesh.push_back( pMesh );
        _listSkinSlot.push_back( skinSlot );
        _listSkinRow.push_back( row );
        _skinBoneCount += pMesh->getSkinBoneCount();
        _skinFrameValueCount += shaderslot::kSkinFrameHeaderFloats + row._morphTargetCount;
        inoutResultOffset += count;
        return 0;
    }

    void GPUDeformPool::rebuildSkinInstanceRows( IRHIDevice* pDevice, const vector<Mesh*>& listSkinMesh, const vector<AnimationSkinAllocationKey>& listSkinSlot,
                                                 const vector<uint32>& listSkinLOD, const vector<uint8>& listSkinOptional )
    {
        // 스킨 원본(바뀐 때만 올린다)과 인스턴스 — 인스턴스는 칸마다 하나이고 결과 구간 · 원본 구간 · 팔레트 시작을 표에 한 줄씩 갖는다.
        rebuildSkinSources( pDevice, listSkinMesh );
        const size_t skinCount = listSkinMesh.size();
        SW_ASSERT( listSkinOptional.size() == skinCount );
        // 받은 차례로 놓아 본다. 모두 들면 없어도 되는 칸 표시를 보지 않는다 — 유닛이 뷰 경계를 넘나들어도 배치(와 지난 벌)가 흔들리지 않는다.
        clearSkinInstanceRows();
        uint32 resultOffset       = 0;
        uint32 droppedCount       = 0;
        uint64 droppedVertexCount = 0;
        for ( size_t skinIndex = 0; skinIndex < skinCount; ++skinIndex )
        {
            const uint32 missingCount = placeSkinInstance( listSkinMesh[skinIndex], listSkinSlot[skinIndex]._slot, listSkinLOD[skinIndex], resultOffset );
            droppedCount += missingCount > 0 ? 1u : 0u;
            droppedVertexCount += missingCount;
        }
        _bSkinOverflowed = droppedCount > 0 ? SW_TRUE : SW_FALSE;
        if ( _bSkinOverflowed == SW_TRUE )
        {
            // 모자란다 — 처음부터 다시 놓는다. 꼭 그리는 칸을 먼저, 없어도 되는 칸(어느 뷰의 절두체에도 없는 유닛)은 남는 자리에만. 못 든 없어도 되는 칸은 오류가 아니다.
            clearSkinInstanceRows();
            resultOffset       = 0;
            droppedCount       = 0;
            droppedVertexCount = 0;
            for ( size_t skinIndex = 0; skinIndex < skinCount; ++skinIndex )
            {
                if ( listSkinOptional[skinIndex] == SW_TRUE )
                    continue;
                const uint32 missingCount = placeSkinInstance( listSkinMesh[skinIndex], listSkinSlot[skinIndex]._slot, listSkinLOD[skinIndex], resultOffset );
                droppedCount += missingCount > 0 ? 1u : 0u;
                droppedVertexCount += missingCount;
            }
            for ( size_t skinIndex = 0; skinIndex < skinCount; ++skinIndex )
            {
                if ( listSkinOptional[skinIndex] == SW_TRUE )
                    (void)placeSkinInstance( listSkinMesh[skinIndex], listSkinSlot[skinIndex]._slot, listSkinLOD[skinIndex], resultOffset );
            }
        }
        // 배치가 바뀐 재구성마다 한 줄이다. 몇 명이 빠졌고 얼마나 모자란지가 있어야 LOD 표 · 인원을 맞출 수 있다(메시마다 찍으면 같은 줄이 수백 번 나온다).
        if ( droppedCount > 0 )
        {
            SW_LOG_ERROR_ID( "GPUDeformPool.MeshDeformPoolLimit", "Mesh deform pool limit exceeded (%# vertices, %# in use) - %# skinned meshes needing %# more vertices are not drawn", _maxVertexCount,
                             _skinVertexBase + resultOffset, droppedCount, droppedVertexCount );
        }
        // 프레임 값(스키닝 방식 + 모프 가중치)은 팔레트 버퍼의 본 행 뒤에 float4 로 싣는다 — 셰이더는 그 버퍼를 float 배열로 본다(float4 셋 × 본 수 = float 열둘 × 본 수).
        for ( GPUSkinInstanceRow& row : _listSkinRow )
        {
            row._frameValueBase += _skinBoneCount * shaderslot::kSkinFloat4PerBone * 4u;
        }
        _vertexCount = _skinVertexBase + resultOffset;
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
        GPUSkinInstanceRow::populateInstanceBuffer( _listSkinRow, getSkinVertexCount(), _listScratchSkinInstanceWord );
        recordUploadResult( GPUDeformPoolInternal::uploadAll( phase, _skinInstance, _listScratchSkinInstanceWord.data(), static_cast<uint32>( _listScratchSkinInstanceWord.size() / 4u ) ) );
        // 칸 표 — 원소가 uint2 라 셰이더 선언(StructuredBuffer<uint2>)과 같은 stride 로 만든다. 못 만들면 표가 걸리지 않아 스킨 메시는 그리지 않는다(셰이더가 NaN 위치로 버린다).
        const uint32 skinResultOffsetCount = static_cast<uint32>( _listSkinResultOffset.size() );
        if ( skinResultOffsetCount == 0 )
            _skinResultOffsetBuffer.release( pDevice );
        else if ( _skinResultOffsetBuffer.ensureCapacity( pDevice, static_cast<uint32>( sizeof( GPUSkinResultOffset ) ), skinResultOffsetCount, kRHIStructuredReadUsage, true, false, nullptr ) == false )
            SW_LOG_ERROR_ID( "GPUDeformPool.FailedCreateSkinResultOffset", "Failed to create the skin slot table (%# slots) - skinned meshes are not drawn", skinResultOffsetCount );
        else
            recordUploadResult( _skinResultOffsetBuffer.upload( phase, _listSkinResultOffset.data(), skinResultOffsetCount * static_cast<uint32>( sizeof( GPUSkinResultOffset ) ) ) );
        if ( _skinBoneCount > 0 )
        {
            if ( _skinPalette.ensureCapacity( pDevice, GPUDeformPoolInternal::kElementStride, getSkinPaletteElementCount(),
                                              kRHIStructuredReadUsage, true, false, nullptr ) == false )
                SW_LOG_ERROR_ID( "GPUDeformPool.FailedCreateSkinPalette", "Failed to create the skin palette buffer (%# bones) - skinned meshes are not drawn", _skinBoneCount );
        }
        else
        {
            _skinPalette.release( pDevice );
        }

        // 버퍼나 UAV 를 못 받으면(장치 메모리 부족 · 드라이버 거절) 디스패치가 돌지 않고 getBaseOf 가 kInvalidPoolBase 를 내 변형 메시는 그리지 않는다.
        // 레스트 포즈로 대신 그리지 않는다. 백엔드가 GPU 변형을 아예 못 하면 능력 질의(_bGPUMeshMorph)가 풀을 만들지 않는다 — 그쪽은 실패가 아니다.
        if ( bMorphBuffer == false )
            SW_LOG_ERROR_ID( "GPUDeformPool.FailedCreateMorphResult", "Failed to create the morph result buffer (%# vertices) - deformed meshes are not drawn", _vertexCount );
        else if ( _morph._uav == kInvalidDescriptorIndex )
            SW_LOG_ERROR_ID( "GPUDeformPool.FailedBindUAVMorph", "Failed to bind a UAV to the morph result buffer - deformed meshes are not drawn" );
    }

    bool GPUDeformPool::updateMorphMeshes( const RHIUploadPhase& phase, const vector<Mesh*>& listMorphMesh, bool bRepack )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // 돌려받은 구간의 키는 이번 호출이 낸 펜스 값이고, GPU 가 끝냈다고 알린 값까지만 다시 나간다(GPUMeshVertexPool::update 와 같은 규칙).
        _morphSpans.beginUpdate( *pDevice );
        // 표시: 처음 보는 내용 토큰은 새 구간이 필요하다. 지워진 자리의 새 메시 · setVertices 는 새 토큰이라 여기로 오고, 옛 토큰의 항목은 쓸기가 돌려준다.
        for ( Mesh* pMesh : listMorphMesh )
        {
            if ( pMesh == nullptr || pMesh->getVertexCount() == 0 )
                continue;
            const uint32 arrCount[MorphSpanPolicy::kSpanCount] = { pMesh->getVertexCount() };
            MorphEntry&  entry                                 = _morphSpans.mark( pMesh->getContentID(), arrCount );
            entry._payload._pMesh                              = pMesh;
        }
        // 쓸기: 이번 목록에 없는 메시의 칸을 돌려준다(구간은 구간 풀이 펜스 뒤에 돌려받는다). 메시는 따라가지 않는다.
        const auto onRemove = [this]( const MorphEntry& entry )
        {
            if ( entry._payload._slot != kInvalidPoolBase )
                (void)_freeMorphSlot.release( _listPoolMorph, entry._payload._slot ); // 비우기 전 값(메시)은 쓰지 않는다
        };
        const bool bChanged = _morphSpans.sweep( onRemove );
        if ( _morphSpans.isEmpty() )
        {
            // 모프 메시가 없다 — 모프 구간을 통째로 놓는다. 스킨 구간은 0 에서 시작한다.
            const bool bHadMorph = _rest.isValid() || _morphSpans.getAllocator( 0 ).getCapacity() > 0;
            _rest.release( pDevice );
            _morphSpans.clear();
            _listPoolMorph.clear();
            _freeMorphSlot.clear();
            _listDeformProgramGeneration.clear();
            return bChanged || bHadMorph;
        }
        if ( bChanged == false && bRepack == false )
            return false;

        // 칸이 바뀌었을 수 있다 — 다음 updateDeformPrograms 가 프로그램 표를 다시 올린다(같은 칸에 다른 메시가 들어와 번호가 우연히 같을 수 있다).
        _listDeformProgramGeneration.clear();

        // 들어온 메시(예산 때문에 못 들어간 메시의 다시 시도 포함)에 구간과 칸을 준다. 하나라도 자리가 없으면 새 버퍼로 다시 채운다.
        const bool bNeedsRepack = bRepack || _rest.isValid() == false;
        if ( bNeedsRepack || placeAddedMorphMeshes( pDevice ) == false )
            repackMorph( phase );
        return true;
    }

    bool GPUDeformPool::placeAddedMorphMeshes( IRHIDevice* pDevice )
    {
        _listScratchRest.clear();
        _listScratchRegion.clear();
        // 자리가 모자라면 이번에 받은 구간은 지워지고 칸은 남는다. 다시 꾸리기가 남은 칸을 그대로 쓴다.
        const bool bPlaced = _morphSpans.placeAdded( [this]( const IdentityToken&, MorphEntry& entry )
        {
            const Mesh* const pMesh = entry._payload._pMesh;
            if ( entry._payload._slot == kInvalidPoolBase )
                entry._payload._slot = _freeMorphSlot.allocate( _listPoolMorph, pMesh );
            RHIBufferCopyRegion region{};
            region._sourceOffset      = static_cast<uint32>( _listScratchRest.size() * sizeof( GPUMorphVertex ) );
            region._destinationOffset = entry._arrBase[0] * static_cast<uint32>( sizeof( GPUMorphVertex ) );
            region._sizeBytes         = entry._arrCount[0] * static_cast<uint32>( sizeof( GPUMorphVertex ) );
            RHIBufferCopyRegion::append( _listScratchRegion, region );
            appendRestVertices( *pMesh, entry._payload._slot );
        } );
        if ( bPlaced == false )
            return false;
        recordUploadResult( pDevice->updateBufferRegions( _rest._buffer, _listScratchRest.data(), _listScratchRest.size() * sizeof( _listScratchRest[0] ), _listScratchRegion.data(),
                                                          static_cast<uint32>( _listScratchRegion.size() ) ) );
        return true;
    }

    void GPUDeformPool::repackMorph( const RHIUploadPhase& phase )
    {
        // 살아 있는 메시를 앞에서부터 잇는다. 칸 번호는 그대로 둔다. 레스트 버퍼는 다 모은 뒤 아래에서 새로 만든다(만들기 단계는 모을 자리만 잡는다).
        const uint32 arrMinimum[MorphSpanPolicy::kAllocatorCount] = { kMinMorphVertices };
        const uint32 arrMaximum[MorphSpanPolicy::kAllocatorCount] = { _maxVertexCount };
        const auto   create                                       = [this]( const uint32( &arrCapacity )[MorphSpanPolicy::kAllocatorCount] )
        {
            // 빈 자리는 0(노멀 w = 0 → 칸 없음)으로 둔다. 컴퓨트는 빈 자리도 돌지만 그 결과는 아무도 읽지 않는다.
            _listScratchRest.assign( arrCapacity[0], GPUMorphVertex{} );
            return true;
        };
        const uint32 unplacedCount = _morphSpans.repack( arrMinimum, arrMaximum, create, [&]( const IdentityToken&, MorphEntry& entry, bool bPlaced )
        {
            if ( bPlaced == false )
            {
                // 상한 초과는 오류다. 이 메시는 풀에 넣지 않는다 — `getBaseOf` 가 kInvalidPoolBase 를 반환하고 그 배치는 그리지 않는다(레스트 포즈로 대신 그리지 않는다).
                if ( entry._payload._slot != kInvalidPoolBase )
                {
                    (void)_freeMorphSlot.release( _listPoolMorph, entry._payload._slot ); // 비우기 전 값(메시)은 쓰지 않는다
                    entry._payload._slot = kInvalidPoolBase;
                }
                return;
            }
            // 맵의 메시는 모두 이번 update 에서 본 것이라 살아 있다(못 본 것은 쓸기에서 지웠다).
            const Mesh* const pMesh = entry._payload._pMesh;
            if ( entry._payload._slot == kInvalidPoolBase )
                entry._payload._slot = _freeMorphSlot.allocate( _listPoolMorph, pMesh );
            GPUDeformPoolInternal::writeRestVertices( *pMesh, entry._payload._slot, _listScratchRest.data() + entry._arrBase[0] );
        } );
        if ( unplacedCount > 0 )
            SW_LOG_ERROR_ID( "GPUDeformPool.MeshDeformPoolLimit2", "Mesh deform pool limit exceeded (%# vertices) - the remaining morph meshes are not drawn", _maxVertexCount );
        const uint32 capacity = _morphSpans.getAllocator( 0 ).getCapacity();
        // 늘 새 버퍼에 올린다(옛 버퍼는 장치가 프레임 지연으로 놓는다). 옛 버퍼가 충분히 크다고 그대로 쓰면, 펜스를 기다리던 반납 구간을 앞 프레임이 아직 읽는 동안
        // 0 번부터 덮는다. 평소 길(`placeAddedMorphMeshes`)은 그 구간을 펜스가 지난 뒤에만 다시 쓴다. 정점 애니메이션 풀(`GPUVertexAnimationPool::repack`)과 같은 규칙이다.
        _rest.release( &phase.getDevice() );
        recordUploadResult( GPUDeformPoolInternal::uploadAll( phase, _rest, _listScratchRest.data(), capacity * shaderslot::kMorphFloat4PerVertex ) );
    }

    void GPUDeformPool::appendRestVertices( const Mesh& mesh, uint32 slot )
    {
        const size_t first = _listScratchRest.size();
        _listScratchRest.resize( first + mesh.getVertexCount() );
        GPUDeformPoolInternal::writeRestVertices( mesh, slot, _listScratchRest.data() + first );
    }

    void GPUDeformPool::updateDeformPrograms( const RHIUploadPhase& phase )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        if ( _listPoolMorph.empty() )
        {
            _deformProgram.release( pDevice );
            _listDeformProgramGeneration.clear();
            return;
        }
        // 칸마다 번호만 본다(프로그램을 바꾸지 않는 프레임은 잠금도 없다). 하나라도 다르면 표와 프로그램을 통째로 다시 올린다 - 미리보기 몇 개 규모다.
        bool bSame = _listDeformProgramGeneration.size() == _listPoolMorph.size() && _deformProgram.isValid();
        // 나간 메시의 칸은 nullptr 이다 - 번호 대신 kUint64 를 둔다(그 칸의 표 값은 -1, 프로그램 없음).
        for ( size_t slot = 0; slot < _listPoolMorph.size() && bSame; ++slot )
        {
            const Mesh*  pMesh      = _listPoolMorph[slot];
            const uint64 generation = ( pMesh != nullptr ) ? pMesh->getGPUDeformProgramGeneration() : constant::invalid_index::kUint64;
            bSame                   = _listDeformProgramGeneration[slot] == generation;
        }
        if ( bSame )
            return;

        _listDeformProgramGeneration.resize( _listPoolMorph.size() );
        _listScratchDeformProgram.assign( _listPoolMorph.size(), float4{ -1.0f, 0.0f, 0.0f, 0.0f } );
        for ( size_t slot = 0; slot < _listPoolMorph.size(); ++slot )
        {
            const Mesh* pMesh = _listPoolMorph[slot];
            if ( pMesh == nullptr )
            {
                _listDeformProgramGeneration[slot] = constant::invalid_index::kUint64;
                continue;
            }
            _listDeformProgramGeneration[slot]             = pMesh->getGPUDeformProgramGeneration(); // 사본보다 먼저 읽는다 - 사이에 바뀌면 다음 프레임에 다시 올린다
            const shared_ptr<const vector<float4>> program = pMesh->getGPUDeformProgram();
            if ( program == nullptr || program->empty() )
                continue;
            _listScratchDeformProgram[slot]._x = static_cast<float32>( _listScratchDeformProgram.size() );
            // y = 이 메시 구간의 풀 안 시작 정점 - 컴퓨트의 정점 번호는 풀 전체 번호라, 메시별 표(정점 UV 등)를 읽는 프로그램이 메시 안 번호를 구하는 데 쓴다.
            // 구간이 바뀌는 때(`updateMorphMeshes` 의 집합 변경)는 세대 표를 비워 이 표가 다시 올라간다. 정확한 정수(2^24 미만)라 float 로 싣는다.
            const MorphEntry* const pEntry = _morphSpans.find( pMesh->getContentID() );
            if ( pEntry != nullptr && pEntry->isPlaced() )
                _listScratchDeformProgram[slot]._y = static_cast<float32>( pEntry->_arrBase[0] );
            _listScratchDeformProgram.insert( _listScratchDeformProgram.end(), program->begin(), program->end() );
        }
        // 못 올렸으면 세대 표를 비운다. 다음 호출이 표와 프로그램을 다시 올린다.
        if ( GPUDeformPoolInternal::uploadAll( phase, _deformProgram, _listScratchDeformProgram.data(), static_cast<uint32>( _listScratchDeformProgram.size() ) ) != RHISubmitResult::Accepted )
            _listDeformProgramGeneration.clear();
    }

    uint32 GPUDeformPool::getSkinPaletteElementCount() const
    {
        return _skinBoneCount * shaderslot::kSkinFloat4PerBone + ( _skinFrameValueCount + 3u ) / 4u;
    }

    void GPUDeformPool::uploadSkinPalettes( const RHIUploadPhase& phase, const vector<GPUSkinPalette>& listPalette, const vector<float4>* pListRow,
                                            const vector<float32>* pListMorphWeight )
    {
        const bool bNothingToUploadPalette = _skinBoneCount == 0 || _skinPalette.isValid() == false;
        if ( bNothingToUploadPalette )
            return;

        // 칸 → 팔레트 항목 표를 한 번 짓는다 — 인스턴스마다 목록을 훑으면 캐릭터 천 명에서 백만 번 비교다.
        _listScratchPaletteIndex.assign( _listSkinResultOffset.size(), kInvalidPoolBase );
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
            const Mesh* const* const pSkinMesh     = _listSkinMesh.data();
            const uint32* const      pSkinSlot     = _listSkinSlot.data();
            const uint32* const      pPaletteIndex = _listScratchPaletteIndex.data();
            // 읽기: 인스턴스 메시 · 칸 · 팔레트. 쓰기: 팔레트 버퍼의 그 인스턴스 본 행 · 프레임 값(인스턴스끼리 겹치지 않는다).
            EngineThreadAccess::parallelFor( span<GPUSkinInstanceRow>( _listSkinRow ), ParallelSchedule::byCost(), [&, pPalette, pSkinMesh, pSkinSlot, pPaletteIndex]( uint32 skinIndex, GPUSkinInstanceRow& row )
            {
                const uint32          found  = pPaletteIndex[pSkinSlot[skinIndex]];
                const GPUSkinPalette* pFound = ( found != kInvalidPoolBase ) ? &listPalette[found] : nullptr;
                row.writePalette( pPalette, pSkinMesh[skinIndex]->getSkinBoneCount(), pFound, pListRow, pListMorphWeight );
            } );
            const size_t   paletteElementCount = static_cast<size_t>( _skinBoneCount ) * shaderslot::kSkinFloat4PerBone;
            float32* const pFrameValue         = reinterpret_cast<float32*>( pPalette + paletteElementCount );
            const size_t   frameFloatCount     = ( getSkinPaletteElementCount() - paletteElementCount ) * 4u;
            for ( size_t valueIndex = _skinFrameValueCount; valueIndex < frameFloatCount; ++valueIndex )
            {
                pFrameValue[valueIndex] = 0.0f;
            }
        } );
        // 프레임마다 통째로 올리므로 다시 낼 표시는 필요 없다. 못 올린 프레임은 지난 팔레트로 스키닝한다.
        SW_PROFILE_SCOPE( "RT.Deform.uploadSkinPalettes.upload" );
        if ( _skinPalette.fill( phase, getSkinPaletteElementCount() * static_cast<uint32>( sizeof( float4 ) ), fillPalette ) != RHISubmitResult::Accepted )
            SW_LOG_WARNING_ONCE_ID( "GPUDeformPool.PaletteUploadFailed", "Skin palette upload failed - skinned meshes use the previous frame's bones this frame" );
    }

    void GPUDeformPool::release( IRHIDevice* pDevice )
    {
        _rest.release( pDevice );
        _morph.release( pDevice );
        _skinRest.release( pDevice );
        _skinWeight.release( pDevice );
        _skinInstance.release( pDevice );
        _skinPalette.release( pDevice );
        _deformProgram.release( pDevice );
        _skinResultOffsetBuffer.release( pDevice );
        _listPoolMorph.clear();
        _listDeformProgramGeneration.clear();
        _freeMorphSlot.clear();
        _morphSpans.clear();
        _listSkinResultOffset.clear();
        _listBuiltSkinSlot.clear();
        _listBuiltSkinLOD.clear();
        _listBuiltSkinOptional.clear();
        _listBuiltSkinContentID.clear();
        _listSkinMesh.clear();
        _listSkinRow.clear();
        _skinSources.clear();
        _vertexCount           = 0;
        _skinVertexBase        = 0;
        _skinBoneCount         = 0;
        _skinSourceVertexCount = 0;
        _skinFrameValueCount   = 0;
        _bSkinLayoutChanged    = SW_TRUE;
        _bSkinHistoryValid     = SW_FALSE;
        _bSkinOverflowed       = SW_FALSE;
        _uploadRetry.reset();
    }
} // namespace sw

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
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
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

            /**
             * @brief 정점 구간 [begin, end) 를 레스트 배치로 @p pRest 의 같은 번호에 씁니다. 레스트 노멀의 w 는 칸 번호 + 1 이다 — 컴퓨트가 프로그램 버퍼의 칸 표에서 그 메시의 변형 프로그램을 찾는다(updateDeformPrograms).
             * @details @p mesh 가 `isGPUNormalRebuild` 면 컴퓨트가 노멀 · 탄젠트를 위치에서 다시 구하므로 노멀 자리에 UV 를 싣는다(위치 w = u, 노멀 x = v).
             *          목록에 없는 칸은 0 을 쓴다(받는 메모리가 업로드 메모리라 비어 있지 않다).
             */
            static void writeRestVertices( const Mesh& mesh, const vector<MeshVertex>& listVertex, uint32 begin, uint32 end, uint32 slot, GPUMorphVertex* pRest )
            {
                const bool    bRebuildNormals = mesh.isGPUNormalRebuild();         // 부르는 곳이 정하지 않는다 — 올리는 길이 셋이라 하나가 어긋나면 노멀 자리에 UV 가 실린다
                const float32 slotTag         = static_cast<float32>( slot + 1u ); // float 로 정확한 정수(2^24 미만) - 비트 재해석은 비정규 수로 지워질 수 있다
                // 여러 워커가 같은 목록을 읽는다. 정점마다 `[]` 를 부르면 레이스 검사의 원자 값을 워커끼리 주고받는다.
                const MeshVertex* const pVertex     = listVertex.data();
                const size_t            vertexCount = listVertex.size();
                for ( uint32 index = begin; index < end; ++index )
                {
                    if ( index >= vertexCount )
                    {
                        pRest[index] = GPUMorphVertex{};
                        continue;
                    }
                    const MeshVertex& vertex     = pVertex[index];
                    GPUMorphVertex    restVertex = GPUMorphVertex::fromVertex( vertex );
                    if ( bRebuildNormals )
                    {
                        restVertex._position._w = vertex._arrUV[0];
                        restVertex._normal      = float4{ vertex._arrUV[1], 0.0f, 0.0f, 0.0f };
                    }
                    restVertex._normal._w = slotTag;
                    pRest[index]          = restVertex;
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
                const bool     bSource            = vertices.hasSourcePositions();
                const float4x4 sourceToMesh       = bSource ? vertices._sourceToMesh : float4x4::Identity;
                const uint32   count              = getPositionCount( vertices );
                pOut[0]                           = sourceToMesh.getColumn( 0 );
                pOut[1]                           = sourceToMesh.getColumn( 1 );
                pOut[2]                           = sourceToMesh.getColumn( 2 );
                pOut[3]                           = float4{ static_cast<float32>( count ), 0.0f, 0.0f, 0.0f }; // float 로 정확한 정수(2^24 미만)
                float4* const           pPosition = pOut + shaderslot::kDynamicPositionHeaderFloat4;
                const float3* const     pSource   = vertices._listSourcePosition.data();
                const MeshVertex* const pVertex   = vertices._listVertex.data();
                for ( uint32 index = 0; index < count; ++index )
                {
                    pPosition[index] = float4{ bSource ? pSource[index] : pVertex[index].getPosition(), 0.0f };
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
             * @brief 갱신 결과를 @p uploadRetry 에 적습니다. `Busy` 면 다음 `GPUDeformPool::update` 가 모프 구간과 인스턴스 표를 처음부터 다시 꾸려 통째로 올린다. 어느 구간을 못 올렸는지는 따로 들지 않는다.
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
        return bHasTarget && bSourceReadable && _skinInstances.isDispatchable();
    }

    bool GPUSkinSourcePool::isSource( const Mesh* pMesh )
    {
        return pMesh != nullptr && pMesh->hasSkin() && pMesh->getVertexCount() > 0;
    }

    bool GPUSkinSourcePool::isMissingSourceReady( const vector<Mesh*>& listSkinMesh ) const
    {
        if ( _bSourceMissing == SW_FALSE )
            return false;
        for ( const Mesh* pMesh : listSkinMesh )
        {
            const bool bMissing = isSource( pMesh ) && _spans.find( pMesh->getContentID() ) == nullptr;
            if ( bMissing && pMesh->getRenderData().isRHIValid() )
                return true;
        }
        return false;
    }

    void GPUSkinSourcePool::update( IRHIDevice* pDevice, const vector<Mesh*>& listSkinMesh )
    {
        // 원본 = 스킨 데이터 번호. 같은 메시를 그리는 칸들은 구간 한 벌을 나눠 쓴다(`_markCount` 가 나눠 쓰는 수).
        // 이번 목록에 없는 원본은 구간을 미뤄 돌려준다. 앞 프레임들이 아직 읽는 중일 수 있어 이번 갱신의 펜스 값이 끝나야 다시 나간다.
        _spans.beginUpdate( *pDevice );
        _bSourceMissing = SW_FALSE;
        for ( Mesh* pMesh : listSkinMesh )
        {
            if ( isSource( pMesh ) == false )
                continue;
            // 새 원본의 내용은 렌더 프록시 버퍼에만 있다. 프록시를 못 만든 메시는 풀에 넣지 않아 그리지 않고, 만들어지면 `isMissingSourceReady` 가 다시 부르게 한다.
            const Entry* const pPlaced = findPlaced( *pMesh );
            if ( pPlaced == nullptr && pMesh->getRenderData().isRHIValid() == false )
            {
                SW_LOG_ERROR_ONCE_ID( "GPUDeformPool.SkinSourceNotCreated", "A skinned mesh has no render proxy buffers to copy its skin source from - it is not drawn until they are created" );
                _bSourceMissing = SW_TRUE;
                continue;
            }
            uint32 arrCount[SpanPolicy::kSpanCount]{};
            if ( pPlaced == nullptr ) // 크기는 새 원본에만 쓰인다(`GPUSpanPool::mark`). 같은 메시를 그리는 인스턴스마다 모프 타깃을 다시 세지 않는다
            {
                arrCount[kRestSpan]      = pMesh->getDrawVertexCount();
                arrCount[kBindDeltaSpan] = pMesh->getSkinBoneCount();
                arrCount[kWeightSpan]    = pMesh->getDrawVertexCount();
                for ( const MeshMorphTarget& target : pMesh->getMorphTargets() )
                {
                    arrCount[kBindDeltaSpan] += static_cast<uint32>( target._listDelta.size() );
                }
            }
            Entry& source          = _spans.mark( pMesh->getContentID(), arrCount );
            source._payload._pMesh = pMesh;
        }
        // 나간 원본의 구간은 다른 원본이 받아 곧바로 채울 수 있다. 아직 기록하지 않은 복사(그리지 않는 프레임이 남긴 것)가 뒤늦게 덮지 않게 버린다.
        const bool bChanged = _spans.sweep( [this]( const Entry& source )
        {
            for ( uint32 span = 0; span < SpanPolicy::kSpanCount; ++span )
            {
                GPUPendingCopy::drop( _listPendingCopy, getBufferOf( span )._buffer, source._arrBase[span] ); // 스킨 원본은 본과 정점이 있어 크기 0 인 구간이 없다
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
        const size_t pendingCount = _listPendingCopy.size();
        const bool   bPlaced      = bBuffersReady && _spans.placeAdded( [this]( const IdentityToken&, const Entry& source )
        { queueSource( source ); } );
        if ( bPlaced == false )
        {
            _listPendingCopy.resize( pendingCount ); // 자리가 모자라 지워진 구간의 복사다. 다시 꾸리며 새 버퍼로 쌓는다
            repack( pDevice );
        }

        _vertexCount = 0;
        for ( const auto& [dataID, source] : _spans.getEntries() )
        {
            if ( source.isPlaced() )
                _vertexCount += source._arrCount[kRestSpan];
        }
    }

    void GPUSkinSourcePool::queueSource( const Entry& source )
    {
        constexpr uint64      kStride = GPUDeformPoolInternal::kSkinSourceStride;
        const MeshRenderData& proxy   = source._payload._pMesh->getRenderData();
        // 프록시의 레스트 버퍼는 [그릴 정점의 레스트][역 바인드][모프 차이] 다. 레스트 구간은 LOD 0 뒤에 낮은 단계라 단계의 범위가 그대로 변형 결과의 범위다.
        const uint64 restBytes      = source._arrCount[kRestSpan] * kStride;
        const uint64 bindDeltaBytes = source._arrCount[kBindDeltaSpan] * kStride;
        _listPendingCopy.push_back( GPUPendingCopy{ _restBuffer._buffer, source._arrBase[kRestSpan] * kStride, proxy.getSkinRestBuffer(), 0, restBytes, source._arrBase[kRestSpan] } );
        _listPendingCopy.push_back( GPUPendingCopy{ _restBuffer._buffer, source._arrBase[kBindDeltaSpan] * kStride, proxy.getSkinRestBuffer(), restBytes, bindDeltaBytes, source._arrBase[kBindDeltaSpan] } );
        _listPendingCopy.push_back( GPUPendingCopy{ _weightBuffer._buffer, source._arrBase[kWeightSpan] * kStride, proxy.getSkinWeightBuffer(), 0, source._arrCount[kWeightSpan] * kStride, source._arrBase[kWeightSpan] } );
    }

    void GPUSkinSourcePool::queueOldPoolCopies( RHIBufferHandle oldRestBuffer, RHIBufferHandle oldWeightBuffer )
    {
        // 구간 종류(레스트 · 역 바인드와 차이 · 가중치)를 바깥에서 돌아 같은 버퍼 쌍의 복사가 잇따른다. 복사는 쌍마다 전이 한 쌍만 낸다(`GPUPendingCopy::record`).
        for ( uint32 span = 0; span < SpanPolicy::kSpanCount; ++span )
        {
            const RHIBufferHandle oldBuffer = span == kWeightSpan ? oldWeightBuffer : oldRestBuffer;
            for ( const auto& [contentID, source] : _spans.getEntries() )
            {
                const uint32 oldBase = source._payload._arrOldBase[span];
                const bool   bCopied = source.isPlaced() && oldBase != kInvalidPoolBase;
                if ( bCopied == false )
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

    void GPUSkinSourcePool::repack( IRHIDevice* pDevice )
    {
        // 새 버퍼는 아무 프레임도 읽지 않는다 — 구간 풀이 대기 중인 반납까지 버리고 살아 있는 원본을 앞에서부터 잇는다. 두 할당기(레스트 · 가중치)의 최소 · 상한은 같다.
        constexpr uint32 kRestAllocator                          = SpanPolicy::getAllocatorOf( kRestSpan );
        constexpr uint32 kWeightAllocator                        = SpanPolicy::getAllocatorOf( kWeightSpan );
        constexpr uint32 arrMinimum[SpanPolicy::kAllocatorCount] = { kMinElements, kMinElements };
        constexpr uint32 arrMaximum[SpanPolicy::kAllocatorCount] = { kMaxElements, kMaxElements };

        // 옛 버퍼에 내용이 있는 원본은 새 버퍼로 GPU 복사한다(정점 풀 `GPUMeshVertexPool::repack` 과 같다). 새 원본은 프록시 버퍼에서 복사한다.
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
            // 풀이 자란 프레임에 렌더 스레드에 남는 비용이다(기본 힙 버퍼 둘).
            SW_PROFILE_SCOPE( "RT.Deform.rebuildSkinSources.createBuffers" );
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

        // 지난 update 의 갱신이 `Busy` 였다. 모프는 처음부터 다시 꾸리고, 인스턴스 표는 집합 비교를 지워 다시 짓는다. 스킨 원본은 올리지 않고 GPU 복사만 쌓으므로 `Busy` 가 없다.
        const bool bRepack = _uploadRetry.consumeRetry();
        if ( bRepack )
            _skinInstances.invalidateRequest();

        // 모프 구간은 바뀐 메시만 올린다. 레스트 포즈 · 스킨 가중치는 변하지 않으므로 한 번만 올린다 — 매 프레임 올리면 이 클래스가 없애려던
        // 바로 그 비용(정점 재업로드)을 다시 치르게 된다.
        bool bMorphChanged = false;
        {
            SW_PROFILE_SCOPE( "RT.Deform.updateMorphMeshes" );
            bMorphChanged = _morphRests.update( phase, listMorphMesh, maxVertexCount, bRepack, _uploadRetry );
        }
        const GPUSkinInstanceTable::Request request{ listSkinMesh, listSkinSlot, listSkinLOD, listSkinOptional };
        const bool                          bSameSkin = _skinInstances.isSameRequest( request ) && _skinSources.isMissingSourceReady( listSkinMesh ) == false;
        if ( bMorphChanged == false && bSameSkin )
        {
            _skinInstances.refreshPreviousStarts( phase, _uploadRetry );
            return;
        }
        // 여기부터는 배치가 바뀐 프레임뿐이다. 안쪽 `RT.Deform.rebuildSkinSources` 와의 차이가 인스턴스 표 · 결과 버퍼 몫이다(캐릭터 하나의 LOD 만 바뀌어도 온다).
        SW_PROFILE_SCOPE( "RT.Deform.rebuildSkinLayout" );

        // 스킨 구간은 모프 용량 뒤에서 시작한다 — 모프 메시가 들고 나도 용량이 그대로면 스킨 인스턴스의 시작이 그대로다.
        _skinVertexBase = _morphRests.getCapacity();

        // 스킨 원본(새로 들어온 것만 복사한다)과 인스턴스 — 인스턴스는 칸마다 하나이고 결과 구간 · 원본 구간 · 팔레트 시작을 표에 한 줄씩 갖는다.
        _skinSources.update( pDevice, listSkinMesh );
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
        // 바꾸기 전 이번 벌이 다음 프레임의 지난 벌이다 — 벌이 제자리이고 그 벌에 디스패치했을 때만 지난 위치로 믿는다. 칸마다의 자리는 칸 표가 싣는다(`updatePreviousStarts`).
        _bHistoryValid           = ( _bResultMoved == SW_FALSE && _bDispatchedSinceAdvance != SW_FALSE ) ? SW_TRUE : SW_FALSE;
        _parity                  = 1u - _parity;
        _bResultMoved            = SW_FALSE;
        _bDispatchedSinceAdvance = SW_FALSE;
        if ( _bLayoutRebuilt == SW_TRUE )
            _listDrawnSlotResult = _listSlotResult; // 이번 디스패치가 쓸 배치 — 다음 `update` 의 지난 자리다
        _bLayoutRebuilt = SW_FALSE;
    }

    bool GPUSkinInstanceTable::updatePreviousStarts()
    {
        bool bChanged   = false;
        _bPreviousMoved = SW_FALSE;
        for ( size_t slot = 0; slot < _listResultOffset.size(); ++slot )
        {
            GPUSkinResultOffset& offset     = _listResultOffset[slot];
            const bool           bHasDrawn  = offset._resultStart != kInvalidPoolBase && slot < _listDrawnSlotResult.size();
            const bool           bSameOwner = bHasDrawn && _listDrawnSlotResult[slot].isSameOwner( _listSlotResult[slot] );
            const uint32         previous   = bSameOwner ? _listDrawnSlotResult[slot]._resultStart : kInvalidPoolBase;
            bChanged                        = bChanged || offset._previousStart != previous;
            offset._previousStart           = previous;
            if ( previous != offset._resultStart )
                _bPreviousMoved = SW_TRUE;
        }
        return bChanged;
    }

    void GPUSkinInstanceTable::refreshPreviousStarts( const RHIUploadPhase& phase, RHIBusyRetry& uploadRetry )
    {
        if ( _bPreviousMoved == SW_TRUE && updatePreviousStarts() )
            uploadResultOffsets( phase, uploadRetry );
    }

    void GPUSkinInstanceTable::uploadResultOffsets( const RHIUploadPhase& phase, RHIBusyRetry& uploadRetry )
    {
        GPUDeformPoolInternal::recordUploadResult(
            uploadRetry, _resultOffsetBuffer.upload( phase, _listResultOffset.data(), static_cast<uint32>( _listResultOffset.size() * sizeof( GPUSkinResultOffset ) ) ) );
    }

    void GPUSkinInstanceTable::ensureHalfCapacity( uint32 vertexBase, uint32 maxVertexCount )
    {
        uint32 halfCapacity = _halfCapacity;
        if ( _vertexCount == 0 )
        {
            halfCapacity = 0;
        }
        else if ( _vertexCount > _halfCapacity )
        {
            // 처음은 요청 그대로, 자라면 1.5 배다(`RHIStructuredBuffer::ensureCapacity` 와 같은 규칙). 예산 안의 배치만 오므로 예산에 잘려도 이번 배치는 든다.
            const uint32 budget = maxVertexCount > vertexBase ? maxVertexCount - vertexBase : 0u;
            halfCapacity        = MathUtil::max( _vertexCount, MathUtil::min( _halfCapacity + _halfCapacity / 2u, budget ) );
        }
        if ( halfCapacity != _halfCapacity || vertexBase != _vertexBase )
            invalidateHistory();
        _halfCapacity = halfCapacity;
        _vertexBase   = vertexBase;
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
        _listSlotResult.clear();
        _listMesh.clear();
        _listSlot.clear();
        _listRow.clear();
        _boneCount       = 0;
        _frameValueCount = 0;
    }

    uint32 GPUSkinInstanceTable::place( const Mesh* pMesh, const AnimationSkinAllocationKey& skinKey, uint32 lodIndex, Placement& placement )
    {
        const uint32 skinSlot = skinKey._slot;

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
        row._inverseBindBase  = pSource->_arrBase[GPUSkinSourcePool::kBindDeltaSpan];
        row._deltaBase        = row._inverseBindBase + pMesh->getSkinBoneCount();
        row._vertexCount      = count;
        row._paletteBase      = _boneCount;
        row._morphTargetCount = pLower != nullptr ? 0u : pMesh->getMorphTargetCount(); // 낮은 단계 정점은 모프 차이가 없다(`Mesh::setLODs`)
        row._frameValueBase   = _frameValueCount;                                      // 팔레트 뒤 구간 기준 — 팔레트 본 수가 정해진 뒤 `rebuild` 가 절대 위치로 옮긴다
        if ( skinSlot >= _listResultOffset.size() )
        {
            _listResultOffset.resize( static_cast<size_t>( skinSlot ) + 1u, GPUSkinResultOffset{} );
            _listSlotResult.resize( static_cast<size_t>( skinSlot ) + 1u, SlotResult{} );
        }
        // 정점 셰이더는 정점 흐름 번호(낮은 단계면 그 단계 첫 정점부터)에서 첫 정점을 빼고 결과 시작에 더한다.
        const uint32 resultStart    = placement._vertexBase + placement._nextResult;
        _listResultOffset[skinSlot] = GPUSkinResultOffset{ resultStart, first };
        _listSlotResult[skinSlot]   = SlotResult{ pMesh->getContentID(), skinKey._generation, first, count, resultStart };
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
        _bLayoutRebuilt    = SW_TRUE;
        Mesh::collectContentIDs( request._listMesh, _listBuiltContentID );

        const size_t skinCount = request._listMesh.size();
        SW_ASSERT( request._listOptional.size() == skinCount );
        // 받은 차례로 놓아 본다. 모두 들면 없어도 되는 칸 표시를 보지 않는다 — 유닛이 뷰 경계를 넘나들어도 배치가 흔들리지 않는다.
        clearRows();
        Placement placement{ sources, morphs, vertexBase, maxVertexCount };
        uint32    droppedCount       = 0;
        uint64    droppedVertexCount = 0;
        for ( size_t skinIndex = 0; skinIndex < skinCount; ++skinIndex )
        {
            const uint32 missingCount = place( request._listMesh[skinIndex], request._listSlot[skinIndex], request._listLOD[skinIndex], placement );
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
                const uint32 missingCount = place( request._listMesh[skinIndex], request._listSlot[skinIndex], request._listLOD[skinIndex], placement );
                droppedCount += missingCount > 0 ? 1u : 0u;
                droppedVertexCount += missingCount;
            }
            for ( size_t skinIndex = 0; skinIndex < skinCount; ++skinIndex )
            {
                if ( request._listOptional[skinIndex] == SW_TRUE )
                    (void)place( request._listMesh[skinIndex], request._listSlot[skinIndex], request._listLOD[skinIndex], placement );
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
        ensureHalfCapacity( vertexBase, maxVertexCount );
        (void)updatePreviousStarts(); // 표는 `ensureBuffers` 가 통째로 올린다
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
        // 묶음은 정점 수에 비례해 수천 개다. 묶음마다 `[]` 를 부르면 레이스 검사가 비용의 대부분이라 포인터를 한 번만 뜬다.
        const GPUSkinInstanceRow* const pRow     = listRow.data();
        const size_t                    rowCount = listRow.size();
        uint32* const                   pRowOf   = outListWord.data() + rowWordCount;
        size_t                          rowIndex = 0;
        for ( uint32 groupIndex = 0; groupIndex < groupCount; ++groupIndex )
        {
            const uint32 firstVertex = groupIndex * shaderslot::kSkinVerticesPerGroup;
            while ( rowIndex + 1u < rowCount && pRow[rowIndex + 1u]._resultOffset <= firstVertex )
            {
                ++rowIndex;
            }
            pRowOf[groupIndex] = static_cast<uint32>( rowIndex );
        }
    }

    void GPUSkinInstanceRow::writePose( float4* pPose, const vector<float4x4>& listInverseBind, const GPUSkinPalette* pEntry, const vector<float4>* pListRow, const vector<float32>* pListMorphWeight ) const
    {
        static_assert( shaderslot::kSkinFrameHeaderFloats == 1u, "프레임 값 머리는 스키닝 방식 하나다" );
        float4* const pBone           = pPose + static_cast<size_t>( _paletteBase ) * shaderslot::kSkinFloat4PerBone;
        const uint32  boneCount       = static_cast<uint32>( listInverseBind.size() );
        uint32        copiedBoneCount = 0;
        const bool    bHasRowList     = pEntry != nullptr && pListRow != nullptr;
        if ( bHasRowList && pEntry->_firstRow < pListRow->size() )
        {
            const size_t listedBoneCount = ( pListRow->size() - pEntry->_firstRow ) / shaderslot::kSkinFloat4PerBone;
            copiedBoneCount              = static_cast<uint32>( MathUtil::min( static_cast<size_t>( MathUtil::min( boneCount, pEntry->_boneCount ) ), listedBoneCount ) );
            Memory::copy( pBone, pListRow->data() + pEntry->_firstRow, static_cast<size_t>( copiedBoneCount ) * shaderslot::kSkinFloat4PerBone * sizeof( float4 ) );
        }
        // 포즈에 없는 본은 바인드 자세(역 바인드의 역) — 컴퓨트가 역 바인드를 곱하면 단위 변환이 된다.
        for ( uint32 boneIndex = copiedBoneCount; boneIndex < boneCount; ++boneIndex )
        {
            float4* const  pRow = pBone + static_cast<size_t>( boneIndex ) * shaderslot::kSkinFloat4PerBone;
            const float4x4 bind = listInverseBind[boneIndex].inverseAffine();
            pRow[0]             = bind.getColumn( 0 );
            pRow[1]             = bind.getColumn( 1 );
            pRow[2]             = bind.getColumn( 2 );
        }
        // 프레임 값 — 머리(스키닝 방식), 뒤로 모프 가중치를 타깃 수만큼. 이웃 인스턴스와 float4 를 나눠 쓰므로 float 단위로만 쓴다.
        float32* const pValue          = reinterpret_cast<float32*>( pPose ) + _frameValueBase;
        const bool     bDualQuaternion = pEntry != nullptr && pEntry->_bDualQuaternion != 0;
        pValue[0]                      = bDualQuaternion ? shaderslot::kSkinMethodDualQuaternion : shaderslot::kSkinMethodLinear;
        float32* const pWeight         = pValue + shaderslot::kSkinFrameHeaderFloats;
        uint32         copiedCount     = 0;
        const bool     bHasWeightList  = pEntry != nullptr && pListMorphWeight != nullptr;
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
        SW_PROFILE_SCOPE( "RT.Deform.rebuildSkinLayout.ensureBuffers" );
        IRHIDevice* const pDevice = &phase.getDevice();
        // 결과는 컴퓨트가 채우므로 초기값이 필요 없어 구간이 바뀌어도 올릴 것이 없다(용량만 맞춘다). 스킨 구간은 두 벌이다(지난 프레임 결과, 머리말 참고).
        const uint64 previousGeneration = _morph._generation;
        const bool   bMorphBuffer       = _morph.ensureCapacity( pDevice, static_cast<uint32>( sizeof( uint32 ) ), getResultVertexCapacity() * shaderslot::kMorphResultWordsPerVertex,
                                                                 kRHIStructuredReadWriteUsage, true, true, nullptr );
        if ( _morph._generation != previousGeneration )
            _skinInstances.invalidateHistory(); // 새 버퍼에는 지난 결과가 없다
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
        // 칸 표 — 원소가 uint4 라 셰이더 선언(StructuredBuffer<uint4>)과 같은 stride 로 만든다. 못 만들면 표가 걸리지 않아 스킨 메시는 그리지 않는다(셰이더가 NaN 위치로 버린다).
        const uint32 skinResultOffsetCount = static_cast<uint32>( _listResultOffset.size() );
        if ( skinResultOffsetCount == 0 )
            _resultOffsetBuffer.release( pDevice );
        else if ( _resultOffsetBuffer.ensureCapacity( pDevice, static_cast<uint32>( sizeof( GPUSkinResultOffset ) ), skinResultOffsetCount, kRHIStructuredReadUsage, true, false, nullptr ) == false )
            SW_LOG_ERROR_ID( "GPUDeformPool.FailedCreateSkinResultOffset", "Failed to create the skin slot table (%# slots) - skinned meshes are not drawn", skinResultOffsetCount );
        else
            uploadResultOffsets( phase, uploadRetry );
        if ( _boneCount > 0 )
        {
            // CPU 가 올리는 포즈와 컴퓨트(skin_palette.hlsl)가 쓰는 팔레트는 배치가 같다.
            const bool bCreated = _poseBuffer.ensureCapacity( pDevice, GPUDeformPoolInternal::kElementStride, getPaletteElementCount(), kRHIStructuredReadUsage, true, false, nullptr ) &&
                                  _paletteBuffer.ensureCapacity( pDevice, GPUDeformPoolInternal::kElementStride, getPaletteElementCount(), kRHIStructuredReadWriteUsage, true, true, nullptr );
            if ( bCreated == false )
                SW_LOG_ERROR_ID( "GPUDeformPool.FailedCreateSkinPalette", "Failed to create the skin palette buffer (%# bones) - skinned meshes are not drawn", _boneCount );
        }
        else
        {
            _poseBuffer.release( pDevice );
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
            const uint32 arrCount[SpanPolicy::kSpanCount] = { getSpanCount( *pMesh ) };
            Entry&       entry                            = _spans.mark( pMesh->getContentID(), arrCount );
            entry._payload._pMesh                         = pMesh;
        }
        // 쓸기: 이번 목록에 없는 메시의 칸을 돌려준다(구간은 구간 풀이 펜스 뒤에 돌려받는다). 메시는 따라가지 않는다.
        const auto onRemove = [this]( const Entry& entry )
        {
            const uint32 slot = entry._payload._slot;
            if ( slot == kInvalidPoolBase )
                return;
            (void)_freeSlot.release( _listMesh, slot ); // 비우기 전 값(메시)은 쓰지 않는다
            if ( slot < _listSlotUploaded.size() )
                _listSlotUploaded[slot].reset(); // 이 칸을 받는 메시는 자기 벌을 올린다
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
            _listProgramSlot.clear();
            _listSlotUploaded.clear();
            return bChanged || bHadMorph;
        }
        if ( bChanged == false && bRepack == false )
            return false;

        // 남은 메시의 구간 · 칸 · 올린 벌은 그대로다. 주인이 바뀐 칸은 `updatePrograms` 가 내용 토큰으로 알아낸다. 다시 꾸릴 때만 모두 다시 올린다(`repack`).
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
        _listProgramSlot.clear();      // 구간의 시작이 모두 바뀐다 — 칸 표를 다시 짓는다
        _listSlotUploaded.clear();     // 새 레스트는 처음 정점이고 위치 구간도 옮겨진다 — 동적 메시는 지금 벌을 다시 올린다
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
            _listProgramSlot.clear();
            return;
        }
        // 칸마다 주인과 번호만 본다(바뀌지 않은 프레임은 잠금도 없다). 새로 올릴 프로그램이 없으면 바뀐 칸의 표 값만 고친다.
        _listScratchProgramRegion.clear();
        bool bRebuild = _listProgramSlot.size() != _listMesh.size() || _programBuffer.isValid() == false;
        for ( size_t slot = 0; slot < _listMesh.size() && bRebuild == false; ++slot )
        {
            const Mesh* const pMesh = _listMesh[slot];
            const ProgramSlot current{ pMesh != nullptr ? pMesh->getContentID() : IdentityToken{}, pMesh != nullptr ? pMesh->getGPUDeformProgramGeneration() : constant::InvalidIndex::kUint64 };
            if ( _listProgramSlot[slot] == current )
                continue;
            const optional<float32> start = findProgramStart( pMesh );
            if ( start.has_value() == false )
            {
                bRebuild = true;
                break;
            }
            _listProgramSlot[slot]  = current;
            _listProgram[slot]      = makeSlotHead( pMesh, *start );
            const uint32 byteOffset = static_cast<uint32>( slot ) * GPUDeformPoolInternal::kElementStride;
            _listScratchProgramRegion.push_back( RHIBufferCopyRegion{ byteOffset, byteOffset, GPUDeformPoolInternal::kElementStride } );
        }
        if ( bRebuild == false && _listScratchProgramRegion.empty() )
            return;

        SW_PROFILE_SCOPE( "RT.Deform.rebuildPrograms" ); // 칸의 주인이나 프로그램이 바뀐 프레임에만 찍힌다
        RHISubmitResult result = RHISubmitResult::Accepted;
        if ( bRebuild )
        {
            rebuildPrograms( pDevice );
            result = GPUDeformPoolInternal::uploadAll( phase, _programBuffer, _listProgram.data(), static_cast<uint32>( _listProgram.size() ) );
        }
        else
        {
            result = _programBuffer.uploadDirtyRegions( phase, _listProgram.data(), static_cast<uint32>( _listProgram.size() ) * GPUDeformPoolInternal::kElementStride, _listScratchProgramRegion );
        }
        // 못 올렸으면 칸 기록을 비운다. 다음 호출이 표와 프로그램을 다시 올린다.
        if ( result != RHISubmitResult::Accepted )
            _listProgramSlot.clear();
    }

    void GPUMorphRestPool::rebuildPrograms( IRHIDevice* pDevice )
    {
        _listProgramSlot.assign( _listMesh.size(), ProgramSlot{} );
        _listProgram.assign( _listMesh.size(), makeSlotHead( nullptr, kNoProgram ) );
        _listNeighborTable.clear();
        bool bAnyNormalRebuild = false;
        for ( size_t slot = 0; slot < _listMesh.size(); ++slot )
        {
            const Mesh* const pMesh = _listMesh[slot];
            if ( pMesh == nullptr )
                continue;
            _listProgramSlot[slot]        = ProgramSlot{ pMesh->getContentID(), pMesh->getGPUDeformProgramGeneration() }; // 사본보다 먼저 읽는다 - 사이에 바뀌면 다음 프레임에 다시 올린다
            const optional<float32> found = findProgramStart( pMesh );
            const float32           start = found.has_value() ? *found : appendProgram( *pMesh );
            _listProgram[slot]            = makeSlotHead( pMesh, start );
            bAnyNormalRebuild             = bAnyNormalRebuild || pMesh->isGPUNormalRebuild();
        }
        // 위치 구간은 레스트 구간과 자리가 같아 용량도 같다. 동적 메시가 없어도 머리만큼은 만들어 둔다 — 모프 컴퓨트가 늘 이 버퍼를 걸고, 빈 디스크립터를 읽으면 장치가 멈추는 백엔드가 있다.
        const uint32 positionElementCount = bAnyNormalRebuild ? getCapacity() : shaderslot::kDynamicPositionHeaderFloat4;
        const uint64 positionGeneration   = _dynamicPositionBuffer._generation;
        if ( _dynamicPositionBuffer.ensureCapacity( pDevice, GPUDeformPoolInternal::kElementStride, positionElementCount, kRHIStructuredReadUsage, true, false, nullptr ) == false )
            SW_LOG_ERROR_ID( "GPUDeformPool.FailedCreateDynamicPosition", "Failed to create the dynamic mesh position buffer (%# float4) - morph meshes are not deformed", positionElementCount );
        else if ( _dynamicPositionBuffer._generation != positionGeneration )
            _listSlotUploaded.clear(); // 새 버퍼는 비어 있다 — 지금 벌을 다시 올린다
    }

    uint32 GPUMorphRestPool::getSpanCount( const Mesh& mesh )
    {
        return mesh.getVertexCount() + ( mesh.isGPUNormalRebuild() ? shaderslot::kDynamicPositionHeaderFloat4 : 0u );
    }

    optional<float32> GPUMorphRestPool::findProgramStart( const Mesh* pMesh ) const
    {
        if ( pMesh == nullptr )
            return kNoProgram;
        if ( pMesh->isGPUNormalRebuild() == false )
        {
            const shared_ptr<const vector<float4>> program = pMesh->getGPUDeformProgram();
            if ( program != nullptr && program->empty() == false )
                return nullopt;
            return kNoProgram;
        }
        // 이웃 표는 위상만의 값이라 인덱스가 같은 동적 메시는 한 벌을 나눠 쓴다(같은 격자의 천 여러 벌).
        for ( const NeighborTable& table : _listNeighborTable )
        {
            if ( table._vertexCount == pMesh->getVertexCount() && table._listIndex == pMesh->getIndices() )
                return table._start;
        }
        return nullopt;
    }

    float32 GPUMorphRestPool::appendProgram( const Mesh& mesh )
    {
        const float32 start = static_cast<float32>( _listProgram.size() );
        if ( mesh.isGPUNormalRebuild() )
        {
            appendNeighborTable( mesh.getIndices(), mesh.getVertexCount(), _listProgram );
            _listNeighborTable.push_back( NeighborTable{ mesh.getIndices(), mesh.getVertexCount(), start } );
            return start;
        }
        const shared_ptr<const vector<float4>> program = mesh.getGPUDeformProgram();
        if ( program == nullptr || program->empty() )
            return kNoProgram; // 게임 스레드가 그 사이에 뗐다
        _listProgram.insert( _listProgram.end(), program->begin(), program->end() );
        return start;
    }

    float4 GPUMorphRestPool::makeSlotHead( const Mesh* pMesh, float32 programStart ) const
    {
        const uint32 base = pMesh != nullptr ? findBase( *pMesh ) : kInvalidPoolBase;
        if ( base == kInvalidPoolBase )
            return float4{ kNoProgram, 0.0f, 0.0f, 0.0f };
        // y = 이 메시 구간의 풀 안 시작 정점 - 컴퓨트의 정점 번호는 풀 전체 번호라, 메시별 표(정점 UV 등)를 읽는 프로그램이 메시 안 번호를 구하는 데 쓴다. 정확한 정수(2^24 미만)라 float 로 싣는다.
        const float32 baseVertex = static_cast<float32>( base );
        // z = 1 이면 "프로그램" 은 이웃 삼각형 표다 — 컴퓨트가 위치에서 노멀 · 탄젠트를 다시 구한다. 원천 위치는 위치 버퍼의 같은 구간(w)에 있다.
        return pMesh->isGPUNormalRebuild() ? float4{ programStart, baseVertex, 1.0f, baseVertex } : float4{ programStart, baseVertex, 0.0f, 0.0f };
    }

    void GPUMorphRestPool::appendNeighborTable( const vector<uint32>& listIndex, uint32 vertexCount, vector<float4>& inoutListElement )
    {
        const size_t   tableStart  = inoutListElement.size();
        const size_t   cornerCount = listIndex.size() - listIndex.size() % 3;
        vector<uint32> listCount( vertexCount, 0u );
        inoutListElement.resize( tableStart + vertexCount + cornerCount, float4{ 0.0f, 0.0f, 0.0f, 0.0f } );
        // 모서리마다 여러 번 읽고 쓰므로 포인터를 한 번만 뜬다(`[]` 의 레이스 검사가 비용의 대부분이 된다).
        const uint32* const pIndex = listIndex.data();
        uint32* const       pCount = listCount.data();
        float4* const       pTable = inoutListElement.data() + tableStart;
        for ( size_t corner = 0; corner < cornerCount; ++corner )
        {
            ++pCount[pIndex[corner]]; // 번호는 `Mesh::setGeometry` 가 정점 범위 안임을 확인했다
        }
        uint32 offset = vertexCount;
        for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
        {
            pTable[vertex]._x = static_cast<float32>( offset ); // 표 시작에서의 거리
            offset += pCount[vertex];
        }
        // 정점 칸의 y 를 채운 수로 쓰며 모서리를 넣는다 — 다 넣으면 그 정점의 삼각형 수다.
        for ( size_t triangle = 0; triangle < cornerCount; triangle += 3 )
        {
            for ( size_t corner = 0; corner < 3; ++corner )
            {
                float4&      head    = pTable[pIndex[triangle + corner]];
                const size_t element = static_cast<size_t>( head._x + head._y );
                // 자기를 첫 꼭짓점으로 돌린 나머지 둘(감김 그대로)
                pTable[element]._x = static_cast<float32>( pIndex[triangle + ( corner + 1 ) % 3] );
                pTable[element]._y = static_cast<float32>( pIndex[triangle + ( corner + 2 ) % 3] );
                head._y += 1.0f;
            }
        }
    }

    void GPUMorphRestPool::uploadDynamicRests( IRHIDevice& device, const vector<GPUDynamicMesh>& listDynamicMesh, RHIBusyRetry& uploadRetry )
    {
        if ( _restBuffer.isValid() == false )
            return;
        SW_PROFILE_SCOPE( "RT.Deform.uploadDynamicRests" );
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
                SW_ASSERT( elementCount <= pEntry->_arrCount[0] ); // `getSpanCount` 가 머리 몫을 더했다
                const uint32 first = GPUDeformPoolInternal::appendFillRegion( _listScratchPositionRegion, pEntry->_arrBase[0], elementCount, GPUDeformPoolInternal::kElementStride );
                _listScratchPositionFill.push_back( PositionFill{ &vertices, first } );
            }
            // 원천 위치만 든 벌은 레스트(UV · 칸 번호)가 첫 기하 그대로다. 정점이 온 벌은 UV · 색도 바뀌었을 수 있다.
            if ( vertices.hasSourcePositions() == false )
            {
                const uint32 vertexCount = static_cast<uint32>( vertices._listVertex.size() );
                SW_ASSERT( vertexCount <= pEntry->_arrCount[0] ); // `Mesh::setDynamicVertices` 가 수를 지킨다
                const uint32 restFirst = GPUDeformPoolInternal::appendFillRegion( _listScratchRegion, pEntry->_arrBase[0], vertexCount );
                queueRests( *dynamicMesh._pMesh, vertices._listVertex, vertexCount, slot, restFirst );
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
        _listMesh.clear();
        _listProgramSlot.clear();
        _listSlotUploaded.clear();
        _freeSlot.clear();
        _spans.clear();
    }

    uint32 GPUSkinInstanceTable::getPaletteElementCount() const
    {
        return _boneCount * shaderslot::kSkinFloat4PerBone + getFrameElementCount();
    }

    void GPUSkinInstanceTable::uploadPalettes( const RHIUploadPhase& phase, const vector<GPUSkinPalette>& listPalette, const vector<float4>* pListRow,
                                               const vector<float32>* pListMorphWeight )
    {
        const bool bNothingToUpload = _boneCount == 0 || _poseBuffer.isValid() == false;
        if ( bNothingToUpload )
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
        const RHIBufferFillDelegate fillPose = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [this, &listPalette, pListRow, pListMorphWeight]( void* pDestination )
        {
            SW_PROFILE_SCOPE( "RT.Deform.uploadSkinPalettes.gather" );
            float4* const            pPose         = static_cast<float4*>( pDestination );
            const Mesh* const* const pSkinMesh     = _listMesh.data();
            const uint32* const      pSkinSlot     = _listSlot.data();
            const uint32* const      pPaletteIndex = _listScratchPaletteIndex.data();
            // 읽기: 인스턴스 메시 · 칸 · 팔레트 항목. 쓰기: 포즈 버퍼의 그 인스턴스 본 행 · 프레임 값(인스턴스끼리 겹치지 않는다).
            EngineThreadAccess::parallelFor( span<GPUSkinInstanceRow>( _listRow ), ParallelSchedule::byCost(), [&, pPose, pSkinMesh, pSkinSlot, pPaletteIndex]( uint32 skinIndex, GPUSkinInstanceRow& row )
            {
                const uint32          found  = pPaletteIndex[pSkinSlot[skinIndex]];
                const GPUSkinPalette* pFound = ( found != kInvalidPoolBase ) ? &listPalette[found] : nullptr;
                row.writePose( pPose, pSkinMesh[skinIndex]->getSkinBinding()._listInverseBind, pFound, pListRow, pListMorphWeight );
            } );
            float32* const pFrameValue     = reinterpret_cast<float32*>( pPose + static_cast<size_t>( _boneCount ) * shaderslot::kSkinFloat4PerBone );
            const size_t   frameFloatCount = static_cast<size_t>( getFrameElementCount() ) * 4u;
            for ( size_t valueIndex = _frameValueCount; valueIndex < frameFloatCount; ++valueIndex )
            {
                pFrameValue[valueIndex] = 0.0f;
            }
        } );
        // 프레임마다 통째로 올리므로 다시 낼 표시는 필요 없다. 못 올린 프레임은 지난 포즈로 스키닝한다.
        SW_PROFILE_SCOPE( "RT.Deform.uploadSkinPalettes.upload" );
        if ( _poseBuffer.fill( phase, getPaletteElementCount() * static_cast<uint32>( sizeof( float4 ) ), fillPose ) != RHISubmitResult::Accepted )
            SW_LOG_WARNING_ONCE_ID( "GPUDeformPool.PaletteUploadFailed", "Skin palette upload failed - skinned meshes use the previous frame's bones this frame" );
    }

    void GPUSkinInstanceTable::releaseBuffers( IRHIDevice* pDevice )
    {
        _rowBuffer.release( pDevice );
        _poseBuffer.release( pDevice );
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
        _listDrawnSlotResult.clear();
        _vertexCount    = 0;
        _halfCapacity   = 0;
        _vertexBase     = 0;
        _bResultMoved   = SW_TRUE;
        _bLayoutRebuilt = SW_FALSE;
        _bPreviousMoved = SW_FALSE;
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

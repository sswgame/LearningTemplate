#include "pch.h"

#include "Engine/Renderer/Scene/GPUMeshMorphPool.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/IndexFreeList.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"
#include "Engine/Graphics/RHI/RHIUploadPhase.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw
{
    namespace
    {
        struct GPUMeshMorphPoolInternal
        {
            static constexpr RHIBufferUsage kReadUsage  = RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource;
            static constexpr RHIBufferUsage kWriteUsage = RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource | RHIBufferUsage::UnorderedAccess;
            /// @brief 버퍼 원소는 float4 / uint4 다. 셰이더 선언과 stride 가 같아야 DX11 이 SRV 를 받는다.
            static constexpr uint32 kElementStride = static_cast<uint32>( sizeof( float4 ) );

            /** @brief 정점의 위치 · 노멀 · 탄젠트를 float4 셋으로 담습니다(레스트). */
            static GPUMorphVertex makeRestVertex( const MeshVertex& vertex )
            {
                GPUMorphVertex restVertex{};
                restVertex._position = float4{ vertex._arrPosition[0], vertex._arrPosition[1], vertex._arrPosition[2], 1.0f };
                // 레스트 노멀도 함께 올린다. 컴퓨트가 변형된 노멀을 만들려면 원래 노멀이 있어야 한다.
                restVertex._normal = float4{ vertex._arrNormal[0], vertex._arrNormal[1], vertex._arrNormal[2], 0.0f };
                // 탄젠트도 — 컴퓨트가 노멀과 같은 행렬로 돌린다. w(바이탄젠트 부호)는 변형으로 바뀌지 않는다.
                restVertex._tangent = float4{ vertex._arrTangent[0], vertex._arrTangent[1], vertex._arrTangent[2], vertex._arrTangent[3] };
                return restVertex;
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
                if ( slot.ensureCapacity( pDevice, kElementStride, elementCount, kReadUsage, true, false, pData ) == false )
                {
                    SW_LOG_ERROR_ID( "GPUMeshMorphPool.CouldNotCreateMesh", "Could not create a mesh deform buffer (%# float4) - the meshes that need it are not drawn", elementCount );
                    return RHISubmitResult::Rejected;
                }
                return slot.upload( phase, pData, elementCount * kElementStride );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool GPUMeshMorphPool::isDispatchable() const
    {
        return getMorphVertexCount() > 0 && _rest._srv != kInvalidDescriptorIndex && _morph._uav != kInvalidDescriptorIndex;
    }

    uint32 GPUMeshMorphPool::getBaseOf( const Mesh* pMesh ) const
    {
        // 결과 구간은 디스패치가 채울 때만 내준다. 버퍼를 못 만들어 디스패치되지 않는 구간을 내주면 정점 셰이더가 비어 있는 결과를 읽는다 —
        // kInvalidBase 를 받은 배치는 그리지 않는다(GPUMeshBatchBinding::_bDeformRefused). 레스트 포즈로 대신 그리지 않는다.
        if ( pMesh == nullptr )
            return kInvalidBase;
        const auto morphIt = _mapMorphEntry.find( pMesh->getContentID() );
        if ( morphIt != _mapMorphEntry.end() && morphIt->second._base != kInvalidBase )
            return isDispatchable() ? morphIt->second._base : kInvalidBase;
        return kInvalidBase;
    }

    uint32 GPUMeshMorphPool::getSkinResultStartOf( uint32 skinSlot ) const
    {
        const bool bResult = skinSlot < _listSkinResultOffset.size() && isSkinDispatchable() && _listSkinResultOffset[skinSlot]._resultStart != kInvalidBase;
        return bResult ? _listSkinResultOffset[skinSlot]._resultStart + getSkinCurrentShift() : kInvalidBase;
    }

    void GPUMeshMorphPool::advanceSkinHistory()
    {
        // 바꾸기 전 이번 벌이 다음 프레임의 지난 벌이다 — 배치가 그대로이고 그 벌에 디스패치했을 때만 지난 위치로 믿는다.
        _bSkinHistoryValid           = ( _bSkinLayoutChanged == SW_FALSE && _bSkinDispatchedSinceAdvance != SW_FALSE ) ? SW_TRUE : SW_FALSE;
        _skinParity                  = 1u - _skinParity;
        _bSkinLayoutChanged          = SW_FALSE;
        _bSkinDispatchedSinceAdvance = SW_FALSE;
    }

    bool GPUMeshMorphPool::isSkinDispatchable() const
    {
        return getSkinVertexCount() > 0 && _skinBoneCount > 0 && _morph._uav != kInvalidDescriptorIndex && _skinRest._srv != kInvalidDescriptorIndex &&
               _skinWeight._srv != kInvalidDescriptorIndex && _skinInstance._srv != kInvalidDescriptorIndex && _skinPalette._srv != kInvalidDescriptorIndex;
    }

    void GPUMeshMorphPool::update( const RHIUploadPhase& phase, const vector<Mesh*>& listMesh, uint32 maxVertexCount )
    {
        update( phase, listMesh, vector<Mesh*>{}, vector<AnimationSkinSlotKey>{}, vector<uint32>{}, maxVertexCount );
    }

    bool GPUMeshMorphPool::isSameList( const vector<Mesh*>& listMesh, const vector<IdentityToken>& listBuiltContentID )
    {
        // 주소가 아니라 내용 토큰을 본다 — 지워진 자리의 새 메시 · 정점을 바꾼 메시는 토큰이 다르다(토큰은 살아 있는 메시 하나의 것이다).
        if ( listBuiltContentID.size() != listMesh.size() )
            return false;
        for ( size_t index = 0; index < listMesh.size(); ++index )
        {
            const Mesh* pMesh = listMesh[index];
            if ( pMesh == nullptr || listBuiltContentID[index] != pMesh->getContentID() )
                return false;
        }
        return true;
    }

    void GPUMeshMorphPool::rebuildSkinSources( IRHIDevice* pDevice, const vector<Mesh*>& listSkinMesh )
    {
        // 원본 = 스킨 데이터 번호. 같은 메시를 그리는 칸들은 구간 한 벌을 나눠 쓴다(`_refCount` 가 나눠 쓰는 수).
        for ( auto& [dataID, source] : _mapSkinSource )
        {
            source._refCount = 0;
        }
        _listScratchSkinAdded.clear();
        for ( Mesh* pMesh : listSkinMesh )
        {
            const bool bSkipSkinMesh = pMesh == nullptr || pMesh->hasSkin() == false || pMesh->getVertexCount() == 0;
            if ( bSkipSkinMesh )
                continue;
            const IdentityToken& dataID = pMesh->getSkinDataID();
            const auto           it     = _mapSkinSource.find( dataID );
            if ( it != _mapSkinSource.end() )
            {
                it->second._pMesh      = pMesh;
                it->second._seenUpdate = _updateCount;
                ++it->second._refCount;
                continue;
            }
            SkinSource source{};
            source._pMesh      = pMesh;
            source._seenUpdate = _updateCount;
            source._refCount   = 1;
            _mapSkinSource.emplace( dataID, source );
            _listScratchSkinAdded.push_back( dataID );
        }

        // 이번 목록에 없는 원본은 구간을 미뤄 돌려준다(앞 프레임들이 아직 읽는 중일 수 있다 — 이번 `update` 의 펜스 값이 끝나야 다시 나간다). 포인터는 따라가지 않는다.
        const uint64 retireFenceValue = _gpuFence.getLastSignalValue();
        _listScratchSkinRemoved.clear();
        for ( const auto& [dataID, source] : _mapSkinSource )
        {
            if ( source._seenUpdate != _updateCount )
                _listScratchSkinRemoved.push_back( dataID );
        }
        for ( const IdentityToken& dataID : _listScratchSkinRemoved )
        {
            const SkinSource& source = _mapSkinSource.find( dataID )->second;
            if ( source._restBase != kInvalidBase )
            {
                _skinRestAllocator.freeDeferred( source._restBase, source._restCount, retireFenceValue );
                _skinWeightAllocator.freeDeferred( source._weightBase, source._restCount, retireFenceValue );
                if ( source._deltaCount > 0 )
                    _skinRestAllocator.freeDeferred( source._deltaBase, source._deltaCount, retireFenceValue );
            }
            _mapSkinSource.erase( dataID );
        }

        const bool bBuffersReady = _skinRest.isValid() && _skinWeight.isValid();
        if ( _mapSkinSource.empty() )
        {
            _skinRest.release( pDevice );
            _skinWeight.release( pDevice );
            _skinRestAllocator.reset( 0 );
            _skinWeightAllocator.reset( 0 );
            _skinSourceVertexCount = 0;
            return;
        }
        if ( _listScratchSkinAdded.empty() && _listScratchSkinRemoved.empty() && bBuffersReady )
            return;

        // 구간 갱신 구간이다. 이 시간이 이 풀의 스킨 원본 갱신 비용이다(집합이 바뀐 프레임에만 찍힌다).
        SW_PROFILE_SCOPE( "RT.Deform.rebuildSkinSources" );
        // 예산 때문에 못 들어간 원본은 집합이 바뀐 프레임에만 다시 시도한다.
        for ( const auto& [dataID, source] : _mapSkinSource )
        {
            if ( source._restBase == kInvalidBase && source._restCount != 0 )
                _listScratchSkinAdded.push_back( dataID );
        }
        bool bPlaced = bBuffersReady;
        _listScratchSkinRest.clear();
        _listScratchSkinWeight.clear();
        _listScratchSkinRestRegion.clear();
        _listScratchSkinWeightRegion.clear();
        for ( size_t index = 0; index < _listScratchSkinAdded.size() && bPlaced; ++index )
        {
            SkinSource& source = _mapSkinSource.find( _listScratchSkinAdded[index] )->second;
            if ( source._restBase != kInvalidBase )
                continue; // 새로 들어온 원본이 재시도 목록에 또 있다
            bPlaced = allocateSkinSource( source );
            if ( bPlaced )
                appendSkinSourceData( source );
        }
        if ( bPlaced )
            flushSkinSourceUpload( pDevice );
        else
            repackSkinSources( pDevice );

        _skinSourceVertexCount = 0;
        for ( const auto& [dataID, source] : _mapSkinSource )
        {
            if ( source._restBase != kInvalidBase )
                _skinSourceVertexCount += source._restCount;
        }
    }

    bool GPUMeshMorphPool::allocateSkinSource( SkinSource& inoutSource )
    {
        const Mesh&  mesh       = *inoutSource._pMesh;
        const uint32 restCount  = mesh.getDrawVertexCount();
        uint32       deltaCount = 0;
        for ( const MeshMorphTarget& target : mesh.getMorphTargets() )
        {
            deltaCount += static_cast<uint32>( target._listDelta.size() );
        }
        inoutSource._restCount  = restCount;
        inoutSource._deltaCount = deltaCount;
        const uint32 restBase   = _skinRestAllocator.allocate( restCount );
        const uint32 deltaBase  = ( restBase != SpanAllocator::kInvalidOffset && deltaCount > 0 ) ? _skinRestAllocator.allocate( deltaCount ) : 0u;
        const uint32 weightBase = ( restBase != SpanAllocator::kInvalidOffset ) ? _skinWeightAllocator.allocate( restCount ) : SpanAllocator::kInvalidOffset;
        if ( restBase == SpanAllocator::kInvalidOffset || deltaBase == SpanAllocator::kInvalidOffset || weightBase == SpanAllocator::kInvalidOffset )
        {
            // 일부만 받았을 수 있다 — 호출자가 새 버퍼로 다시 채워 구간 전체를 새로 준다(그 전에 이 기록을 읽지 않는다).
            inoutSource._restBase = kInvalidBase;
            return false;
        }
        inoutSource._restBase   = restBase;
        inoutSource._deltaBase  = deltaBase;
        inoutSource._weightBase = weightBase;
        return true;
    }

    void GPUMeshMorphPool::appendSkinSourceData( const SkinSource& source )
    {
        const Mesh& mesh = *source._pMesh;
        // 구간은 그 버퍼의 원소 보폭으로 잰다 — 레스트 · 차이는 모프 정점, 가중치는 정점마다 float4 `kSkinFloat4PerVertex` 개(버퍼 크기 `repackSkinSources` · 셰이더 mesh_skin.hlsl 와 같은 상수).
        constexpr uint32 kStride       = static_cast<uint32>( sizeof( GPUMorphVertex ) );
        constexpr uint32 kWeightStride = shaderslot::kSkinFloat4PerVertex * static_cast<uint32>( sizeof( float4 ) );
        static_assert( shaderslot::kSkinFloat4PerVertex == 3, "아래 가중치 쓰기는 정점마다 float4 셋(가중치 · 본 번호 · 차이 구간)을 쓴다 — 상수를 바꾸면 쓰기도 함께 바꾼다" );
        // 레스트 구간: LOD 0 뒤에 낮은 상세 단계 정점이 이어진다(그릴 정점 흐름과 같은 순서라 단계의 범위가 그대로 변형 결과의 범위다).
        RHIBufferCopyRegion restRegion{};
        restRegion._srcOffset = static_cast<uint32>( _listScratchSkinRest.size() ) * kStride;
        restRegion._dstOffset = source._restBase * kStride;
        restRegion._sizeBytes = source._restCount * kStride;
        _listScratchSkinRestRegion.push_back( restRegion );
        for ( const MeshVertex& vertex : mesh.getCPUView().getVertices() )
        {
            _listScratchSkinRest.push_back( GPUMeshMorphPoolInternal::makeRestVertex( vertex ) );
        }
        for ( const MeshVertex& vertex : mesh.getCPUView().getLODVertices() )
        {
            _listScratchSkinRest.push_back( GPUMeshMorphPoolInternal::makeRestVertex( vertex ) );
        }

        // 모프 차이를 정점별로 모은다 — 컴퓨트는 정점 하나의 차이 구간(시작 · 수)을 돌며 (위치 · 노멀 차이, 타깃 번호)를 가중치만큼 더한다.
        // 시작 번호는 이 원본의 차이 구간 시작에 대한 상대 번호다(다른 원본이 들고 나도 바뀌지 않는다).
        const uint32                   vertexCount = mesh.getVertexCount();
        vector<vector<uint32>>         listVertexTarget( vertexCount );
        vector<vector<uint32>>         listVertexDelta( vertexCount );
        const vector<MeshMorphTarget>& listTarget = mesh.getMorphTargets();
        for ( uint32 targetIndex = 0; targetIndex < static_cast<uint32>( listTarget.size() ); ++targetIndex )
        {
            for ( uint32 deltaIndex = 0; deltaIndex < static_cast<uint32>( listTarget[targetIndex]._listDelta.size() ); ++deltaIndex )
            {
                const uint32 vertexIndex = listTarget[targetIndex]._listDelta[deltaIndex]._vertexIndex;
                listVertexTarget[vertexIndex].push_back( targetIndex );
                listVertexDelta[vertexIndex].push_back( deltaIndex );
            }
        }
        vector<uint32> listVertexDeltaStart;
        vector<uint32> listVertexDeltaCount;
        uint32         deltaWritten = 0;
        if ( source._deltaCount > 0 )
        {
            RHIBufferCopyRegion deltaRegion{};
            deltaRegion._srcOffset = static_cast<uint32>( _listScratchSkinRest.size() ) * kStride;
            deltaRegion._dstOffset = source._deltaBase * kStride;
            deltaRegion._sizeBytes = source._deltaCount * kStride;
            _listScratchSkinRestRegion.push_back( deltaRegion );
        }
        for ( uint32 vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex )
        {
            listVertexDeltaStart.push_back( deltaWritten );
            listVertexDeltaCount.push_back( static_cast<uint32>( listVertexTarget[vertexIndex].size() ) );
            for ( size_t entry = 0; entry < listVertexTarget[vertexIndex].size(); ++entry )
            {
                const uint32          targetIndex = listVertexTarget[vertexIndex][entry];
                const MeshMorphDelta& delta       = listTarget[targetIndex]._listDelta[listVertexDelta[vertexIndex][entry]];
                // 차이의 탄젠트 칸은 비어 있다(탄젠트 차이는 없다).
                GPUMorphVertex packed{};
                packed._position = float4{ delta._position._x, delta._position._y, delta._position._z, static_cast<float32>( targetIndex ) };
                packed._normal   = float4{ delta._normal._x, delta._normal._y, delta._normal._z, 0.0f };
                _listScratchSkinRest.push_back( packed );
                ++deltaWritten;
            }
        }

        // 가중치 구간 — 본 번호는 원본 스켈레톤의 번호 그대로다(팔레트 시작은 인스턴스 표가 더한다).
        RHIBufferCopyRegion weightRegion{};
        weightRegion._srcOffset = static_cast<uint32>( _listScratchSkinWeight.size() * sizeof( float4 ) );
        weightRegion._dstOffset = source._weightBase * kWeightStride;
        weightRegion._sizeBytes = source._restCount * kWeightStride;
        _listScratchSkinWeightRegion.push_back( weightRegion );
        const vector<MeshSkinVertex>& listSkin = mesh.getSkinVertices();
        for ( uint32 vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex )
        {
            const MeshSkinVertex& skin = listSkin[vertexIndex];
            _listScratchSkinWeight.push_back( float4{ skin._arrWeight[0], skin._arrWeight[1], skin._arrWeight[2], skin._arrWeight[3] } );
            _listScratchSkinWeight.push_back( float4{ static_cast<float32>( skin._arrJoint[0] ), static_cast<float32>( skin._arrJoint[1] ), static_cast<float32>( skin._arrJoint[2] ),
                                                      static_cast<float32>( skin._arrJoint[3] ) } );
            _listScratchSkinWeight.push_back( float4{ static_cast<float32>( listVertexDeltaStart[vertexIndex] ), static_cast<float32>( listVertexDeltaCount[vertexIndex] ), 0.0f, 0.0f } );
        }
        // 낮은 단계의 스킨 — 모프와 LOD 는 같이 둘 수 없어(`Mesh::setLODs`) 차이 구간이 없다(시작 0 · 수 0).
        for ( const MeshSkinVertex& skin : mesh.getLODSkinVertices() )
        {
            _listScratchSkinWeight.push_back( float4{ skin._arrWeight[0], skin._arrWeight[1], skin._arrWeight[2], skin._arrWeight[3] } );
            _listScratchSkinWeight.push_back( float4{ static_cast<float32>( skin._arrJoint[0] ), static_cast<float32>( skin._arrJoint[1] ), static_cast<float32>( skin._arrJoint[2] ),
                                                      static_cast<float32>( skin._arrJoint[3] ) } );
            _listScratchSkinWeight.push_back( float4{ 0.0f, 0.0f, 0.0f, 0.0f } );
        }
    }

    void GPUMeshMorphPool::flushSkinSourceUpload( IRHIDevice* pDevice )
    {
        if ( _listScratchSkinRestRegion.empty() )
            return;
        IRHIResourceFactory* pFactory = pDevice->getResourceFactory();
        recordUploadResult( pFactory->updateBufferRegions( _skinRest._buffer, _listScratchSkinRest.data(), _listScratchSkinRestRegion.data(),
                                                           static_cast<uint32>( _listScratchSkinRestRegion.size() ) ) );
        recordUploadResult( pFactory->updateBufferRegions( _skinWeight._buffer, _listScratchSkinWeight.data(), _listScratchSkinWeightRegion.data(),
                                                           static_cast<uint32>( _listScratchSkinWeightRegion.size() ) ) );
    }

    void GPUMeshMorphPool::recordUploadResult( RHISubmitResult result )
    {
        if ( result == RHISubmitResult::Busy )
            _bUploadRetry = SW_TRUE;
    }

    void GPUMeshMorphPool::repackSkinSources( IRHIDevice* pDevice )
    {
        // 새 버퍼는 아무 프레임도 읽지 않는다 — 대기 중인 반납까지 버리고 살아 있는 원본을 앞에서부터 잇는다.
        uint32 liveRest   = 0;
        uint32 liveWeight = 0;
        for ( const auto& [dataID, source] : _mapSkinSource )
        {
            const Mesh& mesh = *source._pMesh;
            liveWeight += mesh.getDrawVertexCount();
            liveRest += mesh.getDrawVertexCount();
            for ( const MeshMorphTarget& target : mesh.getMorphTargets() )
            {
                liveRest += static_cast<uint32>( target._listDelta.size() );
            }
        }
        const auto grownCapacity = []( uint32 live )
        {
            const uint32 capacity = MathUtil::max( live + live / 2u, kMinSkinSourceElements );
            return MathUtil::min( capacity, kMaxSkinSourceElements );
        };
        const uint32 restCapacity   = grownCapacity( liveRest );
        const uint32 weightCapacity = grownCapacity( liveWeight );
        _skinRestAllocator.reset( restCapacity );
        _skinWeightAllocator.reset( weightCapacity );

        _skinRest.release( pDevice );
        _skinWeight.release( pDevice );
        const bool bCreated = _skinRest.ensureCapacity( pDevice, GPUMeshMorphPoolInternal::kElementStride, restCapacity * shaderslot::kMorphFloat4PerVertex,
                                                        GPUMeshMorphPoolInternal::kReadUsage, true, false, nullptr ) &&
                              _skinWeight.ensureCapacity( pDevice, GPUMeshMorphPoolInternal::kElementStride, weightCapacity * shaderslot::kSkinFloat4PerVertex,
                                                          GPUMeshMorphPoolInternal::kReadUsage, true, false, nullptr );
        if ( bCreated == false )
        {
            // 못 만들면 오류다 — 그 버퍼를 읽는 구간은 디스패치되지 않고(isSkinDispatchable) 스킨 메시들은 그리지 않는다(getBaseOf).
            SW_LOG_ERROR_ID( "GPUMeshMorphPool.CouldNotCreateSkin", "Could not create the skin source buffers (%# / %# elements) - skinned meshes are not drawn", restCapacity, weightCapacity );
            _skinRest.release( pDevice );
            _skinWeight.release( pDevice );
            for ( auto& [dataID, source] : _mapSkinSource )
            {
                source._restBase = kInvalidBase;
            }
            return;
        }

        _listScratchSkinRest.clear();
        _listScratchSkinWeight.clear();
        _listScratchSkinRestRegion.clear();
        _listScratchSkinWeightRegion.clear();
        bool bWarnedFull = false;
        for ( auto& [dataID, source] : _mapSkinSource )
        {
            if ( allocateSkinSource( source ) == false )
            {
                // 상한 초과는 오류다 — 이 원본은 풀에 없고(그 인스턴스는 getBaseOf = kInvalidBase) 그 배치는 그리지 않는다(바인드 포즈로 대신 그리지 않는다).
                if ( bWarnedFull == false )
                    SW_LOG_ERROR_ID( "GPUMeshMorphPool.SkinSourceBufferLimit", "Skin source buffer limit exceeded (%# elements) - the remaining skinned meshes are not drawn", kMaxSkinSourceElements );
                bWarnedFull = true;
                continue;
            }
            appendSkinSourceData( source );
        }
        flushSkinSourceUpload( pDevice );
    }

    void GPUMeshMorphPool::update( const RHIUploadPhase& phase, const vector<Mesh*>& listMorphMesh, const vector<Mesh*>& listSkinMesh, const vector<AnimationSkinSlotKey>& listSkinSlot,
                                   const vector<uint32>& listSkinLOD, uint32 maxVertexCount )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        _maxVertexCount           = maxVertexCount;

        // 돌려받은 구간의 키는 이번 호출이 낸 펜스 값이고, GPU 가 끝냈다고 알린 값까지만 다시 나간다(GPUMeshVertexPool::update 와 같은 규칙).
        ++_updateCount;
        (void)_gpuFence.signal( *pDevice ); // 이번 호출의 반납 키 — `getLastSignalValue` 로 읽는다
        const uint64 completedFenceValue = _gpuFence.getCompletedValue();
        _morphAllocator.retireDeferred( completedFenceValue );
        _skinRestAllocator.retireDeferred( completedFenceValue );
        _skinWeightAllocator.retireDeferred( completedFenceValue );

        // 지난 update 의 갱신이 `Busy` 였다. 모프는 처음부터 다시 꾸리고, 스킨 원본은 버퍼를 놓아 다시 꾸리게 하고, 인스턴스 표는 집합 비교를 지워 다시 짓는다.
        const bool bRepack = _bUploadRetry != SW_FALSE;
        _bUploadRetry      = SW_FALSE;
        if ( bRepack )
        {
            _skinRest.release( pDevice );
            _skinWeight.release( pDevice );
            _listBuiltSkinContentID.clear();
        }

        // 모프 구간은 바뀐 메시만 올린다. 레스트 포즈 · 스킨 가중치는 변하지 않으므로 한 번만 올린다 — 매 프레임 올리면 이 클래스가 없애려던
        // 바로 그 비용(정점 재업로드)을 다시 치르게 된다.
        const bool bMorphChanged = updateMorphMeshes( phase, listMorphMesh, bRepack );
        const bool bSameSkin     = isSameList( listSkinMesh, _listBuiltSkinContentID ) && listSkinSlot == _listBuiltSkinSlot && listSkinLOD == _listBuiltSkinLOD;
        if ( bMorphChanged == false && bSameSkin )
            return;

        _listBuiltSkinSlot  = listSkinSlot;
        _listBuiltSkinLOD   = listSkinLOD;
        _bSkinLayoutChanged = SW_TRUE; // 결과 자리나 칸의 주인(세대)이 바뀐다 — 지난 벌은 이 배치의 지난 프레임이 아니다
        _listBuiltSkinContentID.clear();
        for ( const Mesh* pMesh : listSkinMesh )
        {
            _listBuiltSkinContentID.push_back( pMesh != nullptr ? pMesh->getContentID() : IdentityToken{} );
        }

        // 스킨 구간은 모프 용량 뒤에서 시작한다 — 모프 메시가 들고 나도 용량이 그대로면 스킨 인스턴스의 시작이 그대로다.
        _skinVertexBase = _morphAllocator.getCapacity();

        rebuildSkinInstanceRows( pDevice, listSkinMesh, listSkinSlot, listSkinLOD );

        if ( _vertexCount == 0 )
        {
            _morph.release( pDevice );
            _skinInstance.release( pDevice );
            _skinPalette.release( pDevice );
            _skinResultOffsets.release( pDevice );
            return;
        }

        ensureDeformBuffers( phase );
    }

    void GPUMeshMorphPool::rebuildSkinInstanceRows( IRHIDevice* pDevice, const vector<Mesh*>& listSkinMesh, const vector<AnimationSkinSlotKey>& listSkinSlot,
                                                    const vector<uint32>& listSkinLOD )
    {
        // 스킨 원본(바뀐 때만 올린다)과 인스턴스 — 인스턴스는 칸마다 하나이고 결과 구간 · 원본 구간 · 팔레트 시작을 표에 한 줄씩 갖는다.
        rebuildSkinSources( pDevice, listSkinMesh );
        _listSkinResultOffset.clear();
        _listSkinMesh.clear();
        _listSkinSlot.clear();
        _listSkinRow.clear();
        _skinBoneCount            = 0;
        _skinFrameValueCount      = 0;
        uint32 resultOffset       = 0;
        uint32 droppedCount       = 0;
        uint64 droppedVertexCount = 0;
        for ( size_t skinIndex = 0; skinIndex < listSkinMesh.size(); ++skinIndex )
        {
            Mesh* const  pMesh     = listSkinMesh[skinIndex];
            const uint32 skinSlot  = listSkinSlot[skinIndex]._slot;
            const auto   morphIt   = ( pMesh != nullptr ) ? _mapMorphEntry.find( pMesh->getContentID() ) : _mapMorphEntry.end();
            const bool   bInMorph  = morphIt != _mapMorphEntry.end() && morphIt->second._base != kInvalidBase;
            const bool   bSeenSlot = skinSlot < _listSkinResultOffset.size() && _listSkinResultOffset[skinSlot]._resultStart != kInvalidBase;
            const bool   bSkipMesh = pMesh == nullptr || pMesh->hasSkin() == false || pMesh->getVertexCount() == 0 || bInMorph || bSeenSlot || skinSlot == kInvalidBase;
            if ( bSkipMesh )
                continue;
            const auto sourceIt = _mapSkinSource.find( pMesh->getSkinDataID() );
            if ( sourceIt == _mapSkinSource.end() || sourceIt->second._restBase == kInvalidBase )
                continue; // 원본이 상한을 넘어 풀에 못 들어갔다(오류는 갱신에서 남겼다)
            // 칸이 그리는 단계 하나만 변형한다 — LOD 0 은 [0, 정점 수), 낮은 단계 k 는 그 단계의 정점 흐름 범위, 무효(군중 묶음)는 모든 단계다.
            const uint32           lodIndex   = listSkinLOD[skinIndex];
            const vector<MeshLOD>& listLOD    = pMesh->getLODs();
            const bool             bAllLevels = lodIndex == kInvalidBase;
            const MeshLOD*         pLower     = ( bAllLevels == false && lodIndex > 0 && listLOD.empty() == false ) ? &listLOD[MathUtil::min( static_cast<size_t>( lodIndex ), listLOD.size() ) - 1] : nullptr;
            const uint32           first      = pLower != nullptr ? pLower->_firstVertex : 0u;
            const uint32           count      = pLower != nullptr ? pLower->_vertexCount : ( bAllLevels ? pMesh->getDrawVertexCount() : pMesh->getVertexCount() );
            if ( _skinVertexBase + resultOffset + count > _maxVertexCount )
            {
                // 상한 초과는 오류다. 이 메시는 풀에 없고(getBaseOf = kInvalidBase) 그 배치는 그리지 않는다(바인드 포즈로 대신 그리지 않는다). 오류는 아래에서 모아 한 줄로 남긴다.
                ++droppedCount;
                droppedVertexCount += count;
                continue;
            }
            GPUSkinInstanceRow row{};
            row._resultOffset     = resultOffset;
            row._sourceBase       = sourceIt->second._weightBase + first;
            row._restBase         = sourceIt->second._restBase + first;
            row._deltaBase        = sourceIt->second._deltaBase;
            row._vertexCount      = count;
            row._paletteBase      = _skinBoneCount;
            row._morphTargetCount = pLower != nullptr ? 0u : pMesh->getMorphTargetCount(); // 낮은 단계 정점은 모프 차이가 없다(`Mesh::setLODs`)
            row._frameValueBase   = _skinFrameValueCount;                                  // 팔레트 뒤 구간 기준 — 팔레트 본 수가 정해진 뒤 아래에서 절대 위치로 옮긴다
            if ( skinSlot >= _listSkinResultOffset.size() )
                _listSkinResultOffset.resize( static_cast<size_t>( skinSlot ) + 1u, GPUSkinResultOffset{} );
            // 정점 셰이더는 정점 흐름 번호(낮은 단계면 그 단계 첫 정점부터)에서 첫 정점을 빼고 결과 시작에 더한다.
            _listSkinResultOffset[skinSlot] = GPUSkinResultOffset{ _skinVertexBase + resultOffset, first };
            _listSkinMesh.push_back( pMesh );
            _listSkinSlot.push_back( skinSlot );
            _listSkinRow.push_back( row );
            _skinBoneCount += pMesh->getSkinBoneCount();
            _skinFrameValueCount += shaderslot::kSkinFrameHeaderFloats + row._morphTargetCount;
            resultOffset += count;
        }
        // 배치가 바뀐 재구성마다 한 줄이다. 몇 명이 빠졌고 얼마나 모자란지가 있어야 LOD 표 · 인원을 맞출 수 있다(메시마다 찍으면 같은 줄이 수백 번 나온다).
        if ( droppedCount > 0 )
            SW_LOG_ERROR_ID( "GPUMeshMorphPool.MeshDeformPoolLimit", "Mesh deform pool limit exceeded (%# vertices, %# in use) - %# skinned meshes needing %# more vertices are not drawn", _maxVertexCount,
                             _skinVertexBase + resultOffset, droppedCount, droppedVertexCount );
        // 프레임 값(스키닝 방식 + 모프 가중치)은 팔레트 버퍼의 본 행 뒤에 float4 로 싣는다 — 셰이더는 그 버퍼를 float 배열로 본다(float4 셋 × 본 수 = float 열둘 × 본 수).
        for ( GPUSkinInstanceRow& row : _listSkinRow )
        {
            row._frameValueBase += _skinBoneCount * shaderslot::kSkinFloat4PerBone * 4u;
        }
        _vertexCount = _skinVertexBase + resultOffset;
    }

    GPUDeformResult GPUDeformResult::fromVertex( const MeshVertex& vertex )
    {
        GPUDeformResult result{};
        result._arrPosition[0] = vertex._arrPosition[0];
        result._arrPosition[1] = vertex._arrPosition[1];
        result._arrPosition[2] = vertex._arrPosition[2];
        result._normal         = OctahedralNormal::fromNormal( float3{ vertex._arrNormal[0], vertex._arrNormal[1], vertex._arrNormal[2] } );
        result._tangent        = OctahedralNormal::fromNormal( float3{ vertex._arrTangent[0], vertex._arrTangent[1], vertex._arrTangent[2] } );
        return result;
    }

    void GPUMeshMorphPool::ensureDeformBuffers( const RHIUploadPhase& phase )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // 결과는 컴퓨트가 채우므로 초기값이 필요 없어 구간이 바뀌어도 올릴 것이 없다(용량만 맞춘다). 스킨 구간은 두 벌이다(지난 프레임 결과, 머리말 참고).
        const bool bMorphBuffer = _morph.ensureCapacity( pDevice, static_cast<uint32>( sizeof( uint32 ) ), getResultVertexCapacity() * shaderslot::kMorphResultWordsPerVertex,
                                                         GPUMeshMorphPoolInternal::kWriteUsage, true, true, nullptr );
        recordUploadResult( GPUMeshMorphPoolInternal::uploadAll( phase, _skinInstance, _listSkinRow.data(), static_cast<uint32>( _listSkinRow.size() ) * shaderslot::kSkinUint4PerInstance ) );
        // 칸 표 — 원소가 uint2 라 셰이더 선언(StructuredBuffer<uint2>)과 같은 stride 로 만든다. 못 만들면 표가 걸리지 않아 스킨 메시는 그리지 않는다(셰이더가 NaN 위치로 버린다).
        const uint32 skinResultOffsetCount = static_cast<uint32>( _listSkinResultOffset.size() );
        if ( skinResultOffsetCount == 0 )
            _skinResultOffsets.release( pDevice );
        else if ( _skinResultOffsets.ensureCapacity( pDevice, static_cast<uint32>( sizeof( GPUSkinResultOffset ) ), skinResultOffsetCount, GPUMeshMorphPoolInternal::kReadUsage, true, false, nullptr ) == false )
            SW_LOG_ERROR_ID( "GPUMeshMorphPool.FailedCreateSkinResultOffset", "Failed to create the skin slot table (%# slots) - skinned meshes are not drawn", skinResultOffsetCount );
        else
            recordUploadResult( _skinResultOffsets.upload( phase, _listSkinResultOffset.data(), skinResultOffsetCount * static_cast<uint32>( sizeof( GPUSkinResultOffset ) ) ) );
        if ( _skinBoneCount > 0 )
        {
            if ( _skinPalette.ensureCapacity( pDevice, GPUMeshMorphPoolInternal::kElementStride, _skinBoneCount * shaderslot::kSkinFloat4PerBone + ( _skinFrameValueCount + 3u ) / 4u,
                                              GPUMeshMorphPoolInternal::kReadUsage, true, false, nullptr ) == false )
                SW_LOG_ERROR_ID( "GPUMeshMorphPool.FailedCreateSkinPalette", "Failed to create the skin palette buffer (%# bones) - skinned meshes are not drawn", _skinBoneCount );
        }
        else
        {
            _skinPalette.release( pDevice );
        }

        // 버퍼나 UAV 를 못 받으면(장치 메모리 부족 · 드라이버 거절) 디스패치가 돌지 않고 getBaseOf 가 kInvalidBase 를 내 변형 메시는 그리지 않는다.
        // 레스트 포즈로 대신 그리지 않는다. 백엔드가 GPU 변형을 아예 못 하면 능력 질의(_bGPUMeshMorph)가 풀을 만들지 않는다 — 그쪽은 실패가 아니다.
        if ( bMorphBuffer == false )
            SW_LOG_ERROR_ID( "GPUMeshMorphPool.FailedCreateMorphResult", "Failed to create the morph result buffer (%# vertices) - deformed meshes are not drawn", _vertexCount );
        else if ( _morph._uav == kInvalidDescriptorIndex )
            SW_LOG_ERROR_ID( "GPUMeshMorphPool.FailedBindUAVMorph", "Failed to bind a UAV to the morph result buffer - deformed meshes are not drawn" );
    }

    bool GPUMeshMorphPool::updateMorphMeshes( const RHIUploadPhase& phase, const vector<Mesh*>& listMorphMesh, bool bRepack )
    {
        IRHIDevice* const pDevice          = &phase.getDevice();
        const uint64      retireFenceValue = _gpuFence.getLastSignalValue();
        const bool        bMarkedChange    = markListedMorphMeshes( listMorphMesh );
        const bool        bChanged         = sweepUnlistedMorphMeshes( retireFenceValue ) || bMarkedChange;
        if ( _mapMorphEntry.empty() )
        {
            // 모프 메시가 없다 — 모프 구간을 통째로 놓는다. 스킨 구간은 0 에서 시작한다.
            const bool bHadMorph = _rest.isValid() || _morphAllocator.getCapacity() > 0;
            _rest.release( pDevice );
            _morphAllocator.reset( 0 );
            _listPoolMorph.clear();
            _freeMorphSlot.clear();
            _listDeformProgramGeneration.clear();
            return bChanged || bHadMorph;
        }
        if ( bChanged == false && bRepack == false )
            return false;

        // 칸이 바뀌었을 수 있다 — 다음 updateDeformPrograms 가 프로그램 표를 다시 올린다(같은 칸에 다른 메시가 들어와 번호가 우연히 같을 수 있다).
        _listDeformProgramGeneration.clear();
        // 예산 때문에 못 들어간 메시는 집합이 바뀐 프레임에만 다시 시도한다.
        _listScratchAdded.insert( _listScratchAdded.end(), _listScratchRetry.begin(), _listScratchRetry.end() );

        // 3) 들어온 메시에 구간과 칸을 준다. 하나라도 자리가 없으면 새 버퍼로 다시 채운다.
        if ( bRepack || _rest.isValid() == false || placeAddedMorphMeshes( pDevice ) == false )
            repackMorph( phase );
        return true;
    }

    bool GPUMeshMorphPool::markListedMorphMeshes( const vector<Mesh*>& listMorphMesh )
    {
        // 1) 표시: 처음 보는 내용 토큰은 새 구간이 필요하다 — 지워진 자리의 새 메시 · setVertices 는 새 토큰이라 여기로 오고 옛 토큰의 항목은 쓸기가 돌려준다.
        bool bChanged = false;
        _listScratchAdded.clear();
        _listScratchRetry.clear();
        for ( Mesh* pMesh : listMorphMesh )
        {
            if ( pMesh == nullptr || pMesh->getVertexCount() == 0 )
                continue;
            const IdentityToken& contentID = pMesh->getContentID();
            const auto           it        = _mapMorphEntry.find( contentID );
            if ( it == _mapMorphEntry.end() )
            {
                _mapMorphEntry.emplace( contentID, MorphEntry{ pMesh, _updateCount, kInvalidBase, pMesh->getVertexCount(), kInvalidBase } );
                _listScratchAdded.push_back( contentID );
                bChanged = true;
                continue;
            }
            MorphEntry& entry = it->second;
            if ( entry._seenUpdate == _updateCount )
                continue; // 같은 메시가 목록에 또 있다
            entry._seenUpdate = _updateCount;
            entry._pMesh      = pMesh;
            if ( entry._base == kInvalidBase )
                _listScratchRetry.push_back( contentID ); // 예산 때문에 못 들어간 메시
        }
        return bChanged;
    }

    bool GPUMeshMorphPool::sweepUnlistedMorphMeshes( uint64 retireFenceValue )
    {
        // 2) 쓸기: 이번 목록에 없는 메시의 구간과 칸을 돌려준다. 메시는 따라가지 않는다.
        _listScratchRemoved.clear();
        for ( const auto& [contentID, entry] : _mapMorphEntry )
        {
            if ( entry._seenUpdate != _updateCount )
                _listScratchRemoved.push_back( contentID );
        }
        for ( const IdentityToken& contentID : _listScratchRemoved )
        {
            releaseMorphEntry( _mapMorphEntry.find( contentID )->second, retireFenceValue );
            _mapMorphEntry.erase( contentID );
        }
        return _listScratchRemoved.empty() == false;
    }

    bool GPUMeshMorphPool::placeAddedMorphMeshes( IRHIDevice* pDevice )
    {
        _listScratchRest.clear();
        _listScratchRegion.clear();
        for ( const IdentityToken& contentID : _listScratchAdded )
        {
            MorphEntry&       entry = _mapMorphEntry.find( contentID )->second;
            const Mesh* const pMesh = entry._pMesh;
            const uint32      base  = _morphAllocator.allocate( entry._count );
            if ( base == SpanAllocator::kInvalidOffset )
                return false;
            entry._base = base;
            entry._slot = _freeMorphSlot.allocate( _listPoolMorph, pMesh );
            RHIBufferCopyRegion region{};
            region._srcOffset = static_cast<uint32>( _listScratchRest.size() * sizeof( GPUMorphVertex ) );
            region._dstOffset = base * static_cast<uint32>( sizeof( GPUMorphVertex ) );
            region._sizeBytes = entry._count * static_cast<uint32>( sizeof( GPUMorphVertex ) );
            _listScratchRegion.push_back( region );
            appendRestVertices( *pMesh, entry._slot );
        }
        recordUploadResult( pDevice->getResourceFactory()->updateBufferRegions( _rest._buffer, _listScratchRest.data(), _listScratchRegion.data(),
                                                                                static_cast<uint32>( _listScratchRegion.size() ) ) );
        return true;
    }

    void GPUMeshMorphPool::repackMorph( const RHIUploadPhase& phase )
    {
        // 새 레스트 버퍼는 아무 프레임도 읽지 않는다 — 대기 중인 반납까지 버리고 살아 있는 메시를 앞에서부터 잇는다. 칸 번호는 그대로 둔다.
        uint32 liveCount = 0;
        for ( const auto& [contentID, entry] : _mapMorphEntry )
        {
            liveCount += entry._count;
        }
        uint32 capacity = liveCount + liveCount / 2u;
        if ( capacity < kMinMorphVertices )
            capacity = kMinMorphVertices;
        if ( capacity > _maxVertexCount )
            capacity = _maxVertexCount;

        _morphAllocator.reset( capacity );

        // 빈 자리는 0(노멀 w = 0 → 칸 없음)으로 둔다. 컴퓨트는 빈 자리도 돌지만 그 결과는 아무도 읽지 않는다.
        _listScratchRest.assign( capacity, GPUMorphVertex{} );
        bool bWarnedFull = false;
        for ( auto& [contentID, entry] : _mapMorphEntry )
        {
            const Mesh* const pMesh = entry._pMesh;
            entry._base             = _morphAllocator.allocate( entry._count );
            if ( entry._base == SpanAllocator::kInvalidOffset )
            {
                // 상한 초과는 오류다. 이 메시는 풀에 넣지 않는다 — `getBaseOf` 가 kInvalidBase 를 반환하고 그 배치는 그리지 않는다(레스트 포즈로 대신 그리지 않는다).
                entry._base = kInvalidBase;
                if ( entry._slot != kInvalidBase )
                {
                    (void)_freeMorphSlot.release( _listPoolMorph, entry._slot ); // 비우기 전 값(메시)은 쓰지 않는다
                    entry._slot = kInvalidBase;
                }
                if ( bWarnedFull == false )
                    SW_LOG_ERROR_ID( "GPUMeshMorphPool.MeshDeformPoolLimit2", "Mesh deform pool limit exceeded (%# vertices) - the remaining morph meshes are not drawn", _maxVertexCount );
                bWarnedFull = true;
                continue;
            }
            if ( entry._slot == kInvalidBase )
                entry._slot = _freeMorphSlot.allocate( _listPoolMorph, pMesh );
            // 맵의 메시는 모두 이번 update 에서 본 것이라 살아 있다(못 본 것은 쓸기에서 지웠다).
            const vector<MeshVertex>& listVertex = pMesh->getCPUView().getVertices();
            const float32             slotTag    = static_cast<float32>( entry._slot + 1u ); // float 로 정확한 정수(2^24 미만) - 비트 재해석은 비정규 수로 지워질 수 있다
            for ( uint32 vertexIndex = 0; vertexIndex < entry._count; ++vertexIndex )
            {
                GPUMorphVertex restVertex                                          = GPUMeshMorphPoolInternal::makeRestVertex( listVertex[vertexIndex] );
                restVertex._normal._w                                              = slotTag;
                _listScratchRest[static_cast<size_t>( entry._base ) + vertexIndex] = restVertex;
            }
        }
        recordUploadResult( GPUMeshMorphPoolInternal::uploadAll( phase, _rest, _listScratchRest.data(), capacity * shaderslot::kMorphFloat4PerVertex ) );
    }

    void GPUMeshMorphPool::releaseMorphEntry( MorphEntry& inoutEntry, uint64 retireFenceValue )
    {
        if ( inoutEntry._base != kInvalidBase )
            _morphAllocator.freeDeferred( inoutEntry._base, inoutEntry._count, retireFenceValue );
        if ( inoutEntry._slot != kInvalidBase )
            (void)_freeMorphSlot.release( _listPoolMorph, inoutEntry._slot ); // 비우기 전 값(메시)은 쓰지 않는다
        inoutEntry._base = kInvalidBase;
        inoutEntry._slot = kInvalidBase;
    }

    void GPUMeshMorphPool::appendRestVertices( const Mesh& mesh, uint32 slot )
    {
        // 레스트 노멀의 w 는 칸 번호 + 1 이다 - 컴퓨트가 프로그램 버퍼의 칸 표에서 그 메시의 변형 프로그램을 찾는다(updateDeformPrograms).
        const float32 slotTag = static_cast<float32>( slot + 1u ); // float 로 정확한 정수(2^24 미만) - 비트 재해석은 비정규 수로 지워질 수 있다
        for ( const MeshVertex& vertex : mesh.getCPUView().getVertices() )
        {
            GPUMorphVertex restVertex = GPUMeshMorphPoolInternal::makeRestVertex( vertex );
            restVertex._normal._w     = slotTag;
            _listScratchRest.push_back( restVertex );
        }
    }

    void GPUMeshMorphPool::updateDeformPrograms( const RHIUploadPhase& phase )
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
            const auto entryIt = _mapMorphEntry.find( pMesh->getContentID() );
            if ( entryIt != _mapMorphEntry.end() && entryIt->second._base != kInvalidBase )
                _listScratchDeformProgram[slot]._y = static_cast<float32>( entryIt->second._base );
            _listScratchDeformProgram.insert( _listScratchDeformProgram.end(), program->begin(), program->end() );
        }
        // 못 올렸으면 세대 표를 비운다. 다음 호출이 표와 프로그램을 다시 올린다.
        if ( GPUMeshMorphPoolInternal::uploadAll( phase, _deformProgram, _listScratchDeformProgram.data(), static_cast<uint32>( _listScratchDeformProgram.size() ) ) != RHISubmitResult::Accepted )
            _listDeformProgramGeneration.clear();
    }

    void GPUMeshMorphPool::uploadSkinPalettes( const RHIUploadPhase& phase, const vector<GPUSkinPalette>& listPalette, const vector<float4>* pListRow,
                                               const vector<float32>* pListMorphWeight )
    {
        const bool bNothingToUploadPalette = _skinBoneCount == 0 || _skinPalette.isValid() == false;
        if ( bNothingToUploadPalette )
            return;

        // 칸 → 팔레트 항목 표를 한 번 짓는다 — 인스턴스마다 목록을 훑으면 캐릭터 천 명에서 백만 번 비교다.
        _listScratchPaletteIndex.assign( _listSkinResultOffset.size(), kInvalidBase );
        for ( uint32 paletteIndex = 0; paletteIndex < static_cast<uint32>( listPalette.size() ); ++paletteIndex )
        {
            const uint32 skinSlot = listPalette[paletteIndex]._skinSlot._slot;
            if ( skinSlot < _listScratchPaletteIndex.size() )
                _listScratchPaletteIndex[skinSlot] = paletteIndex;
        }

        // 풀 순서로 다시 모은다. 팔레트가 없는(아직 평가되지 않은) 메시는 단위 변환 — 바인드 포즈다. 단위 변환은 그 인스턴스의 본 행 방식(선형 · 듀얼 쿼터니언)으로 적는다.
        const size_t paletteElementCount = static_cast<size_t>( _skinBoneCount ) * shaderslot::kSkinFloat4PerBone;
        _listScratchPaletteRow.assign( paletteElementCount + ( _skinFrameValueCount + 3u ) / 4u, float4{} );
        for ( size_t skinIndex = 0; skinIndex < _listSkinMesh.size(); ++skinIndex )
        {
            const Mesh*           pMesh           = _listSkinMesh[skinIndex];
            const uint32          boneBase        = _listSkinRow[skinIndex]._paletteBase;
            const uint32          boneCount       = pMesh->getSkinBoneCount();
            const uint32          found           = _listScratchPaletteIndex[_listSkinSlot[skinIndex]];
            const GPUSkinPalette* pFound          = ( found != kInvalidBase ) ? &listPalette[found] : nullptr;
            const bool            bDualQuaternion = pFound != nullptr && pFound->_bDualQuaternion != 0;
            for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
            {
                float4*      pRow     = &_listScratchPaletteRow[( static_cast<size_t>( boneBase ) + boneIndex ) * shaderslot::kSkinFloat4PerBone];
                const size_t rowStart = ( pFound != nullptr ) ? static_cast<size_t>( pFound->_firstRow ) + static_cast<size_t>( boneIndex ) * shaderslot::kSkinFloat4PerBone : 0u;
                const bool   bHasBone = pFound != nullptr && pListRow != nullptr && boneIndex < pFound->_boneCount && rowStart + shaderslot::kSkinFloat4PerBone <= pListRow->size();
                if ( bHasBone )
                {
                    for ( uint32 rowIndex = 0; rowIndex < shaderslot::kSkinFloat4PerBone; ++rowIndex )
                    {
                        pRow[rowIndex] = ( *pListRow )[rowStart + rowIndex];
                    }
                    continue;
                }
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
            // 프레임 값 — 머리(스키닝 방식)는 늘 싣고, 모프 가중치는 팔레트 뒤 구간에 이 인스턴스 몫(타깃 수)만큼. 없으면 0(레스트).
            const GPUSkinInstanceRow& row    = _listSkinRow[skinIndex];
            float32*                  pValue = reinterpret_cast<float32*>( _listScratchPaletteRow.data() ) + row._frameValueBase;
            pValue[0]                        = bDualQuaternion ? shaderslot::kSkinMethodDualQuaternion : shaderslot::kSkinMethodLinear;
            const bool bNoMorphWeights       = row._morphTargetCount == 0 || pFound == nullptr || pListMorphWeight == nullptr;
            if ( bNoMorphWeights )
                continue;
            float32* pWeight = pValue + shaderslot::kSkinFrameHeaderFloats;
            for ( uint32 targetIndex = 0; targetIndex < row._morphTargetCount && targetIndex < pFound->_morphWeightCount; ++targetIndex )
            {
                const size_t source = static_cast<size_t>( pFound->_firstMorphWeight ) + targetIndex;
                if ( source < pListMorphWeight->size() )
                    pWeight[targetIndex] = ( *pListMorphWeight )[source];
            }
        }
        (void)_skinPalette.upload( phase, _listScratchPaletteRow.data(), static_cast<uint32>( _listScratchPaletteRow.size() * sizeof( float4 ) ) ); // 프레임마다 통째로 올린다
    }

    void GPUMeshMorphPool::release( IRHIDevice* pDevice )
    {
        _rest.release( pDevice );
        _morph.release( pDevice );
        _skinRest.release( pDevice );
        _skinWeight.release( pDevice );
        _skinInstance.release( pDevice );
        _skinPalette.release( pDevice );
        _deformProgram.release( pDevice );
        _skinResultOffsets.release( pDevice );
        _listPoolMorph.clear();
        _listDeformProgramGeneration.clear();
        _freeMorphSlot.clear();
        _mapMorphEntry.clear();
        _morphAllocator.reset( 0 );
        _listSkinResultOffset.clear();
        _listBuiltSkinSlot.clear();
        _listBuiltSkinLOD.clear();
        _listBuiltSkinContentID.clear();
        _listSkinMesh.clear();
        _listSkinRow.clear();
        _mapSkinSource.clear();
        _skinRestAllocator.reset( 0 );
        _skinWeightAllocator.reset( 0 );
        _vertexCount           = 0;
        _skinVertexBase        = 0;
        _skinBoneCount         = 0;
        _skinSourceVertexCount = 0;
        _skinFrameValueCount   = 0;
        _bSkinLayoutChanged    = SW_TRUE;
        _bSkinHistoryValid     = SW_FALSE;
    }
} // namespace sw

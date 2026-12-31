#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUMeshVertexPool.h"

#include "Core/Container/unordered_map.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIMeshVertexStreams.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw
{
    GPUMeshVertexPool::GPUMeshVertexPool( MeshVertexFormat format )
        : _spans{}
        , _vertexBuffer{}
        , _indexBuffer{}
        , _listScratchBusy{}
        , _listScratchByte{}
        , _listScratchIndex{}
        , _listScratchIndexRegion{}
        , _listScratchDynamicRegion{}
        , _listScratchDynamicChunk{}
        , _listPendingCopy{}
        , _listRetiredBuffer{}
        , _format{ format }
        , _uploadRetry{}
        , _liveVertexCount{ 0 }
    {
    }

    RHISubmitResult GPUMeshVertexPool::queueMeshFill( IRHIDevice& device, const Mesh& mesh, uint32 firstVertex, uint32 vertexCapacity )
    {
        if ( mesh.isDynamic() )
            return RHISubmitResult::Accepted; // 동적 메시의 구간은 스냅샷의 벌로 채운다(`uploadDynamicVertices`)
        const uint32          count                = mesh.getDrawVertexCount();
        const uint32          attributeStride      = constant::render::MeshVertexTable::getMeshAttributeStride( _format );
        const uint64          destinationPosition  = static_cast<uint64>( firstVertex ) * constant::render::kMeshPositionStride;
        const uint64          destinationAttribute = RHIMeshVertexStreams::computeAttributeOffset( vertexCapacity ) + static_cast<uint64>( firstVertex ) * attributeStride;
        const MeshRenderData& proxy                = mesh.getRenderData();
        if ( proxy.isRHIValid() )
        {
            // GPU 원본 — 렌더 프록시 버퍼는 [위치 구간(그릴 정점 수 칸)][속성 구간] 이다(`Mesh::getAttributeStreamOffset`). CPU 정점을 읽지 않는다.
            const RHIBufferHandle source = proxy.getVertexBuffer();
            _listPendingCopy.push_back( GPUPendingCopy{ _vertexBuffer._buffer, destinationPosition, source, 0, static_cast<uint64>( count ) * constant::render::kMeshPositionStride, firstVertex } );
            _listPendingCopy.push_back( GPUPendingCopy{ _vertexBuffer._buffer, destinationAttribute, source, mesh.getAttributeStreamOffset(), static_cast<uint64>( count ) * attributeStride, firstVertex } );
            return RHISubmitResult::Accepted;
        }
        // 프록시를 만들지 못한 메시. CPU 정점을 쥔 메시만 여기 온다(절차 메시는 CPU 정점을 놓지 않는다). GPU 전용 버퍼라 스테이징으로 올린다.
        const Mesh::CPUView cpu = mesh.getCPUView();
        if ( cpu.isAvailable() == false || cpu.getVertices().empty() )
        {
            SW_LOG_ERROR_ONCE_ID( "GPUMeshVertexPool.NoVertexSource", "A pooled mesh has neither a render proxy vertex buffer nor CPU vertices - its pool span stays empty" );
            return RHISubmitResult::Rejected;
        }
        _listScratchByte.resize( RHIMeshVertexStreams::computeBufferBytes( _format, count ) );
        writeDrawVertices( mesh, 0, count );
        const RHIBufferCopyRegion arrRegion[2] = {
            RHIBufferCopyRegion{                                                    0,  static_cast<uint32>( destinationPosition ), count * constant::render::kMeshPositionStride},
            RHIBufferCopyRegion{RHIMeshVertexStreams::computeAttributeOffset( count ), static_cast<uint32>( destinationAttribute ),                       count * attributeStride},
        };
        return device.updateBufferRegions( _vertexBuffer._buffer, _listScratchByte.data(), _listScratchByte.size(), arrRegion, 2 );
    }

    void GPUMeshVertexPool::abandonPlacement( Entry& inoutEntry )
    {
        if ( inoutEntry.isPlaced() == false )
            return;
        // 이번 update 에서 받은 구간이라 아무 프레임도 읽지 않았다. 펜스를 기다리지 않고 곧바로 돌려준다.
        dropPlacement( inoutEntry );
        _spans.freeNow( inoutEntry );
        _uploadRetry.record( RHISubmitResult::Busy );
    }

    void GPUMeshVertexPool::dropPlacement( const Entry& entry )
    {
        if ( entry.isPlaced() == false )
            return;
        GPUPendingCopy::drop( _listPendingCopy, _vertexBuffer._buffer, entry._arrBase[kVertexSpan] );
        _liveVertexCount -= entry._arrCount[kVertexSpan];
    }

    void GPUMeshVertexPool::recordPendingCopies( IRHICommandList& cmd, IRHIDevice& device )
    {
        GPUPendingCopy::record( _listPendingCopy, cmd, RHIBufferState::VertexOrConstant );
        // 옛 풀을 읽는 복사를 방금 기록했다 — 이 프레임이 끝난 뒤에 놓는다(`releaseHandle` 이 이미 만든 패킷 뒤로 미룬다).
        for ( RHIGeometryBuffer& retired : _listRetiredBuffer )
        {
            retired.release( &device );
        }
        _listRetiredBuffer.clear();
    }

    uint32 GPUMeshVertexPool::getAttributeOffset() const
    {
        return RHIMeshVertexStreams::computeAttributeOffset( getCapacity() );
    }

    void GPUMeshVertexPool::writeDrawVertices( const Mesh& mesh, uint32 firstVertex, uint32 vertexCapacity )
    {
        const uint32 lod0Count = static_cast<uint32>( mesh.getCPUView().getVertices().size() );
        RHIMeshVertexStreams::write( _format, mesh.getCPUView().getVertices().data(), lod0Count, firstVertex, vertexCapacity, _listScratchByte.data() );
        RHIMeshVertexStreams::write( _format, mesh.getCPUView().getLODVertices().data(), static_cast<uint32>( mesh.getCPUView().getLODVertices().size() ), firstVertex + lod0Count, vertexCapacity,
                                     _listScratchByte.data() );
    }

    GPUMeshVertexPool::Placement GPUMeshVertexPool::getPlacementOf( const Mesh* pMesh ) const
    {
        if ( pMesh == nullptr )
            return Placement{};
        const Entry* const pEntry = _spans.find( pMesh->getContentID() );
        if ( pEntry == nullptr || pEntry->isPlaced() == false )
            return Placement{};
        return Placement{ pEntry->_arrBase[kVertexSpan], pEntry->_arrBase[kIndexSpan] };
    }

    bool GPUMeshVertexPool::update( IRHIDevice* pDevice, const vector<Mesh*>& listMesh, uint32 maxVertexCount )
    {
        if ( pDevice == nullptr )
            return false;

        // 돌려받은 구간의 키는 펜스 값이다 — 이번에 나간 메시를 읽던 앞 프레임은 모두 이 펜스 앞에 냈다. GPU 가 그 값을 끝냈다고 알린 구간만 다시 나간다.
        _spans.beginUpdate( *pDevice );

        // 지난 update 의 갱신이 `Busy` 였으면 그 메시는 자리를 놓고 기다린다. 집합이 같아도 이번에 다시 낸다.
        const bool bUploadRetry = _uploadRetry.consumeRetry();
        // 표시: 처음 보는 내용 토큰은 새 구간이 필요하다 — 지워진 자리의 새 메시 · setGeometry 는 새 토큰이라 여기로 오고, 옛 토큰의 항목은 쓸기가 돌려준다.
        for ( Mesh* pMesh : listMesh )
        {
            const bool bNoIndices = pMesh == nullptr || pMesh->getIndices().empty();
            if ( bNoIndices || pMesh->getVertexFormat() != _format )
                continue; // 다른 형식은 그 형식의 풀이 담는다
            // 정점 수는 LOD 0 뒤에 낮은 단계까지다(배치는 단계의 범위로 그린다).
            const uint32 arrCount[SpanPolicy::kSpanCount] = { pMesh->getDrawVertexCount(), pMesh->getDrawIndexCount() };
            Entry&       entry                            = _spans.mark( pMesh->getContentID(), arrCount );
            entry._payload._pMesh                         = pMesh;
        }
        const auto onRemove = [this]( const Entry& entry )
        { dropPlacement( entry ); };
        const bool bChanged = _spans.sweep( onRemove ) || bUploadRetry;
        if ( _spans.isEmpty() )
        {
            // 풀을 끄거나(gv_vertexPool=false) 씬이 비었다 — 버퍼를 놓는다. 배치는 자기 정점 · 인덱스 버퍼로 돌아간다.
            const bool bHadBuffer = _vertexBuffer.isValid();
            release( pDevice );
            return bChanged || bHadBuffer;
        }
        if ( bChanged == false )
            return false;

        // 들어온 메시(예산 때문에 못 들어간 메시의 다시 시도 포함)에 구간을 준다. 하나라도 자리가 없으면(용량 부족, 조각남) 새 버퍼로 다시 채운다.
        if ( _vertexBuffer.isValid() == false || placeAddedMeshes( pDevice ) == false )
            repack( pDevice, maxVertexCount );
        return true;
    }

    bool GPUMeshVertexPool::placeAddedMeshes( IRHIDevice* pDevice )
    {
        _listScratchIndex.clear();
        _listScratchIndexRegion.clear();
        // 자리가 없으면 이번에 받은 자리는 모두 지워진다. 이번에 자리만 받고 아직 채우지 않은 메시는 옛 풀에 내용이 없어, repack 이 옛 풀(남이 쓰던 빈 구간)에서 복사하지 않고 원본에서 채운다.
        const bool bPlaced = _spans.placeAdded( [this]( const IdentityToken&, Entry& entry )
        {
            const uint32 indexBase  = entry._arrBase[kIndexSpan];
            const uint32 indexCount = entry._arrCount[kIndexSpan];
            _liveVertexCount += entry._arrCount[kVertexSpan];
            entry._payload._pUploaded.reset(); // 새 구간에는 아직 아무것도 없다
            RHIBufferCopyRegion::append( _listScratchIndexRegion, RHIBufferCopyRegion{ static_cast<uint32>( _listScratchIndex.size() * sizeof( uint32 ) ), indexBase * static_cast<uint32>( sizeof( uint32 ) ),
                                                                                       indexCount * static_cast<uint32>( sizeof( uint32 ) ) } );
            appendDrawIndices( *entry._payload._pMesh );
        } );
        if ( bPlaced == false )
            return false;
        // 정점은 GPU 원본(렌더 프록시)에서 복사로 채운다. 프레임 업로드 단계가 기록한다. 인덱스는 CPU 인덱스에서 그대로 올린다(내용을 담아 만든 인덱스 버퍼의 구간 갱신).
        // 스테이징이 모자라(`Busy`) 못 올린 메시는 자리를 놓는다. 다음 update 가 새 자리에 다시 채운다(`_uploadRetry`).
        const RHISubmitResult indexResult = _listScratchIndexRegion.empty()
                                              ? RHISubmitResult::Accepted
                                              : pDevice->updateBufferRegions( _indexBuffer._buffer, _listScratchIndex.data(), _listScratchIndex.size() * sizeof( uint32 ), _listScratchIndexRegion.data(),
                                                                              static_cast<uint32>( _listScratchIndexRegion.size() ) );
        for ( const IdentityToken& contentID : _spans.getAddedKeys() )
        {
            Entry& entry = _spans.get( contentID );
            if ( indexResult == RHISubmitResult::Busy || queueMeshFill( *pDevice, *entry._payload._pMesh, entry._arrBase[kVertexSpan], getCapacity() ) == RHISubmitResult::Busy )
                abandonPlacement( entry );
        }
        return true;
    }

    void GPUMeshVertexPool::repack( IRHIDevice* pDevice, uint32 maxVertexCount )
    {
        // 옛 풀 정점 버퍼는 새 풀로 GPU 복사하는 원본이다(CPU 정점을 다시 읽지 않는다). 그 복사를 프레임 업로드 단계가 기록한 뒤에 지연 해제한다.
        // 옛 자리(구간 시작)를 먼저 적어 둔다 — 아래에서 새 자리로 덮는다. 내용이 바뀌어 다시 들어온 메시는 옛 자리가 없다(쓸기가 돌려줬다).
        const RHIBufferHandle oldVertexBuffer   = _vertexBuffer._buffer;
        const uint32          oldAttributeStart = RHIMeshVertexStreams::computeAttributeOffset( getCapacity() );
        _mapScratchOldBase.clear();
        for ( const auto& [contentID, entry] : _spans.getEntries() )
        {
            // 동적 메시는 옮기지 않는다 — 복사는 프레임 업로드 단계에 기록되어 곧바로 올리는 이번 벌을 옛 내용으로 덮는다.
            const bool bHasOldSpan = oldVertexBuffer != nullptr && entry.isPlaced();
            if ( bHasOldSpan && entry._payload._pMesh->isDynamic() == false )
                _mapScratchOldBase[entry._payload._pMesh] = entry._arrBase[kVertexSpan];
        }

        // 새 버퍼는 아무 프레임도 읽지 않는다 — 구간 풀이 대기 중인 반납까지 버리고 살아 있는 메시를 앞에서부터 잇는다. 할당기 번호는 구간 번호와 같다.
        const uint32 arrMinimum[SpanPolicy::kAllocatorCount] = { kMinPoolVertices, kIndicesPerVertex * kMinPoolVertices };
        const uint32 arrMaximum[SpanPolicy::kAllocatorCount] = { maxVertexCount, kIndicesPerVertex * maxVertexCount };
        const uint32 attributeStride                         = constant::render::MeshVertexTable::getMeshAttributeStride( _format );
        uint32       capacity                                = 0;
        uint32       indexCapacity                           = 0;
        uint32       newAttribute                            = 0;
        const auto   create                                  = [&]( const uint32( &arrCapacity )[SpanPolicy::kAllocatorCount] )
        {
            capacity      = arrCapacity[kVertexSpan];
            indexCapacity = arrCapacity[kIndexSpan];
            if ( oldVertexBuffer != nullptr )
                _listRetiredBuffer.push_back( std::exchange( _vertexBuffer, RHIGeometryBuffer{} ) );
            _indexBuffer.release( pDevice ); // 인덱스는 CPU 인덱스에서 새로 올린다(새 인덱스 버퍼에 구간 갱신)
            _liveVertexCount = 0;
            if ( _vertexBuffer.createGPUVertex( *pDevice, RHIMeshVertexStreams::computeBufferBytes( _format, capacity ) ) == false )
            {
                SW_LOG_ERROR_ID( "GPUMeshVertexPool.FailedCreateVertexPool", "Failed to create the vertex pool buffers (%# vertices, %# indices) - the batches are drawn with their own buffers.", capacity, indexCapacity );
                return false;
            }
            // 인덱스 구간은 앞에서부터 이어지므로 목록 끝이 곧 구간 시작이다.
            _listScratchIndex.clear();
            _listScratchIndex.reserve( indexCapacity );
            _listScratchBusy.clear();
            newAttribute = RHIMeshVertexStreams::computeAttributeOffset( capacity );
            return true;
        };
        const uint32 unplacedCount = _spans.repack( arrMinimum, arrMaximum, create, [&]( const IdentityToken& contentID, const Entry& entry, bool bPlaced )
        {
            if ( bPlaced == false )
                return;
            // 맵의 메시는 모두 이번 update 에서 본 것이라 살아 있다(못 본 것은 쓸기에서 지웠다).
            const Mesh* const pMesh = entry._payload._pMesh;
            const uint32      base  = entry._arrBase[kVertexSpan];
            const uint32      count = entry._arrCount[kVertexSpan];
            const auto        oldIt = _mapScratchOldBase.find( pMesh );
            if ( oldIt != _mapScratchOldBase.end() )
            {
                // 옛 풀 → 새 풀 — 위치 구간과 속성 구간을 한 번씩(두 풀의 속성 구간 시작은 용량이 정한다).
                _listPendingCopy.push_back( GPUPendingCopy{ _vertexBuffer._buffer, static_cast<uint64>( base ) * constant::render::kMeshPositionStride, oldVertexBuffer,
                                                            static_cast<uint64>( oldIt->second ) * constant::render::kMeshPositionStride,
                                                            static_cast<uint64>( count ) * constant::render::kMeshPositionStride, base } );
                _listPendingCopy.push_back( GPUPendingCopy{ _vertexBuffer._buffer, newAttribute + static_cast<uint64>( base ) * attributeStride, oldVertexBuffer,
                                                            oldAttributeStart + static_cast<uint64>( oldIt->second ) * attributeStride, static_cast<uint64>( count ) * attributeStride, base } );
            }
            else if ( queueMeshFill( *pDevice, *pMesh, base, capacity ) == RHISubmitResult::Busy )
            {
                // 구간은 다 꾸린 뒤에 놓는다. 지금 놓으면 다음 메시가 그 구간을 받아 인덱스 목록이 구간 순서와 어긋난다.
                _listScratchBusy.push_back( contentID );
            }
            appendDrawIndices( *pMesh );
            _liveVertexCount += count;
        } );
        if ( _vertexBuffer.isValid() == false )
            return; // 정점 버퍼를 못 만들었다 — 오류는 create 가 남겼고 구간 풀이 자리를 지웠다
        if ( unplacedCount > 0 )
        {
            SW_LOG_WARNING_ID( "GPUMeshVertexPool.VertexPoolFullVertices",
                               "The vertex pool is full (%# vertices, %# indices) - the remaining meshes are drawn with their own vertex and index buffers (they cannot join multi-draw).", maxVertexCount,
                               kIndicesPerVertex * maxVertexCount );
        }
        // 꼬리는 비워 둔 용량이다 — 0 으로 채워 버퍼 전체를 한 번에 만든다(createBuffer(Index) 는 내용 없이 만들 수 없다).
        _listScratchIndex.resize( indexCapacity );
        if ( _indexBuffer.createIndex( *pDevice, _listScratchIndex.data(), indexCapacity * static_cast<uint32>( sizeof( uint32 ) ) ) == false )
        {
            SW_LOG_ERROR_ID( "GPUMeshVertexPool.FailedCreateVertexPool", "Failed to create the vertex pool buffers (%# vertices, %# indices) - the batches are drawn with their own buffers.", capacity, indexCapacity );
            _listRetiredBuffer.push_back( std::exchange( _vertexBuffer, RHIGeometryBuffer{} ) ); // 쌓인 복사가 읽거나 쓴다 — 기록한 뒤 놓는다
            // 항목은 남긴다 — 내용이 같으면 집합이 바뀐 프레임에만 다시 시도한다(매 프레임 다시 만들며 오류를 쌓지 않는다).
            _spans.clearPlacements();
            _liveVertexCount = 0;
            return;
        }
        for ( const IdentityToken& contentID : _listScratchBusy )
        {
            abandonPlacement( _spans.get( contentID ) );
        }
    }

    bool GPUMeshVertexPool::uploadDynamicVertices( IRHIDevice& device, const vector<GPUDynamicMesh>& listDynamicMesh )
    {
        // 메시마다 조각 둘(위치 · 속성)과 채울 정점 구간을 쌓고 한 번에 올린다. 메시마다 올리면 스테이징 확보 · 배리어가 메시 수만큼 되풀이된다.
        _listScratchDynamicRegion.clear();
        _listScratchDynamicChunk.clear();
        const uint32 attributeStride = constant::render::MeshVertexTable::getMeshAttributeStride( _format );
        uint32       filledBytes     = 0;
        bool         bChanged        = false;
        for ( const GPUDynamicMesh& dynamicMesh : listDynamicMesh )
        {
            const Entry* const pEntry = _spans.find( dynamicMesh._pMesh->getContentID() );
            if ( pEntry == nullptr || pEntry->isPlaced() == false )
                continue; // 다른 형식의 풀이 담거나 자리를 받지 못했다
            const bool bUploadedBefore = hasUploadedVertices( *pEntry );
            if ( bUploadedBefore && pEntry->_payload._pUploaded == dynamicMesh._pVertices )
                continue;
            // 원천 위치만 든 벌은 여기에 정점을 올리지 않는다 — 위치 · 노멀은 모프 결과에서 읽고, 스트림에서 읽는 UV · 색은 첫 기하 그대로다. 구간이 새것이면 그 첫 기하를 채운다.
            const bool bSource = dynamicMesh._pVertices->hasSourcePositions();
            if ( bUploadedBefore && bSource )
            {
                _spans.get( dynamicMesh._pMesh->getContentID() )._payload._pUploaded = dynamicMesh._pVertices;
                bChanged                                                             = true; // 배치 표의 경계가 바뀐다
                continue;
            }
            const vector<MeshVertex>& listVertex = bSource ? dynamicMesh._pMesh->getCPUView().getVertices() : dynamicMesh._pVertices->_listVertex;
            const uint32              count      = static_cast<uint32>( listVertex.size() );
            const uint32              base       = pEntry->_arrBase[kVertexSpan];
            SW_ASSERT( count == pEntry->_arrCount[kVertexSpan] ); // `Mesh::setDynamicVertices` 가 수를 지킨다
            const uint32 positionBytes = RHIMeshVertexStreams::computeAttributeOffset( count );
            RHIBufferCopyRegion::append( _listScratchDynamicRegion, RHIBufferCopyRegion{ filledBytes, base * constant::render::kMeshPositionStride, positionBytes } );
            RHIBufferCopyRegion::append( _listScratchDynamicRegion, RHIBufferCopyRegion{ filledBytes + positionBytes, getAttributeOffset() + base * attributeStride, count * attributeStride } );
            for ( uint32 begin = 0; begin < count; begin += kPoolFillChunkVertices )
            {
                _listScratchDynamicChunk.push_back( DynamicFillChunk{ &dynamicMesh, &listVertex, filledBytes, begin, MathUtil::min( count, begin + kPoolFillChunkVertices ) } );
            }
            filledBytes += RHIMeshVertexStreams::computeBufferBytes( _format, count );
        }
        if ( _listScratchDynamicChunk.empty() )
            return bChanged;

        const MeshVertexFormat       format = _format;
        const span<DynamicFillChunk> listChunk{ _listScratchDynamicChunk };
        const RHIBufferFillDelegate  fill   = SW_DELEGATE_LAMBDA( RHIBufferFillDelegate, [format, listChunk]( void* pDestination )
        {
            uint8* const pByte = static_cast<uint8*>( pDestination );
            // 읽는 것: 스냅샷이 붙든 정점 벌 · 바뀌지 않는 첫 기하. 쓰는 것: 그 메시 블록에서 구간의 제 위치 · 속성 칸. 공유 쓰기는 없다.
            EngineThreadAccess::parallelFor( listChunk, ParallelSchedule::byCost(), [format, pByte]( uint32, DynamicFillChunk& chunk )
            {
                const vector<MeshVertex>& listVertex = *chunk._pListVertex;
                RHIMeshVertexStreams::write( format, listVertex.data() + chunk._begin, chunk._end - chunk._begin, chunk._begin, static_cast<uint32>( listVertex.size() ), pByte + chunk._blockOffset );
            } );
        } );
        const RHISubmitResult        result = device.fillBufferRegions( _vertexBuffer._buffer, _listScratchDynamicRegion.data(), static_cast<uint32>( _listScratchDynamicRegion.size() ), fill );

        for ( const DynamicFillChunk& chunk : _listScratchDynamicChunk )
        {
            if ( chunk._begin != 0 )
                continue; // 메시마다 첫 구간에서 한 번 적는다
            Entry& entry = _spans.get( chunk._pDynamicMesh->_pMesh->getContentID() );
            if ( result == RHISubmitResult::Accepted )
            {
                entry._payload._pUploaded      = chunk._pDynamicMesh->_pVertices;
                entry._payload._uploadedBuffer = _vertexBuffer._buffer;
                bChanged                       = true;
            }
            else if ( hasUploadedVertices( entry ) == false )
            {
                abandonPlacement( entry ); // 빈 구간을 그리지 않는다 — 다음 update 가 다시 준다
                bChanged = true;
            }
        }
        return bChanged;
    }

    void GPUMeshVertexPool::appendDrawIndices( const Mesh& mesh )
    {
        _listScratchIndex.insert( _listScratchIndex.end(), mesh.getIndices().begin(), mesh.getIndices().end() );
        _listScratchIndex.insert( _listScratchIndex.end(), mesh.getLODIndices().begin(), mesh.getLODIndices().end() );
    }

    void GPUMeshVertexPool::release( IRHIDevice* pDevice )
    {
        _vertexBuffer.release( pDevice );
        _indexBuffer.release( pDevice );
        // 기록하지 못한 복사는 버린다(디바이스가 바뀌거나 내려간다) — 옛 풀 버퍼도 함께 놓는다.
        for ( RHIGeometryBuffer& retired : _listRetiredBuffer )
        {
            retired.release( pDevice );
        }
        _listRetiredBuffer.clear();
        _listPendingCopy.clear();
        _spans.clear();
        _liveVertexCount = 0;
    }
} // namespace sw

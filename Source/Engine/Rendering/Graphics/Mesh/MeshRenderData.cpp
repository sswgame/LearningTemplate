#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIMeshVertexStreams.h"

namespace sw
{
    MeshRenderData::~MeshRenderData()
    {
        releaseBuffers();
    }

    void MeshRenderData::prepareRHI()
    {
        if ( isRHIValid() == false && _owner.getIndices().empty() == false )
            (void)_owner._cpuVertices.ensureLoaded(); // 실패는 메시가 알렸고, 이어지는 initRHI 가 다시 시도해 올리지 않는다
    }

    bool MeshRenderData::initRHI( IRHIDevice* pDevice )
    {
        if ( pDevice == nullptr || _owner.getIndices().empty() )
            return false;

        // 워커에서 버퍼를 만들어도 되는지는 백엔드가 알려 준다(`_bThreadSafeBufferCreation`. OpenGL 은 생성을 컨텍스트를 쥔 스레드로 미뤄 참이다).
        // 거짓인 백엔드(WebGPU)에서 워커가 여기 들어왔다면 부른 쪽이 틀린 것이다. GPUUploadQueue 는 그 백엔드에서 요청을 받지 않고 렌더 스레드가 만든다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() && pDevice->getCapabilities()._bThreadSafeBufferCreation == SW_FALSE )
            SW_ASSERT( TaskSubsystem::isOnPoolWorkerThread() == false );
        // 이미 GPU 에 있으면 그대로 둔다. 이전 디바이스가 죽었다면 통보(`releaseRHI`, `clearRHI`)가 먼저 와서
        // 여기를 비워 놓았으므로, 값이 남아 있다는 것은 곧 살아 있는 디바이스의 것이라는 뜻이다.
        if ( isRHIValid() )
            return true;
        SW_PROFILE_SCOPE( "Asset.Mesh.initRHI" ); // 로드 워커 · 업로드 큐 · 렌더 스레드가 함께 센다(게임 스레드 몫은 `GT.GPUUpload.flush`)
        releaseBuffers();

        // 놓은 메시를 다시 올린다(장치 교체) — 보통은 `prepareRHI` 가 워커에서 이미 읽었다.
        if ( _owner._cpuVertices.ensureLoaded() == false )
            return false;
        // 업로드는 CPU 사본을 읽기만 한다 - 원본 메시를 워커(외형 조립)가 함께 읽으므로 const 로 받아 경합 검출기가 쓰기로 보지 않게 한다.
        const vector<uint32>&     listIndex     = _owner.getIndices();
        const vector<uint32>&     listLODIndex  = _owner.getLODIndices();
        const vector<MeshVertex>& listVertex    = _owner._cpuVertices.getVertices();
        const vector<MeshVertex>& listLODVertex = _owner._cpuVertices.getLODVertices();
        // GPU 정점 = [위치 구간][속성 구간](RHIMeshVertexStreams) — 형식은 메시가 정한다. 그릴 정점 흐름은 LOD 0 뒤에 낮은 단계다(배치가 단계의 범위로 그린다).
        const MeshVertexFormat format          = _owner.getVertexFormat();
        const uint32           drawVertexCount = _owner.getDrawVertexCount();
        const uint32           lod0Count       = static_cast<uint32>( listVertex.size() );
        vector<uint8>          listStreamByte( RHIMeshVertexStreams::computeBufferBytes( format, drawVertexCount ) );
        RHIMeshVertexStreams::write( format, listVertex.data(), lod0Count, 0, drawVertexCount, listStreamByte.data() );
        RHIMeshVertexStreams::write( format, listLODVertex.data(), drawVertexCount - lod0Count, lod0Count, drawVertexCount, listStreamByte.data() );
        // 인덱스 폭은 그릴 정점 수가 정한다(파일과 같은 규칙 — `MeshAssetFormat::getIndexBytes`). 작은 메시는 uint16 으로 올려 인덱스 바이트가 절반이다.
        // 그릴 인덱스 흐름은 LOD 0 뒤에 낮은 단계다. 두 원본에서 올릴 폭으로 바로 옮겨 이어 붙인 사본을 따로 만들지 않는다(LOD 가 없는 uint32 는 원본 그대로).
        const uint32   indexStride = MeshAssetFormat::getIndexBytes( drawVertexCount );
        const uint32   indexCount  = _owner.getDrawIndexCount();
        vector<uint16> listShortIndex;
        vector<uint32> listDrawIndex;
        const void*    pIndexBytes = listIndex.data();
        if ( indexStride == sizeof( uint16 ) )
        {
            // 칸 수를 알아 한 번에 잡고 곧바로 쓴다(push_back 은 칸마다 용량 검사 · 경합 표시를 치른다).
            VectorUtil::resizeForOverwrite( listShortIndex, indexCount );
            uint16* pShort = listShortIndex.data();
            for ( const uint32 index : listIndex )
            {
                *pShort = static_cast<uint16>( index );
                ++pShort;
            }
            for ( const uint32 index : listLODIndex )
            {
                *pShort = static_cast<uint16>( index );
                ++pShort;
            }
            pIndexBytes = listShortIndex.data();
        }
        else if ( listLODIndex.empty() == false )
        {
            listDrawIndex.reserve( indexCount );
            listDrawIndex.insert( listDrawIndex.end(), listIndex.begin(), listIndex.end() );
            listDrawIndex.insert( listDrawIndex.end(), listLODIndex.begin(), listLODIndex.end() );
            pIndexBytes = listDrawIndex.data();
        }
        const uint32  indexBytes = indexCount * indexStride;
        RHIBufferDesc vertexDesc{};
        vertexDesc._type         = RHIBufferType::Vertex;
        vertexDesc._sizeBytes    = static_cast<uint32>( listStreamByte.size() );
        vertexDesc._pInitialData = listStreamByte.data();
        RHIBufferDesc indexDesc{};
        indexDesc._type                    = RHIBufferType::Index;
        indexDesc._sizeBytes               = indexBytes;
        indexDesc._pInitialData            = pIndexBytes;
        const RHIBufferHandle vertexBuffer = pDevice->createBuffer( RHIResourceCreateKey{}, vertexDesc );
        const RHIBufferHandle indexBuffer  = indexBytes > 0 ? pDevice->createBuffer( RHIResourceCreateKey{}, indexDesc ) : nullptr;
        if ( vertexBuffer == nullptr || indexBuffer == nullptr )
        {
            SW_LOG_ERROR_ID( "Mesh.CreateVertexBufferFailedVerts", "createBuffer(Vertex / Index) failed (%# verts, %# indices)", listVertex.size(), listIndex.size() );
            if ( vertexBuffer != nullptr )
                pDevice->releaseHandle( vertexBuffer );
            if ( indexBuffer != nullptr )
                pDevice->releaseHandle( indexBuffer );
            return false;
        }
        // meshlet 경계는 CPU 정점이 있는 지금 만든다. 버퍼를 붙이기 전에 채워, 올라갔다고 보이는 메시에는 늘 있다.
        if ( MeshletSet::isEligible( _owner ) )
        {
            SW_PROFILE_SCOPE( "Asset.Mesh.buildMeshlets" );
            vector<uint32> listBoundary;
            MeshletSet::collectBoundaries( _owner, listBoundary );
            _meshlets.build( listVertex, listLODVertex, listIndex, listLODIndex, listBoundary );
        }
        _vertex.attach( pDevice, vertexBuffer );
        _index.attach( pDevice, indexBuffer );
        _indexStride = indexStride;
        _owner._cpuVertices.release(); // 팩토리가 초기 내용을 이미 옮겼다(스테이징 · 업로드 큐)
        return true;
    }

    MeshRenderData::DynamicUpload MeshRenderData::updateDynamicRHI( IRHIDevice* pDevice, const shared_ptr<const MeshDynamicVertices>& pVertices )
    {
        if ( initRHI( pDevice ) == false )
            return DynamicUpload::NoBuffer;
        if ( _pUploadedDynamic == pVertices )
            return DynamicUpload::Kept;
        if ( pVertices->hasSourcePositions() )
        {
            // 위치 · 노멀은 모프 결과에서 읽는다. 버퍼에는 initRHI 가 올린 첫 기하(UV · 색)가 그대로 맞는다.
            _pUploadedDynamic = pVertices;
            return DynamicUpload::Uploaded;
        }
        const MeshVertexFormat format = _owner.getVertexFormat();
        const uint32           count  = static_cast<uint32>( pVertices->_listVertex.size() );
        vector<uint8>          listStreamByte( RHIMeshVertexStreams::computeBufferBytes( format, count ) );
        RHIMeshVertexStreams::write( format, pVertices->_listVertex.data(), count, 0, count, listStreamByte.data() );
        if ( pDevice->updateBufferRange( _vertex._buffer, listStreamByte.data(), static_cast<uint32>( listStreamByte.size() ), 0 ) != RHISubmitResult::Accepted )
            return _pUploadedDynamic != nullptr ? DynamicUpload::Kept : DynamicUpload::NoBuffer; // 한 번도 못 올렸으면 버퍼는 첫 기하다 - 그리지 않는다
        _pUploadedDynamic = pVertices;
        return DynamicUpload::Uploaded;
    }

    void MeshRenderData::releaseRHI( IRHIDevice* pDevice )
    {
        // 디바이스가 죽기 전에 오는 통보다. 정상적으로 반환한다. 다른 디바이스의 것이면 내 것이 아니다.
        if ( pDevice == nullptr || _vertex._pDevice != pDevice )
            return;
        releaseBuffers(); // 인덱스 버퍼는 정점 버퍼와 같은 디바이스의 것이다(함께 만든다)
    }

    void MeshRenderData::clearRHI( IRHIDevice* pDevice )
    {
        // 다른 디바이스가 죽었다는 통보다. 내 버퍼는 멀쩡하다.
        if ( _vertex._pDevice != pDevice )
            return;
        // 디바이스가 이미 없다. 버퍼는 그와 함께 갔다. destroy 하면 해제 후 사용이다.
        _vertex.clear();
        _index.clear();
        _pUploadedDynamic.reset();
    }

    void MeshRenderData::releaseBuffers()
    {
        // 소멸자에서도 불린다. 그 시점에 디바이스가 이미 죽었다면 통보가 먼저 와서 여기를 비워 놓았으므로,
        // getLiveDevice() 는 널을 반환하고 반환 호출로 들어가지 않는다.
        // 마지막 소유는 게임 스레드가 아무 때나 놓는다(지형 LOD 교체, 씬 교체). 렌더 스레드가 프레임을 기록하는 동안이면 반환을 그 프레임 뒤로
        // 미룬다. 팩터리를 직접 부르면 기록이 읽는 백엔드 테이블(DX11 버퍼 SRV, 기록 상태에 바인딩된 정점 버퍼)을 기록과 동시에 바꾸게 된다.
        _vertex.release();
        _index.release();
        _pUploadedDynamic.reset();
        _meshlets._listMeshlet.clear();
    }

    void MeshRenderData::DeviceBuffer::release()
    {
        if ( IRHIDevice* pLiveDevice = getLiveDevice() )
            pLiveDevice->releaseHandle( _buffer );
        clear();
    }
} // namespace sw

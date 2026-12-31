#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Diagnostics/NanDiagnostic.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIMeshVertexStreams.h"

#include <meshoptimizer.h>

namespace sw
{
    namespace
    {
        /** @brief 스킨 정점 하나의 가중치 원소 셋입니다(mesh_skin.hlsl 과 같은 차례). */
        struct GPUSkinWeight
        {
            float4 _weight{};
            float4 _joint{};      ///< 원본 스켈레톤의 본 번호 그대로다(팔레트 시작은 인스턴스 표가 더한다)
            float4 _deltaRange{}; ///< 이 정점의 모프 차이 (시작, 수). 시작은 이 메시의 차이 안 상대 번호라 풀의 어느 구간으로 옮겨도 그대로다
        };
        static_assert( sizeof( GPUSkinWeight ) == SW_SKIN_FLOAT4_PER_VERTEX * sizeof( float4 ), "가중치는 정점마다 float4 SW_SKIN_FLOAT4_PER_VERTEX 개다(mesh_skin.hlsl)" );

        /** @brief 깊이 패스의 정점 위치를 정하는 값 전부입니다. 바이트가 같은 정점은 정점 셰이더가 비트까지 같은 위치를 낸다. */
        struct DepthVertexKey
        {
            float32        _arrPosition[3]{};
            MeshSkinVertex _skin{};
            uint32         _morphVertex{ 0 }; ///< 모프 차이가 닿는 정점이면 정점 번호 + 1(남과 합치지 않는다), 아니면 0
        };
        static_assert( sizeof( DepthVertexKey ) == 3 * sizeof( float32 ) + sizeof( MeshSkinVertex ) + sizeof( uint32 ), "바이트로 비교하므로 채움 칸이 없어야 한다" );

        struct MeshRenderDataInternal
        {
            /** @brief 그릴 정점 흐름(LOD 0 뒤에 낮은 단계)의 정점마다 위치를 정하는 값을 모읍니다. */
            static vector<DepthVertexKey> makeDepthVertexKeys( const Mesh& mesh, const vector<MeshVertex>& listVertex, const vector<MeshVertex>& listLODVertex )
            {
                vector<DepthVertexKey> listKey( listVertex.size() + listLODVertex.size() );
                const auto             writeKeys = [&listKey]( const vector<MeshVertex>& listSource, const vector<MeshSkinVertex>& listSkin, size_t firstVertex )
                {
                    for ( size_t index = 0; index < listSource.size(); ++index )
                    {
                        DepthVertexKey& key = listKey[firstVertex + index];
                        Memory::copy( key._arrPosition, listSource[index]._arrPosition, sizeof( key._arrPosition ) );
                        if ( listSkin.empty() == false )
                            key._skin = listSkin[index];
                    }
                };
                writeKeys( listVertex, mesh.getSkinVertices(), 0 );
                writeKeys( listLODVertex, mesh.getLODSkinVertices(), listVertex.size() );
                for ( const MeshMorphTarget& target : mesh.getMorphTargets() )
                {
                    for ( const MeshMorphTarget::Delta& delta : target._listDelta )
                    {
                        listKey[delta._vertexIndex]._morphVertex = delta._vertexIndex + 1u;
                    }
                }
                return listKey;
            }

            /** @brief 그릴 인덱스 흐름(LOD 0 뒤에 낮은 단계)을 32 비트 그대로 이어 붙인 사본입니다. */
            static vector<uint32> makeDrawIndices( const Mesh& mesh )
            {
                vector<uint32> listDraw;
                listDraw.reserve( mesh.getDrawIndexCount() );
                listDraw.insert( listDraw.end(), mesh.getIndices().begin(), mesh.getIndices().end() );
                listDraw.insert( listDraw.end(), mesh.getLODIndices().begin(), mesh.getLODIndices().end() );
                return listDraw;
            }

            /**
             * @brief 깊이 전용 인덱스 흐름(`MeshRenderData::getDepthIndexOffset`)을 @p pDestination(`Mesh::getDrawIndexCount` 칸)에 씁니다.
             * @details 따로 그리는 범위(구간 · LOD · LOD 구간)마다 그 범위 안에서만 합치고 순서를 바꾼다. 다른 LOD 의 정점을 가리키지 않고, 어느 범위를 그려도 삼각형 집합이 같다.
             *          GPU 가 정점을 따로 정하는 메시(동적 · VAT · GPU 모프)는 위치 · 스킨만으로 같다고 할 수 없어 그릴 인덱스를 그대로 쓴다.
             *          합치기만 하면 정점 캐시 순서가 갈린 정점에 맞춰져 있어 이득이 작다. 라이브러리도 합친 뒤 `meshopt_optimizeVertexCache` 를 권한다
             *          (https://github.com/zeux/meshoptimizer/blob/v1.3/README.md "Shadow indexing").
             */
            static void writeDepthIndices( const Mesh& mesh, const vector<MeshVertex>& listVertex, const vector<MeshVertex>& listLODVertex, uint16* pDestination )
            {
                const bool bMovedPerVertex = mesh.findVertexAnimation() != nullptr || mesh.isGPUMorphEnabled();
                if ( mesh.isDynamic() || bMovedPerVertex )
                {
                    MeshRenderData::writeShortIndices( mesh, pDestination );
                    return;
                }
                SW_PROFILE_SCOPE( "Asset.Mesh.buildDepthIndices" );
                const uint32         lod0IndexCount = mesh.getIndexCount();
                const uint32         drawIndexCount = mesh.getDrawIndexCount();
                const vector<uint32> listSource     = makeDrawIndices( mesh );

                vector<uint32> listBoundary;
                MeshletSet::collectBoundaries( mesh, listBoundary );
                for ( const uint32 boundary : { 0u, lod0IndexCount, drawIndexCount } )
                {
                    listBoundary.push_back( boundary );
                }
                VectorUtil::sortUnique( listBoundary );

                const vector<DepthVertexKey> listKey = makeDepthVertexKeys( mesh, listVertex, listLODVertex );
                // 메시렛은 인덱스 흐름의 연속 범위다. 순서를 바꾸면 메시렛 인자가 다른 삼각형을 그린다.
                const bool     bReorder = MeshletSet::isEligible( mesh ) == false;
                vector<uint32> listDepth( drawIndexCount );
                for ( size_t range = 0; range + 1 < listBoundary.size(); ++range )
                {
                    const uint32  first  = listBoundary[range];
                    const uint32  count  = listBoundary[range + 1] - first;
                    uint32* const pDepth = listDepth.data() + first;
                    meshopt_generateShadowIndexBuffer( pDepth, listSource.data() + first, count, listKey.data(), listKey.size(), sizeof( DepthVertexKey ), sizeof( DepthVertexKey ) );
                    if ( bReorder )
                        meshopt_optimizeVertexCache( pDepth, pDepth, count, listKey.size() );
                }
                for ( uint32 index = 0; index < drawIndexCount; ++index )
                {
                    pDestination[index] = static_cast<uint16>( listDepth[index] );
                }
            }

            /** @brief 정점 흐름의 한 부분(LOD 0 또는 낮은 단계)의 레스트와 가중치를 @p firstVertex 칸부터 씁니다. */
            static void writeSkinVertices( const vector<MeshVertex>& listVertex, const vector<MeshSkinVertex>& listSkin, uint32 firstVertex, vector<GPUMorphVertex>& inoutListRest,
                                           vector<GPUSkinWeight>& inoutListWeight )
            {
                SW_ASSERT( listVertex.size() == listSkin.size() && firstVertex + listVertex.size() <= inoutListWeight.size() ); // `Mesh::setSkin` · `setLODs` 가 수를 맞춘다
                for ( size_t index = 0; index < listVertex.size(); ++index )
                {
                    inoutListRest[firstVertex + index] = GPUMorphVertex::fromVertex( listVertex[index] );
                    const MeshSkinVertex& skin         = listSkin[index];
                    GPUSkinWeight&        weight       = inoutListWeight[firstVertex + index];
                    weight._weight                     = float4{ skin._arrWeight[0], skin._arrWeight[1], skin._arrWeight[2], skin._arrWeight[3] };
                    weight._joint                      = float4{ static_cast<float32>( skin._arrJoint[0] ), static_cast<float32>( skin._arrJoint[1] ), static_cast<float32>( skin._arrJoint[2] ), static_cast<float32>( skin._arrJoint[3] ) };
                }
            }

            /** @brief 모프 차이를 정점별로 모아 @p pDelta 에 쓰고 정점마다의 (시작, 수)를 가중치에 적습니다. 카운팅 정렬이라 차이를 두 번만 훑는다. */
            static void writeSkinDeltas( const Mesh& mesh, GPUMorphVertex* pDelta, vector<GPUSkinWeight>& inoutListWeight )
            {
                const vector<MeshMorphTarget>& listTarget  = mesh.getMorphTargets();
                const uint32                   vertexCount = mesh.getVertexCount();
                vector<uint32>                 listNext( vertexCount, 0u ); // 정점마다 차이 수, 이어서 다음에 쓸 칸
                for ( const MeshMorphTarget& target : listTarget )
                {
                    for ( const MeshMorphTarget::Delta& delta : target._listDelta )
                    {
                        ++listNext[delta._vertexIndex]; // 번호는 `Mesh::setMorphTargets` 가 정점 범위 안임을 확인했다
                    }
                }
                uint32 start = 0;
                for ( uint32 vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex )
                {
                    const uint32 count                       = listNext[vertexIndex];
                    inoutListWeight[vertexIndex]._deltaRange = float4{ static_cast<float32>( start ), static_cast<float32>( count ), 0.0f, 0.0f };
                    listNext[vertexIndex]                    = start;
                    start += count;
                }
                for ( uint32 targetIndex = 0; targetIndex < static_cast<uint32>( listTarget.size() ); ++targetIndex )
                {
                    for ( const MeshMorphTarget::Delta& delta : listTarget[targetIndex]._listDelta )
                    {
                        GPUMorphVertex& packed = pDelta[listNext[delta._vertexIndex]++];
                        packed._position       = float4{ delta._position, static_cast<float32>( targetIndex ) };
                        packed._normal         = float4{ delta._normal, 0.0f }; // 탄젠트 차이는 없다
                    }
                }
            }
        };
    } // namespace

    MeshRenderData::~MeshRenderData()
    {
        releaseBuffers();
    }

    void MeshRenderData::prepareRHI()
    {
        if ( isRHIValid() == false && _owner.getIndices().empty() == false )
            (void)_owner._cpuVertices.ensureLoaded(); // 실패는 메시가 알렸고, 이어지는 initRHI 가 다시 시도해 올리지 않는다
    }

    void MeshRenderData::writeShortIndices( const Mesh& mesh, uint16* pDestination )
    {
        SW_ASSERT( MeshAssetFormat::getIndexBytes( mesh.getDrawVertexCount() ) == sizeof( uint16 ) );
        for ( const vector<uint32>* pListIndex : { &mesh.getIndices(), &mesh.getLODIndices() } )
        {
            for ( const uint32 index : *pListIndex )
            {
                *pDestination = static_cast<uint16>( index );
                ++pDestination;
            }
        }
    }

    bool MeshRenderData::initRHI( IRHIDevice* pDevice )
    {
        if ( pDevice == nullptr )
            return false;
        // 아직 채우지 않은 메시는 올릴 것이 없어 성공이다. 실패로 세면 그런 메시 하나가 살아 있는 동안의 백엔드 교체가 앱을 끝낸다.
        if ( _owner.getIndices().empty() )
            return true;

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
        const void*    pIndexBytes      = listIndex.data();
        uint32         indexBytes       = indexCount * indexStride;
        uint32         depthIndexOffset = 0;
        if ( indexStride == sizeof( uint16 ) )
        {
            // [그릴 인덱스][깊이 전용 인덱스]. 정점 풀이 둘을 따로 복사하므로 시작이 4 바이트 배수가 되게 짝수 칸으로 맞춘다.
            // 칸 수를 알아 한 번에 잡고 곧바로 쓴다(push_back 은 칸마다 용량 검사 · 경합 표시를 치른다).
            const uint32 spanCount = MathUtil::align( indexCount, 2u );
            VectorUtil::resizeForOverwrite( listShortIndex, static_cast<size_t>( spanCount ) * 2u );
            listShortIndex[spanCount - 1u]      = 0; // 홀수면 맞춤 칸이다. 짝수면 아래에서 덮는다
            listShortIndex[spanCount * 2u - 1u] = 0;
            writeShortIndices( _owner, listShortIndex.data() );
            MeshRenderDataInternal::writeDepthIndices( _owner, listVertex, listLODVertex, listShortIndex.data() + spanCount );
            pIndexBytes      = listShortIndex.data();
            depthIndexOffset = spanCount * indexStride;
            indexBytes       = depthIndexOffset * 2u;
        }
        else if ( listLODIndex.empty() == false )
        {
            listDrawIndex = MeshRenderDataInternal::makeDrawIndices( _owner );
            pIndexBytes   = listDrawIndex.data();
        }
        if ( _owner.hasSkin() && createSkinBuffers( pDevice ) == false )
            return false;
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
            _skinRest.release();
            _skinWeight.release();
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
        _indexStride      = indexStride;
        _depthIndexOffset = depthIndexOffset;
        _owner._cpuVertices.release(); // 팩토리가 초기 내용을 이미 옮겼다(스테이징 · 업로드 큐)
        return true;
    }

    bool MeshRenderData::createSkinBuffers( IRHIDevice* pDevice )
    {
        // 메시를 읽거나 조립한 워커에서 돈다. 스키닝 풀은 여기서 올린 버퍼를 GPU 복사만 하므로 렌더 스레드가 CPU 정점 · 모프 차이를 읽지 않는다.
        SW_PROFILE_SCOPE( "Mesh.createSkinBuffers" );
        const uint32 drawVertexCount = _owner.getDrawVertexCount();
        size_t       deltaCount      = 0;
        for ( const MeshMorphTarget& target : _owner.getMorphTargets() )
        {
            deltaCount += target._listDelta.size();
        }
        const uint32            vertexCount     = _owner.getVertexCount();
        const vector<float4x4>& listInverseBind = _owner.getSkinBinding()._listInverseBind;
        const size_t            boneCount       = listInverseBind.size();
        // [그릴 정점의 레스트][역 바인드][모프 차이]. 역 바인드 하나는 행렬의 0 · 1 · 2 열이고(아핀이라 넷째 열은 싣지 않는다) 원소 하나와 크기가 같다. 팔레트 컴퓨트(skin_palette.hlsl)가 읽는다.
        vector<GPUMorphVertex> listRest( drawVertexCount + boneCount + deltaCount );
        vector<GPUSkinWeight>  listWeight( drawVertexCount );
        for ( size_t boneIndex = 0; boneIndex < boneCount; ++boneIndex )
        {
            const float4x4& inverseBind           = listInverseBind[boneIndex];
            listRest[drawVertexCount + boneIndex] = GPUMorphVertex{ inverseBind.getColumn( 0 ), inverseBind.getColumn( 1 ), inverseBind.getColumn( 2 ) };
        }
#if defined( SW_DO_CHECKS )
        // 곱은 GPU 가 하므로 깨진 역 바인드는 여기서 알린다. 셰이더는 NaN 정점을 조용히 버린다.
        const size_t nonFiniteBone = NanDiagnostic::findFirstNonFinite( listInverseBind.data(), boneCount );
        if ( nonFiniteBone < boneCount )
            SW_LOG_ERROR_ID( "Mesh.NonFiniteInverseBind", "메시 '%#' 의 역 바인드 행렬 %# 번이 유한하지 않습니다 - 그 본을 따르는 정점이 사라집니다", _owner.getSourceAsset().str(), nonFiniteBone );
#endif
        MeshRenderDataInternal::writeSkinVertices( _owner._cpuVertices.getVertices(), _owner.getSkinVertices(), 0, listRest, listWeight );
        MeshRenderDataInternal::writeSkinVertices( _owner._cpuVertices.getLODVertices(), _owner.getLODSkinVertices(), vertexCount, listRest, listWeight );
        if ( deltaCount > 0 )
            MeshRenderDataInternal::writeSkinDeltas( _owner, listRest.data() + drawVertexCount + boneCount, listWeight );

        // 정점 버퍼 종류로 만든다. 첫 내용이 제출 맨 앞에서 올라가 같은 프레임의 복사가 읽고, 다섯 백엔드가 복사 원본으로 받는다(정점 풀이 정점 버퍼를 복사하는 길과 같다).
        RHIBufferDesc restDesc{};
        restDesc._type         = RHIBufferType::Vertex;
        restDesc._sizeBytes    = static_cast<uint32>( listRest.size() * sizeof( GPUMorphVertex ) );
        restDesc._pInitialData = listRest.data();
        RHIBufferDesc weightDesc{};
        weightDesc._type         = RHIBufferType::Vertex;
        weightDesc._sizeBytes    = static_cast<uint32>( listWeight.size() * sizeof( GPUSkinWeight ) );
        weightDesc._pInitialData = listWeight.data();
        _skinRest.attach( pDevice, pDevice->createBuffer( RHIResourceCreateKey{}, restDesc ) );
        _skinWeight.attach( pDevice, pDevice->createBuffer( RHIResourceCreateKey{}, weightDesc ) );
        if ( _skinRest.isResident() && _skinWeight.isResident() )
            return true;
        SW_LOG_ERROR_ID( "Mesh.CreateSkinBufferFailed", "createBuffer(skin rest / weight) failed (%# verts, %# morph deltas)", drawVertexCount, deltaCount );
        _skinRest.release();
        _skinWeight.release();
        return false;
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
        _skinRest.clear();
        _skinWeight.clear();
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
        _skinRest.release();
        _skinWeight.release();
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

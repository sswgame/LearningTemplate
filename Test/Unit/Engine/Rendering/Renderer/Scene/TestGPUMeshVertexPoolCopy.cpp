/**
 * @file TestGPUMeshVertexPoolCopy.cpp
 * @brief 정점 풀이 CPU 사본 대신 렌더 프록시 정점 · 인덱스 버퍼에서 GPU 복사로 채우는가(감사 R-15 후속 1)입니다 — 복사는 쌓였다가 프레임 업로드 단계가 기록한다.
 * @details 디바이스 · 리스트는 가짜(`FakeRHIDevice.h`)이고 팩토리는 버퍼 핸들만 내는 `test::FakeRHIDevice` 다. 복사 내용이 아니라 원본 · 도착 · 오프셋 · 크기를 본다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/array.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIMeshVertexStreams.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Renderer/Scene/GPUMeshVertexPool.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshTestShapes.h"
#include "Unit/Engine/Rendering/Graphics/RHI/ContentRecordingRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUMeshVertexPoolTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestGPUMeshVertexPoolCopy )

using namespace sw;

namespace
{
    constexpr uint32 kMaxPoolVertices = 4u * 1024u * 1024u; // 엔진 설정 `_render._meshPoolMaxVertices` 의 값

    using Shapes = test::MeshTestShapes;

    /** @brief 정점 풀에 올라간 메시 하나의 그릴 인덱스와 깊이 전용 인덱스입니다. */
    struct PooledIndices
    {
        vector<uint32> _listDraw;
        vector<uint32> _listDepth;
    };

    /** @brief @p mesh 를 프록시 → 풀 복사로 올리고 두 인덱스 버퍼의 그 메시 구간을 읽습니다. */
    PooledIndices readPooledIndices( Mesh& mesh )
    {
        test::ContentRecordingRHIDevice device;
        SW_EXPECT_TRUE( mesh.getRenderData().initRHI( &device ) );
        GPUMeshVertexPool pool{ mesh.getVertexFormat() };
        SW_EXPECT_TRUE( pool.update( &device, vector<Mesh*>{ &mesh }, kMaxPoolVertices ) );
        test::FakeRHICommandList list{ 0 };
        pool.recordPendingCopies( list, device );
        device.applyCopies( list );
        const uint32 firstIndex = pool.getPlacementOf( &mesh )._firstIndex;
        const auto   readStream = [&]( RHIBufferHandle buffer )
        {
            vector<uint32> listIndex;
            for ( uint32 index = 0; index < mesh.getDrawIndexCount(); ++index )
            {
                listIndex.push_back( device.read<uint16>( buffer, static_cast<size_t>( firstIndex + index ) * GPUMeshVertexPool::kIndexStride ) );
            }
            return listIndex;
        };
        PooledIndices result{ readStream( pool.getIndexBuffer() ), readStream( pool.getDepthIndexBuffer() ) };
        pool.release( &device );
        mesh.getRenderData().releaseRHI( &device );
        return result;
    }

    size_t countUnique( vector<uint32> listIndex )
    {
        VectorUtil::sortUnique( listIndex );
        return listIndex.size();
    }

    /** @brief 삼각형마다 모서리 셋의 위치(감는 순서 그대로)를 정렬한 목록입니다. 순서만 바뀐 인덱스끼리 같다. */
    vector<array<float32, 9>> makeSortedTriangles( const Mesh& mesh, const vector<uint32>& listIndex )
    {
        const vector<MeshVertex>& listVertex    = mesh.getCPUView().getVertices();
        const vector<MeshVertex>& listLODVertex = mesh.getCPUView().getLODVertices();
        vector<array<float32, 9>> listTriangle( listIndex.size() / 3 );
        for ( size_t corner = 0; corner < listIndex.size(); ++corner )
        {
            const size_t      index  = listIndex[corner];
            const MeshVertex& vertex = index < listVertex.size() ? listVertex[index] : listLODVertex[index - listVertex.size()];
            Memory::copy( &listTriangle[corner / 3][corner % 3 * 3], vertex._arrPosition, sizeof( vertex._arrPosition ) );
        }
        VectorUtil::sort( listTriangle );
        return listTriangle;
    }

    /** @brief 두 삼각형이 정점을 나눠 쓰지 않는 사각형입니다. 정점 3 · 4 는 0 · 2 와 위치만 같고 UV 가 다르다(고유 정점 6, 고유 위치 4). */
    shared_ptr<Mesh> makeSplitQuad()
    {
        const vector<MeshVertex> listQuad = Shapes::makeQuadVertices();
        vector<MeshVertex>       listVertex{ listQuad[0], listQuad[1], listQuad[2], listQuad[0], listQuad[2], listQuad[3] };
        listVertex[3]._arrUV[0] += 0.25f;
        listVertex[4]._arrUV[0] += 0.25f;
        const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        SW_EXPECT_TRUE( mesh->setGeometry( std::move( listVertex ), vector<uint32>{ 0u, 1u, 2u, 3u, 4u, 5u } ) );
        return mesh;
    }
} // namespace

/**
 * @brief [GPUMeshVertexPoolCopyTest] 프록시 버퍼가 있는 메시는 풀에 GPU 복사(위치 · 속성 두 구간과 인덱스)로 들고, 복사는 프레임 업로드 단계가 기록할 때까지 쌓인다
 * @details 변이: 풀이 CPU 정점으로 쓰면 복사가 쌓이지 않고 스테이징 갱신 수가 오른다. 속성 구간 원본 오프셋을 0 으로 두면 둘째 복사 단언이 진다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, ProxyMeshFillsByGPUCopy )
{
    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> mesh = Shapes::makeTriangle();
    SW_REQUIRE_TRUE( mesh->getRenderData().initRHI( &device ) );
    const RHIBufferHandle proxy = mesh->getRenderData().getVertexBuffer();

    GPUMeshVertexPool pool{ MeshVertexFormat::Packed };
    SW_REQUIRE_TRUE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) );
    SW_EXPECT_EQUAL( 1u, device._gpuVertexBufferCount ); // 풀 정점 버퍼는 GPU 전용이다
    SW_EXPECT_EQUAL( 0u, device._bufferUpdateCount );    // CPU 정점을 올리지 않았다
    SW_EXPECT_EQUAL( 2u, GPUMeshVertexPoolTestAccess::getPendingCopyCount( pool ) );

    test::FakeRHICommandList list{ 0 };
    pool.recordPendingCopies( list, device );
    SW_EXPECT_EQUAL( 0u, GPUMeshVertexPoolTestAccess::getPendingCopyCount( pool ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), list._listBufferCopy.size() );
    const GPUMeshVertexPool::Placement          placement = pool.getPlacementOf( mesh.get() );
    const test::FakeRHICommandList::BufferCopy& position  = list._listBufferCopy[0];
    const test::FakeRHICommandList::BufferCopy& attribute = list._listBufferCopy[1];
    SW_EXPECT_EQUAL( proxy, position._source );
    SW_EXPECT_EQUAL( pool.getVertexBuffer(), position._destination );
    SW_EXPECT_EQUAL( uint64{ 0 }, position._sourceOffset );
    SW_EXPECT_EQUAL( static_cast<uint64>( placement._baseVertex ) * constant::render::kMeshPositionStride, position._destinationOffset );
    SW_EXPECT_EQUAL( uint64{ 3 } * constant::render::kMeshPositionStride, position._sizeBytes );
    SW_EXPECT_EQUAL( static_cast<uint64>( mesh->getAttributeStreamOffset() ), attribute._sourceOffset );
    SW_EXPECT_EQUAL( static_cast<uint64>( pool.getAttributeOffset() ) + static_cast<uint64>( placement._baseVertex ) * constant::render::MeshVertexTable::getMeshAttributeStride( MeshVertexFormat::Packed ),
                     attribute._destinationOffset );
    const test::FakeRHICommandList::BufferCopy& index = list._listBufferCopy[2];
    SW_EXPECT_EQUAL( mesh->getRenderData().getIndexBuffer(), index._source );
    SW_EXPECT_EQUAL( pool.getIndexBuffer(), index._destination );
    SW_EXPECT_EQUAL( static_cast<uint64>( placement._firstIndex ) * GPUMeshVertexPool::kIndexStride, index._destinationOffset );
    SW_EXPECT_EQUAL( uint64{ 4 } * GPUMeshVertexPool::kIndexStride, index._sizeBytes ); // 인덱스 셋을 4 바이트 배수로 올렸다
    const test::FakeRHICommandList::BufferCopy& depthIndex = list._listBufferCopy[3]; // 깊이 전용 인덱스 — 같은 프록시 버퍼의 뒤 구간이 같은 자리로 간다
    SW_EXPECT_EQUAL( pool.getDepthIndexBuffer(), depthIndex._destination );
    SW_EXPECT_EQUAL( uint64{ 4 } * GPUMeshVertexPool::kIndexStride, depthIndex._sourceOffset );
    SW_EXPECT_EQUAL( index._destinationOffset, depthIndex._destinationOffset );
    SW_EXPECT_EQUAL( list._transitionCount, 12u ); // 정점 버퍼 쌍과 두 인덱스 버퍼 쌍마다 앞 둘 + 뒤 둘 — 원본 · 도착이 같은 잇따른 복사 둘이 전이 한 쌍을 나눠 쓴다
    pool.release( &device );
    mesh->getRenderData().releaseRHI( &device );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 복사를 기록하기 전에 나간 메시의 복사는 버린다 — 그 구간을 받은 다른 메시의 내용을 뒤늦게 덮지 않는다
 * @details 그리지 않는 프레임(`FrameRenderer::executePacketWithoutDrawing`)은 풀을 고치기만 하고 복사를 기록하지 않는다. 변이: 항목을 내릴 때 쌓인 복사를 남기면 A 의 복사 둘이 남아 진다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, CopiesOfARemovedMeshAreDropped )
{
    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> meshA = Shapes::makeTriangle();
    const shared_ptr<Mesh> meshB = Shapes::makeTriangle();
    for ( const shared_ptr<Mesh>& mesh : { meshA, meshB } )
    {
        SW_REQUIRE_TRUE( mesh->getRenderData().initRHI( &device ) );
    }
    GPUMeshVertexPool pool{ MeshVertexFormat::Packed };
    SW_REQUIRE_TRUE( pool.update( &device, vector<Mesh*>{ meshA.get() }, kMaxPoolVertices ) ); // 기록하지 않는 프레임
    SW_EXPECT_EQUAL( 2u, GPUMeshVertexPoolTestAccess::getPendingCopyCount( pool ) );
    SW_REQUIRE_TRUE( pool.update( &device, vector<Mesh*>{ meshB.get() }, kMaxPoolVertices ) ); // A 가 나가고 B 가 들어온다
    SW_EXPECT_EQUAL( 2u, GPUMeshVertexPoolTestAccess::getPendingCopyCount( pool ) );
    test::FakeRHICommandList list{ 0 };
    pool.recordPendingCopies( list, device );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), list._listBufferCopy.size() );
    for ( const test::FakeRHICommandList::BufferCopy& copy : list._listBufferCopy )
    {
        SW_EXPECT_TRUE( copy._source == meshB->getRenderData().getVertexBuffer() || copy._source == meshB->getRenderData().getIndexBuffer() );
    }
    pool.release( &device );
    for ( const shared_ptr<Mesh>& mesh : { meshA, meshB } )
    {
        mesh->getRenderData().releaseRHI( &device );
    }
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 프록시가 없는 메시(동적 메시)는 CPU 정점을 스테이징으로 올린다 — GPU 복사는 쌓이지 않는다
 * @details 변이: 프록시가 없는데도 복사를 쌓으면 원본 0 의 복사가 생겨 첫 단언이 진다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, MeshWithoutProxyUploadsCPUVertices )
{
    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> mesh = Shapes::makeTriangle();

    GPUMeshVertexPool pool{ MeshVertexFormat::Packed };
    SW_REQUIRE_TRUE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) );
    SW_EXPECT_EQUAL( 0u, GPUMeshVertexPoolTestAccess::getPendingCopyCount( pool ) );
    SW_EXPECT_EQUAL( 3u, device._bufferUpdateCount ); // 인덱스 둘(그릴 · 깊이 전용) + 정점
    pool.release( &device );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 스테이징이 모자라 정점 갱신이 `Busy` 면 그 메시는 자리를 놓고, 집합이 같은 다음 update 가 다시 채운다
 * @details 변이: `Busy` 를 보지 않으면 첫 update 뒤에도 자리가 남아(빈 구간을 그린다) 첫 단언이 지고, 다시 내기 깃발을 빠뜨리면 둘째 update 가 false 라 진다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, BusyUploadIsResubmittedNextUpdate )
{
    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> mesh = Shapes::makeTriangle(); // 프록시가 없다 — CPU 정점을 스테이징으로 올린다

    GPUMeshVertexPool pool{ MeshVertexFormat::Packed };
    device._bufferUpdateResult = RHISubmitResult::Busy;
    SW_REQUIRE_TRUE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) );
    SW_EXPECT_TRUE( pool.getPlacementOf( mesh.get() )._baseVertex == kInvalidPoolBase );
    SW_EXPECT_EQUAL( 0u, GPUMeshVertexPoolTestAccess::getVertexCount( pool ) );

    device._bufferUpdateResult = RHISubmitResult::Accepted;
    SW_EXPECT_TRUE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) );
    SW_EXPECT_TRUE( pool.getPlacementOf( mesh.get() )._baseVertex != kInvalidPoolBase );
    SW_EXPECT_EQUAL( 3u, GPUMeshVertexPoolTestAccess::getVertexCount( pool ) );
    pool.release( &device );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 들어온 메시 일부만 자리를 받고 풀이 차 다시 꾸리면, 자리만 받은 메시는 옛 풀이 아니라 자기 프록시에서 채운다
 * @details 플레이 아웃 뒤 지형 청크가 한꺼번에 들어와 엉뚱한 기하를 그리던 결함(editor.flow_terrain afterplay)이다 — 자리만 받고 채우지 않은 메시를
 *          다시 꾸리기가 "옛 풀에 있는 메시" 로 보고 옛 풀의 빈 구간(남이 쓰던 내용)을 복사했다.
 *          변이: placeAddedMeshes 의 실패 길에서 자리를 지우지 않으면 옛 풀을 원본으로 한 복사가 넷(A 둘 + B 둘)이 되어 진다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, PartlyPlacedMeshesRefillFromTheirProxyOnRepack )
{
    test::FakeRHIDevice    device;
    constexpr uint32       kWide = 30000u; // 첫 용량은 최소 용량(64 Ki 정점) — 둘은 들고 셋째는 못 든다
    const shared_ptr<Mesh> meshA = Shapes::makeWideMesh( kWide );
    const shared_ptr<Mesh> meshB = Shapes::makeWideMesh( kWide );
    const shared_ptr<Mesh> meshC = Shapes::makeWideMesh( kWide );
    for ( const shared_ptr<Mesh>& mesh : { meshA, meshB, meshC } )
    {
        SW_REQUIRE_TRUE( mesh->getRenderData().initRHI( &device ) );
    }
    GPUMeshVertexPool pool{ MeshVertexFormat::Packed };
    SW_REQUIRE_TRUE( pool.update( &device, vector<Mesh*>{ meshA.get() }, kMaxPoolVertices ) );
    test::FakeRHICommandList firstList{ 0 };
    pool.recordPendingCopies( firstList, device );
    const RHIBufferHandle oldPool = pool.getVertexBuffer();

    SW_REQUIRE_TRUE( pool.update( &device, vector<Mesh*>{ meshA.get(), meshB.get(), meshC.get() }, kMaxPoolVertices ) );
    SW_REQUIRE_TRUE( pool.getVertexBuffer() != oldPool ); // 다시 꾸렸다
    test::FakeRHICommandList list{ 0 };
    pool.recordPendingCopies( list, device );
    uint32 fromOldPool = 0;
    uint32 fromProxyB  = 0;
    for ( const test::FakeRHICommandList::BufferCopy& copy : list._listBufferCopy )
    {
        fromOldPool += copy._source == oldPool ? 1u : 0u;
        fromProxyB += copy._source == meshB->getRenderData().getVertexBuffer() ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 2u, fromOldPool ); // A 의 위치 · 속성 구간만 옛 풀에서 옮긴다
    SW_EXPECT_EQUAL( 2u, fromProxyB );  // B 는 자리만 받았던 메시 — 자기 프록시에서 채운다
    pool.release( &device );
    for ( const shared_ptr<Mesh>& mesh : { meshA, meshB, meshC } )
    {
        mesh->getRenderData().releaseRHI( &device );
    }
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 같은 주소의 새 내용(지워진 자리의 새 메시 · setGeometry)은 캐시 적중이 아니다 — 풀이 새 내용을 다시 채운다
 * @details 풀의 키는 주소가 아니라 내용 토큰(`Mesh::getContentID`)이다. 같은 객체에 새 기하를 주면 주소는 같고 토큰만 바뀐다 — 지워진 메시 자리에 새 메시가 온 것과 같은 모양이다.
 *          변이: 키를 주소로 두고 토큰 비교를 빠뜨리면 둘째 update 가 바뀐 것이 없다고 보고(false) 스테이징 갱신이 늘지 않는다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, NewContentAtSameAddressIsNotACacheHit )
{
    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> mesh = Shapes::makeTriangle();

    GPUMeshVertexPool pool{ MeshVertexFormat::Packed };
    SW_REQUIRE_TRUE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) );
    SW_EXPECT_EQUAL( 3u, device._bufferUpdateCount );
    SW_EXPECT_FALSE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) ); // 같은 내용 — 올릴 것이 없다

    const Mesh* const  pAddress = mesh.get();
    vector<MeshVertex> listVertex( 3 );
    listVertex[1]._arrPosition[0] = 2.0f;
    listVertex[2]._arrPosition[1] = 2.0f;
    SW_REQUIRE_TRUE( mesh->setGeometry( std::move( listVertex ), vector<uint32>{ 0, 1, 2 } ) );
    SW_REQUIRE_TRUE( mesh.get() == pAddress );
    SW_EXPECT_TRUE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) );
    SW_EXPECT_EQUAL( 6u, device._bufferUpdateCount ); // 새 내용을 다시 올렸다(새 자리의 인덱스 둘 + 정점)
    SW_EXPECT_TRUE( pool.getPlacementOf( mesh.get() )._baseVertex != kInvalidPoolBase );
    SW_EXPECT_EQUAL( 3u, GPUMeshVertexPoolTestAccess::getVertexCount( pool ) ); // 옛 내용의 구간은 돌려받았다
    pool.release( &device );
}

/** @brief [GPUMeshVertexPoolCopyTest] 정점 상한은 부르는 쪽이 준 설정 값이다 — 상한을 넘는 메시는 들어가지 못하고(자기 버퍼로 그린다) 상한을 올리면 들어간다 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, LimitComesFromTheCaller )
{
    test::FakeRHIDevice    device;
    constexpr uint32       kSmallLimit = 64u * 1024u;
    const shared_ptr<Mesh> meshA       = Shapes::makeWideMesh( 40000u );
    const shared_ptr<Mesh> meshB       = Shapes::makeWideMesh( 40000u );
    const vector<Mesh*>    listMesh{ meshA.get(), meshB.get() };
    const auto             countPlaced = [&listMesh]( const GPUMeshVertexPool& pool )
    {
        uint32 placedCount = 0;
        for ( const Mesh* pMesh : listMesh )
        {
            placedCount += pool.getPlacementOf( pMesh )._baseVertex != kInvalidPoolBase ? 1u : 0u;
        }
        return placedCount;
    };
    SW_EXPECT_LOG( "GPUMeshVertexPool.VertexPoolFullVertices" );
    GPUMeshVertexPool small{ MeshVertexFormat::Packed };
    (void)small.update( &device, listMesh, kSmallLimit );
    SW_EXPECT_EQUAL( 1u, countPlaced( small ) );
    GPUMeshVertexPool large{ MeshVertexFormat::Packed };
    (void)large.update( &device, listMesh, kMaxPoolVertices );
    SW_EXPECT_EQUAL( 2u, countPlaced( large ) );
    small.release( &device );
    large.release( &device );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 풀이 커져도 있던 메시의 인덱스를 다시 올리지 않고, 옮긴 인덱스는 메시의 것과 같다
 * @details 예전에는 다시 꾸릴 때마다 모든 메시의 CPU 인덱스를 용량만큼 이어 붙여 새 버퍼의 첫 내용으로 올렸다(RT.GPUScene.vertexPool 의 튀는 프레임).
 *          프록시가 있는 메시 · 없는 메시 · 동적 메시가 섞여 있다. 변이: 다시 꾸리기가 CPU 인덱스를 올리면 바이트 단언이, 옛 자리를 잘못 읽으면 내용 단언이 진다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, GrowingThePoolCopiesIndicesFromTheOldPool )
{
    test::ContentRecordingRHIDevice device;
    const auto                      makeMesh = []( uint32 vertexCount, vector<uint32> listIndex )
    {
        const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        SW_EXPECT_TRUE( mesh->setGeometry( vector<MeshVertex>( vertexCount ), std::move( listIndex ) ) );
        return mesh;
    };
    const shared_ptr<Mesh> proxyMesh   = makeMesh( 30000u, { 29999u, 7u, 1u } );
    const shared_ptr<Mesh> cpuOnly   = makeMesh( 4u, { 3u, 1u, 0u, 2u, 0u, 3u } );
    const shared_ptr<Mesh> dynamic   = Mesh::create( MeshCPUAccess::Keep );
    const shared_ptr<Mesh> lateMesh  = makeMesh( 40000u, { 39999u, 5u, 6u } );
    const auto             drawFrame = [&device]( GPUMeshVertexPool& pool )
    {
        test::FakeRHICommandList list{ 0 };
        pool.recordPendingCopies( list, device );
        device.applyCopies( list );
    };
    SW_REQUIRE_TRUE( dynamic->setDynamicVertices( vector<MeshVertex>( 3 ) ) );
    SW_REQUIRE_TRUE( proxyMesh->getRenderData().initRHI( &device ) );
    SW_REQUIRE_TRUE( lateMesh->getRenderData().initRHI( &device ) );

    GPUMeshVertexPool pool{ MeshVertexFormat::Packed };
    vector<Mesh*>     listMesh{ proxyMesh.get(), cpuOnly.get(), dynamic.get() };
    SW_REQUIRE_TRUE( pool.update( &device, listMesh, kMaxPoolVertices ) );
    drawFrame( pool );
    const RHIBufferHandle oldIndexBuffer = pool.getIndexBuffer();

    const uint64 bytesBefore = device._bufferUpdateBytes;
    listMesh.push_back( lateMesh.get() );
    SW_REQUIRE_TRUE( pool.update( &device, listMesh, kMaxPoolVertices ) );
    drawFrame( pool );
    SW_REQUIRE_TRUE( pool.getIndexBuffer() != oldIndexBuffer ); // 첫 용량(64 Ki 정점)을 넘어 다시 꾸렸다
    SW_EXPECT_EQUAL( bytesBefore, device._bufferUpdateBytes );
    for ( const Mesh* pMesh : listMesh )
    {
        const uint32 firstIndex = pool.getPlacementOf( pMesh )._firstIndex;
        SW_REQUIRE_TRUE( firstIndex != kInvalidPoolBase );
        const vector<uint32>& listIndex = pMesh->getIndices();
        SW_REQUIRE_TRUE( device.getContentBytes( pool.getIndexBuffer() ) >= ( firstIndex + listIndex.size() ) * GPUMeshVertexPool::kIndexStride );
        for ( size_t index = 0; index < listIndex.size(); ++index )
        {
            SW_EXPECT_EQUAL( listIndex[index], static_cast<uint32>( device.read<uint16>( pool.getIndexBuffer(), ( firstIndex + index ) * GPUMeshVertexPool::kIndexStride ) ) );
        }
    }
    pool.release( &device );
    proxyMesh->getRenderData().releaseRHI( &device );
    lateMesh->getRenderData().releaseRHI( &device );
}

/** @brief [GPUMeshVertexPoolCopyTest] 풀 인덱스는 uint16 이라 그릴 정점이 65536 개인 메시까지 담고, 하나라도 넘으면 담지 않는다(자기 uint32 버퍼로 그린다) */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, OnlyShortIndexMeshesEnterThePool )
{
    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> fits  = Shapes::makeWideMesh( 65536u );
    const shared_ptr<Mesh> large = Shapes::makeWideMesh( 65537u );
    GPUMeshVertexPool      pool{ MeshVertexFormat::Packed };
    SW_REQUIRE_TRUE( pool.update( &device, vector<Mesh*>{ fits.get(), large.get() }, kMaxPoolVertices ) );
    SW_EXPECT_TRUE( pool.getPlacementOf( fits.get() )._baseVertex != kInvalidPoolBase );
    SW_EXPECT_TRUE( pool.getPlacementOf( large.get() )._baseVertex == kInvalidPoolBase );
    pool.release( &device );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 동적 메시는 정점이 바뀌어도 같은 구간을 지키고, 바뀐 벌만 한 번 덮어 올린다
 * @details 변이: 갱신이 내용 토큰을 바꾸면 둘째 update 가 true 가 되고, 같은 벌을 다시 올리면 갱신 수 단언이 진다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, DynamicMeshOverwritesItsSpan )
{
    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( vector<MeshVertex>( 3 ) ) );

    GPUMeshVertexPool pool{ MeshVertexFormat::Packed };
    SW_REQUIRE_TRUE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) );
    const uint32 baseVertex = pool.getPlacementOf( mesh.get() )._baseVertex;
    SW_REQUIRE_TRUE( baseVertex != kInvalidPoolBase );
    const uint32 afterPlace = device._bufferUpdateCount; // 자리만 받았다(정점은 아직 없다)

    vector<GPUDynamicMesh> listDynamic{ GPUDynamicMesh{ mesh.get(), mesh->getDynamicVertices() } };
    SW_EXPECT_TRUE( pool.uploadDynamicVertices( device, listDynamic ) );
    SW_EXPECT_FALSE( pool.uploadDynamicVertices( device, listDynamic ) ); // 같은 벌
    SW_EXPECT_EQUAL( afterPlace + 1u, device._bufferUpdateCount );

    SW_REQUIRE_TRUE( mesh->setDynamicVertices( vector<MeshVertex>( 3 ) ) );
    SW_EXPECT_FALSE( mesh->setDynamicVertices( vector<MeshVertex>( 6 ) ) ); // 수가 다르면 새 메시를 만든다
    SW_EXPECT_FALSE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) );
    listDynamic[0]._pVertices = mesh->getDynamicVertices();
    SW_EXPECT_TRUE( pool.uploadDynamicVertices( device, listDynamic ) );
    SW_EXPECT_EQUAL( afterPlace + 2u, device._bufferUpdateCount );
    SW_EXPECT_EQUAL( baseVertex, pool.getPlacementOf( mesh.get() )._baseVertex );
    SW_EXPECT_EQUAL( 0u, GPUMeshVertexPoolTestAccess::getPendingCopyCount( pool ) );
    pool.release( &device );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 위치만 받은 동적 메시는 정점 풀에 첫 기하를 한 번 올리고, 뒤 갱신은 바이트 없이 벌만 바꿔 배치 표의 경계를 다시 올리게 한다
 * @details 변이: 갱신마다 정점을 올리면 갱신 수가 늘고, 벌만 바꾼 것을 알리지 않으면 셋째 호출이 false 라 컬링이 옛 경계를 쓴다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, PositionUpdatesDoNotUploadVertices )
{
    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    mesh->enableGPUNormalRebuild();
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( vector<MeshVertex>( 6 ) ) );
    SW_REQUIRE_TRUE( mesh->setDynamicPositions( vector<float3>( 3 ), float4x4::Identity ) ); // 처음 올리기 전에 이미 위치만 든 벌이다

    GPUMeshVertexPool pool{ MeshVertexFormat::Packed };
    SW_REQUIRE_TRUE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) );
    const uint32           afterPlace = device._bufferUpdateCount;
    vector<GPUDynamicMesh> listDynamic{ GPUDynamicMesh{ mesh.get(), mesh->getDynamicVertices() } };
    SW_EXPECT_TRUE( pool.uploadDynamicVertices( device, listDynamic ) );
    SW_EXPECT_EQUAL( afterPlace + 1u, device._bufferUpdateCount );

    SW_REQUIRE_TRUE( mesh->setDynamicPositions( vector<float3>( 3, float3{ 1.0f, 2.0f, 3.0f } ), float4x4::Identity ) );
    listDynamic[0]._pVertices = mesh->getDynamicVertices();
    SW_EXPECT_TRUE( pool.uploadDynamicVertices( device, listDynamic ) );
    SW_EXPECT_FALSE( pool.uploadDynamicVertices( device, listDynamic ) ); // 같은 벌
    SW_EXPECT_EQUAL( afterPlace + 1u, device._bufferUpdateCount );
    pool.release( &device );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 바뀐 동적 메시 여럿은 갱신 한 번에 올라가고, 구간마다의 바이트는 그 메시를 직렬로 한 번에 쓴 스트림과 같다
 * @details 가운데 메시는 채우기 구간 둘로 나뉜다. 변이: 메시 블록의 시작 · 구간의 첫 정점 · 속성 구간의 시작 가운데 하나를 빠뜨리면 바이트가 어긋나고, 메시마다 올리면 갱신 수가 셋이다.
 *          `Busy` 를 보지 않고 올린 벌로 적으면 빈 구간의 자리가 남아 둘째 묶음의 단언이 진다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, DynamicMeshesFillTheirSpansInOneUpload )
{
    test::ContentRecordingRHIDevice device;
    const uint32                    arrVertexCount[3] = { 3u, kPoolFillChunkVertices + 902u, 6u }; // 삼각형 목록이라 3 의 배수다
    vector<shared_ptr<Mesh>>        listOwned;
    vector<Mesh*>                   listMesh;
    vector<GPUDynamicMesh>          listDynamic;
    float32                         nextValue = 1.0f;
    for ( const uint32 vertexCount : arrVertexCount )
    {
        vector<MeshVertex> listVertex( vertexCount );
        for ( MeshVertex& vertex : listVertex )
        {
            vertex._arrPosition[0] = nextValue;
            vertex._arrUV[1]       = nextValue;
            nextValue += 1.0f;
        }
        const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        SW_REQUIRE_TRUE( mesh->setDynamicVertices( std::move( listVertex ) ) );
        listOwned.push_back( mesh );
        listMesh.push_back( mesh.get() );
        listDynamic.push_back( GPUDynamicMesh{ mesh.get(), mesh->getDynamicVertices() } );
    }

    GPUMeshVertexPool pool{ MeshVertexFormat::Packed };
    SW_REQUIRE_TRUE( pool.update( &device, listMesh, kMaxPoolVertices ) );
    device._bufferUpdateResult = RHISubmitResult::Busy;
    SW_EXPECT_TRUE( pool.uploadDynamicVertices( device, listDynamic ) );
    for ( const Mesh* pMesh : listMesh )
    {
        SW_EXPECT_EQUAL( kInvalidPoolBase, pool.getPlacementOf( pMesh )._baseVertex );
    }

    device._bufferUpdateResult = RHISubmitResult::Accepted;
    SW_REQUIRE_TRUE( pool.update( &device, listMesh, kMaxPoolVertices ) );
    const uint32 beforeUpload = device._bufferUpdateCount;
    SW_EXPECT_TRUE( pool.uploadDynamicVertices( device, listDynamic ) );
    SW_EXPECT_EQUAL( beforeUpload + 1u, device._bufferUpdateCount );

    const uint32 attributeStride = constant::render::MeshVertexTable::getMeshAttributeStride( MeshVertexFormat::Packed );
    for ( const GPUDynamicMesh& dynamicMesh : listDynamic )
    {
        const vector<MeshVertex>& listVertex = dynamicMesh._pVertices->_listVertex;
        const uint32              count      = static_cast<uint32>( listVertex.size() );
        vector<uint8>             listExpected( RHIMeshVertexStreams::computeBufferBytes( MeshVertexFormat::Packed, count ) );
        RHIMeshVertexStreams::write( MeshVertexFormat::Packed, listVertex.data(), count, 0, count, listExpected.data() );

        const uint32 baseVertex = pool.getPlacementOf( dynamicMesh._pMesh )._baseVertex;
        SW_REQUIRE_TRUE( baseVertex != kInvalidPoolBase );
        const size_t positionBytes   = RHIMeshVertexStreams::computeAttributeOffset( count );
        const size_t positionOffset  = static_cast<size_t>( baseVertex ) * constant::render::kMeshPositionStride;
        const size_t attributeOffset = pool.getAttributeOffset() + static_cast<size_t>( baseVertex ) * attributeStride;
        SW_REQUIRE_TRUE( device.getContentBytes( pool.getVertexBuffer() ) >= attributeOffset + static_cast<size_t>( count ) * attributeStride );
        const uint8* const pContent = device._mapContent.find( pool.getVertexBuffer() )->second.data();
        SW_EXPECT_EQUAL( 0, Memory::compare( pContent + positionOffset, listExpected.data(), positionBytes ) );
        SW_EXPECT_EQUAL( 0, Memory::compare( pContent + attributeOffset, listExpected.data() + positionBytes, static_cast<size_t>( count ) * attributeStride ) );
    }
    pool.release( &device );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 동적 메시의 `getVertices` 는 처음 정점 그대로이고 지금 모양은 `getCurrentVertices` 다. 동적 메시는 기하 · 스킨 · LOD 를 거절한다
 * @details 변이: `getVertices` 가 벌을 따라가면 렌더 스레드가 게임 스레드의 값을 읽고, 거절이 없으면 `setLODs` 가 내용 토큰 · 구간 크기를 바꾼다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, DynamicMeshKeepsItsFirstGeometry )
{
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    vector<MeshVertex>     listVertex( 3 );
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( vector<MeshVertex>( listVertex ) ) );
    listVertex[0].setPosition( float3{ 1.0f, 0.0f, 0.0f } );
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( std::move( listVertex ) ) );
    SW_EXPECT_NEAR( 0.0f, mesh->getCPUView().getVertices()[0]._arrPosition[0], 1.0e-6f );
    vector<MeshVertex> listScratch;
    SW_EXPECT_NEAR( 1.0f, mesh->getCPUView().getCurrentVertices( listScratch )[0]._arrPosition[0], 1.0e-6f );

    SW_EXPECT_LOG( "Mesh.DynamicMeshRefusesChange" );
    const IdentityToken contentID = mesh->getContentID();
    SW_EXPECT_FALSE( mesh->setGeometry( vector<MeshVertex>( 3 ), vector<uint32>{ 0u, 1u, 2u } ) );
    SW_EXPECT_FALSE( mesh->setSkin( vector<MeshSkinVertex>( 3 ), MeshSkinBinding::makeIdentity( 1u ) ) );
    SW_EXPECT_FALSE( mesh->setLODs( vector<MeshLODLevel>{} ) );
    SW_EXPECT_TRUE( contentID == mesh->getContentID() );

    // 스킨 메시는 동적이 될 수 없다
    const shared_ptr<Mesh> skinned = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( skinned->setGeometry( vector<MeshVertex>( 3 ), vector<uint32>{ 0u, 1u, 2u } ) );
    SW_REQUIRE_TRUE( skinned->setSkin( vector<MeshSkinVertex>( 3 ), MeshSkinBinding::makeIdentity( 1u ) ) );
    SW_EXPECT_FALSE( skinned->setDynamicVertices( vector<MeshVertex>( 3 ) ) );
    SW_EXPECT_FALSE( skinned->isDynamic() );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 풀 밖 동적 메시는 벌을 한 번도 못 올렸으면 그리지 않고, 새 벌을 올린 때만 `Uploaded` 다
 * @details 변이: 첫 `Busy` 를 그릴 수 있다고 답하면 첫 기하를 그리고, 같은 벌을 `Uploaded` 로 답하면 배치 표를 매 프레임 다시 올린다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, DynamicMeshOwnBufferReportsUpload )
{
    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setDynamicVertices( vector<MeshVertex>( 3 ) ) );
    MeshRenderData& renderData = mesh->getRenderData();
    SW_REQUIRE_TRUE( renderData.initRHI( &device ) );

    device._bufferUpdateResult = RHISubmitResult::Busy;
    SW_EXPECT_TRUE( renderData.updateDynamicRHI( &device, mesh->getDynamicVertices() ) == MeshRenderData::DynamicUpload::NoBuffer );
    device._bufferUpdateResult = RHISubmitResult::Accepted;
    SW_EXPECT_TRUE( renderData.updateDynamicRHI( &device, mesh->getDynamicVertices() ) == MeshRenderData::DynamicUpload::Uploaded );
    SW_EXPECT_TRUE( renderData.updateDynamicRHI( &device, mesh->getDynamicVertices() ) == MeshRenderData::DynamicUpload::Kept );

    SW_REQUIRE_TRUE( mesh->setDynamicVertices( vector<MeshVertex>( 3 ) ) );
    device._bufferUpdateResult = RHISubmitResult::Busy;
    SW_EXPECT_TRUE( renderData.updateDynamicRHI( &device, mesh->getDynamicVertices() ) == MeshRenderData::DynamicUpload::Kept );
    device._bufferUpdateResult = RHISubmitResult::Accepted;
    renderData.releaseRHI( &device );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 깊이 전용 인덱스는 위치가 같은 정점을 하나로 바꾸되 그리는 삼각형은 그대로다 — 큐브의 고유 정점이 24 에서 8 로 준다
 * @details 풀의 두 인덱스 버퍼는 메시마다의 자리가 같아 간접 인자를 함께 쓴다. 변이: 복사가 프록시의 깊이 구간 대신 그릴 구간을 읽으면 고유 정점이 24 라 진다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, DepthIndicesShareVerticesAtTheSamePosition )
{
    const shared_ptr<Mesh> cube  = PrimitiveMeshBuilder::createBuiltinCube();
    const PooledIndices    index = readPooledIndices( *cube );
    SW_REQUIRE_EQUAL( size_t{ 36 }, index._listDepth.size() );
    SW_EXPECT_EQUAL( size_t{ 24 }, countUnique( index._listDraw ) );
    SW_EXPECT_EQUAL( size_t{ 8 }, countUnique( index._listDepth ) );
    SW_EXPECT_TRUE( makeSortedTriangles( *cube, index._listDraw ) == makeSortedTriangles( *cube, index._listDepth ) );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 위치가 같아도 GPU 가 다르게 옮기는 정점(본 영향이 다르다 · 모프 차이가 닿는다 · GPU 모프)은 깊이 전용 인덱스에서 합치지 않는다
 * @details 합치면 그림자 · 프리패스의 이음매가 벌어지고 본 패스가 LessEqual 에서 진다. 변이: 키에서 스킨이나 모프 번호를 빼면 고유 정점이 4 가 된다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, DepthIndicesKeepVerticesThatDeformApart )
{
    SW_EXPECT_EQUAL( size_t{ 4 }, countUnique( readPooledIndices( *makeSplitQuad() )._listDepth ) );

    const shared_ptr<Mesh> skinned = makeSplitQuad();
    vector<MeshSkinVertex> listSkin( 6 );
    listSkin[3]._arrJoint[0] = 1; // 정점 0 과 위치가 같다
    SW_REQUIRE_TRUE( skinned->setSkin( std::move( listSkin ), MeshSkinBinding::makeIdentity( 2u ) ) );
    SW_EXPECT_EQUAL( size_t{ 5 }, countUnique( readPooledIndices( *skinned )._listDepth ) );

    const shared_ptr<Mesh> morphed = makeSplitQuad();
    SW_REQUIRE_TRUE( morphed->setSkin( vector<MeshSkinVertex>( 6 ), MeshSkinBinding::makeIdentity( 1u ) ) );
    vector<MeshMorphTarget> listTarget( 1 );
    listTarget[0]._name = hashed_string( "Smile" );
    listTarget[0]._listDelta.push_back( MeshMorphTarget::Delta{ 4u, float3{ 0.0f, 0.0f, 1.0f }, float3{} } ); // 정점 2 와 위치가 같다
    SW_REQUIRE_TRUE( morphed->setMorphTargets( std::move( listTarget ) ) );
    SW_EXPECT_EQUAL( size_t{ 5 }, countUnique( readPooledIndices( *morphed )._listDepth ) );

    const shared_ptr<Mesh> gpuMorphed = makeSplitQuad();
    gpuMorphed->setGPUMorphEnabled( true );
    const PooledIndices index = readPooledIndices( *gpuMorphed );
    SW_EXPECT_TRUE( index._listDraw == index._listDepth );
}

/**
 * @brief [GPUMeshVertexPoolCopyTest] 깊이 전용 인덱스는 구간 · LOD 범위를 지키고, 올린 뒤 구간을 바꾸거나 GPU 모프를 켜면 새 내용으로 다시 올린다
 * @details 구간 하나 · 단계 하나만 그리는 간접 인자가 같은 범위를 읽는다. 변이: 범위를 넘어 합치거나 순서를 바꾸면 구간의 삼각형이 달라지거나 LOD 1 이 LOD 0 정점(스키닝하지 않는 정점)을 가리킨다.
 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, DepthIndicesStayInsideSectionAndLODRanges )
{
    const shared_ptr<Mesh> mesh = makeSplitQuad();
    SW_REQUIRE_TRUE( mesh->setSections( vector<MeshSection>{
        MeshSection{  hashed_string( "Left" ), 0, 3, MeshViewVisibility::Both },
        MeshSection{ hashed_string( "Right" ), 3, 3, MeshViewVisibility::Both }
    } ) );
    MeshLODLevel level{};
    level._listVertex = vector<MeshVertex>( mesh->getCPUView().getVertices().begin(), mesh->getCPUView().getVertices().begin() + 3 );
    level._listIndex  = vector<uint32>{ 0u, 1u, 2u };
    level._error      = 0.5f;
    level._listSectionRange.push_back( MeshLODSectionRange{ 0, 3 } );
    level._listSectionRange.push_back( MeshLODSectionRange{ 3, 0 } );
    vector<MeshLODLevel> listLevel;
    listLevel.push_back( std::move( level ) );
    SW_REQUIRE_TRUE( mesh->setLODs( std::move( listLevel ) ) );

    const PooledIndices index = readPooledIndices( *mesh );
    SW_REQUIRE_EQUAL( size_t{ 9 }, index._listDepth.size() );
    for ( size_t first = 0; first < 9; first += 3 )
    {
        const vector<uint32> listDraw( index._listDraw.begin() + first, index._listDraw.begin() + first + 3 );
        const vector<uint32> listDepth( index._listDepth.begin() + first, index._listDepth.begin() + first + 3 );
        SW_EXPECT_TRUE( makeSortedTriangles( *mesh, listDraw ) == makeSortedTriangles( *mesh, listDepth ) );
    }
    for ( size_t corner = 6; corner < 9; ++corner )
    {
        SW_EXPECT_TRUE( index._listDepth[corner] >= mesh->getVertexCount() );
    }

    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> uploaded = makeSplitQuad();
    SW_REQUIRE_TRUE( uploaded->getRenderData().initRHI( &device ) );
    IdentityToken contentID = uploaded->getContentID();
    SW_REQUIRE_TRUE( uploaded->setSections( vector<MeshSection>{ MeshSection{ hashed_string( "Left" ), 0, 3, MeshViewVisibility::Both } } ) );
    SW_EXPECT_FALSE( uploaded->getRenderData().isRHIValid() );
    SW_EXPECT_FALSE( contentID == uploaded->getContentID() );
    SW_REQUIRE_TRUE( uploaded->getRenderData().initRHI( &device ) );
    contentID = uploaded->getContentID();
    uploaded->setGPUMorphEnabled( true );
    SW_EXPECT_FALSE( uploaded->getRenderData().isRHIValid() );
    SW_EXPECT_FALSE( contentID == uploaded->getContentID() );
}

SW_TEST_FILE_END()

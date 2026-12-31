/**
 * @file TestGPUMeshVertexPoolCopy.cpp
 * @brief 정점 풀이 CPU 정점 대신 렌더 프록시 정점 버퍼에서 GPU 복사로 채우는가(감사 R-15 후속 1)입니다 — 복사는 쌓였다가 프레임 업로드 단계가 기록한다.
 * @details 디바이스 · 리스트는 가짜(`FakeRHIDevice.h`)이고 팩토리는 버퍼 핸들만 내는 `test::FakeRHIDevice` 다. 복사 내용이 아니라 원본 · 도착 · 오프셋 · 크기를 본다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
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
} // namespace

/**
 * @brief [GPUMeshVertexPoolCopyTest] 프록시 버퍼가 있는 메시는 풀에 GPU 복사(위치 · 속성 두 구간)로 들고, 복사는 프레임 업로드 단계가 기록할 때까지 쌓인다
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
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), list._listBufferCopy.size() );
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
    SW_EXPECT_EQUAL( list._transitionCount, 4u ); // 앞 둘 + 뒤 둘 — 원본 · 도착이 같은 잇따른 복사 둘이 전이 한 쌍을 나눠 쓴다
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
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), list._listBufferCopy.size() );
    for ( const test::FakeRHICommandList::BufferCopy& copy : list._listBufferCopy )
    {
        SW_EXPECT_EQUAL( meshB->getRenderData().getVertexBuffer(), copy._source );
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
    SW_EXPECT_EQUAL( 1u, device._bufferUpdateCount );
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
    SW_EXPECT_EQUAL( 1u, device._bufferUpdateCount );
    SW_EXPECT_FALSE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) ); // 같은 내용 — 올릴 것이 없다

    const Mesh* const  pAddress = mesh.get();
    vector<MeshVertex> listVertex( 3 );
    listVertex[1]._arrPosition[0] = 2.0f;
    listVertex[2]._arrPosition[1] = 2.0f;
    SW_REQUIRE_TRUE( mesh->setGeometry( std::move( listVertex ), vector<uint32>{ 0, 1, 2 } ) );
    SW_REQUIRE_TRUE( mesh.get() == pAddress );
    SW_EXPECT_TRUE( pool.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices ) );
    SW_EXPECT_EQUAL( 3u, device._bufferUpdateCount ); // 새 내용을 다시 올렸다(정점 + 새 자리의 인덱스)
    SW_EXPECT_TRUE( pool.getPlacementOf( mesh.get() )._baseVertex != kInvalidPoolBase );
    SW_EXPECT_EQUAL( 3u, GPUMeshVertexPoolTestAccess::getVertexCount( pool ) ); // 옛 내용의 구간은 돌려받았다
    pool.release( &device );
}

/** @brief [GPUMeshVertexPoolCopyTest] 정점 상한은 부르는 쪽이 준 설정 값이다 — 상한을 넘는 메시는 들어가지 못하고(자기 버퍼로 그린다) 상한을 올리면 들어간다 */
SW_TEST_CASE( GPUMeshVertexPoolCopyTest, LimitComesFromTheCaller )
{
    test::FakeRHIDevice    device;
    constexpr uint32       kSmallLimit = 64u * 1024u;
    const shared_ptr<Mesh> mesh        = Mesh::create( MeshCPUAccess::Keep );
    vector<uint32>         listIndex;
    for ( uint32 index = 0; index < kSmallLimit + 2u; ++index )
    {
        listIndex.push_back( index );
    }
    SW_REQUIRE_TRUE( mesh->setGeometry( vector<MeshVertex>( kSmallLimit + 2u ), std::move( listIndex ) ) );
    SW_EXPECT_LOG( "GPUMeshVertexPool.VertexPoolFullVertices" );
    GPUMeshVertexPool small{ MeshVertexFormat::Packed };
    (void)small.update( &device, vector<Mesh*>{ mesh.get() }, kSmallLimit );
    SW_EXPECT_TRUE( small.getPlacementOf( mesh.get() )._baseVertex == kInvalidPoolBase );
    GPUMeshVertexPool large{ MeshVertexFormat::Packed };
    (void)large.update( &device, vector<Mesh*>{ mesh.get() }, kMaxPoolVertices );
    SW_EXPECT_TRUE( large.getPlacementOf( mesh.get() )._baseVertex != kInvalidPoolBase );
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

SW_TEST_FILE_END()

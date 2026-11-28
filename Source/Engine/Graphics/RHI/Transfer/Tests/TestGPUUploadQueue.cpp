// GPUUploadQueueTest: 게임 스레드가 앞당겨 만드는 메시 업로드: 워커 버퍼 생성을 못 하는 백엔드는 받지 않고(GL 은 받는다), 같은 메시는 한 번, 비우면 모두 상주하고, 디바이스를 바꾸면 쌓인 요청을 버린다(가짜 RHI, nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"
#include "Engine/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Graphics/RHI/Tests/FakeRHIDevice.h"
#include "Engine/Graphics/RHI/Transfer/GPUUploadQueue.h"

using namespace sw;

namespace
{
    struct GPUUploadQueueTestUtil
    {
        /** @brief 삼각형 하나짜리 메시입니다. */
        static shared_ptr<Mesh> makeTriangle()
        {
            const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            vector<MeshVertex>     listVertex( 3 );
            listVertex[1]._arrPosition[0] = 1.0f;
            listVertex[2]._arrPosition[1] = 1.0f;
            const bool bSet               = mesh->setGeometry( std::move( listVertex ), vector<uint32>{ 0, 1, 2 } ); // 값 셋 · 인덱스 셋 — 늘 맞다
            SW_EXPECT_TRUE( bSet );
            return mesh;
        }
    };
} // namespace

/** @brief [GPUUploadQueueTest] 워커 버퍼 생성을 허용하지 않는 백엔드(WebGPU)면 요청을 받지 않는다 — 렌더 스레드가 만든다 */
SW_TEST_CASE( GPUUploadQueueTest, BackendWithoutWorkerCreationTakesNothing )
{
    test::FakeRHIBufferFactory factory;
    test::FakeRHIDevice        device;
    device._pResourceFactory    = &factory;
    const shared_ptr<Mesh> mesh = GPUUploadQueueTestUtil::makeTriangle();
    TaskSubsystem          taskManager; // 시작하지 않았다 — 병렬 본문은 이 스레드에서 돈다
    GPUUploadQueue         queue;
    queue.bindDevice( &device, &taskManager );
    SW_EXPECT_FALSE( queue.shouldCreateMeshes() );
    queue.requestMesh( mesh );
    SW_EXPECT_EQUAL( 0u, queue.getPendingCount() );
    SW_EXPECT_EQUAL( 0u, queue.flush() );
    SW_EXPECT_FALSE( mesh->getRenderData().isRHIValid() );
}

/** @brief [GPUUploadQueueTest] 같은 메시의 되풀이 요청 · 빈 메시 · 없는 메시는 세지 않고, 비우면 모두 상주하며, 상주한 메시는 다시 받지 않는다 */
SW_TEST_CASE( GPUUploadQueueTest, FlushCreatesEachRequestedMeshOnce )
{
    test::FakeRHIBufferFactory factory;
    test::FakeRHIDevice        device;
    device._pResourceFactory          = &factory;
    device._bThreadSafeBufferCreation = SW_TRUE;
    const shared_ptr<Mesh> first      = GPUUploadQueueTestUtil::makeTriangle();
    const shared_ptr<Mesh> second     = GPUUploadQueueTestUtil::makeTriangle();
    const shared_ptr<Mesh> empty      = Mesh::create( MeshCPUAccess::Keep );
    TaskSubsystem          taskManager;
    GPUUploadQueue         queue;
    queue.bindDevice( &device, &taskManager );
    SW_EXPECT_TRUE( queue.shouldCreateMeshes() );
    queue.requestMesh( first );
    queue.requestMesh( first );
    queue.requestMesh( second );
    queue.requestMesh( empty );
    queue.requestMesh( nullptr );
    SW_EXPECT_EQUAL( 2u, queue.getPendingCount() );
    SW_EXPECT_EQUAL( 2u, queue.flush() );
    SW_EXPECT_EQUAL( 0u, queue.getPendingCount() );
    SW_EXPECT_TRUE( first->getRenderData().isRHIValid() );
    SW_EXPECT_TRUE( second->getRenderData().isRHIValid() );

    queue.requestMesh( first );
    SW_EXPECT_EQUAL( 0u, queue.getPendingCount() );
    SW_EXPECT_EQUAL( 0u, queue.flush() );
}

/** @brief [GPUUploadQueueTest] 디바이스를 다시 걸면 쌓인 요청을 버리고 같은 메시를 새로 받으며, 풀면(nullptr) 받지 않는다 */
SW_TEST_CASE( GPUUploadQueueTest, RebindingDropsOldRequests )
{
    test::FakeRHIBufferFactory factory;
    test::FakeRHIDevice        device;
    device._pResourceFactory          = &factory;
    device._bThreadSafeBufferCreation = SW_TRUE;
    const shared_ptr<Mesh> mesh       = GPUUploadQueueTestUtil::makeTriangle();
    TaskSubsystem          taskManager;
    GPUUploadQueue         queue;
    queue.bindDevice( &device, &taskManager );
    queue.requestMesh( mesh );
    SW_EXPECT_EQUAL( 1u, queue.getPendingCount() );
    queue.bindDevice( &device, &taskManager );
    SW_EXPECT_EQUAL( 0u, queue.getPendingCount() );
    queue.requestMesh( mesh ); // 거르는 표도 비었다
    SW_EXPECT_EQUAL( 1u, queue.getPendingCount() );

    queue.bindDevice( nullptr, nullptr );
    SW_EXPECT_FALSE( queue.shouldCreateMeshes() );
    queue.requestMesh( mesh );
    SW_EXPECT_EQUAL( 0u, queue.getPendingCount() );
    SW_EXPECT_EQUAL( 0u, queue.flush() );
    SW_EXPECT_FALSE( mesh->getRenderData().isRHIValid() );
}

/**
 * @brief [GPUUploadQueueTest] OpenGL 능력(텍스처 · PSO 는 워커 생성 불가, 버퍼는 가능)이면 큐가 켜져 워커에서 메시를 만든다
 * @details GL 은 컨텍스트가 없는 스레드에 버퍼 핸들만 내주고 생성을 컨텍스트를 쥔 스레드로 미룬다(`OpenGLRHIDevice::createGlBuffer`).
 *          변이: 큐가 `_bThreadSafeResourceCreation` 을 보면 GL 에서 꺼져 둘째 단언이, GL 표가 버퍼 능력을 거짓으로 두면 첫 단언이 진다.
 */
SW_TEST_CASE( GPUUploadQueueTest, OpenGLCapabilitiesEnableWorkerMeshCreation )
{
    const RHICapabilities glCaps = RHIStaticCapabilities::makeOpenGLCapabilities();
    SW_EXPECT_TRUE( glCaps._bThreadSafeBufferCreation != SW_FALSE && glCaps._bThreadSafeResourceCreation == SW_FALSE );

    test::FakeRHIBufferFactory factory;
    test::FakeRHIDevice        device;
    device._pResourceFactory            = &factory;
    device._bThreadSafeResourceCreation = glCaps._bThreadSafeResourceCreation;
    device._bThreadSafeBufferCreation   = glCaps._bThreadSafeBufferCreation;
    const shared_ptr<Mesh> mesh         = GPUUploadQueueTestUtil::makeTriangle();
    TaskSubsystem          taskManager;
    GPUUploadQueue         queue;
    queue.bindDevice( &device, &taskManager );
    SW_EXPECT_TRUE( queue.shouldCreateMeshes() );
    queue.requestMesh( mesh );
    SW_EXPECT_EQUAL( 1u, queue.flush() );
    SW_EXPECT_TRUE( mesh->getRenderData().isRHIValid() );
}

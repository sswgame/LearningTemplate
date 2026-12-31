// MeshCPUAccessTest — CPU 정점의 수명: 그리기용으로 요청한 파일 메시는 업로드 뒤 CPU 정점을 놓고, 장치가 바뀌거나 쥐도록 요청하면 `.mesh` 를 다시 읽는다. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/File/FileUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/GPUUploadQueue.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshAssetFormatTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/HeldWorkers.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMeshCPUAccess )

using namespace sw;

namespace
{
    /** @struct MeshCacheTestAccess @brief `MeshCache` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshCacheTestAccess
    {
        static constexpr const utf8* kReloadShared = "reloadShared";

        static bool reloadShared( string_view path ) { return test::ReflectedMethod<bool( string_view )>::callStatic<MeshCache>( kReloadShared, path ); }
    };

    /** @brief 정점 셋의 삼각형 하나와 낮은 단계(정점 셋) 하나짜리 `.mesh` 내용입니다. 정점의 x 는 번호다. */
    MeshAssetData makeData()
    {
        MeshAssetData data{};
        data._listVertex.resize( 3 );
        for ( uint32 index = 0; index < 3; ++index )
        {
            data._listVertex[index]._arrPosition[0] = static_cast<float32>( index );
            data._listVertex[index]._arrPosition[1] = index == 2 ? 1.0f : 0.0f;
            data._listVertex[index]._arrNormal[2]   = 1.0f;
            data._listVertex[index]._arrColor[3]    = 1.0f;
        }
        data._listIndex = vector<uint32>{ 0, 1, 2 };
        MeshLODLevel level{};
        level._listVertex = data._listVertex;
        level._listIndex  = data._listIndex;
        level._error      = 0.25f;
        data._listLOD.push_back( std::move( level ) );
        return data;
    }

    /** @brief @p data 를 임시 도메인의 `.mesh` 로 쓰고 그 에셋 id 를 돌려줍니다. */
    string writeMesh( const test::ScopedScratchDomain& domain, const utf8* pFileName, const MeshAssetData& data )
    {
        vector<uint8> bytes;
        MeshAssetFormatTestAccess::makeBytes( data, bytes );
        SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFileName ), bytes ).has_value() );
        return test::ScopedScratchDomain::makeID( pFileName ).str();
    }

    /** @brief 메시가 만든 버퍼(정점 · 인덱스)의 바이트를 만든 차례로 적는 장치입니다. 만드는 쪽이 한 번에 하나일 때만 쓴다. */
    struct MeshBufferRecordingDevice final : public test::FakeRHIDevice
    {
        vector<vector<uint8>> _listCreatedByte;

    protected:
        RHIBufferHandle createBufferNative( const RHIBufferDesc& desc ) override
        {
            const uint8* const pBytes = static_cast<const uint8*>( desc._pInitialData );
            _listCreatedByte.emplace_back( pBytes, pBytes + desc._sizeBytes );
            return FakeRHIDevice::createBufferNative( desc );
        }
    };

    /** @brief `makeData` 의 기하 · LOD 를 든, 실행 중에 지은 메시입니다(파일을 거치지 않는다). */
    shared_ptr<Mesh> makeRuntimeMesh()
    {
        MeshAssetData          data = makeData();
        const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        const bool             bSet = mesh->setGeometry( std::move( data._listVertex ), std::move( data._listIndex ) ) && mesh->setLODs( std::move( data._listLOD ) ); // 워커에서도 부른다
        SW_ASSERT( bSet );
        (void)bSet;
        return mesh;
    }
} // namespace

/**
 * @brief [MeshCPUAccessTest] 그리기용 요청의 메시는 업로드 뒤 CPU 정점을 놓고(수 · 경계는 남는다), 그 뒤의 쥐기 요청은 같은 메시에 파일을 다시 읽어 되돌린다
 * @details 변이: 업로드가 놓지 않으면 바이트 단언이, 쥐기 요청이 파일을 다시 읽지 않으면 되돌린 정점 단언이 진다.
 */
SW_TEST_CASE( MeshCPUAccessTest, ReleasesAfterUploadAndKeepRequestRestores )
{
    const test::ScopedScratchDomain domain;
    const string                    path = writeMesh( domain, "cpuaccessrelease.mesh", makeData() );
    test::FakeRHIDevice             device;

    const shared_ptr<Mesh> mesh = MeshCache::load( path, MeshCPUAccess::ReleaseAfterUpload );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    SW_EXPECT_TRUE( mesh->getCPUAccess() == MeshCPUAccess::ReleaseAfterUpload );
    SW_EXPECT_EQUAL( uint64{ 6u * sizeof( MeshVertex ) }, mesh->getCPUVertexBytes() );
    const float3 boundsMax = mesh->getLocalBoundsMax();
    SW_REQUIRE_TRUE( mesh->getRenderData().initRHI( &device ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, mesh->getCPUVertexBytes() );
    SW_EXPECT_EQUAL( 3u, mesh->getVertexCount() );
    SW_EXPECT_EQUAL( 6u, mesh->getDrawVertexCount() );
    SW_EXPECT_NEAR( boundsMax._x, mesh->getLocalBoundsMax()._x, 0.0f );
    SW_EXPECT_EQUAL( 3u, mesh->getIndexCount() ); // 인덱스는 놓지 않는다

    const shared_ptr<Mesh> kept = MeshCache::load( path, MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( kept == mesh ); // 같은 메시에 되돌린다 — 배치 · 정점 풀이 갈리지 않는다
    SW_EXPECT_TRUE( mesh->getCPUAccess() == MeshCPUAccess::Keep );
    SW_REQUIRE_EQUAL( size_t{ 3 }, mesh->getCPUView().getVertices().size() );
    SW_EXPECT_NEAR( 2.0f, mesh->getCPUView().getVertices()[2]._arrPosition[0], 1.0e-6f );
    SW_EXPECT_EQUAL( size_t{ 3 }, mesh->getCPUView().getLODVertices().size() );
    // 한 번 쥔 메시는 다시 올려도 놓지 않고, 그리기용 요청도 되돌리지 않는다.
    mesh->getRenderData().releaseRHI( &device );
    SW_REQUIRE_TRUE( mesh->getRenderData().initRHI( &device ) );
    SW_EXPECT_TRUE( MeshCache::load( path, MeshCPUAccess::ReleaseAfterUpload ) == mesh );
    SW_EXPECT_TRUE( mesh->getCPUAccess() == MeshCPUAccess::Keep );
    SW_EXPECT_EQUAL( uint64{ 6u * sizeof( MeshVertex ) }, mesh->getCPUVertexBytes() );
    mesh->getRenderData().releaseRHI( &device );
}

/**
 * @brief [MeshCPUAccessTest] 놓은 메시는 장치가 바뀌면 워커 준비(`prepareRHI`)에서 파일을 다시 읽어 새 장치에 올리고, 올린 뒤 다시 놓는다. 파일이 없으면 오류이고 올리지 않는다
 * @details 변이: 다시 읽지 않으면 빈 정점으로 버퍼를 만들고 통과한다 — 준비 뒤 바이트 단언이 진다.
 */
SW_TEST_CASE( MeshCPUAccessTest, DeviceSwapReadsTheFileAgain )
{
    const test::ScopedScratchDomain domain;
    const string                    path = writeMesh( domain, "cpuaccessswap.mesh", makeData() );
    test::FakeRHIDevice             device;
    const shared_ptr<Mesh>          mesh = MeshCache::load( path, MeshCPUAccess::ReleaseAfterUpload );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    MeshRenderData& renderData = mesh->getRenderData();
    SW_REQUIRE_TRUE( renderData.initRHI( &device ) );
    renderData.releaseRHI( &device );
    SW_EXPECT_FALSE( renderData.isRHIValid() );

    renderData.prepareRHI();
    SW_EXPECT_EQUAL( uint64{ 6u * sizeof( MeshVertex ) }, mesh->getCPUVertexBytes() );
    SW_REQUIRE_TRUE( renderData.initRHI( &device ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, mesh->getCPUVertexBytes() );
    SW_EXPECT_TRUE( mesh->getCPUAccess() == MeshCPUAccess::ReleaseAfterUpload );

    // 디스크의 파일이 올린 것과 다르면(정점 수가 바뀌었고 아직 다시 읽지 않았다) 다른 내용을 올리지 않는다.
    renderData.releaseRHI( &device );
    MeshAssetData changed = makeData();
    changed._listLOD.clear();
    (void)writeMesh( domain, "cpuaccessswap.mesh", changed );
    SW_EXPECT_LOG( "Mesh.CPUVerticesChanged" );
    SW_EXPECT_FALSE( renderData.initRHI( &device ) );
    SW_EXPECT_FALSE( renderData.isRHIValid() );
}

/**
 * @brief [MeshCPUAccessTest] 워커가 읽은 그리기용 메시는 준비된 때 이미 GPU 버퍼가 있어 업로드 큐가 할 일이 없다. 정점을 읽으려는 요청(`Keep`)과 부른 스레드의 로드는 만들지 않는다
 * @details 변이: 로드가 버퍼를 만들지 않으면 첫 상주 단언이, 요청을 가리지 않고 만들면 `Keep` 단언이 진다.
 */
SW_TEST_CASE( MeshCPUAccessTest, WorkerLoadIsResidentWhenReady )
{
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() > 0 );
    const test::ScopedScratchDomain domain;
    const string                    drawnPath = writeMesh( domain, "cpuaccessdrawn.mesh", makeData() );
    const string                    keptPath  = writeMesh( domain, "cpuaccesskept.mesh", makeData() );
    const string                    syncPath  = writeMesh( domain, "cpuaccesssync.mesh", makeData() );
    test::FakeRHIDevice             device;
    device._bThreadSafeBufferCreation = SW_TRUE;
    MeshCache& cache                  = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MeshCache>();
    cache.linkDevice( &device );
    {
        const MeshHandle drawn = MeshCache::request( drawnPath, MeshCPUAccess::ReleaseAfterUpload );
        const MeshHandle kept  = MeshCache::request( keptPath, MeshCPUAccess::Keep );
        // `wait()` 는 아직 집지 않은 로드를 이 스레드에서 읽는다 — 워커가 읽게 상태만 묻는다.
        SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&drawn, &kept]()
        { return drawn.isReady() && kept.isReady(); } ) );
        const shared_ptr<Mesh> drawnMesh = drawn.get();
        const shared_ptr<Mesh> keptMesh  = kept.get();
        SW_EXPECT_TRUE( drawnMesh != nullptr && drawnMesh->getRenderData().isRHIValid() );
        SW_EXPECT_TRUE( drawnMesh != nullptr && drawnMesh->getCPUVertexBytes() == 0u );
        SW_EXPECT_TRUE( keptMesh != nullptr && keptMesh->getRenderData().isRHIValid() == false );

        const shared_ptr<Mesh> syncMesh = MeshCache::load( syncPath, MeshCPUAccess::ReleaseAfterUpload );
        SW_EXPECT_TRUE( syncMesh != nullptr && syncMesh->getRenderData().isRHIValid() == false );
    }
    engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitAll( "MeshCPUAccessTest" ); // 읽기를 마친 워커 태스크도 제 사본을 놓는다
    cache.linkDevice( nullptr );                                                           // 놓인 메시의 버퍼를 장치가 살아 있을 때 내린다
}

/**
 * @brief [MeshCPUAccessTest] 같은 메시의 그리기용 요청과 `Keep` 요청이 읽는 동안 겹치면(외형 · 인스턴스 부품의 원본과 메시 컴포넌트) 어느 쪽이 먼저든 CPU 정점을 쥐고 GPU 버퍼도 만든다
 * @details 변이: 버퍼를 만들지를 `_cpuAccess` 로 정하면 두 상주 단언이 진다 — 그 메시는 처음 그리는 프레임에 게임 스레드가 만든다.
 */
SW_TEST_CASE( MeshCPUAccessTest, DrawRequestJoiningKeepLoadIsResidentWhenReady )
{
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() > 0 );
    const test::ScopedScratchDomain domain;
    const string                    drawFirstPath = writeMesh( domain, "cpuaccessdrawfirst.mesh", makeData() );
    const string                    keepFirstPath = writeMesh( domain, "cpuaccesskeepfirst.mesh", makeData() );
    const string                    sourcePath    = writeMesh( domain, "cpuaccesssource.mesh", makeData() );
    test::FakeRHIDevice             device;
    device._bThreadSafeBufferCreation = SW_TRUE;
    MeshCache& cache                  = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MeshCache>();
    cache.linkDevice( &device );
    {
        test::HeldWorkers heldWorkers;
        const MeshHandle  drawFirst = MeshCache::request( drawFirstPath, MeshCPUAccess::ReleaseAfterUpload );
        const MeshHandle  keepJoin  = MeshCache::request( drawFirstPath, MeshCPUAccess::Keep );
        const MeshHandle  keepFirst = MeshCache::request( keepFirstPath, MeshCPUAccess::Keep );
        const MeshHandle  drawJoin  = MeshCache::request( keepFirstPath, MeshCPUAccess::ReleaseAfterUpload );
        const MeshHandle  source    = MeshCache::requestDrawnSource( sourcePath ); // 두 요청을 한 번에 내는 창구
        SW_EXPECT_TRUE( drawFirst.isLoading() && keepFirst.isLoading() );
        heldWorkers.release();
        // `wait()` 는 아직 집지 않은 로드를 이 스레드에서 읽는다 — 워커가 읽게 상태만 묻는다.
        SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&drawFirst, &keepFirst, &source]()
        { return drawFirst.isReady() && keepFirst.isReady() && source.isReady(); } ) );
        for ( const MeshHandle* pHandle : { &keepJoin, &drawJoin, &source } )
        {
            const shared_ptr<Mesh> mesh = pHandle->get();
            SW_EXPECT_TRUE( mesh != nullptr && mesh->getRenderData().isRHIValid() );
            SW_EXPECT_TRUE( mesh != nullptr && mesh->getCPUAccess() == MeshCPUAccess::Keep && mesh->getCPUView().getVertices().size() == 3u );
        }
    }
    engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitAll( "MeshCPUAccessTest" ); // 읽기를 마친 워커 태스크도 제 사본을 놓는다
    cache.linkDevice( nullptr );                                                           // 놓인 메시의 버퍼를 장치가 살아 있을 때 내린다
}

/**
 * @brief [MeshCPUAccessTest] 워커가 지은 메시를 `initRHIOnWorker` 로 올린 버퍼는 업로드 큐가 올린 것과 바이트까지 같고, 그 메시는 큐가 다시 받지 않는다. 부른 스레드가 워커가 아니면 아무것도 하지 않는다
 * @details 변이: 워커 검사를 빼면 부른 스레드 단언이, 버퍼를 만들지 않으면 상주 단언이, LOD 를 넣기 전에 만들면 바이트 단언이 진다.
 */
SW_TEST_CASE( MeshCPUAccessTest, WorkerBuiltMeshUploadsTheSameBytesAsTheQueue )
{
    TaskSubsystem& taskSubsystem = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
    SW_REQUIRE_TRUE( taskSubsystem.getWorkerCount() > 0 );
    MeshBufferRecordingDevice device;
    device._bThreadSafeBufferCreation = SW_TRUE;
    MeshCache& cache                  = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MeshCache>();
    cache.linkDevice( &device );
    {
        GPUUploadQueue queue;
        queue.linkDevice( &device, &taskSubsystem );
        const shared_ptr<Mesh> queued = makeRuntimeMesh();
        MeshCache::initRHIOnWorker( *queued );
        SW_EXPECT_FALSE( queued->getRenderData().isRHIValid() );
        queue.requestMesh( queued );
        SW_EXPECT_EQUAL( 1u, queue.flush() );
        vector<vector<uint8>> listQueuedByte;
        listQueuedByte.swap( device._listCreatedByte );

        shared_ptr<Mesh> built;
        atomic<bool>     bDone{ false };
        TaskHandle       build = taskSubsystem.emplaceTask( "BuildMesh", SW_DELEGATE_LAMBDA( TaskDelegate, [&built, &bDone]()
        {
            built = makeRuntimeMesh();
            MeshCache::initRHIOnWorker( *built );
            bDone.store( true, std::memory_order_release );
        } ) );
        build.submit();
        // 태스크를 기다리면 이 스레드가 대신 돌 수 있다 — 워커가 짓게 깃발만 묻는다.
        SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&bDone]()
        { return bDone.load( std::memory_order_acquire ); } ) );
        taskSubsystem.waitAll( "MeshCPUAccessTest" );
        SW_EXPECT_TRUE( built != nullptr && built->getRenderData().isRHIValid() );
        SW_EXPECT_EQUAL( size_t{ 2 }, device._listCreatedByte.size() ); // 정점 하나 · 인덱스 하나
        SW_EXPECT_TRUE( device._listCreatedByte == listQueuedByte );
        queue.requestMesh( built );
        SW_EXPECT_EQUAL( 0u, queue.flush() );
    }
    cache.linkDevice( nullptr ); // 메시가 먼저 사라져 버퍼는 장치가 살아 있을 때 놓였다
}

/**
 * @brief [MeshCPUAccessTest] 워커가 모아 쥔 내장 도형은 이름마다 하나이고 이미 GPU 버퍼가 있어, 게임 스레드의 요청이 같은 메시를 받고 업로드 큐가 할 일이 없다
 * @details 변이: 모으기가 목록을 빠뜨리면 수 단언이, 버퍼를 만들지 않으면 상주 단언이, 캐시를 거치지 않으면 같은 메시 단언이 진다.
 */
SW_TEST_CASE( MeshCPUAccessTest, WorkerCollectedPrimitivesAreSharedAndResident )
{
    TaskSubsystem& taskSubsystem = engine::EngineScopeUtil::getSubsystem<TaskSubsystem>();
    SW_REQUIRE_TRUE( taskSubsystem.getWorkerCount() > 0 );
    test::FakeRHIDevice device;
    device._bThreadSafeBufferCreation = SW_TRUE;
    MeshCache& cache                  = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MeshCache>();
    cache.linkDevice( &device );
    {
        vector<shared_ptr<Mesh>> listShared;
        atomic<bool>             bDone{ false };
        TaskHandle               collect = taskSubsystem.emplaceTask( "CollectPrimitives", SW_DELEGATE_LAMBDA( TaskDelegate, [&listShared, &bDone]()
        {
            PrimitiveMeshBuilder::collectSharedPrimitives( listShared );
            bDone.store( true, std::memory_order_release );
        } ) );
        collect.submit();
        // 태스크를 기다리면 이 스레드가 대신 돌 수 있다 — 워커가 짓게 깃발만 묻는다.
        SW_EXPECT_TRUE( test::TestRunner::waitUntil( [&bDone]()
        { return bDone.load( std::memory_order_acquire ); } ) );
        taskSubsystem.waitAll( "MeshCPUAccessTest" );
        SW_EXPECT_EQUAL( size_t{ SW_COUNT_OF( MeshAssetFormat::kArrBuiltinName ) }, listShared.size() );
        GPUUploadQueue queue;
        queue.linkDevice( &device, &taskSubsystem );
        for ( const string_view name : MeshAssetFormat::kArrBuiltinName )
        {
            const shared_ptr<Mesh> requested = PrimitiveMeshBuilder::getOrCreatePrimitive( name );
            SW_REQUIRE_NOT_NULL( requested.get() );
            SW_EXPECT_TRUE( requested->getRenderData().isRHIValid() );
            SW_EXPECT_TRUE( VectorUtil::contains( listShared, requested ) );
            queue.requestMesh( requested );
        }
        SW_EXPECT_EQUAL( 0u, queue.flush() );
    }
    cache.linkDevice( nullptr ); // 메시가 먼저 사라져 버퍼는 장치가 살아 있을 때 놓였다
}

/**
 * @brief [MeshCPUAccessTest] 그리기용 메시의 CPU 정점은 놓기 전이어도 읽을 수 없다 — 놓는 때에 기대는 코드가 생기지 않는다(오류와 빈 토큰)
 */
SW_TEST_CASE( MeshCPUAccessTest, ViewOfReleasingMeshIsEmptyEvenBeforeUpload )
{
    const test::ScopedScratchDomain domain;
    const string                    path = writeMesh( domain, "cpuaccessview.mesh", makeData() );
    const shared_ptr<Mesh>          mesh = MeshCache::load( path, MeshCPUAccess::ReleaseAfterUpload );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    SW_EXPECT_LOG( "Mesh.CPUVerticesReleased" );
    const Mesh::CPUView view = mesh->getCPUView();
    SW_EXPECT_FALSE( view.isAvailable() );
    SW_EXPECT_TRUE( view.getVertices().empty() );
    // 아직 놓지 않았으면 쥐기 요청은 읽지 않고 바로 된다.
    SW_EXPECT_TRUE( mesh->tryRetainCPUVertices() );
    SW_EXPECT_EQUAL( size_t{ 3 }, mesh->getCPUView().getVertices().size() );
}

/**
 * @brief [MeshCPUAccessTest] 아직 채우지 않은 메시는 올릴 것이 없어 `initRHI` 가 성공한다 — 실패로 세면 백엔드 교체가 앱을 끝낸다
 */
SW_TEST_CASE( MeshCPUAccessTest, EmptyMeshIsNotAnUploadFailure )
{
    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_EXPECT_TRUE( mesh->getRenderData().initRHI( &device ) );
    SW_EXPECT_TRUE( mesh->getRenderData().isRHIValid() == false );
}

/**
 * @brief [MeshCPUAccessTest] 모프 타깃이 있는 파일은 그리기용으로 요청해도 CPU 정점을 쥔다(휴지 자세를 CPU 정점에서 올린다)
 */
SW_TEST_CASE( MeshCPUAccessTest, MorphMeshKeepsItsVertices )
{
    const test::ScopedScratchDomain domain;
    MeshAssetData                   data = makeData();
    MeshMorphTarget                 target{};
    target._name = hashed_string( "Smile" );
    MeshMorphTarget::Delta delta{};
    delta._position = float3{ 0.5f, 0.0f, 0.0f };
    target._listDelta.push_back( delta );
    data._listMorphTarget.push_back( std::move( target ) );
    const string           path = writeMesh( domain, "cpuaccessmorph.mesh", data );
    test::FakeRHIDevice    device;
    const shared_ptr<Mesh> mesh = MeshCache::load( path, MeshCPUAccess::ReleaseAfterUpload );
    SW_REQUIRE_NOT_NULL( mesh.get() );
    SW_REQUIRE_EQUAL( 1u, mesh->getMorphTargetCount() );
    SW_EXPECT_TRUE( mesh->getCPUAccess() == MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->getRenderData().initRHI( &device ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, mesh->getCPUView().getVertices().size() );
    mesh->getRenderData().releaseRHI( &device );
}

/**
 * @brief [MeshCPUAccessTest] 쥔 메시를 다시 읽으면 다시 읽기 판이 오른다 — 판으로 거르는 쪽(외형 조립의 틱)이 바뀐 내용을 놓치지 않는다
 */
SW_TEST_CASE( MeshCPUAccessTest, ReloadAdvancesTheReloadEpoch )
{
    const test::ScopedScratchDomain domain;
    const string                    path = writeMesh( domain, "cpuaccessepoch.mesh", makeData() );
    const shared_ptr<Mesh>          mesh = MeshCache::load( path, MeshCPUAccess::Keep );
    SW_REQUIRE_NOT_NULL( mesh.get() );

    const uint32 epoch = SharedAssetCacheLookup::getReloadEpoch();
    SW_REQUIRE_TRUE( MeshCacheTestAccess::reloadShared( path ) );
    SW_EXPECT_TRUE( SharedAssetCacheLookup::getReloadEpoch() != epoch );
}

SW_TEST_FILE_END()

// TerrainLODTest — 청크 LOD 가 돌아올 때 들고 있던 메시를 꺼내 쓰고(CPU 로 다시 만들지 않는다), 높이를 쓴 청크는 버린다(감사 RN-7, nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainComponentTestAccess.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainTestServices.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestTerrainLOD )

using namespace sw;

namespace TerrainLODTestUtil
{
    /** @brief 해상도 — 청크 칸 기본값(32)으로 4 × 4 청크다. */
    constexpr uint32 kResolution = 129;

    /** @brief 백그라운드로 넘긴 짓기가 끝나길 기다립니다. 워커가 없으면 이미 끝나 있다. */
    static void waitForBackground()
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitAll( "TerrainLODTest" );
    }
} // namespace TerrainLODTestUtil

/**
 * @brief [TerrainLODTest] 가까이 → 멀리 → 다시 가까이 오면 청크 메시를 새로 만들지 않고, 높이를 쓴 청크는 다음 LOD 교체에서 새로 만든다
 */
SW_TEST_CASE( TerrainLODTest, ReturningLODsReuseCachedChunkMeshes )
{
    namespace Util = TerrainLODTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, Util::kResolution, "lod.heightfield" );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    GameObject*                     pObject = manager.createGameObject( hashed_string( "Terrain" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    TerrainComponent* pTerrain = pObject->addComponent<TerrainComponent>();
    SW_REQUIRE_NOT_NULL( pTerrain );
    pTerrain->setLODDistance( 20.0f );
    pTerrain->setHeightfieldPath( heightfieldID );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );
    const uint32 chunkCount = pTerrain->getChunkLayout().getChunkCount();
    SW_REQUIRE_EQUAL( 16u, chunkCount );

    const float3 nearPosition{ 1.0f, 2.0f, 1.0f };
    const float3 farPosition{ 100000.0f, 2.0f, 100000.0f };
    SW_REQUIRE_TRUE( pTerrain->updateLODs( nearPosition ) > 0 ); // 가장 거친 메시로 태어난 가까운 청크가 고와진다
    SW_REQUIRE_TRUE( pTerrain->updateLODs( farPosition ) > 0 );  // 모두 가장 거칠게
    const uint32 nearCornerFarLOD  = TerrainComponentTestAccess::getChunkLOD( *pTerrain, 0, 0 );
    const uint64 builtBeforeReturn = TerrainComponentTestAccess::getChunkMeshBuildCount( *pTerrain );

    // 같은 자리로 돌아오면 LOD · 이웃이 처음과 같다 — 모두 들고 있던 메시다.
    SW_EXPECT_TRUE( pTerrain->updateLODs( nearPosition ) > 0 );
    SW_EXPECT_EQUAL( builtBeforeReturn, TerrainComponentTestAccess::getChunkMeshBuildCount( *pTerrain ) );
    SW_EXPECT_TRUE( TerrainComponentTestAccess::getChunkLOD( *pTerrain, 0, 0 ) < nearCornerFarLOD );
    SW_EXPECT_TRUE( TerrainComponentTestAccess::getChunkVertexCount( *pTerrain, 0, 0 ) > TerrainComponentTestAccess::getChunkVertexCount( *pTerrain, 3, 3 ) ); // 꺼낸 메시의 정점 수도 그 LOD 의 것이다

    // 높이를 쓴 청크는 들고 있던 메시를 버린다 — 멀리 가면 그 청크만 새로 만든다(나머지는 들고 있던 먼 메시다).
    vector<float32>   listHeight = pTerrain->getHeightfield().getHeightSamples();
    TerrainSampleRect editedRect{};
    editedRect.include( 5, 5 );
    listHeight[static_cast<size_t>( 5 ) * Util::kResolution + 5] = 3.0f;
    SW_REQUIRE_TRUE( pTerrain->writeHeights( listHeight, editedRect ) );
    SW_REQUIRE_EQUAL( 0u, TerrainComponentTestAccess::getStaleChunkCount( *pTerrain ) );
    const uint64 builtBeforeFar = TerrainComponentTestAccess::getChunkMeshBuildCount( *pTerrain );
    (void)pTerrain->updateLODs( farPosition );
    const uint64 builtByFar = TerrainComponentTestAccess::getChunkMeshBuildCount( *pTerrain ) - builtBeforeFar;
    SW_EXPECT_TRUE( 0 < builtByFar && builtByFar < chunkCount );
}

/**
 * @brief [TerrainLODTest] 새로 읽은 지형은 메시 없이(백그라운드가 없으면 삼각형 둘짜리 청크로) 태어나고, 첫 시점이 정한 LOD 만 짓는다 — 여유는 LOD 0 쪽을 붙들고, 시점이 없는 씬은 모두 LOD 0 이다
 */
SW_TEST_CASE( TerrainLODTest, LoadBuildsOnlyTheLODsTheFirstViewNeeds )
{
    namespace Util = TerrainLODTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, Util::kResolution, "first.heightfield" );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    GameObject*                     pObject = manager.createGameObject( hashed_string( "Terrain" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    TerrainComponent* pTerrain = pObject->addComponent<TerrainComponent>();
    SW_REQUIRE_NOT_NULL( pTerrain );
    pTerrain->setLODDistance( 20.0f );
    pTerrain->setHeightfieldPath( heightfieldID );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );
    const TerrainChunkLayout layout = pTerrain->getChunkLayout();
    SW_EXPECT_EQUAL( FrameJob::isBackgroundAvailable() ? 0u : 4u, TerrainComponentTestAccess::getChunkVertexCount( *pTerrain, 0, 0 ) );

    // 청크 (0, 0) 의 서쪽 21 m — 임계값 20 m 를 막 넘어 LOD 1 이지만 여유(10 %)가 LOD 0 을 붙든다.
    const float3 origin        = pTerrain->getHeightfield().getOrigin();
    const float3 viewPosition  = origin + float3{ -21.0f, pTerrain->getHeightfield().getSampleHeight( 16, 16 ), 1.0f };
    const uint64 builtBySpawn  = TerrainComponentTestAccess::getChunkMeshBuildCount( *pTerrain );
    const uint32 changedByView = pTerrain->updateLODs( viewPosition );
    SW_EXPECT_EQUAL( 0u, TerrainComponentTestAccess::getChunkLOD( *pTerrain, 0, 0 ) );
    SW_EXPECT_TRUE( TerrainComponentTestAccess::getChunkLOD( *pTerrain, layout._chunkCountX - 1, layout._chunkCountZ - 1 ) > 0u );
    SW_EXPECT_EQUAL( static_cast<uint64>( changedByView ), TerrainComponentTestAccess::getChunkMeshBuildCount( *pTerrain ) - builtBySpawn );
    pTerrain->chooseInitialLODs(); // 이미 골랐다
    SW_EXPECT_TRUE( TerrainComponentTestAccess::getChunkLOD( *pTerrain, layout._chunkCountX - 1, layout._chunkCountZ - 1 ) > 0u );

    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );
    pTerrain->chooseInitialLODs(); // 매니저에 카메라가 없다
    Util::waitForBackground();
    pTerrain->chooseInitialLODs(); // 다 지은 것을 거둔다
    SW_EXPECT_FALSE( pTerrain->isAwaitingFirstMeshes() );
    SW_EXPECT_TRUE( TerrainComponentTestAccess::getChunkVertexCount( *pTerrain, 0, 0 ) > 4u );
    for ( uint32 chunkIndex = 0; chunkIndex < layout.getChunkCount(); ++chunkIndex )
    {
        SW_EXPECT_EQUAL( 0u, TerrainComponentTestAccess::getChunkLOD( *pTerrain, layout.getChunkX( chunkIndex ), layout.getChunkZ( chunkIndex ) ) );
    }
}

/**
 * @brief [TerrainLODTest] 뷰 컷은 여유 없이 거리 그대로 고른다 — 여유가 붙들던 청크가 컷에서 바뀌고, 컷 결과는 다음 틱에도 그대로다
 * @details 변이: 컷에서도 여유를 두면 멀어지는 어느 걸음에서도 바뀌는 청크가 없다.
 */
SW_TEST_CASE( TerrainLODTest, ViewCutIgnoresHysteresis )
{
    namespace Util = TerrainLODTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, Util::kResolution, "cut.heightfield" );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    GameObject*                     pObject = manager.createGameObject( hashed_string( "Terrain" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    TerrainComponent* pTerrain = pObject->addComponent<TerrainComponent>();
    SW_REQUIRE_NOT_NULL( pTerrain );
    pTerrain->setLODDistance( 20.0f );
    pTerrain->setHeightfieldPath( heightfieldID );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );

    (void)pTerrain->updateLODs( float3{ 1.0f, 2.0f, 1.0f }, false );
    float3 position{ 1.0f, 2.0f, 1.0f };
    uint32 changedByCut = 0;
    for ( uint32 step = 0; step < 400 && changedByCut == 0; ++step )
    {
        position._x -= 0.25f; // 지형 밖으로 조금씩 물러난다 — 문턱을 막 넘은 청크는 여유가 붙든다
        (void)pTerrain->updateLODs( position );
        changedByCut = pTerrain->updateLODs( position, false );
    }
    SW_EXPECT_TRUE( changedByCut > 0 );
    SW_EXPECT_EQUAL( 0u, pTerrain->updateLODs( position ) );
}

/**
 * @brief [TerrainLODTest] 프레임을 넘겨 지은 LOD 메시는 그 자리에서 지은 것과 바이트가 같고, 짓는 사이 높이를 쓰면 버리고 새 높이로 다시 짓는다
 * @details 첫 짓기(로드)는 그 자리에서 고른 지형과, 다음 짓기는 LOD 를 바꾼 지형과 견준다. 첫 짓기를 거두기 전에는 레지스트리에 없다. 변이: 낡은 결과를 받으면 높이를 쓴 청크가 옛 높이로 남아 두 지형이 갈린다.
 */
SW_TEST_CASE( TerrainLODTest, BackgroundBuildMatchesImmediateBuild )
{
    namespace Util = TerrainLODTestUtil;
    const test::ScopedScratchDomain domain;
    HeightfieldAsset                asset;
    asset._resolution = Util::kResolution;
    asset._listHeight.resize( static_cast<size_t>( Util::kResolution ) * Util::kResolution );
    for ( size_t sampleIndex = 0; sampleIndex < asset._listHeight.size(); ++sampleIndex )
    {
        asset._listHeight[sampleIndex] = static_cast<uint16>( sampleIndex * 7919u ); // 흩어진 높이 - 메시가 자리마다 다르다
    }
    vector<uint8> bytes;
    asset.saveToMemory( bytes );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "background.heightfield" ), bytes ).has_value() );

    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    TerrainComponent*               arrTerrain[2]{};
    for ( TerrainComponent*& pTerrain : arrTerrain )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( "Terrain" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        pTerrain = pObject->addComponent<TerrainComponent>();
        SW_REQUIRE_NOT_NULL( pTerrain );
        pTerrain->setLODDistance( 20.0f );
        pTerrain->setHeightfieldPath( test::ScopedScratchDomain::makeID( "background.heightfield" ).str() );
        SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );
    }
    TerrainComponent& immediate            = *arrTerrain[0];
    TerrainComponent& background           = *arrTerrain[1];
    const auto        countDifferentChunks = [&immediate, &background]()
    {
        uint32 differentCount = 0;
        for ( uint32 chunkIndex = 0; chunkIndex < immediate.getChunkLayout().getChunkCount(); ++chunkIndex )
        {
            const Mesh&               lhs           = TerrainComponentTestAccess::getChunkMesh( immediate, chunkIndex );
            const Mesh&               rhs           = TerrainComponentTestAccess::getChunkMesh( background, chunkIndex );
            const vector<MeshVertex>& listLhsVertex = lhs.getCPUView().getVertices();
            const vector<MeshVertex>& listRhsVertex = rhs.getCPUView().getVertices();
            const bool                bSameSize     = listLhsVertex.size() == listRhsVertex.size() && lhs.getIndices() == rhs.getIndices();
            const bool                bSame         = bSameSize && Memory::compare( listLhsVertex.data(), listRhsVertex.data(), listLhsVertex.size() * sizeof( MeshVertex ) ) == 0;
            differentCount += bSame ? 0u : 1u;
        }
        return differentCount;
    };

    const float3 nearPosition{ 1.0f, 2.0f, 1.0f };
    SW_REQUIRE_EQUAL( 0u, countDifferentChunks() );
    SW_REQUIRE_TRUE( immediate.updateLODs( nearPosition ) > 0 );
    TerrainComponentTestAccess::chooseWantedLODs( background, nearPosition );
    TerrainComponentTestAccess::launchLODBuild( background );
    SW_EXPECT_TRUE( countDifferentChunks() > 0 ); // 받기 전에는 앞 메시다
    Util::waitForBackground();
    SW_EXPECT_EQUAL( FrameJob::isBackgroundAvailable(), background.isAwaitingFirstMeshes() );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::tryFinishLODBuild( background ) );
    SW_EXPECT_EQUAL( 0u, countDifferentChunks() );
    background.chooseInitialLODs(); // 이미 골랐다 - 배치만 등록한다
    SW_EXPECT_FALSE( background.isAwaitingFirstMeshes() );

    // 넘긴 뒤 높이를 쓴다 - 낡은 결과는 버리고, 다시 넘긴 것이 새 높이로 짓는다.
    const float3 farCorner = immediate.getHeightfield().getOrigin() + float3{ immediate.getHeightfield().getSize()._x, 2.0f, immediate.getHeightfield().getSize()._y };
    TerrainComponentTestAccess::chooseWantedLODs( background, farCorner );
    TerrainComponentTestAccess::launchLODBuild( background );
    vector<float32>   listHeight = immediate.getHeightfield().getHeightSamples();
    TerrainSampleRect editedRect{};
    editedRect.include( Util::kResolution - 5, Util::kResolution - 5 );
    listHeight[static_cast<size_t>( Util::kResolution - 5 ) * Util::kResolution + Util::kResolution - 5] += 3.0f;
    SW_REQUIRE_TRUE( immediate.writeHeights( listHeight, editedRect ) );
    SW_REQUIRE_TRUE( background.writeHeights( listHeight, editedRect ) );
    Util::waitForBackground();
    const uint32 nearLOD = TerrainComponentTestAccess::getChunkLOD( background, 0, 0 );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::tryFinishLODBuild( background ) );
    SW_EXPECT_EQUAL( nearLOD, TerrainComponentTestAccess::getChunkLOD( background, 0, 0 ) ); // 버렸다
    SW_REQUIRE_TRUE( immediate.updateLODs( farCorner ) > 0 );
    TerrainComponentTestAccess::chooseWantedLODs( background, farCorner );
    TerrainComponentTestAccess::launchLODBuild( background );
    Util::waitForBackground();
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::tryFinishLODBuild( background ) );
    SW_EXPECT_EQUAL( 0u, countDifferentChunks() );
}

/**
 * @brief [TerrainLODTest] 257 샘플 지형(청크 64)을 20 m/s 로 오가는 동안 `updateLODs` 의 총 시간과 새로 만든 청크 메시 수입니다(감사 RN-7 측정 — 판정은 통합이 한다).
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=TerrainLODTest.CrossingBench` 5 번, 로그(`TerrainLODTest.CrossingBench`) 값의 중앙값.
 *          60 Hz 로 한쪽 끝에서 다른 끝까지 갔다가 돌아온다 — 돌아오는 길은 들고 있던 메시를 꺼내 써야 한다. 마지막에 컷(맞은편 끝으로 순간 이동)을 두 번 한다.
 */
SW_TEST_CASE( TerrainLODTest, CrossingBench, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다" )
{
    constexpr uint32                kResolution = 257;
    const test::ScopedScratchDomain domain;
    HeightfieldAsset                asset;
    asset._resolution = kResolution;
    asset._listHeight.assign( static_cast<size_t>( kResolution ) * kResolution, uint16{ 0 } );
    vector<uint8> bytes;
    asset.saveToMemory( bytes );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "bench.heightfield" ), bytes ).has_value() );

    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Terrain" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    TerrainComponent* pTerrain = pObject->addComponent<TerrainComponent>();
    SW_REQUIRE_NOT_NULL( pTerrain );
    pTerrain->setSize( float2{ 2048.0f, 2048.0f } ); // 2 km
    pTerrain->setLODDistance( 64.0f );
    pTerrain->setHeightfieldPath( test::ScopedScratchDomain::makeID( "bench.heightfield" ).str() );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );

    constexpr float32 kSpeed     = 20.0f;
    constexpr float32 kDeltaTime = 1.0f / 60.0f;
    const uint64      builtStart = TerrainComponentTestAccess::getChunkMeshBuildCount( *pTerrain );
    uint32            changed    = 0;
    const Stopwatch   watch;
    for ( uint32 pass = 0; pass < 2; ++pass ) // 0: 가는 길, 1: 돌아오는 길
    {
        for ( int32 travelledIndex = 0; static_cast<float32>( travelledIndex ) * ( kSpeed * kDeltaTime ) <= 2048.0f; ++travelledIndex )
        {
            const float32 travelled = static_cast<float32>( travelledIndex ) * ( kSpeed * kDeltaTime );
            const float32 x         = pass == 0 ? travelled : 2048.0f - travelled;
            changed += pTerrain->updateLODs( float3{ x, 10.0f, 1024.0f } );
        }
    }
    changed += pTerrain->updateLODs( float3{ 0.0f, 10.0f, 1024.0f } ); // 컷
    changed += pTerrain->updateLODs( float3{ 2048.0f, 10.0f, 1024.0f } );
    const int64  nanos = watch.getElapsed().toNanoseconds();
    const uint64 built = TerrainComponentTestAccess::getChunkMeshBuildCount( *pTerrain ) - builtStart;
    SW_EXPECT_TRUE( built <= changed );
    SW_LOG_INFO_ID( "TerrainLODTest.CrossingBench", "terrain crossing: %# chunk mesh changes, %# built (rest reused), updateLODs total %# ns", changed, built, nanos );
}

SW_TEST_FILE_END()

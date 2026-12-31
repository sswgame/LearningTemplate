// 씬 내비게이션 조각의 순수 로직 — 베이크 경계 자르기, 재베이크 줄 중복 거절, 알린 영역 모으기. 엔진 없이 부른다.
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/NavGeometryCollector.h"
#include "Engine/World/Navigation/Scene/NavMeshState.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Navigation/NavTestSettings.h"
#include "Unit/Engine/World/Navigation/Scene/SceneNavigationSubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestNavMeshRebakeQueue )
using namespace sw;

namespace
{
    /** @struct NavGeometryCollectorTestAccess @brief `NavGeometryCollector` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NavGeometryCollectorTestAccess
    {
        static constexpr const utf8* kClipToSurfaceBox = "clipToSurfaceBox";

        static AABB clipToSurfaceBox( const AABB& geometryBounds, const AABB& surfaceBox ) { return test::ReflectedMethod<AABB( const AABB&, const AABB& )>::callStatic<NavGeometryCollector>( kClipToSurfaceBox, geometryBounds, surfaceBox ); }
    };
} // namespace

SW_TEST_CASE( NavMeshRebakeQueueTest, BakeBoundsAreClippedToTheSurfaceBox )
{
    const sw::AABB geometry{
        sw::float3{-10.0f, -1.0f, -10.0f},
        sw::float3{ 10.0f,  3.0f,  10.0f}
    };
    const sw::AABB surface{
        sw::float3{0.0f, -5.0f,  2.0f},
        sw::float3{4.0f,  5.0f, 20.0f}
    };
    const sw::AABB clipped = NavGeometryCollectorTestAccess::clipToSurfaceBox( geometry, surface );
    SW_EXPECT_NEAR( 0.0f, clipped._min._x, 1.0e-6f );
    SW_EXPECT_NEAR( -1.0f, clipped._min._y, 1.0e-6f );
    SW_EXPECT_NEAR( 2.0f, clipped._min._z, 1.0e-6f );
    SW_EXPECT_NEAR( 4.0f, clipped._max._x, 1.0e-6f );
    SW_EXPECT_NEAR( 3.0f, clipped._max._y, 1.0e-6f );
    SW_EXPECT_NEAR( 10.0f, clipped._max._z, 1.0e-6f );

    // 겹치지 않으면 표면 상자를 그대로 쓴다.
    const sw::AABB apart{
        sw::float3{50.0f, 0.0f, 50.0f},
        sw::float3{60.0f, 1.0f, 60.0f}
    };
    const sw::AABB fallback = NavGeometryCollectorTestAccess::clipToSurfaceBox( geometry, apart );
    SW_EXPECT_NEAR( 50.0f, fallback._min._x, 1.0e-6f );
    SW_EXPECT_NEAR( 60.0f, fallback._max._z, 1.0e-6f );
}

/** @brief [NavMeshRebakeQueueTest] 같은 타일은 줄에 한 번만 서고, 굽는 중인 타일을 다시 넣으면 그 일이 끝날 때까지 줄에 남는다(같은 타일을 둘이 굽지 않는다) */
SW_TEST_CASE( NavMeshRebakeQueueTest, DirtyTileIsQueuedOnceAndInFlightTileWaits )
{
    const NavMeshSettings      settings = test::NavTestSettings::makeSingleAgent();
    const unique_ptr<INavMesh> pNavMesh = NavMeshBackend::createNavMesh();
    SW_REQUIRE_TRUE( pNavMesh->initialize( settings._listAgentType[0], settings, AABB{ float3{ -20.0f, -1.0f, -20.0f }, float3{ 20.0f, 3.0f, 20.0f } } ) );
    NavMeshState::TileBaker tileBaker{ *pNavMesh };
    tileBaker.setGeometry( make_shared<NavMeshGeometry>() );

    tileBaker.addTile( int2{ 0, 1 } );
    tileBaker.addTile( int2{ 0, 1 } );
    tileBaker.addTile( int2{ 1, 0 } );
    SW_EXPECT_EQUAL( 2u, tileBaker.getPendingCount() );

    tileBaker.launch( 1 ); // (0, 1) 만 굽는다. 끼우기 전까지는 굽는 중이다
    SW_EXPECT_EQUAL( 2u, tileBaker.getPendingCount() );
    tileBaker.addTile( int2{ 0, 1 } );
    SW_EXPECT_EQUAL( 3u, tileBaker.getPendingCount() );
    tileBaker.launch( 4 ); // (1, 0) 만 넘어간다
    tileBaker.addTile( int2{ 0, 1 } );
    SW_EXPECT_EQUAL( 3u, tileBaker.getPendingCount() ); // 넘어갔다면 줄이 비어 하나 더 선다
}

/** @brief [NavMeshRebakeQueueTest] 줄에 선 메시를 풀지 않은 기하를 넘겨도 읽는 함수는 푼 뒤의 기하를 본다 — 바로 더한 기하와 영역 해시가 같다 */
SW_TEST_CASE( NavMeshRebakeQueueTest, GeometryWithQueuedMeshIsResolvedBeforeReads )
{
    const NavMeshSettings      settings = test::NavTestSettings::makeSingleAgent();
    const unique_ptr<INavMesh> pNavMesh = NavMeshBackend::createNavMesh();
    SW_REQUIRE_TRUE( pNavMesh->initialize( settings._listAgentType[0], settings, AABB{ float3{ -20.0f, -1.0f, -20.0f }, float3{ 20.0f, 3.0f, 20.0f } } ) );
    vector<MeshVertex> listVertex;
    for ( const float3& point : { float3{ 0.0f, 0.0f, 0.0f }, float3{ 0.0f, 0.0f, 6.0f }, float3{ 6.0f, 0.0f, 6.0f } } )
    {
        listVertex.push_back( MeshVertex::make( point, float3{ 0.0f, 1.0f, 0.0f }, float2{} ) );
    }
    vector<uint32>  listIndex{ 0, 1, 2 };
    NavMeshGeometry direct;
    SW_REQUIRE_TRUE( direct.addTriangles( listVertex, listIndex.data(), 3, float4x4{}, 0 ) );
    shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setGeometry( std::move( listVertex ), std::move( listIndex ) ) );
    shared_ptr<NavMeshGeometry> pQueued = make_shared<NavMeshGeometry>();
    pQueued->queueMesh( std::move( mesh ), float4x4{}, 0, hashed_string{ "NavMeshRebakeQueueTestMesh" } );
    SW_EXPECT_TRUE( pQueued->hasQueuedInputs() );

    NavMeshState::TileBaker tileBaker{ *pNavMesh };
    tileBaker.setGeometry( std::move( pQueued ) );
    const NavMeshGeometry* pGeometry = tileBaker.findGeometry();
    SW_REQUIRE_NOT_NULL( pGeometry );
    SW_EXPECT_FALSE( pGeometry->hasQueuedInputs() );
    SW_EXPECT_EQUAL( 1u, pGeometry->getTriangleCount() );
    const AABB region{ float3{ -1.0f, -1.0f, -1.0f }, float3{ 7.0f, 1.0f, 7.0f } };
    SW_EXPECT_EQUAL( direct.computeRegionHash( region ), pGeometry->computeRegionHash( region ) );
}

/** @brief [NavMeshRebakeQueueTest] 기하를 바꾸면 영역 해시가 달라진 타일만 줄에 선다 — 내용이 같은 기하면 하나도 서지 않는다 */
SW_TEST_CASE( NavMeshRebakeQueueTest, ReplacedGeometryQueuesOnlyChangedTiles )
{
    const NavMeshSettings      settings = test::NavTestSettings::makeSingleAgent();
    const unique_ptr<INavMesh> pNavMesh = NavMeshBackend::createNavMesh();
    SW_REQUIRE_TRUE( pNavMesh->initialize( settings._listAgentType[0], settings, AABB{ float3{ -20.0f, -1.0f, -20.0f }, float3{ 20.0f, 3.0f, 20.0f } } ) );
    const auto makeGeometry = []( bool bExtraBox )
    {
        shared_ptr<NavMeshGeometry> pGeometry = make_shared<NavMeshGeometry>();
        SW_EXPECT_TRUE( pGeometry->addBox( float3{ 20.0f, 0.5f, 20.0f }, float4x4{}, 0 ) );
        if ( bExtraBox )
            SW_EXPECT_TRUE( pGeometry->addBox( float3{ 0.5f, 1.0f, 0.5f }, float4x4::makeTranslation( float3{ -15.0f, 1.0f, -15.0f } ), 0 ) );
        return pGeometry;
    };
    NavMeshState::TileBaker tileBaker{ *pNavMesh };
    tileBaker.setGeometry( makeGeometry( false ) );
    tileBaker.replaceGeometry( makeGeometry( false ) );
    SW_EXPECT_TRUE( tileBaker.isGeometryBusy() ); // 견준 결과를 거두기 전이다
    SW_EXPECT_EQUAL( 1u, tileBaker.getPendingCount() );
    tileBaker.wait();
    SW_EXPECT_TRUE( tileBaker.collectChangedTiles() );
    SW_EXPECT_FALSE( tileBaker.isGeometryBusy() );
    SW_EXPECT_EQUAL( 0u, tileBaker.getPendingCount() );

    const shared_ptr<NavMeshGeometry> pBefore       = makeGeometry( false );
    const shared_ptr<NavMeshGeometry> pAfter        = makeGeometry( true );
    const NavTileGrid&                grid          = pNavMesh->getTileGrid();
    uint32                            expectedCount = 0;
    for ( int32 tileIndex = 0; tileIndex < grid.getTileCount(); ++tileIndex )
    {
        const AABB region = pNavMesh->computeTileBakeRegion( tileIndex % grid._tileCountX, tileIndex / grid._tileCountX );
        if ( pBefore->computeRegionHash( region ) != pAfter->computeRegionHash( region ) )
            ++expectedCount;
    }
    SW_REQUIRE_TRUE( 0u < expectedCount && expectedCount < static_cast<uint32>( grid.getTileCount() ) );
    tileBaker.replaceGeometry( makeGeometry( true ) );
    // 견준 결과를 거두지 않은 채 같은 기하로 또 바꾼다 — 앞 견주기가 찾은 타일이 사라지지 않는다.
    tileBaker.replaceGeometry( makeGeometry( true ) );
    tileBaker.wait();
    SW_EXPECT_TRUE( tileBaker.collectChangedTiles() );
    SW_EXPECT_EQUAL( expectedCount, tileBaker.getPendingCount() );
}

SW_TEST_CASE( NavMeshRebakeQueueTest, InvalidatedAreasAreCountedUntilCleared )
{
    using TestAccess = SceneNavigationSubsystemTestAccess;
    GameObjectManager         manager;
    SceneNavigationSubsystem& navigation = manager.getSubsystem<SceneNavigationSubsystem>();
    SW_EXPECT_EQUAL( 0u, TestAccess::getPendingTileCount( navigation ) );

    // 뒤집힌 상자(빈 경계)는 버린다.
    navigation.invalidateArea( AABB{ float3{ 1.0f, 1.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }, false );
    SW_EXPECT_EQUAL( 0u, TestAccess::getPendingTileCount( navigation ) );

    navigation.invalidateArea( AABB{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 1.0f, 1.0f, 1.0f } }, false );
    navigation.invalidateArea( AABB{ float3{ 2.0f, 0.0f, 2.0f }, float3{ 3.0f, 1.0f, 3.0f } }, true );
    SW_EXPECT_EQUAL( 2u, TestAccess::getPendingTileCount( navigation ) );

    navigation.onSceneCleared();
    SW_EXPECT_EQUAL( 0u, TestAccess::getPendingTileCount( navigation ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, TestAccess::getRebakedTileCount( navigation ).get() );
}

SW_TEST_FILE_END()

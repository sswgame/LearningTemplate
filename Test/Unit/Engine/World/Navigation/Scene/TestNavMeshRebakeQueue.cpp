// 씬 내비게이션 조각의 순수 로직 — 베이크 경계 자르기, 재베이크 줄 중복 거절, 알린 영역 모으기. 엔진 없이 부른다.
#include "pch.h"

#include "Core/Math/AABB.h"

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

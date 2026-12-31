/**
 * @file TestSceneNavigationBake.cpp
 * @brief 바닥이 있는 씬에서 다시 베이크(`SceneNavigationSubsystem::rebakeAllNavMeshes`, 에디터 `navigation.bake` 가 부른다)가 내비메시를 세우는지 봅니다. 장치 없이 돈다.
 */
#include "pch.h"

#include "Core/Diagnostics/CacheStats.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/ContentSource.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Component/NavMeshLinkComponent.h"
#include "Engine/World/Navigation/Component/NavMeshModifierComponent.h"
#include "Engine/World/Navigation/Component/NavMeshSurfaceComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshAsset.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSettings.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Diagnostics/CacheStatsHandleTestAccess.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedContentSource.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Navigation/NavTestSettings.h"
#include "Unit/Engine/World/Navigation/Scene/NavBoxSourceTestComponent.h"
#include "Unit/Engine/World/Navigation/Scene/SceneNavigationSubsystemTestAccess.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"

SW_TEST_FILE_BEGIN( TestSceneNavigationBake )

using namespace sw;

namespace
{
    struct SceneNavigationBakeTestUtil
    {
        /** @brief @p pOwner 의 기하로 @p center(기본 원점)에 놓인 상자 하나를 내게 합니다. 반 크기를 주지 않으면 16 m × 16 m 바닥입니다. */
        static void attachFloor( GameObject* pOwner, const float3& center = float3{}, const float3& halfExtents = float3{ 8.0f, 0.5f, 8.0f } )
        {
            NavBoxSourceTestComponent::attach( pOwner, { NavTestBox{ center, halfExtents } } );
        }

        /** @brief 바닥 오브젝트 하나의 씬입니다. @p bSurface 면 그 오브젝트에 기본 종류를 맡는 표면(메시 · 강체 모두)을 단다. */
        static SceneDocument makeDocument( bool bSurface = true )
        {
            SceneDocument doc{};
            doc._name   = "NavBake";
            doc._bValid = true;
            doc._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Ground", "0,0,0", {}, bSurface ? "<NavMeshSurfaceComponent _geometrySource=\"Both\" />" : "" ) );
            return doc;
        }
    };
    using Util = SceneNavigationBakeTestUtil;
} // namespace

SW_TEST_CASE( SceneNavigationBakeTest, RebakeOnFloorSceneBuildsNavMesh )
{
    const NavMeshSettings settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string   agentName = settings._listAgentType[0]._name;

    Scene scene{ "NavBake" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument() ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
    navigation.setSettings( settings );

    const INavMesh* pFirst = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_EXPECT_TRUE( pFirst->getPolygonCount() > 0 );

    // 에디터 베이크 버튼과 같은 길 — 마련했던 종류를 버리고 다시 세운다.
    SW_EXPECT_EQUAL( 1u, navigation.rebakeAllNavMeshes() );
    navigation.flushTileBakes();
    const INavMesh* pRebaked = navigation.findNavMesh( agentName );
    SW_REQUIRE_NOT_NULL( pRebaked );
    SW_EXPECT_TRUE( pRebaked->getPolygonCount() > 0 );
    vector<hashed_string> listAgentType;
    navigation.collectBakedAgentTypes( listAgentType );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listAgentType.size() );
    SW_EXPECT_TRUE( listAgentType[0] == agentName );
}

/**
 * @brief [SceneNavigationBakeTest] 결함: 같은 씬을 켤 때마다(프로세스마다) 같은 타일을 처음부터 게임 스레드에서 구웠다
 *        — 앞서 같은 입력으로 구운 것이 DDC 에 있으면 끼우고, 그 타일 바이트가 다시 굽기(남긴 것을 읽지 않는다)의 것과 같다
 */
SW_TEST_CASE( SceneNavigationBakeTest, SameSceneInputReusesBakedTiles )
{
    const NavMeshSettings           settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string             agentName = settings._listAgentType[0]._name;
    const CacheStatsCounters* const pStats    = CacheStatsHandleTestAccess::getCounters( CacheStats::getOrCreate( "NavMeshBake" ) );
    SW_REQUIRE_NOT_NULL( pStats );

    for ( uint32 runIndex = 0; runIndex < 2; ++runIndex )
    {
        const uint64 hitCount = pStats->getHitCount();
        Scene        scene{ "NavBake" };
        SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument() ) );
        GameObjectManager&        objects    = *scene.getObjectManager();
        SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
        SceneNavigationSubsystemTestAccess::setSourcePath( navigation, "test/navbake_reuse.scene.xml" );
        Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
        navigation.setSettings( settings );
        const INavMesh* pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
        SW_REQUIRE_NOT_NULL( pNavMesh );
        NavPath path;
        SW_EXPECT_TRUE( navigation.findPath( agentName, float3{ -3.0f, 0.5f, 0.0f }, float3{ 3.0f, 0.5f, 0.0f }, path ) == NavPathStatus::Complete );
        if ( runIndex == 0 )
            continue; // DDC 는 실행 사이에 남는다 — 처음은 앞선 테스트 실행이 남긴 것을 읽었을 수 있어 세지 않는다

        SW_EXPECT_EQUAL( hitCount + 1, pStats->getHitCount() );
        vector<NavTileData> listReusedTile;
        pNavMesh->collectTiles( listReusedTile );
        SW_REQUIRE_EQUAL( 1u, navigation.rebakeAllNavMeshes() );
        SW_EXPECT_EQUAL( hitCount + 1, pStats->getHitCount() );
        const INavMesh* pRebaked = navigation.findNavMesh( agentName );
        SW_REQUIRE_NOT_NULL( pRebaked );
        vector<NavTileData> listRebakedTile;
        pRebaked->collectTiles( listRebakedTile );
        SW_REQUIRE_TRUE( listRebakedTile.empty() == false );
        SW_REQUIRE_EQUAL( listRebakedTile.size(), listReusedTile.size() );
        for ( size_t tileIndex = 0; tileIndex < listRebakedTile.size(); ++tileIndex )
        {
            SW_EXPECT_TRUE( listRebakedTile[tileIndex]._bytes == listReusedTile[tileIndex]._bytes );
        }
    }
}

/**
 * @brief [SceneNavigationBakeTest] 결함: 설정 해시가 맞지 않는 쿠킹본을 경고만 남기고 런타임에 구웠다(쿠킹본만 읽는 배포가 매 기동 조용히 느려진다)
 *        — 쿠킹본만 읽는 실행은 오류로 멈추고, 소스 실행만 굽는다
 */
SW_TEST_CASE( SceneNavigationBakeTest, StaleCookedNavMeshIsRefusedInCookedContent )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.CookedNavmeshRefused" );
    SW_EXPECT_LOG( "SceneNavigationSubsystem.CookedNavmeshBakedAtRuntime" );
    const NavMeshSettings settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string   agentName = settings._listAgentType[0]._name;
    NavMeshAssetEntry     staleEntry;
    staleEntry._agentType    = agentName;
    staleEntry._settingsHash = NavMeshSettings::computeAgentTypeHash( settings._listAgentType[0] ) + 1u;
    shared_ptr<NavMeshAsset> pStale = make_shared<NavMeshAsset>();
    pStale->setEntry( staleEntry );
    PackManager* pPacks = engine::EngineScopeUtil::findSubsystem<PackManager>(); // 테스트 호스트는 에셋 매니저가 팩 매니저를 건다
    SW_REQUIRE_NOT_NULL( pPacks );

    for ( const ContentSource source : { ContentSource::Cooked, ContentSource::Source } )
    {
        Scene scene{ "NavBake" };
        SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument() ) );
        GameObjectManager&        objects    = *scene.getObjectManager();
        SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
        Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
        navigation.setSettings( settings );
        navigation.setCookedAsset( pStale );
        const test::ScopedContentSource contentSource{ *pPacks, source };
        const INavMesh*                 pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
        if ( source == ContentSource::Cooked )
            SW_EXPECT_NULL( pNavMesh );
        else
            SW_EXPECT_NOT_NULL( pNavMesh );
    }
}

/**
 * @brief [SceneNavigationBakeTest] 전체 입력 해시를 견줄 항목이 있을 때만 재도록 옮긴 뒤에도(`MeshPreparation::installCooked`) 설정은 맞고 씬 입력만 다른 쿠킹본을
 *        쿠킹 실행은 거절하고 소스 실행은 굽는다
 */
SW_TEST_CASE( SceneNavigationBakeTest, CookedNavMeshWithOtherInputIsRefusedInCookedContent )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.CookedNavmeshRefused" );
    SW_EXPECT_LOG( "SceneNavigationSubsystem.CookedNavmeshBakedAtRuntime" );
    const NavMeshSettings settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string   agentName = settings._listAgentType[0]._name;
    NavMeshAssetEntry     staleEntry;
    staleEntry._agentType    = agentName;
    staleEntry._settingsHash = NavMeshSettings::computeAgentTypeHash( settings._listAgentType[0] );
    staleEntry._inputHash    = 1u; // 바닥 기하의 해시가 아니다
    shared_ptr<NavMeshAsset> pStale = make_shared<NavMeshAsset>();
    pStale->setEntry( staleEntry );
    PackManager* pPacks = engine::EngineScopeUtil::findSubsystem<PackManager>();
    SW_REQUIRE_NOT_NULL( pPacks );

    for ( const ContentSource source : { ContentSource::Cooked, ContentSource::Source } )
    {
        Scene scene{ "NavBake" };
        SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument() ) );
        GameObjectManager&        objects    = *scene.getObjectManager();
        SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
        Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
        navigation.setSettings( settings );
        navigation.setCookedAsset( pStale );
        const test::ScopedContentSource contentSource{ *pPacks, source };
        const INavMesh*                 pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
        if ( source == ContentSource::Cooked )
            SW_EXPECT_NULL( pNavMesh );
        else
            SW_EXPECT_NOT_NULL( pNavMesh );
    }
}

/**
 * @brief [SceneNavigationBakeTest] 결함: 표면이 없는 씬을 소스 실행은 모은 기하 전체로 굽고 쿠킹 실행은 내비 없이 두어, 같은 씬이 실행마다 다르게 걸었다
 *        — 두 실행 모두 표면이 맡지 않는 종류는 내비메시가 없고 경고를 남긴다(언리얼 NavMeshBoundsVolume)
 */
SW_TEST_CASE( SceneNavigationBakeTest, SceneWithoutSurfaceHasNoNavMeshInEitherRun )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.NavmeshNoSurface" );
    const NavMeshSettings settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string   agentName = settings._listAgentType[0]._name;
    PackManager*          pPacks    = engine::EngineScopeUtil::findSubsystem<PackManager>();
    SW_REQUIRE_NOT_NULL( pPacks );

    for ( const ContentSource source : { ContentSource::Cooked, ContentSource::Source } )
    {
        Scene scene{ "NavBake" };
        SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( false ) ) );
        GameObjectManager&        objects    = *scene.getObjectManager();
        SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
        Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
        navigation.setSettings( settings );
        navigation.setCookedAsset( make_shared<NavMeshAsset>() ); // 쿠커는 표면 없는 씬의 종류를 굽지 않는다
        const test::ScopedContentSource contentSource{ *pPacks, source };
        SW_EXPECT_NULL( SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName ) );
    }
}

/**
 * @brief [SceneNavigationBakeTest] 결함 막기: 표면이 없어 실패로 둔 종류가 나중에 온 표면(스트리밍 셀 · 스폰한 프리팹)으로도 영영 마련되지 않으면 안 된다
 *        — 그 종류를 맡는 표면이 등록되면 다음 마련이 굽는다
 */
SW_TEST_CASE( SceneNavigationBakeTest, SurfaceAddedLaterBuildsTheFailedAgentType )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.NavmeshNoSurface" );
    const NavMeshSettings settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string   agentName = settings._listAgentType[0]._name;

    Scene scene{ "NavBake" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument( false ) ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    GameObject*               pGround    = objects.findGameObjectByName( hashed_string{ "Ground" } );
    SW_REQUIRE_NOT_NULL( pGround );
    Util::attachFloor( pGround );
    navigation.setSettings( settings );
    SW_EXPECT_NULL( SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName ) );

    NavMeshSurfaceComponent* pSurface = pGround->addComponent<NavMeshSurfaceComponent>();
    SW_REQUIRE_NOT_NULL( pSurface );
    pSurface->setGeometrySource( NavGeometrySource::Both );
    const INavMesh* pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
    SW_REQUIRE_NOT_NULL( pNavMesh );
    SW_EXPECT_TRUE( pNavMesh->getPolygonCount() > 0 );
}

/**
 * @brief [SceneNavigationBakeTest] 결함: 표면은 늘 켜져 있고 기하만 끈 데이터 레이어에 있는 씬은 레이어를 켜고 꺼도 내비메시가 그대로였다(묶음이 오르내릴 때 알리는 곳이 없었다)
 *        — 묶음이 오르면 그 기하가 닿은 타일만 다시 굽고, 내리면 다시 열린다
 * @details 바닥(16 m × 16 m, 타일 2 × 2)을 가로지르는 벽이 `Night` 레이어에 있다. 벽은 서쪽 타일 열에만 닿는다.
 *          변이: `refreshSceneContentGeometry` 를 부르지 않으면 레이어를 켠 뒤에도 재베이크 수가 0 이고 경로가 `Complete` 로 남는다. 타일마다 입력 해시를 견주지 않으면 네 타일을 모두 굽는다.
 */
SW_TEST_CASE( SceneNavigationBakeTest, DataLayerGeometryRebakesOnlyTheTilesItTouches )
{
    const NavMeshSettings settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string   agentName = settings._listAgentType[0]._name;
    SceneDocument         doc       = Util::makeDocument();
    SceneDataLayerDef     night{}; // 처음 꺼져 있다
    night._name = "Night";
    doc._sceneSettings._listDataLayer.push_back( night );
    SceneDocument::GameObjectNode wall = test::SceneTestNode::make( 2, "Wall", "0,0,0" );
    wall._listDataLayer.push_back( "Night" );
    doc._listGameObjectNode.push_back( wall );

    Scene scene{ "NavLayer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    SceneDataLayerSubsystem&  layers     = objects.getSubsystem<SceneDataLayerSubsystem>();
    Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
    navigation.setSettings( settings );
    const INavMesh* pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
    SW_REQUIRE_NOT_NULL( pNavMesh );
    const uint64 tileCount = static_cast<uint64>( pNavMesh->getTileGrid().getTileCount() );
    SW_REQUIRE_EQUAL( uint64{ 4 }, tileCount );
    const float3 west{ -6.0f, 0.5f, 0.0f };
    const float3 east{ 6.0f, 0.5f, 0.0f };
    NavPath      open;
    SW_REQUIRE_TRUE( navigation.findPath( agentName, west, east, open ) == NavPathStatus::Complete );
    navigation.update( GameSeconds{ 0.0f } ); // 오르내린 묶음이 없다 — 굽지 않는다
    navigation.flushTileBakes();
    SW_EXPECT_EQUAL( uint64{ 0 }, SceneNavigationSubsystemTestAccess::getRebakedTileCount( navigation ).get() );

    SW_REQUIRE_TRUE( layers.setLayerActive( "Night", true ) );
    layers.update( GameSeconds{ 0.0f } ); // `DestroyPost` 자리 — 묶음을 짓는다
    GameObject* pWall = objects.findGameObjectByName( hashed_string{ "Wall" } );
    SW_REQUIRE_NOT_NULL( pWall );
    // 벽은 x -2.5 ~ -1.5, 바닥의 z 를 끝까지 가로지른다 — 서쪽 타일 열(x -8 ~ 1.6)에만 닿는다.
    Util::attachFloor( pWall, float3{ -2.0f, 2.0f, 0.0f }, float3{ 0.5f, 2.0f, 8.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    navigation.flushTileBakes();
    const uint64 rebakedWithWall = SceneNavigationSubsystemTestAccess::getRebakedTileCount( navigation ).get();
    SW_EXPECT_TRUE( rebakedWithWall > 0 );
    SW_EXPECT_TRUE( rebakedWithWall < tileCount ); // 벽이 닿지 않은 동쪽 타일 열은 굽지 않는다
    NavPath blocked;
    SW_EXPECT_TRUE( navigation.findPath( agentName, west, east, blocked ) != NavPathStatus::Complete );

    SW_REQUIRE_TRUE( layers.setLayerActive( "Night", false ) );
    layers.update( GameSeconds{ 0.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    navigation.flushTileBakes();
    SW_EXPECT_TRUE( SceneNavigationSubsystemTestAccess::getRebakedTileCount( navigation ).get() > rebakedWithWall );
    NavPath reopened;
    SW_EXPECT_TRUE( navigation.findPath( agentName, west, east, reopened ) == NavPathStatus::Complete );
}

/**
 * @brief [SceneNavigationBakeTest] 결함: 쿠킹 실행에서 세이브가 다른 데이터 레이어 구성을 얹으면 전체 입력 해시가 달라 쿠킹본을 통째로 거절했다(내비 없음)
 *        — 타일 입력 해시가 다른 타일만 다시 굽는다
 * @details 벽이 `Night` 레이어에 있다. 레이어를 끈 씬으로 쿠킹하고, 켠 씬에 그 쿠킹본을 준다.
 */
SW_TEST_CASE( SceneNavigationBakeTest, CookedNavMeshWithOtherLayersRebakesOnlyTheChangedTiles )
{
    const NavMeshSettings settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string   agentName = settings._listAgentType[0]._name;
    SceneDocument         doc       = Util::makeDocument();
    SceneDataLayerDef     night{};
    night._name = "Night";
    doc._sceneSettings._listDataLayer.push_back( night );
    SceneDocument::GameObjectNode wall = test::SceneTestNode::make( 2, "Wall", "0,0,0" );
    wall._listDataLayer.push_back( "Night" );
    doc._listGameObjectNode.push_back( wall );
    PackManager* pPacks = engine::EngineScopeUtil::findSubsystem<PackManager>();
    SW_REQUIRE_NOT_NULL( pPacks );

    shared_ptr<NavMeshAsset> pCooked = make_shared<NavMeshAsset>();
    {
        Scene scene{ "NavLayer" };
        SW_REQUIRE_TRUE( scene.instantiate( doc ) );
        GameObjectManager&        objects    = *scene.getObjectManager();
        SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
        Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
        navigation.setSettings( settings );
        NavMeshAssetEntry entry;
        SW_REQUIRE_TRUE( navigation.tryMakeCookedEntry( agentName, entry ) );
        pCooked->setEntry( entry );
    }

    Scene scene{ "NavLayer" };
    SW_REQUIRE_TRUE( scene.instantiate( doc ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    SceneDataLayerSubsystem&  layers     = objects.getSubsystem<SceneDataLayerSubsystem>();
    SW_REQUIRE_TRUE( layers.setLayerActive( "Night", true ) );
    layers.update( GameSeconds{ 0.0f } );
    GameObject* pWall = objects.findGameObjectByName( hashed_string{ "Wall" } );
    SW_REQUIRE_NOT_NULL( pWall );
    Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
    Util::attachFloor( pWall, float3{ -2.0f, 2.0f, 0.0f }, float3{ 0.5f, 2.0f, 8.0f } );
    navigation.setSettings( settings );
    navigation.setCookedAsset( pCooked );
    const test::ScopedContentSource contentSource{ *pPacks, ContentSource::Cooked };
    const INavMesh*                 pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
    SW_REQUIRE_NOT_NULL( pNavMesh );
    navigation.flushTileBakes();
    SW_EXPECT_TRUE( SceneNavigationSubsystemTestAccess::getRebakedTileCount( navigation ).get() > 0 );
    SW_EXPECT_TRUE( SceneNavigationSubsystemTestAccess::getRebakedTileCount( navigation ).get() < static_cast<uint64>( pNavMesh->getTileGrid().getTileCount() ) );
    NavPath blocked;
    SW_EXPECT_TRUE( navigation.findPath( agentName, float3{ -6.0f, 0.5f, 0.0f }, float3{ 6.0f, 0.5f, 0.0f }, blocked ) != NavPathStatus::Complete );
}

/**
 * @brief [SceneNavigationBakeTest] 결함: 하위 레벨로 더한 씬의 벽을 내비메시가 몰랐다(데이터 레이어 묶음만 알림이 있었다)
 *        — 다 지으면 그 벽이 닿은 타일만 다시 굽고, 빼면 다시 열린다
 * @details `DataLayerGeometryRebakesOnlyTheTilesItTouches` 와 같은 바닥 · 벽이다. 벽 오브젝트만 하위 레벨 씬 `shop` 에 있다.
 *          변이: `SceneSubLevelSubsystem::getContentSerial` 이 오르지 않으면 더한 뒤에도 재베이크 수가 0 이다.
 */
SW_TEST_CASE( SceneNavigationBakeTest, SubLevelGeometryRebakesTheTilesItTouches )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true }; // 문서 읽기를 갱신이 기다린다
    const NavMeshSettings                    settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string                      agentName = settings._listAgentType[0]._name;
    SceneDocument                            shop{};
    shop._name   = "Shop";
    shop._bValid = true;
    shop._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Wall", "0,0,0" ) );
    SW_REQUIRE_TRUE( shop.save( domain.makeDiskPath( "shop.scene.bin" ), SerializeFormat::Binary ) );

    Scene scene{ "NavSubLevel" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument() ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    SceneSubLevelSubsystem&   subLevels  = objects.getSubsystem<SceneSubLevelSubsystem>();
    Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
    navigation.setSettings( settings );
    SW_REQUIRE_NOT_NULL( SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName ) );
    const float3 west{ -6.0f, 0.5f, 0.0f };
    const float3 east{ 6.0f, 0.5f, 0.0f };

    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", test::ScopedScratchDomain::makeID( "shop.scene.bin" ).str(), SceneSubLevelSubsystem::Placement{} ) );
    subLevels.update( GameSeconds{ 0.0f } );
    objects.mergePendingAdds();
    GameObject* pWall = objects.findGameObjectByName( hashed_string{ "Shop/Wall" } );
    SW_REQUIRE_NOT_NULL( pWall );
    Util::attachFloor( pWall, float3{ -2.0f, 2.0f, 0.0f }, float3{ 0.5f, 2.0f, 8.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    navigation.flushTileBakes();
    const uint64 rebakedWithWall = SceneNavigationSubsystemTestAccess::getRebakedTileCount( navigation ).get();
    SW_EXPECT_TRUE( rebakedWithWall > 0 );
    NavPath blocked;
    SW_EXPECT_TRUE( navigation.findPath( agentName, west, east, blocked ) != NavPathStatus::Complete );

    SW_REQUIRE_TRUE( subLevels.removeSubLevel( "Shop" ) );
    subLevels.update( GameSeconds{ 0.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    navigation.flushTileBakes();
    SW_EXPECT_TRUE( SceneNavigationSubsystemTestAccess::getRebakedTileCount( navigation ).get() > rebakedWithWall );
    NavPath reopened;
    SW_EXPECT_TRUE( navigation.findPath( agentName, west, east, reopened ) == NavPathStatus::Complete );
}

/**
 * @brief [SceneNavigationBakeTest] 결함: 표에 없는 영역 이름을 단 수정자의 기하를 보통 땅으로 구워, 막으려던 곳이 걸을 곳이 되었다
 *        — 그 기하는 굽지 않는다(그 오브젝트가 없는 씬과 폴리곤 수가 같다)
 */
SW_TEST_CASE( SceneNavigationBakeTest, ModifierWithUnknownAreaIsLeftOut )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.NavMeshModifierNamesUnknown" );
    const NavMeshSettings settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string   agentName = settings._listAgentType[0]._name;
    uint32                arrPolygonCount[2]{};
    for ( uint32 caseIndex = 0; caseIndex < 2; ++caseIndex )
    {
        const bool bWithPool = caseIndex == 1;
        Scene      scene{ "NavBake" };
        SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument() ) );
        GameObjectManager&        objects    = *scene.getObjectManager();
        SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
        Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
        // 바닥 옆 30 m 에 같은 바닥 상자를 하나 더 둔다. 수정자의 영역 이름은 표에 없다.
        if ( bWithPool )
        {
            GameObject* pPool = objects.createGameObject( hashed_string{ "Pool" } );
            SW_REQUIRE_NOT_NULL( pPool );
            pPool->addComponent<SceneComponent>()->setWorldPosition( float3{ 30.0f, 0.0f, 0.0f } );
            pPool->addComponent<NavMeshModifierComponent>()->setAreaName( hashed_string{ "SceneNavigationBakeTestUnknownArea" } );
            Util::attachFloor( pPool, float3{ 30.0f, 0.0f, 0.0f } );
        }
        navigation.setSettings( settings );
        const INavMesh* pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
        SW_REQUIRE_NOT_NULL( pNavMesh );
        arrPolygonCount[caseIndex] = pNavMesh->getPolygonCount();
    }
    SW_EXPECT_TRUE( arrPolygonCount[0] > 0u );
    SW_EXPECT_EQUAL( arrPolygonCount[0], arrPolygonCount[1] );
}

/**
 * @brief [SceneNavigationBakeTest] 결함: 막은 링크의 끝을 옮기면 링크 번호가 바뀌는데 막힘을 다시 적지 않아 새 번호가 열렸다
 */
SW_TEST_CASE( SceneNavigationBakeTest, MovedLinkStaysDisabled )
{
    const NavMeshSettings settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string   agentName = settings._listAgentType[0]._name;

    Scene scene{ "NavBake" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument() ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
    navigation.setSettings( settings );

    GameObject* pDoor = objects.createGameObject( hashed_string{ "Door" } );
    SW_REQUIRE_NOT_NULL( pDoor );
    (void)pDoor->addComponent<SceneComponent>();
    NavMeshLinkComponent* pLink = pDoor->addComponent<NavMeshLinkComponent>();
    SW_REQUIRE_NOT_NULL( pLink );
    pLink->setLinkEnabled( false );
    const INavMesh* pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
    SW_REQUIRE_NOT_NULL( pNavMesh );
    navigation.update( GameSeconds{ 0.0f } );
    SW_EXPECT_FALSE( pNavMesh->isOffMeshLinkEnabled( pLink->computeCurrentLinkID() ) );

    pLink->setStartOffset( float3{ 1.0f, 0.0f, 0.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    SW_EXPECT_FALSE( pNavMesh->isOffMeshLinkEnabled( pLink->computeCurrentLinkID() ) );
}

/** @brief [SceneNavigationBakeTest] 결함: 군중에 든 에이전트의 종류를 바꿔도 옛 종류의 군중에 남아 옛 내비메시를 걸었다 */
SW_TEST_CASE( SceneNavigationBakeTest, ChangedAgentTypeMovesTheAgentToItsCrowd )
{
    NavMeshSettings     settings = test::NavTestSettings::makeSingleAgent();
    const hashed_string oldType  = settings._listAgentType[0]._name;
    const hashed_string runner{ "Runner" };
    NavAgentTypeDef     runnerType = settings._listAgentType[0];
    runnerType._name               = runner;
    settings._listAgentType.push_back( runnerType );

    Scene scene{ "NavBake" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument() ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    GameObject*               pGround    = objects.findGameObjectByName( hashed_string{ "Ground" } );
    SW_REQUIRE_NOT_NULL( pGround );
    pGround->getComponent<NavMeshSurfaceComponent>()->setAgentTypes( { oldType, runner } );
    Util::attachFloor( pGround );
    navigation.setSettings( settings );
    SW_REQUIRE_NOT_NULL( SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, oldType ) );
    SW_REQUIRE_NOT_NULL( SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, runner ) );

    GameObject* pObject = objects.createGameObject( hashed_string{ "Walker0" } );
    SW_REQUIRE_NOT_NULL( pObject );
    pObject->addComponent<SceneComponent>()->setWorldPosition( float3{ -6.0f, 0.5f, 0.0f } );
    NavMeshAgentComponent* pAgent = pObject->addComponent<NavMeshAgentComponent>();
    SW_REQUIRE_NOT_NULL( pAgent );
    objects.beginPlay();
    pAgent->setDestination( float3{ 6.0f, 0.5f, 0.0f } );
    const auto step = [&navigation]()
    {
        navigation.update( GameSeconds{ 1.0f / 30.0f } );
        navigation.completeFrameJob();
    };
    step();
    SW_REQUIRE_NOT_NULL( SceneNavigationSubsystemTestAccess::findCrowd( navigation, oldType ) );
    SW_REQUIRE_NOT_NULL( SceneNavigationSubsystemTestAccess::findCrowd( navigation, runner ) );
    SW_REQUIRE_EQUAL( 1u, SceneNavigationSubsystemTestAccess::findCrowd( navigation, oldType )->getActiveAgentCount() );

    pAgent->setAgentType( runner );
    step();
    SW_EXPECT_EQUAL( 0u, SceneNavigationSubsystemTestAccess::findCrowd( navigation, oldType )->getActiveAgentCount() );
    SW_EXPECT_EQUAL( 1u, SceneNavigationSubsystemTestAccess::findCrowd( navigation, runner )->getActiveAgentCount() );
    SW_EXPECT_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Moving );
}

/** @brief [SceneNavigationBakeTest] 결함: 수정자를 그릴 상자 없는 부모에 달면 자손의 타일을 다시 베이크하지 않아 뺀 바닥이 걸을 곳으로 남았다 */
SW_TEST_CASE( SceneNavigationBakeTest, ModifierOnParentRebakesTheChildTiles )
{
    const NavMeshSettings settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string   agentName = settings._listAgentType[0]._name;
    const float3          childCenter{ 30.0f, 0.0f, 0.0f };

    Scene scene{ "NavBake" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeDocument() ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );

    GameObject* pParent = objects.createGameObject( hashed_string{ "Prop" } );
    GameObject* pChild  = objects.createGameObject( hashed_string{ "PropFloor" } );
    SW_REQUIRE_NOT_NULL( pParent );
    SW_REQUIRE_NOT_NULL( pChild );
    (void)pParent->addComponent<SceneComponent>();
    MeshComponent* pMesh = pChild->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setLocalPosition( childCenter );
    pMesh->setLocalScale( float3{ 8.0f, 1.0f, 8.0f } ); // 그릴 상자(단위 큐브)가 자식 바닥의 타일을 덮는다
    SW_REQUIRE_TRUE( pChild->attachToParent( pParent ) );
    Util::attachFloor( pChild, childCenter );
    navigation.setSettings( settings );
    SW_REQUIRE_NOT_NULL( SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName ) );
    AABB box{};
    SW_REQUIRE_FALSE( pParent->tryGetWorldBox( box ) ); // 부모에 상자가 있으면 이 테스트는 결함 자리를 지나지 않는다
    SW_REQUIRE_TRUE( pChild->tryGetWorldBox( box ) );
    const float3 onChild{ 30.0f, 0.5f, 0.0f };
    NavLocation  location;
    SW_REQUIRE_TRUE( navigation.tryGetNearestPoint( agentName, onChild, location ) );

    pParent->addComponent<NavMeshModifierComponent>()->setIgnoreFromBuild( true );
    navigation.flushTileBakes();
    SW_EXPECT_FALSE( navigation.tryGetNearestPoint( agentName, onChild, location ) );
}

/**
 * @brief [SceneNavigationBakeTest] 결함: 플레이를 시작한 갱신이 내비메시 마련(메시 정점 옮기기 · 해시 · 타일 끼우기 · 베이크)을 게임 스레드에서 모두 해 한 프레임이 수십 ms 멈췄다
 *        — 마련은 워커가 하고 끝난 뒤의 갱신이 올린다. 결정적 실행은 시작한 갱신에 서고, 도는 동안 알린 기하 변경도 사라지지 않는다
 * @details 세 회: 결정적 실행 · 워커가 끝난 뒤 갱신이 올림 · `flushTileBakes` 가 도는 마련을 끝냄. 변이: 도는 동안 `processDirtyAreas` 가 알린 영역을 꺼내 버리면 벽을 세운 뒤에도 경로가 `Complete` 다.
 */
SW_TEST_CASE( SceneNavigationBakeTest, PlayStartPreparesNavMeshOnWorkerWithoutLosingChanges )
{
    enum class Arrival : uint8
    {
        Deterministic,
        NextUpdate,
        Flush,
    };
    const NavMeshSettings settings  = test::NavTestSettings::makeSingleAgent();
    const hashed_string   agentName = settings._listAgentType[0]._name;
    const float3          west{ -6.0f, 0.5f, 0.0f };
    const float3          east{ 6.0f, 0.5f, 0.0f };
    for ( const Arrival arrival : { Arrival::Deterministic, Arrival::NextUpdate, Arrival::Flush } )
    {
        const test::ScopedDeterministicRunPolicy finishJobs{ arrival == Arrival::Deterministic };
        SceneDocument                            doc = Util::makeDocument();
        doc._listGameObjectNode.push_back( test::SceneTestNode::make( 2, "Wall", "0,0,0" ) );
        Scene scene{ "NavBake" };
        SW_REQUIRE_TRUE( scene.instantiate( doc ) );
        GameObjectManager&        objects    = *scene.getObjectManager();
        SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
        Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
        navigation.setSettings( settings );
        objects.beginPlay();

        navigation.update( GameSeconds{ 0.0f } );
        // 워커가 이 줄보다 먼저 끝났으면 다음 갱신이 올린다 — 서 있거나 기다린다고 알리거나 둘 중 하나다.
        SW_EXPECT_TRUE( navigation.getWaitingMeshCount() > 0 || navigation.findNavMesh( agentName ) != nullptr );
        if ( arrival == Arrival::Deterministic )
            SW_EXPECT_NOT_NULL( navigation.findNavMesh( agentName ) );

        // 바닥을 가로지르는 벽을 세우고 알린다 — 마련 중인 기하에는 없다.
        Util::attachFloor( objects.findGameObjectByName( hashed_string{ "Wall" } ), float3{ -2.0f, 2.0f, 0.0f }, float3{ 0.5f, 2.0f, 8.0f } );
        navigation.invalidateArea( AABB::fromCenterHalfSize( float3{ -2.0f, 2.0f, 0.0f }, float3{ 0.5f, 2.0f, 8.0f } ), true );
        if ( arrival == Arrival::NextUpdate )
        {
            navigation.update( GameSeconds{ 0.0f } ); // 아직 돌고 있으면 알린 영역을 남겨 둔다
            engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().waitLoadTasks( "SceneNavigationBakeTest" );
            navigation.update( GameSeconds{ 0.0f } );
            SW_EXPECT_EQUAL( 0u, navigation.getWaitingMeshCount() );
            SW_EXPECT_NOT_NULL( navigation.findNavMesh( agentName ) );
        }
        navigation.flushTileBakes();
        SW_EXPECT_EQUAL( 0u, navigation.getWaitingMeshCount() );
        SW_REQUIRE_NOT_NULL( navigation.findNavMesh( agentName ) );
        NavPath blocked;
        SW_EXPECT_TRUE( navigation.findPath( agentName, west, east, blocked ) != NavPathStatus::Complete );
    }
}

/**
 * @brief [SceneNavigationBakeTest] 컴포넌트를 빼면 그것만 빠지고 남은 표면의 순서는 등록 순서 그대로다 — 순서가 첫 표면 고르기 · 군중 슬롯 · 덧칠 부피 해시를 정한다
 * @details 변이: 표면을 따로 든 목록에서 맞바꿔 지우면 순서가 `{ C, B }` 가 되어 지고, 빠진 컴포넌트가 남으면 수 단언이 진다.
 */
SW_TEST_CASE( SceneNavigationBakeTest, ComponentOrderSurvivesRemoval )
{
    GameObjectManager         manager;
    SceneNavigationSubsystem& navigation = manager.getSubsystem<SceneNavigationSubsystem>();
    const hashed_string       arrType[3] = { hashed_string{ "A" }, hashed_string{ "B" }, hashed_string{ "C" } };
    GameObject*               arrObject[3]{};
    NavMeshSurfaceComponent*  arrSurface[3]{};
    NavMeshAgentComponent*    arrAgent[3]{};
    for ( uint32 index = 0; index < 3; ++index )
    {
        arrObject[index] = manager.createGameObject( arrType[index] );
        SW_REQUIRE_NOT_NULL( arrObject[index] );
        arrSurface[index] = arrObject[index]->addComponent<NavMeshSurfaceComponent>();
        arrAgent[index]   = arrObject[index]->addComponent<NavMeshAgentComponent>();
        SW_REQUIRE_NOT_NULL( arrSurface[index] );
        SW_REQUIRE_NOT_NULL( arrAgent[index] );
        arrSurface[index]->setAgentTypes( { arrType[index] } );
    }
    manager.mergePendingAdds();
    SW_EXPECT_EQUAL( size_t{ 3 }, manager.getComponentRegistry().getAll<NavMeshAgentComponent>().size() );

    SW_REQUIRE_TRUE( arrObject[0]->removeComponent( arrSurface[0] ) );
    SW_REQUIRE_TRUE( arrObject[0]->removeComponent( arrAgent[0] ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, manager.getComponentRegistry().getAll<NavMeshAgentComponent>().size() );
    vector<hashed_string> listType;
    navigation.collectSurfaceAgentTypes( listType );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listType.size() ) );
    SW_EXPECT_TRUE( listType[0] == arrType[1] );
    SW_EXPECT_TRUE( listType[1] == arrType[2] );
}

SW_TEST_FILE_END()

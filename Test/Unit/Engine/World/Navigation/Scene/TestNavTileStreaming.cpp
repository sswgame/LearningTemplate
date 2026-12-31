// NavTileStreamingTest — 스트리밍 씬의 내비메시 타일 스트리밍(감사 A-13): 씬 셀과 같은 원점 · 반경으로 쿠킹본 타일을 올리고 내린다(Detour `addTile` · `removeTile`).
// 타일마다 그 영역의 입력 해시를 쿠킹 때와 견주어 다른 타일만 지금 기하로 다시 굽고, 셀이 오르내리면 그 구역 타일의 입력을 다시 잰다.
// 쿠킹본은 메모리로 주고(`SceneNavigationSubsystem::setCookedAsset`), 씬 기하는 기하 소스(`INavGeometrySource`)가 낸다.
// 먼 경로(`NavMeshState::StreamTileSet`) — 오르지 않은 타일 너머 목적지로 출발해 타일이 오를 때마다 이어 가고, 내려간 구역은 대략 그래프로 가상 이동하며, 관찰자 둘(전용 서버 구성)에서도 닿는다.
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Component/NavMeshLinkComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshAsset.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/NavMeshState.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Navigation/NavTestSettings.h"
#include "Unit/Engine/World/Navigation/Scene/NavBoxSourceTestComponent.h"
#include "Unit/Engine/World/Navigation/Scene/SceneNavigationSubsystemTestAccess.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestNavTileStreaming )

using namespace sw;

namespace
{
    // 칸 이름은 여기 한 곳에만 적는다. 이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다(컴파일 오류가 아니다).
    constexpr const utf8* kRouteReplanCountField = "_routeReplanCount";

    struct NavTileStreamingTestUtil
    {
        /** @brief 씬 컴포넌트 하나짜리 씬 오브젝트입니다. @p bSurface 면 기본 종류를 맡는 내비 표면(메시 · 강체 모두)도 단다. */
        static SceneDocument::GameObjectNode makeNode( uint64 fileID, const utf8* pName, const utf8* pPosition, bool bSurface = false )
        {
            return test::SceneTestNode::make( fileID, pName, pPosition, {}, bSurface ? "<NavMeshSurfaceComponent _geometrySource=\"Both\" />" : "" );
        }

        /** @brief 셀 한 변 10 m · 로딩 반경 6 m 인 스트리밍 문서입니다. 늘 올라 있는 `Ground`(원점, 내비 표면)와 셀 (3,0) 의 `FarGround`(35,0,5)가 있다. */
        static SceneDocument makeStreamingDocument()
        {
            SceneDocument doc{};
            doc._name                                        = "NavStream";
            doc._sceneSettings._bStreaming                   = true;
            doc._sceneSettings._cellGrid._cellSize           = 10.0f;
            doc._sceneSettings._cellGrid._loadingRadius      = 6.0f;
            doc._sceneSettings._unloadMargin                 = 0.0f;
            doc._sceneSettings._maxCellLoadsPerFrame         = 1;
            doc._sceneSettings._addToWorldBudgetMicroseconds = 1000;
            doc._bValid                                      = true;
            doc._listGameObjectNode.push_back( makeNode( 1, "Ground", "0,0,0", true ) );
            SceneDocument::StreamingCell cell{};
            cell._cell = StreamingCellCoord{ 3, 0 };
            cell._listGameObjectNode.push_back( makeNode( 2, "FarGround", "35,0,5" ) );
            doc._listStreamingCell.push_back( std::move( cell ) );
            return doc;
        }

        static NavMeshSettings makeSettings()
        {
            NavMeshSettings settings           = test::NavTestSettings::makeSingleAgent();
            settings._maxPathRequestsPerUpdate = 8; // 정책 값(기본 0 은 "넘기지 않음") — 비동기 요청이 워커로 간다
            return settings;
        }

        /**
         * @brief 상자들(@p listBox)을 실제 백엔드로 베이크해 쿠킹본을 만듭니다(쿠커가 하는 일). @p bTileHashes 면 타일마다 그 영역의 입력 해시를 적고, 아니면 "모름"(0)으로 둔다.
         */
        static shared_ptr<NavMeshAsset> cook( const NavMeshSettings& settings, const vector<NavTestBox>& listBox, bool bTileHashes, uint32& outTileCount )
        {
            const NavAgentTypeDef& agentType = settings._listAgentType[0];
            NavMeshGeometry        geometry;
            NavBoxSourceTestComponent::addBoxes( listBox, 0, geometry );
            const AABB           bounds = NavMeshAsset::computeBakeBounds( geometry );
            unique_ptr<INavMesh> pBaked = NavMeshBackend::createNavMesh();
            // 도우미는 값을 돌려주므로 SW_REQUIRE_*(케이스 본문 전용)를 쓰지 않는다 — 기대로 남기고 nullptr 로 알린다.
            SW_EXPECT_NOT_NULL( pBaked );
            if ( pBaked == nullptr )
                return nullptr;
            const bool bInitialized = pBaked->initialize( agentType, settings, bounds );
            SW_EXPECT_TRUE( bInitialized );
            const bool bBaked = bInitialized && NavMeshAsset::bakeAllTiles( *pBaked, geometry );
            SW_EXPECT_TRUE( bBaked );
            if ( bBaked == false )
                return nullptr;
            outTileCount = pBaked->getLoadedTileCount();
            NavMeshAssetEntry entry;
            entry._agentType    = agentType._name;
            entry._settingsHash = NavMeshSettings::computeAgentTypeHash( agentType );
            entry._bounds       = bounds;
            pBaked->collectTiles( entry._listTile );
            SW_EXPECT_TRUE( pBaked->collectClusterGraph( entry._clusterGraph ) ); // 쿠커(`SceneNavigationSubsystem::tryMakeCookedEntry`)와 같다
            for ( const NavTileData& tile : entry._listTile )
            {
                entry._listTileInputHash.push_back( bTileHashes ? geometry.computeRegionHash( pBaked->computeTileBakeRegion( tile._tileX, tile._tileZ ) ) : uint64{ 0 } );
            }
            shared_ptr<NavMeshAsset> pAsset = make_shared<NavMeshAsset>();
            pAsset->setEntry( entry );
            return pAsset;
        }

        static void setSource( SceneStreamingSubsystem& streaming, const float3& position )
        {
            const StreamingSource source{ position, streaming.getHostGrid().getLoadingRadius(), Priority::Normal };
            SW_EXPECT_TRUE( streaming.setExternalSources( span<const StreamingSource>( &source, 1 ) ) );
        }

        /** @brief 고정 걸음(초)입니다. */
        static constexpr float32 kDeltaTime = 1.0f / 30.0f;

        /** @brief x [-5, 95] · z [-4, 4] 의 긴 땅입니다 — 9.6 m 타일 열한 개가 한 줄로 잇는다(타일마다 클러스터 하나). */
        static vector<NavTestBox> makeStrip()
        {
            return {
                NavTestBox{ float3{ 45.0f, 0.0f, 0.0f }, float3{ 50.0f, 0.5f, 4.0f } }
            };
        }

        /** @brief 이름 붙은 오브젝트에 씬 컴포넌트 · 내비메시 에이전트를 붙입니다(자리 @p position, 최고 속도 @p maxSpeed). */
        static NavMeshAgentComponent* spawnAgent( GameObjectManager& objects, const utf8* pName, const float3& position, float32 maxSpeed )
        {
            GameObject* pObject = objects.createGameObject( hashed_string{ pName } );
            if ( pObject == nullptr )
                return nullptr;
            SceneComponent* pScene = pObject->addComponent<SceneComponent>();
            pScene->setWorldPosition( position );
            NavMeshAgentComponent* pAgent = pObject->addComponent<NavMeshAgentComponent>();
            pAgent->setMaxSpeed( maxSpeed );
            return pAgent;
        }

        /** @brief 내비게이션 갱신 한 번(갱신 → 결과 쓰기 — 매니저의 `Navigation` · `FlushPostAnimation` 단계 차례)입니다. */
        static void step( SceneNavigationSubsystem& navigation )
        {
            navigation.update( GameSeconds{ kDeltaTime } );
            navigation.completeFrameJob();
        }
    };
    using Util = NavTileStreamingTestUtil;
    using Box  = NavTestBox;

    /** @brief 긴 땅 씬 하나 — 쿠킹본(대략 그래프 포함) · 기하 소스 · 마련한 내비메시입니다. 케이스마다 원점과 에이전트만 다르다. */
    struct NavStripWorld
    {
        NavMeshSettings          _settings  = Util::makeSettings();
        vector<Box>              _listStrip = Util::makeStrip();
        uint32                   _tileCount = 0;
        shared_ptr<NavMeshAsset> _pAsset    = Util::cook( _settings, _listStrip, true, _tileCount );
        Scene                    _scene{ "NavStream" };

        /** @brief 씬을 세우고 쿠킹본으로 내비메시를 마련합니다. 실패하면 false 입니다. */
        bool prepare()
        {
            if ( _pAsset == nullptr || _scene.instantiate( Util::makeStreamingDocument() ) == false )
                return false;
            NavBoxSourceTestComponent::attach( _scene.getObjectManager()->findGameObjectByName( hashed_string{ "Ground" } ), _listStrip );
            SceneNavigationSubsystem& navigation = getNavigation();
            navigation.setSettings( _settings );
            navigation.setCookedAsset( _pAsset );
            return SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, _settings._listAgentType[0]._name ) != nullptr && SceneNavigationSubsystemTestAccess::isLoadedFromCooked( navigation, _settings._listAgentType[0]._name );
        }

        GameObjectManager&        getObjects() const { return *_scene.getObjectManager(); }
        SceneNavigationSubsystem& getNavigation() { return getObjects().getSubsystem<SceneNavigationSubsystem>(); }
        SceneStreamingSubsystem&  getStreaming() { return getObjects().getSubsystem<SceneStreamingSubsystem>(); }
    };
} // namespace

/** @brief [NavTileStreamingTest] 타일을 내리면 그 구역 경로 질의가 "경로 없음" 이 되고, 다시 올리면 원래 경로가 돌아온다(입력이 쿠킹 때와 같아 쿠킹본 타일을 끼운다) */
SW_TEST_CASE( NavTileStreamingTest, StreamedOutTilesFailPathsUntilStreamedIn )
{
    const NavMeshSettings settings  = Util::makeSettings();
    const hashed_string   agentName = settings._listAgentType[0]._name;
    const vector<Box>     listGround = {
        Box{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 8.0f, 0.5f, 8.0f } }
    };
    uint32                   tileCount = 0;
    shared_ptr<NavMeshAsset> pAsset    = Util::cook( settings, listGround, true, tileCount );

    Scene scene{ "NavStream" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeStreamingDocument() ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneStreamingSubsystem&  streaming  = objects.getSubsystem<SceneStreamingSubsystem>();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    NavBoxSourceTestComponent::attach( objects.findGameObjectByName( hashed_string{ "Ground" } ), listGround );
    navigation.setSettings( settings );
    navigation.setCookedAsset( pAsset );
    const INavMesh* pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
    SW_REQUIRE_NOT_NULL( pNavMesh );
    SW_EXPECT_TRUE( SceneNavigationSubsystemTestAccess::isLoadedFromCooked( navigation, agentName ) );
    SW_EXPECT_EQUAL( 0u, pNavMesh->getLoadedTileCount() ); // 원점이 오기 전에는 타일이 없다

    const float3 start{ -5.0f, 0.5f, -5.0f };
    const float3 end{ 5.0f, 0.5f, 5.0f };
    Util::setSource( streaming, float3{ 0.0f, 0.0f, 0.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( tileCount, pNavMesh->getLoadedTileCount() );
    SW_EXPECT_EQUAL( 0u, SceneNavigationSubsystemTestAccess::getPendingTileCount( navigation ) ); // 입력이 쿠킹 때와 같다 — 다시 굽지 않는다
    NavPath original;
    SW_REQUIRE_TRUE( navigation.findPath( agentName, start, end, original ) != NavPathStatus::Failed );

    Util::setSource( streaming, float3{ -500.0f, 0.0f, -500.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, pNavMesh->getLoadedTileCount() );
    NavPath gone;
    SW_EXPECT_TRUE( navigation.findPath( agentName, start, end, gone ) == NavPathStatus::Failed ); // 내린 구역은 "경로 없음" 이다

    Util::setSource( streaming, float3{ 0.0f, 0.0f, 0.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    NavPath restored;
    SW_REQUIRE_TRUE( navigation.findPath( agentName, start, end, restored ) == original._status );
    SW_EXPECT_EQUAL( original._listPoint.size(), restored._listPoint.size() );
    SW_EXPECT_NEAR( original.computeLength(), restored.computeLength(), 1.0e-4f );
}

/**
 * @brief [NavTileStreamingTest] 결함: 올라 있는 쿠킹본 타일은 셀에 들지 않는 하위 레벨이 올린 벽을 몰랐다(하위 레벨은 셀 번호를 올리지 않는다)
 *        — 그 벽이 닿은 타일을 다시 굽는다
 */
SW_TEST_CASE( NavTileStreamingTest, SubLevelGeometryRebakesResidentTiles )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy finishJobs{ true }; // 문서 읽기를 갱신이 기다린다
    const NavMeshSettings                    settings  = Util::makeSettings();
    const hashed_string                      agentName = settings._listAgentType[0]._name;
    const vector<Box>                        listGround   = {
        Box{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 8.0f, 0.5f, 8.0f } }
    };
    uint32                   tileCount = 0;
    shared_ptr<NavMeshAsset> pAsset    = Util::cook( settings, listGround, true, tileCount );
    SceneDocument            shop{};
    shop._name   = "Shop";
    shop._bValid = true;
    shop._listGameObjectNode.push_back( Util::makeNode( 1, "Wall", "0,0,0" ) );
    SW_REQUIRE_TRUE( shop.save( domain.makeDiskPath( "shop.scene.bin" ), SerializeFormat::Binary ) );

    Scene scene{ "NavStream" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeStreamingDocument() ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneStreamingSubsystem&  streaming  = objects.getSubsystem<SceneStreamingSubsystem>();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    SceneSubLevelSubsystem&   subLevels  = objects.getSubsystem<SceneSubLevelSubsystem>();
    NavBoxSourceTestComponent::attach( objects.findGameObjectByName( hashed_string{ "Ground" } ), listGround );
    navigation.setSettings( settings );
    navigation.setCookedAsset( pAsset );
    SW_REQUIRE_NOT_NULL( SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName ) );
    Util::setSource( streaming, float3{ 0.0f, 0.0f, 0.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    navigation.flushTileBakes();
    SW_EXPECT_EQUAL( uint64{ 0 }, SceneNavigationSubsystemTestAccess::getRebakedTileCount( navigation ).get() );

    SW_REQUIRE_TRUE( subLevels.addSubLevel( scene, "Shop", test::ScopedScratchDomain::makeID( "shop.scene.bin" ).str(), SceneSubLevelSubsystem::Placement{} ) );
    subLevels.update( GameSeconds{ 0.0f } );
    objects.mergePendingAdds();
    GameObject* pWall = objects.findGameObjectByName( hashed_string{ "Shop/Wall" } );
    SW_REQUIRE_NOT_NULL( pWall );
    const vector<Box> listWall = {
        Box{ float3{ -2.0f, 2.0f, 0.0f }, float3{ 0.5f, 2.0f, 8.0f } }
    };
    NavBoxSourceTestComponent::attach( pWall, listWall );
    navigation.update( GameSeconds{ 0.0f } );
    navigation.flushTileBakes();
    SW_EXPECT_TRUE( SceneNavigationSubsystemTestAccess::getRebakedTileCount( navigation ).get() > 0 );
    NavPath blocked;
    SW_EXPECT_TRUE( navigation.findPath( agentName, float3{ -6.0f, 0.5f, 0.0f }, float3{ 6.0f, 0.5f, 0.0f }, blocked ) != NavPathStatus::Complete );
}

/**
 * @brief [NavTileStreamingTest] 결함: 끼우기에 실패한 타일(`Failed`)은 반경을 벗어나도 `Idle` 로 돌아가지 않아 그 세션에서 다시 읽지 않았다
 *        — 반경 밖으로 나가면 실패 표시가 풀린다
 */
SW_TEST_CASE( NavTileStreamingTest, FailedTileIsRetriedAfterLeavingTheRadius )
{
    SW_EXPECT_LOG( "RecastNavMesh.TileBytesMalformed" ); // 표가 깨진 바이트는 Detour 에 닿기 전에 걸린다
    SW_EXPECT_LOG( "NavMeshState.TileStreamFailed" );
    const NavMeshSettings settings  = Util::makeSettings();
    const hashed_string   agentName = settings._listAgentType[0]._name;
    const vector<Box>     listGround = {
        Box{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 8.0f, 0.5f, 8.0f } }
    };
    uint32                         tileCount = 0;
    const shared_ptr<NavMeshAsset> pCooked   = Util::cook( settings, listGround, true, tileCount );
    SW_REQUIRE_NOT_NULL( pCooked );
    const NavMeshAssetEntry* pCookedEntry = pCooked->findEntry( agentName );
    SW_REQUIRE_NOT_NULL( pCookedEntry );
    // 첫 타일 바이트의 `dtMeshHeader` 표를 깨 끼우기가 실패하게 한다.
    NavMeshAssetEntry entry = *pCookedEntry;
    SW_REQUIRE_TRUE( entry._listTile.empty() == false && entry._listTile[0]._bytes.empty() == false );
    entry._listTile[0]._bytes[0]       = static_cast<uint8>( entry._listTile[0]._bytes[0] ^ 0xFFu );
    shared_ptr<NavMeshAsset> pAsset = make_shared<NavMeshAsset>();
    pAsset->setEntry( entry );

    Scene scene{ "NavStream" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeStreamingDocument() ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneStreamingSubsystem&  streaming  = objects.getSubsystem<SceneStreamingSubsystem>();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    NavBoxSourceTestComponent::attach( objects.findGameObjectByName( hashed_string{ "Ground" } ), listGround );
    navigation.setSettings( settings );
    navigation.setCookedAsset( pAsset );
    SW_REQUIRE_NOT_NULL( SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName ) );

    const NavMeshState* pState = SceneNavigationSubsystemTestAccess::getStateTable( navigation ).find( agentName );
    SW_REQUIRE_NOT_NULL( pState );
    const NavMeshState::StreamTileSet& streamTiles = pState->getStreamTiles();
    Util::setSource( streaming, float3{ 0.0f, 0.0f, 0.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 1u, streamTiles.countTiles( AsyncLoadState::Failed ) );

    Util::setSource( streaming, float3{ -500.0f, 0.0f, -500.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, streamTiles.countTiles( AsyncLoadState::Failed ) ); // 다시 들어오면 `Idle && bInLoad` 로 다시 읽는다
    SW_EXPECT_EQUAL( 0u, streamTiles.countTiles( AsyncLoadState::Ready ) );
}

/** @brief [NavTileStreamingTest] 한 갱신은 `_maxTileInstallsPerUpdate` 개까지만 끼우고 나머지를 다음 갱신이 잇는다. 결정적 실행은 상한 없이 한 번에 끼운다 */
SW_TEST_CASE( NavTileStreamingTest, TileInstallsAreCappedPerUpdate )
{
    NavMeshSettings settings           = Util::makeSettings();
    settings._maxTileInstallsPerUpdate = 1;
    const hashed_string agentName      = settings._listAgentType[0]._name;
    const vector<Box>   listGround     = {
        Box{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 8.0f, 0.5f, 8.0f } }
    };
    uint32                         tileCount = 0;
    const shared_ptr<NavMeshAsset> pAsset    = Util::cook( settings, listGround, true, tileCount );
    SW_REQUIRE_EQUAL( 4u, tileCount );
    for ( const bool bDeterministic : { false, true } )
    {
        const test::ScopedDeterministicRunPolicy policy{ bDeterministic };
        Scene                                    scene{ "NavStream" };
        SW_REQUIRE_TRUE( scene.instantiate( Util::makeStreamingDocument() ) );
        GameObjectManager&        objects    = *scene.getObjectManager();
        SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
        NavBoxSourceTestComponent::attach( objects.findGameObjectByName( hashed_string{ "Ground" } ), listGround );
        navigation.setSettings( settings );
        navigation.setCookedAsset( pAsset );
        const INavMesh* pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
        SW_REQUIRE_NOT_NULL( pNavMesh );
        Util::setSource( objects.getSubsystem<SceneStreamingSubsystem>(), float3{ 0.0f, 0.0f, 0.0f } );
        for ( uint32 updateIndex = 1; updateIndex <= tileCount; ++updateIndex )
        {
            navigation.update( GameSeconds{ 0.0f } );
            SW_EXPECT_EQUAL( bDeterministic ? tileCount : updateIndex, pNavMesh->getLoadedTileCount() );
        }
    }
}

/** @brief [NavTileStreamingTest] 결함: 결정적 실행도 다시 굽기의 끝을 기다리지 않아 타일이 오르는 갱신이 워커 속도에 달렸다 — 넘긴 다음 갱신에 늘 오른다 */
SW_TEST_CASE( NavTileStreamingTest, DeterministicRunInstallsRebakedTilesOnTheNextUpdate )
{
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    const NavMeshSettings                    settings   = Util::makeSettings();
    const hashed_string                      agentName  = settings._listAgentType[0]._name;
    const vector<Box>                        listGround = {
        Box{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 8.0f, 0.5f, 8.0f } }
    };
    uint32                         tileCount = 0;
    const shared_ptr<NavMeshAsset> pAsset    = Util::cook( settings, listGround, false, tileCount ); // 타일 입력 해시를 모른다 — 네 타일 모두 다시 굽는다
    SW_REQUIRE_EQUAL( settings._maxConcurrentTileBakeCount, tileCount );                             // 한 갱신이 모두 워커에 넘긴다

    Scene scene{ "NavStream" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeStreamingDocument() ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    NavBoxSourceTestComponent::attach( objects.findGameObjectByName( hashed_string{ "Ground" } ), listGround );
    navigation.setSettings( settings );
    navigation.setCookedAsset( pAsset );
    const INavMesh* pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
    SW_REQUIRE_NOT_NULL( pNavMesh );
    Util::setSource( objects.getSubsystem<SceneStreamingSubsystem>(), float3{ 0.0f, 0.0f, 0.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, pNavMesh->getLoadedTileCount() );
    navigation.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( tileCount, pNavMesh->getLoadedTileCount() );
}

/** @brief [NavTileStreamingTest] 타일 영역의 입력이 쿠킹 때와 다르면 그 타일만 다시 굽고, 이웃 타일은 쿠킹본 그대로 끼운다 */
SW_TEST_CASE( NavTileStreamingTest, TileWithChangedInputIsRebakedAlone )
{
    const NavMeshSettings    settings  = Util::makeSettings();
    const hashed_string      agentName = settings._listAgentType[0]._name;
    uint32                   tileCount = 0;
    shared_ptr<NavMeshAsset> pAsset    = Util::cook( settings, {
                                                                   Box{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 8.0f, 0.5f, 8.0f } }
    },
                                                     true, tileCount );
    SW_REQUIRE_EQUAL( 4u, tileCount ); // 9.6 m 타일 2 × 2 가 16 m 상자를 덮는다

    Scene scene{ "NavStream" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeStreamingDocument() ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneStreamingSubsystem&  streaming  = objects.getSubsystem<SceneStreamingSubsystem>();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    // 런타임 기하는 쿠킹 뒤 타일 (1,1) 자리에 상자 하나가 더 놓였다 — 다른 세 타일의 영역(테두리 포함)에는 닿지 않는다.
    NavBoxSourceTestComponent::attach( objects.findGameObjectByName( hashed_string{ "Ground" } ),
                                       { Box{ float3{ 0.0f, 0.0f, 0.0f }, float3{ 8.0f, 0.5f, 8.0f } }, Box{ float3{ 6.0f, 1.0f, 6.0f }, float3{ 0.5f, 0.5f, 0.5f } } } );
    navigation.setSettings( settings );
    navigation.setCookedAsset( pAsset );
    const INavMesh* pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
    SW_REQUIRE_NOT_NULL( pNavMesh );

    Util::setSource( streaming, float3{ 0.0f, 0.0f, 0.0f } );
    navigation.update( GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 3u, pNavMesh->getLoadedTileCount() );                                        // 셋은 쿠킹본 타일이다
    SW_EXPECT_EQUAL( 1u, SceneNavigationSubsystemTestAccess::getPendingTileCount( navigation ) ); // 하나만 다시 굽는다
    navigation.flushTileBakes();
    SW_EXPECT_EQUAL( 4u, pNavMesh->getLoadedTileCount() );
    SW_EXPECT_EQUAL( uint64{ 1 }, SceneNavigationSubsystemTestAccess::getRebakedTileCount( navigation ).get() );
}

/** @brief [NavTileStreamingTest] 셀이 오르면 그 구역 타일의 입력을 다시 재고, 다시 베이크가 셀의 기하가 든 지금 기하를 쓴다 */
SW_TEST_CASE( NavTileStreamingTest, LoadedCellRefreshesTileInputForRebake )
{
    const NavMeshSettings settings  = Util::makeSettings();
    const hashed_string   agentName = settings._listAgentType[0]._name;
    const vector<Box>     listFar   = {
        Box{ float3{ 35.0f, 0.0f, 5.0f }, float3{ 4.0f, 0.5f, 4.0f } }
    };
    uint32                   tileCount = 0;
    shared_ptr<NavMeshAsset> pAsset    = Util::cook( settings, listFar, false, tileCount ); // 타일 입력 해시를 모른다 — 늘 지금 기하로 굽는다

    Scene scene{ "NavStream" };
    SW_REQUIRE_TRUE( scene.instantiate( Util::makeStreamingDocument() ) );
    GameObjectManager&        objects    = *scene.getObjectManager();
    SceneStreamingSubsystem&  streaming  = objects.getSubsystem<SceneStreamingSubsystem>();
    SceneNavigationSubsystem& navigation = objects.getSubsystem<SceneNavigationSubsystem>();
    navigation.setSettings( settings );
    navigation.setCookedAsset( pAsset );
    const INavMesh* pNavMesh = SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName );
    SW_REQUIRE_NOT_NULL( pNavMesh );

    const float3 start{ 32.0f, 0.5f, 2.0f };
    const float3 end{ 38.0f, 0.5f, 8.0f };
    Util::setSource( streaming, float3{ 35.0f, 0.0f, 5.0f } );
    navigation.update( GameSeconds{ 0.0f } ); // 셀이 아직 오르지 않았다 — 지금 기하에는 먼 땅이 없다
    navigation.flushTileBakes();
    NavPath before;
    SW_EXPECT_TRUE( navigation.findPath( agentName, start, end, before ) == NavPathStatus::Failed );

    streaming.update( GameSeconds{ 0.0f } ); // 셀 (3,0) 이 오른다
    GameObject* pFarGround = objects.findGameObjectByName( hashed_string{ "FarGround" } );
    SW_REQUIRE_NOT_NULL( pFarGround );
    NavBoxSourceTestComponent::attach( pFarGround, listFar );
    navigation.update( GameSeconds{ 0.0f } ); // 셀이 오른 것을 보고 기하를 다시 모아 그 구역 타일을 다시 정한다
    SW_EXPECT_TRUE( SceneNavigationSubsystemTestAccess::getPendingTileCount( navigation ) > 0u );
    navigation.flushTileBakes();
    NavPath after;
    SW_EXPECT_TRUE( navigation.findPath( agentName, start, end, after ) != NavPathStatus::Failed );
}

/** @brief [NavTileStreamingTest] 계층 경로 질의 — 목적지 타일이 내려가 있으면 세밀 경로는 앞선 타일 가장자리까지이고 그 너머는 대략 점(마지막은 목적지)이다. 보통 경로는 실패한다 */
SW_TEST_CASE( NavTileStreamingTest, StreamingPathReachesPastStreamedOutTiles )
{
    NavStripWorld world;
    SW_REQUIRE_TRUE( world.prepare() );
    SceneNavigationSubsystem& navigation = world.getNavigation();
    const hashed_string       agentName  = world._settings._listAgentType[0]._name;
    Util::setSource( world.getStreaming(), float3{ 0.0f, 0.0f, 0.0f } );
    Util::step( navigation );

    const float3 start{ 0.0f, 0.5f, 0.0f };
    const float3 end{ 90.0f, 0.5f, 0.0f };
    NavPath      direct;
    SW_EXPECT_TRUE( navigation.findPath( agentName, start, end, direct ) == NavPathStatus::Failed ); // 목적지 타일이 없다
    NavPath path;
    SW_REQUIRE_TRUE( navigation.findStreamingPath( agentName, start, end, path ) == NavPathStatus::Partial );
    SW_EXPECT_TRUE( path.isEndReachable() );
    SW_EXPECT_TRUE( path.computeRouteLength() > 88.0f );
    const vector<float3>& listCoarse = path._listCoarsePoint;
    SW_REQUIRE_TRUE( path._listPoint.empty() == false );
    SW_EXPECT_TRUE( path._listPoint.back()._x < 14.2f ); // 오른 타일(0 · 1) 안에서 끝난다
    SW_REQUIRE_TRUE( listCoarse.size() >= 2u );
    SW_EXPECT_NEAR( end._x, listCoarse.back()._x, 1.0e-4f );
    for ( size_t pointIndex = 1; pointIndex < listCoarse.size(); ++pointIndex )
    {
        SW_EXPECT_TRUE( listCoarse[pointIndex]._x > listCoarse[pointIndex - 1]._x ); // 한 줄 땅이라 앞으로만 간다
    }
}

/** @brief [NavTileStreamingTest] 원점이 에이전트를 따라가면(클라이언트 카메라) 오르지 않은 먼 목적지로도 출발하고, 타일이 오를 때마다 중간 목표를 이어 도착한다 */
SW_TEST_CASE( NavTileStreamingTest, FarDestinationIsReachedAsTilesStreamIn )
{
    NavStripWorld world;
    SW_REQUIRE_TRUE( world.prepare() );
    SceneNavigationSubsystem& navigation = world.getNavigation();
    NavMeshAgentComponent*    pAgent     = Util::spawnAgent( world.getObjects(), "Walker", float3{ 0.0f, 0.5f, 0.0f }, 10.0f );
    SW_REQUIRE_NOT_NULL( pAgent );
    world.getObjects().beginPlay();
    Util::setSource( world.getStreaming(), float3{ 0.0f, 0.0f, 0.0f } );
    Util::step( navigation );

    pAgent->setDestination( float3{ 90.0f, 0.5f, 0.0f } );
    Util::step( navigation );
    SW_EXPECT_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Moving ); // 먼 목적지라고 실패하지 않는다
    SW_EXPECT_TRUE( pAgent->isFollowingCoarseRoute() );
    for ( uint32 frame = 0; frame < 900 && pAgent->getMoveStatus() == NavMoveStatus::Moving; ++frame )
    {
        Util::setSource( world.getStreaming(), pAgent->getAgentPosition() );
        Util::step( navigation );
    }
    SW_EXPECT_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Arrived );
    SW_EXPECT_TRUE( pAgent->getAgentPosition()._x > 88.0f );
    SW_EXPECT_TRUE( test::ReflectedFieldRead::read<uint32>( *pAgent, kRouteReplanCountField ) >= 2u ); // 타일이 오를 때마다 이어 갔다
    SW_EXPECT_FALSE( pAgent->isFollowingCoarseRoute() );
}

/**
 * @brief [NavTileStreamingTest] 전용 서버 구성 — 원점이 관찰자 둘(x 0 · 45)뿐이면 그 사이 · 너머 타일은 내려가 있다. 에이전트는 내려간 구역을 대략 그래프로 가상 이동하고,
 *        둘째 관찰자 둘레의 오른 타일에서는 군중(세밀 이동)으로 돌아오며, 관찰자 밖 목적지에도 닿는다
 */
SW_TEST_CASE( NavTileStreamingTest, ServerObserversLeaveGapsTheAgentCrossesVirtually )
{
    NavStripWorld world;
    SW_REQUIRE_TRUE( world.prepare() );
    SceneNavigationSubsystem& navigation = world.getNavigation();
    NavMeshAgentComponent*    pAgent     = Util::spawnAgent( world.getObjects(), "Courier", float3{ 0.0f, 0.5f, 0.0f }, 10.0f );
    SW_REQUIRE_NOT_NULL( pAgent );
    world.getObjects().beginPlay();
    const float32         radius       = world.getStreaming().getHostGrid().getLoadingRadius();
    const StreamingSource arrObserver[2] = {
        StreamingSource{ float3{ 0.0f, 0.0f, 0.0f }, radius, Priority::Normal},
        StreamingSource{float3{ 45.0f, 0.0f, 0.0f }, radius, Priority::Normal}
    };
    SW_REQUIRE_TRUE( world.getStreaming().setExternalSources( span<const StreamingSource>( arrObserver, 2 ) ) );
    Util::step( navigation );

    pAgent->setDestination( float3{ 90.0f, 0.5f, 0.0f } );
    bool bSawVirtualMove  = false;
    bool bReturnedToCrowd = false;
    for ( uint32 frame = 0; frame < 900 && pAgent->getMoveStatus() != NavMoveStatus::Arrived && pAgent->getMoveStatus() != NavMoveStatus::Failed; ++frame )
    {
        Util::step( navigation );
        bSawVirtualMove = bSawVirtualMove || pAgent->isInVirtualMove();
        // 가상 이동 뒤 둘째 관찰자 둘레(타일 4 · 5 — x 33.4 ~ 52.6)에서 군중으로 걷는다.
        const float32 x  = pAgent->getAgentPosition()._x;
        bReturnedToCrowd = bReturnedToCrowd || ( bSawVirtualMove && pAgent->isInVirtualMove() == false && pAgent->isOnNavMesh() && 33.4f < x && x < 52.6f );
    }
    SW_EXPECT_TRUE( bSawVirtualMove );
    SW_EXPECT_TRUE( bReturnedToCrowd );
    SW_EXPECT_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Arrived );
    SW_EXPECT_NEAR( 90.0f, pAgent->getAgentPosition()._x, 1.0f );
    SW_EXPECT_FALSE( pAgent->isInVirtualMove() );
    SW_EXPECT_TRUE( test::ReflectedFieldRead::read<uint32>( *pAgent, kRouteReplanCountField ) >= 3u ); // 중간 목표 · 가상 이동 · 되돌아옴 · 다시 가상 이동
}

/**
 * @brief [NavTileStreamingTest] 결함: 리플레이 키가 먼 경로(가상 이동 · 대략 점)를 싣지 않아 되돌린 에이전트가 군중 걷기로 돌아갔다
 *        — 가상 이동 중에 뜬 키를 되돌리면 가상 이동과 대략 점이 그대로이고 같은 자리를 지난다
 */
SW_TEST_CASE( NavTileStreamingTest, VirtualMoveIsRestoredFromTheReplayKey )
{
    constexpr uint32 kVerifyTicks = 30;
    const float3     start{ 0.0f, 0.5f, 0.0f };

    NavStripWorld recorded;
    SW_REQUIRE_TRUE( recorded.prepare() );
    const float32         radius       = recorded.getStreaming().getHostGrid().getLoadingRadius();
    const StreamingSource arrObserver[2] = {
        StreamingSource{ float3{ 0.0f, 0.0f, 0.0f }, radius, Priority::Normal},
        StreamingSource{float3{ 45.0f, 0.0f, 0.0f }, radius, Priority::Normal}
    };
    SceneNavigationSubsystem& recordedNavigation = recorded.getNavigation();
    NavMeshAgentComponent*    pRecorded          = Util::spawnAgent( recorded.getObjects(), "Courier", start, 10.0f );
    SW_REQUIRE_NOT_NULL( pRecorded );
    recorded.getObjects().beginPlay();
    SW_REQUIRE_TRUE( recorded.getStreaming().setExternalSources( span<const StreamingSource>( arrObserver, 2 ) ) );
    Util::step( recordedNavigation );
    pRecorded->setDestination( float3{ 90.0f, 0.5f, 0.0f } );
    for ( uint32 frame = 0; frame < 900 && pRecorded->isInVirtualMove() == false; ++frame )
    {
        Util::step( recordedNavigation );
    }
    SW_REQUIRE_TRUE( pRecorded->isInVirtualMove() );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( recordedNavigation.writeSimulationState( bytes ) );
    const vector<float3> listKeyRoute = pRecorded->getCoarseRoutePoints();
    const float3         keyPosition = pRecorded->getOwner().getPrimarySceneComponent()->getWorldPosition();

    NavStripWorld restored;
    SW_REQUIRE_TRUE( restored.prepare() );
    SceneNavigationSubsystem& restoredNavigation = restored.getNavigation();
    NavMeshAgentComponent*    pRestored          = Util::spawnAgent( restored.getObjects(), "Courier", keyPosition, 10.0f );
    SW_REQUIRE_NOT_NULL( pRestored );
    restored.getObjects().beginPlay();
    SW_REQUIRE_TRUE( restored.getStreaming().setExternalSources( span<const StreamingSource>( arrObserver, 2 ) ) );
    unordered_map<uint64, uint64> mapObjectID;
    mapObjectID.emplace( pRecorded->getOwner().getObjectID(), pRestored->getOwner().getObjectID() );
    SW_REQUIRE_TRUE( restoredNavigation.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_TRUE( pRestored->isInVirtualMove() );
    SW_REQUIRE_EQUAL( listKeyRoute.size(), pRestored->getCoarseRoutePoints().size() );
    for ( size_t pointIndex = 0; pointIndex < listKeyRoute.size(); ++pointIndex )
    {
        SW_EXPECT_NEAR( listKeyRoute[pointIndex]._x, pRestored->getCoarseRoutePoints()[pointIndex]._x, 1.0e-4f );
        SW_EXPECT_NEAR( listKeyRoute[pointIndex]._z, pRestored->getCoarseRoutePoints()[pointIndex]._z, 1.0e-4f );
    }

    for ( uint32 tick = 0; tick < kVerifyTicks; ++tick )
    {
        Util::step( recordedNavigation );
        Util::step( restoredNavigation );
        SW_EXPECT_NEAR( pRecorded->getAgentPosition()._x, pRestored->getAgentPosition()._x, 1.0e-3f );
        SW_EXPECT_NEAR( pRecorded->getAgentPosition()._z, pRestored->getAgentPosition()._z, 1.0e-3f );
    }
    SW_EXPECT_TRUE( pRestored->getMoveStatus() != NavMoveStatus::Arrived );
}

/** @brief [NavTileStreamingTest] 결함: 씬을 비운 뒤 남은 에이전트가 옛 대략 점 · 중간 목표를 들고 있었다 */
SW_TEST_CASE( NavTileStreamingTest, ClearedSceneLeavesNoCoarseRoute )
{
    NavStripWorld world;
    SW_REQUIRE_TRUE( world.prepare() );
    SceneNavigationSubsystem& navigation = world.getNavigation();
    NavMeshAgentComponent*    pAgent     = Util::spawnAgent( world.getObjects(), "Walker", float3{ 0.0f, 0.5f, 0.0f }, 10.0f );
    SW_REQUIRE_NOT_NULL( pAgent );
    world.getObjects().beginPlay();
    Util::setSource( world.getStreaming(), float3{ 0.0f, 0.0f, 0.0f } );
    Util::step( navigation );
    pAgent->setDestination( float3{ 90.0f, 0.5f, 0.0f } );
    Util::step( navigation );
    SW_REQUIRE_TRUE( pAgent->isFollowingCoarseRoute() );
    SW_REQUIRE_FALSE( pAgent->getCoarseRoutePoints().empty() );

    navigation.setSettings( world._settings ); // 씬 비우기와 같은 길
    SW_EXPECT_FALSE( pAgent->isFollowingCoarseRoute() );
    SW_EXPECT_TRUE( pAgent->getCoarseRoutePoints().empty() );
}

/** @brief [NavTileStreamingTest] 선 타일이 내려갔다 다시 오른 뒤에도 에이전트가 군중에 다시 붙어 목적지로 간다(Detour 는 `INVALID` 에이전트를 스스로 되살리지 않는다) */
SW_TEST_CASE( NavTileStreamingTest, AgentOnReloadedTileMovesAgain )
{
    NavStripWorld world;
    SW_REQUIRE_TRUE( world.prepare() );
    SceneNavigationSubsystem& navigation = world.getNavigation();
    NavMeshAgentComponent*    pAgent     = Util::spawnAgent( world.getObjects(), "Sleeper", float3{ 0.0f, 0.5f, 0.0f }, 5.0f );
    SW_REQUIRE_NOT_NULL( pAgent );
    world.getObjects().beginPlay();
    Util::setSource( world.getStreaming(), float3{ 0.0f, 0.0f, 0.0f } );
    Util::step( navigation );
    Util::step( navigation );

    Util::setSource( world.getStreaming(), float3{ -500.0f, 0.0f, -500.0f } );
    Util::step( navigation );
    Util::step( navigation );
    Util::setSource( world.getStreaming(), float3{ 0.0f, 0.0f, 0.0f } );
    Util::step( navigation );

    pAgent->setDestination( float3{ 3.0f, 0.5f, 0.0f } );
    for ( uint32 frame = 0; frame < 120 && pAgent->getMoveStatus() == NavMoveStatus::Moving; ++frame )
    {
        Util::step( navigation );
    }
    SW_EXPECT_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Arrived );
    SW_EXPECT_TRUE( pAgent->isOnNavMesh() );
}

/** @brief [NavTileStreamingTest] 비동기 경로 요청도 같은 계층 경로다 — 오르지 않은 타일 너머 끝을 `Failed` 로 끝내지 않고 `Partial` 과 대략 점(마지막은 끝)으로 낸다 */
SW_TEST_CASE( NavTileStreamingTest, AsyncPathReachesPastStreamedOutTiles )
{
    NavStripWorld world;
    SW_REQUIRE_TRUE( world.prepare() );
    SceneNavigationSubsystem& navigation = world.getNavigation();
    const hashed_string       agentName  = world._settings._listAgentType[0]._name;
    Util::setSource( world.getStreaming(), float3{ 0.0f, 0.0f, 0.0f } );
    Util::step( navigation );

    const float3   start{ 0.0f, 0.5f, 0.0f };
    const float3   end{ 90.0f, 0.5f, 0.0f };
    NavPathHandle  ticket = navigation.requestPath( agentName, start, end );
    NavPath        path;
    AsyncLoadState state = AsyncLoadState::Pending;
    for ( uint32 frame = 0; frame < 4 && state == AsyncLoadState::Pending; ++frame )
    {
        Util::step( navigation ); // 넘기고 → 다음 갱신이 수확한다
        state = navigation.takePathResult( ticket, path );
    }
    SW_REQUIRE_TRUE( state == AsyncLoadState::Ready );
    SW_EXPECT_TRUE( path._status == NavPathStatus::Partial );
    SW_EXPECT_TRUE( path.isEndReachable() );
    SW_REQUIRE_TRUE( path._listCoarsePoint.empty() == false );
    SW_EXPECT_NEAR( end._x, path._listCoarsePoint.back()._x, 1.0e-4f );

    // 동기 질의와 같은 함수다 — 같은 점을 낸다.
    NavPath direct;
    (void)navigation.findStreamingPath( agentName, start, end, direct );
    SW_EXPECT_EQUAL( direct._listPoint.size(), path._listPoint.size() );
    SW_EXPECT_EQUAL( direct._listCoarsePoint.size(), path._listCoarsePoint.size() );
}

/**
 * @brief [NavTileStreamingTest] 월드 원점을 옮겨도 내비메시는 절대 자리 그대로다 — 질의는 로컬 자리로 묻고 로컬로 받으며, 앞서 낸 비동기 요청도 새 로컬로 온다. 타일은 다시 굽지 않는다
 */
SW_TEST_CASE( NavTileStreamingTest, OriginShiftKeepsQueriesLocal )
{
    NavStripWorld world;
    SW_REQUIRE_TRUE( world.prepare() );
    SceneNavigationSubsystem& navigation = world.getNavigation();
    const hashed_string       agentName  = world._settings._listAgentType[0]._name;
    Util::setSource( world.getStreaming(), float3{ 0.0f, 0.0f, 0.0f } ); // 바깥 원점은 절대 자리다
    Util::step( navigation );
    const uint32 loadedTileCount = navigation.findNavMesh( agentName )->getLoadedTileCount();

    const float3 start{ 0.0f, 0.5f, -2.0f };
    const float3 end{ 8.0f, 0.5f, 2.0f };
    const float3 shift{ 1000.0f, 0.0f, 500.0f };
    NavPath      before;
    SW_REQUIRE_TRUE( navigation.findPath( agentName, start, end, before ) == NavPathStatus::Complete );
    NavPathHandle ticket = navigation.requestPath( agentName, start, end );
    SW_REQUIRE_TRUE( world._scene.shiftWorldOrigin( double3{ 1000.0, 0.0, 500.0 } ) );

    NavPath after;
    SW_REQUIRE_TRUE( navigation.findPath( agentName, start - shift, end - shift, after ) == NavPathStatus::Complete );
    SW_REQUIRE_EQUAL( before._listPoint.size(), after._listPoint.size() );
    SW_EXPECT_NEAR( before._listPoint.back()._x - shift._x, after._listPoint.back()._x, 1.0e-3f );
    SW_EXPECT_NEAR( before._listPoint.back()._z - shift._z, after._listPoint.back()._z, 1.0e-3f );
    NavLocation location;
    SW_REQUIRE_TRUE( navigation.tryGetNearestPoint( agentName, start - shift, location ) );
    SW_EXPECT_NEAR( start._x - shift._x, location._position._x, 1.0e-3f );
    NavRaycastHit hit;
    SW_REQUIRE_TRUE( navigation.raycast( agentName, start - shift, end - shift, hit ) );
    SW_EXPECT_NEAR( end._x - shift._x, hit._position._x, 1.0e-3f );

    NavPath        async;
    AsyncLoadState state = AsyncLoadState::Pending;
    for ( uint32 frame = 0; frame < 4 && state == AsyncLoadState::Pending; ++frame )
    {
        Util::step( navigation );
        state = navigation.takePathResult( ticket, async );
    }
    SW_REQUIRE_TRUE( state == AsyncLoadState::Ready );
    SW_REQUIRE_TRUE( async._listPoint.empty() == false );
    SW_EXPECT_NEAR( end._x - shift._x, async._listPoint.back()._x, 1.0e-3f );
    SW_EXPECT_EQUAL( loadedTileCount, navigation.findNavMesh( agentName )->getLoadedTileCount() );
    SW_EXPECT_EQUAL( 0u, SceneNavigationSubsystemTestAccess::getPendingTileCount( navigation ) );
}

/** @brief [NavTileStreamingTest] 걷는 에이전트는 원점이 옮겨져도 이어 간다 — 목적지 · 군중 자리 · 쓴 자리가 같은 만큼 옮겨져 순간이동으로 보지 않고 옮긴 목적지에 닿는다 */
SW_TEST_CASE( NavTileStreamingTest, AgentKeepsWalkingAcrossOriginShift )
{
    NavStripWorld world;
    SW_REQUIRE_TRUE( world.prepare() );
    SceneNavigationSubsystem& navigation = world.getNavigation();
    NavMeshAgentComponent*    pAgent     = Util::spawnAgent( world.getObjects(), "Walker", float3{ 0.0f, 0.5f, 0.0f }, 5.0f );
    SW_REQUIRE_NOT_NULL( pAgent );
    world.getObjects().beginPlay();
    Util::setSource( world.getStreaming(), float3{ 0.0f, 0.0f, 0.0f } );
    Util::step( navigation );
    pAgent->setDestination( float3{ 8.0f, 0.5f, 0.0f } );
    for ( uint32 frame = 0; frame < 15; ++frame )
    {
        Util::step( navigation );
    }
    const float3 beforeShift = pAgent->getAgentPosition();
    SW_REQUIRE_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Moving );
    SW_EXPECT_TRUE( beforeShift._x > 0.1f );

    SW_REQUIRE_TRUE( world._scene.shiftWorldOrigin( double3{ 1000.0, 0.0, 500.0 } ) );
    SW_EXPECT_NEAR( beforeShift._x - 1000.0f, pAgent->getAgentPosition()._x, 1.0e-3f );
    SW_EXPECT_NEAR( -992.0f, pAgent->getDestination()._x, 1.0e-3f );
    const float32 distanceLeft = 8.0f - beforeShift._x;
    uint32        frameCount   = 0;
    while ( frameCount < 200 && pAgent->getMoveStatus() == NavMoveStatus::Moving )
    {
        Util::step( navigation );
        ++frameCount;
    }
    SW_EXPECT_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Arrived );
    SW_EXPECT_NEAR( -992.0f, pAgent->getAgentPosition()._x, 0.5f );
    SW_EXPECT_NEAR( -500.0f, pAgent->getAgentPosition()._z, 0.5f );
    // 옮긴 자리를 바깥 순간이동으로 봤다면 멈췄다 처음부터 속도를 올린다 — 남은 거리를 최고 속도로 가는 시간의 두 배 안에 닿는다.
    SW_EXPECT_TRUE( static_cast<float32>( frameCount ) * Util::kDeltaTime < 2.0f * distanceLeft / 5.0f + 1.0f );
}

/** @brief [NavTileStreamingTest] 링크 번호는 절대 자리로 정한다 — 원점을 옮겨도 쿠킹본 · 막기 상태가 가리키는 번호가 그대로다 */
SW_TEST_CASE( NavTileStreamingTest, LinkNumberSurvivesOriginShift )
{
    NavStripWorld world;
    SW_REQUIRE_TRUE( world.prepare() );
    GameObject* pObject = world.getObjects().createGameObject( hashed_string{ "Ladder" } );
    SW_REQUIRE_NOT_NULL( pObject );
    pObject->addComponent<SceneComponent>()->setWorldPosition( float3{ 4.0f, 0.5f, 1.0f } );
    const NavMeshLinkComponent* pLink = pObject->addComponent<NavMeshLinkComponent>();
    SW_REQUIRE_NOT_NULL( pLink );
    const uint32 linkID = pLink->computeCurrentLinkID();
    SW_EXPECT_NOT_EQUAL( 0u, linkID );
    SW_REQUIRE_TRUE( world._scene.shiftWorldOrigin( double3{ 1000.0, 0.0, 500.0 } ) );
    SW_EXPECT_EQUAL( linkID, pLink->computeCurrentLinkID() );
}

SW_TEST_FILE_END()

// ScenePreloadTest — 열기 전에 미리 읽기(`SceneSubsystem::preloadScene`): 쿠킹이 구운 프리로드 목록이 있는 씬만 미리 읽고, 여러 씬을 함께 든다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneContentPreload.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/ScenePreloadList.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/PreloadRefTestComponent.h"

SW_TEST_FILE_BEGIN( TestScenePreload )

using namespace sw;

namespace
{
    constexpr const utf8* kPlainPrefabXML = PreloadRefTestComponent::kPlainPrefabXML;
} // namespace

/**
 * @brief [SceneManagerTest] 로드 요청의 답을 읽으면 답 전은 Loading, 빈 답(읽기 실패 · 밀려남)은 Failed, 활성 씬의 답은 Active 다
 * @details 시나리오 `LoadScene` 은 이 판정으로 실패한 로드를 시한까지 붙잡지 않고 바로 끝낸다. 변이: 빈 답을 Loading 으로 보면 둘째 단언이 진다(실패가 시한까지 기다렸다).
 */
SW_TEST_CASE( SceneManagerTest, LoadProgressReportsAFailedLoadAtOnce )
{
    SceneSubsystem           sceneManager;
    TaskPromise<SceneHandle> failedLoad{};
    const TaskFuture<SceneHandle> failedFuture = failedLoad.getFuture();
    SW_EXPECT_TRUE( sceneManager.readLoadProgress( failedFuture ) == SceneLoadProgress::Loading );
    failedLoad.setValue( SceneHandle{} );
    SW_EXPECT_TRUE( sceneManager.readLoadProgress( failedFuture ) == SceneLoadProgress::Failed );

    Scene* const pScene = sceneManager.createEmptyActiveScene( "Active" );
    SW_REQUIRE_NOT_NULL( pScene );
    TaskPromise<SceneHandle> activeLoad{};
    const TaskFuture<SceneHandle> activeFuture = activeLoad.getFuture();
    activeLoad.setValue( SceneHandle{ pScene->getHandleSerial() } );
    SW_EXPECT_TRUE( sceneManager.readLoadProgress( activeFuture ) == SceneLoadProgress::Active );
    sceneManager.shutdownSubsystem();
}

/** @brief [SceneManagerTest] 월드 플레이 알림은 바뀔 때만 한 번씩 오고, 구독을 놓으면 오지 않는다(활성 씬이 없어도 온다) */
SW_TEST_CASE( SceneManagerTest, WorldPlayChangesAreBroadcastOnce )
{
    SceneSubsystem sceneManager;
    vector<int32>  listPlaying;
    Subscription   subscription = sceneManager.onWorldPlayChanged().add( SW_DELEGATE_LAMBDA( Delegate<void( bool )>, [&listPlaying]( bool bPlaying )
      { listPlaying.push_back( bPlaying ? 1 : 0 ); } ) );
    sceneManager.setScenePlaying( true );
    sceneManager.setScenePlaying( true );
    sceneManager.setScenePlaying( false );
    SW_REQUIRE_TRUE( listPlaying.size() == 2 );
    SW_EXPECT_EQUAL( 1, listPlaying[0] );
    SW_EXPECT_EQUAL( 0, listPlaying[1] );
    subscription.reset();
    sceneManager.setScenePlaying( true );
    SW_EXPECT_TRUE( listPlaying.size() == 2 );
    sceneManager.setScenePlaying( false );
}

/**
 * @brief [SceneManagerTest] 플레이 중에 매니저를 내리면 끝 알림이 한 번 오고 영속 표시도 잊는다.
 *        결함이면 종료가 플레이 칸만 직접 내려 구독자가 끝을 못 듣고, 남은 표시가 다시 연 매니저의 새 씬에서 같은 id 의 오브젝트를 옮겼다
 */
SW_TEST_CASE( SceneManagerTest, ShutdownWhilePlayingBroadcastsTheEndAndForgetsMarks )
{
    SceneSubsystem sceneManager;
    vector<int32>  listPlaying;
    Subscription   subscription = sceneManager.onWorldPlayChanged().add( SW_DELEGATE_LAMBDA( Delegate<void( bool )>, [&listPlaying]( bool bPlaying )
      { listPlaying.push_back( bPlaying ? 1 : 0 ); } ) );
    Scene* const pScene = sceneManager.createEmptyActiveScene( "Playing" );
    SW_REQUIRE_TRUE( pScene != nullptr );
    GameObject* const pRoot = pScene->getObjectManager()->createGameObject( hashed_string( "Keeper" ) );
    sceneManager.setScenePlaying( true );
    sceneManager.markPersistent( pRoot );
    SW_REQUIRE_TRUE( sceneManager.findGameInstanceStateName() != nullptr );

    sceneManager.shutdownSubsystem();
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPlaying.size() );
    SW_EXPECT_EQUAL( 0, listPlaying[1] );
    SW_EXPECT_FALSE( sceneManager.isWorldPlaying() );
    SW_EXPECT_TRUE( sceneManager.findGameInstanceStateName() == nullptr );
}

/** @brief [SceneManagerTest] 씬 핸들은 올라 있는 동안만 풀린다 — 내려간 씬의 핸들은 뒤에 연 씬으로 풀리지 않는다 */
SW_TEST_CASE( SceneManagerTest, HandleOfAnUnloadedSceneDoesNotResolve )
{
    SceneSubsystem sceneManager;
    Scene* const   pFirst = sceneManager.createEmptyActiveScene( "First" );
    SW_REQUIRE_TRUE( pFirst != nullptr );
    const SceneHandle first{ pFirst->getHandleSerial() };
    SW_EXPECT_TRUE( sceneManager.resolveScene( first ) == pFirst );
    Scene* const pSecond = sceneManager.createEmptyActiveScene( "Second" );
    SW_REQUIRE_TRUE( pSecond != nullptr );
    SW_EXPECT_TRUE( sceneManager.resolveScene( first ) == nullptr );
    SW_EXPECT_TRUE( sceneManager.resolveScene( SceneHandle{ pSecond->getHandleSerial() } ) == pSecond );
    SW_EXPECT_TRUE( sceneManager.resolveScene( SceneHandle{} ) == nullptr );
}

/** @brief [SceneManagerTest] 모든 씬 목록은 미리보기 씬도 담는다 — 모듈 경계가 빠뜨리면 열린 편집기가 사라진 코드의 컴포넌트를 틱한다 */
SW_TEST_CASE( SceneManagerTest, AllScenesIncludePreviewScenes )
{
    SceneSubsystem sceneManager;
    Scene* const   pActive  = sceneManager.createEmptyActiveScene( "Active" );
    Scene* const   pPreview = sceneManager.createPreviewScene( "Preview", ScenePreviewPolicy{} );
    vector<Scene*> listScene;
    sceneManager.collectAllScenes( listScene );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listScene.size() );
    SW_EXPECT_TRUE( listScene[0] == pActive );
    SW_EXPECT_TRUE( listScene[1] == pPreview );
}

/**
 * @brief [SceneManagerTest] 씬 열쇠는 활성 씬 · 미리보기 씬과 "어느 씬에도 없음" 을 가르고, 열쇠로 그 씬을 다시 찾는다.
 *        결함이면 씬 밖 매니저도 미리보기 키 0(활성 씬)으로 와 되돌리기가 활성 씬에서 같은 id 의 다른 오브젝트를 찾았다
 */
SW_TEST_CASE( SceneManagerTest, SceneKeySeparatesActiveFromNone )
{
    SceneSubsystem sceneManager;
    Scene* const   pActive  = sceneManager.createEmptyActiveScene( "Active" );
    Scene* const   pPreview = sceneManager.createPreviewScene( "Preview", ScenePreviewPolicy{} );
    SW_REQUIRE_TRUE( pActive != nullptr && pPreview != nullptr );

    const optional<SceneKey> activeKey = sceneManager.findSceneKeyOf( pActive->getObjectManager() );
    SW_REQUIRE_TRUE( activeKey.has_value() );
    SW_EXPECT_TRUE( activeKey->isActive() );
    SW_EXPECT_TRUE( sceneManager.findScene( *activeKey ) == pActive );

    const optional<SceneKey> previewKey = sceneManager.findSceneKeyOf( pPreview->getObjectManager() );
    SW_REQUIRE_TRUE( previewKey.has_value() );
    SW_EXPECT_FALSE( previewKey->isActive() );
    SW_EXPECT_TRUE( sceneManager.findScene( *previewKey ) == pPreview );

    GameObjectManager loose;
    SW_EXPECT_FALSE( sceneManager.findSceneKeyOf( &loose ).has_value() );
    SW_EXPECT_FALSE( sceneManager.findSceneKeyOf( nullptr ).has_value() );
}

/** @brief [ScenePreloadTest] 목록이 있는 씬은 미리 읽기를 걸고(두 번 불러도 같다), 목록이 없거나 빈 씬은 걸지 않는다. 방금 청한 씬으로 상한이 차면 새 청을 거절한다 */
SW_TEST_CASE( ScenePreloadTest, PreloadsOnlyScenesWithAList )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "used.txt" ), "x" ).has_value() );
    const string scene = test::ScopedScratchDomain::makeID( "a.scene.xml" ).str();
    const string empty = test::ScopedScratchDomain::makeID( "empty.scene.xml" ).str();
    SW_REQUIRE_TRUE( ScenePreloadList::write( domain.makeDiskPath( "a.preload.json" ), vector<string>{ test::ScopedScratchDomain::makeID( "used.txt" ).str() } ) );
    SW_REQUIRE_TRUE( ScenePreloadList::write( domain.makeDiskPath( "empty.preload.json" ), vector<string>{} ) );

    SceneSubsystem sceneManager;
    SW_EXPECT_TRUE( sceneManager.preloadScene( scene ) == ScenePreloadResult::Reading );
    SW_EXPECT_TRUE( sceneManager.preloadScene( scene ) == ScenePreloadResult::Reading );
    SW_EXPECT_TRUE( sceneManager.preloadScene( empty ) == ScenePreloadResult::NoList ); // 목록이 비었다 — 걸지 않는다
    SW_EXPECT_TRUE( sceneManager.isScenePreloadDone( empty ) );
    SW_EXPECT_TRUE( sceneManager.preloadScene( test::ScopedScratchDomain::makeID( "none.scene.xml" ).str() ) == ScenePreloadResult::NoList );

    // 다른 씬을 청해도 앞의 것은 남는다(링크 여럿) — 아직 한 프레임도 돌지 않아 둘 다 끝나지 않았다
    const string second = test::ScopedScratchDomain::makeID( "b.scene.xml" ).str();
    SW_REQUIRE_TRUE( ScenePreloadList::write( domain.makeDiskPath( "b.preload.json" ), vector<string>{ test::ScopedScratchDomain::makeID( "used.txt" ).str() } ) );
    SW_EXPECT_TRUE( sceneManager.preloadScene( second ) == ScenePreloadResult::Reading );
    SW_EXPECT_FALSE( sceneManager.isScenePreloadDone( scene ) );
    SW_EXPECT_FALSE( sceneManager.isScenePreloadDone( second ) );

    // 상한(`gv_scenePreloadAheadCount` 기본 4)이 방금 청한 씬으로 차면 새 청을 거절하고 앞의 것을 남긴다
    ScenePreloadResult last = ScenePreloadResult::Reading;
    const utf8* const arrName[][2] = {
        { "c.preload.json", "c.scene.xml" },
        { "d.preload.json", "d.scene.xml" },
        { "e.preload.json", "e.scene.xml" }
    };
    for ( const auto& arrFile : arrName )
    {
        SW_REQUIRE_TRUE( ScenePreloadList::write( domain.makeDiskPath( arrFile[0] ), vector<string>{ test::ScopedScratchDomain::makeID( "used.txt" ).str() } ) );
        last = sceneManager.preloadScene( test::ScopedScratchDomain::makeID( arrFile[1] ).str() );
    }
    SW_EXPECT_TRUE( last == ScenePreloadResult::NoSlot );
    SW_EXPECT_FALSE( sceneManager.isScenePreloadDone( scene ) );
}

/** @brief [ScenePreloadTest] 쿠킹이 쓴 목록은 차례까지 그대로 읽히고, `paths` 가 빠진 파일은 빈 목록으로 읽히지 않고 거절된다 */
SW_TEST_CASE( ScenePreloadTest, ListRoundTripsAndRefusesAMissingKey )
{
    const test::ScopedScratchDomain domain;
    const vector<string>            listWritten{ "game/a/models/rock.mesh", "game/a/soil.prefab.xml" };
    SW_REQUIRE_TRUE( ScenePreloadList::write( domain.makeDiskPath( "round.preload.json" ), listWritten ) );
    vector<string> listRead{ "stale" };
    SW_REQUIRE_TRUE( ScenePreloadList::read( test::ScopedScratchDomain::makeID( "round.preload.json" ), listRead ) );
    SW_EXPECT_TRUE( listRead == listWritten );

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "broken.preload.json" ), R"({ "version": 1 })" ).has_value() );
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "ScenePreloadList.ScenePreloadListCould" );
    SW_EXPECT_FALSE( ScenePreloadList::read( test::ScopedScratchDomain::makeID( "broken.preload.json" ), listRead ) );
    SW_EXPECT_TRUE( listRead.empty() );
}

/**
 * @brief [ScenePreloadTest] 씬의 미리 읽기 모음은 컴포넌트의 에셋 참조 칸(프리팹)을 담는다 — 쿠킹 목록이 없는 실행은 비동기 로드 워커가 이 모음으로 미리 읽기를 세운다.
 *        없으면 프리팹이 등록 훅에서 하나씩 동기로 읽혔다(farmsoil 9.9 ms)
 */
SW_TEST_CASE( ScenePreloadTest, SceneCollectsComponentAssetReferences )
{
    Scene             scene{ "PreloadCollect" };
    GameObject* const pObject = scene.getObjectManager()->createGameObject( hashed_string( "Field" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    PreloadRefTestComponent* const pComp = pObject->addComponent<PreloadRefTestComponent>();
    SW_REQUIRE_NOT_NULL( pComp );
    SW_REQUIRE_TRUE( pComp->_prefab.assign( "game/a/soil.prefab.xml" ) );

    vector<string> listPath{ "stale" };
    scene.collectPreloadAssetPaths( listPath );
    SW_EXPECT_TRUE( ( listPath == vector<string>{ "game/a/soil.prefab.xml" } ) );
}

/**
 * @brief [ScenePreloadTest] 캐시가 읽은 프리팹은 스폰 때 함께 읽힐 에셋(컴포넌트가 가리키는 프리팹 · 중첩 노드의 원본)을 오름차순으로 낸다 — 미리 읽기가 이 목록으로 닫힌 집합까지 읽는다.
 *        없으면 플레이 중 스폰의 프레임이 총알 · 데칼 프리팹을 하나씩 동기로 읽었다(8.7 ms)
 */
SW_TEST_CASE( ScenePreloadTest, PrefabListsWhatItsSpawnReads )
{
    const test::ScopedScratchDomain domain;
    const string                    shotID  = test::ScopedScratchDomain::makeID( "a_shot.prefab.xml" ).str();
    const string                    wheelID = test::ScopedScratchDomain::makeID( "b_wheel.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "a_shot.prefab.xml" ), kPlainPrefabXML ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "b_wheel.prefab.xml" ), kPlainPrefabXML ).has_value() );
    StringBuilder<constant::buffer::kMax1024> builder;
    builder.appendFormat( "<Prefab formatVersion=\"0\" name=\"Gun\"><GameObject _schemaVersion=\"0\" _name=\"Gun\" _bActive=\"true\"><_listComponent>"
                          "<SceneComponent _localID=\"1\" /><PreloadRefTestComponent _localID=\"2\" _prefab=\"%#\" /></_listComponent></GameObject>"
                          "<PrefabInstance name=\"Wheel\" prefab=\"%#\" localID=\"#0000000000000001\" /></Prefab>",
                          shotID, wheelID );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "gun.prefab.xml" ), builder.toString() ).has_value() );

    PrefabCache                         cache;
    const shared_ptr<const PrefabAsset> pAsset = cache.loadPrefab( test::ScopedScratchDomain::makeID( "gun.prefab.xml" ).str() );
    SW_REQUIRE_NOT_NULL( pAsset.get() );
    SW_EXPECT_TRUE( ( pAsset->getSpawnAssetPaths() == vector<string>{ shotID, wheelID } ) );
}

/**
 * @brief [ScenePreloadTest] 중첩 노드가 덮어쓴 값이 가리키는 프리팹도 스폰 때 읽을 에셋에 든다. 덮어쓴 값은 원형에 합쳐지지 않아, 빠지면 그 값을 스폰하는 프레임이 동기로 읽었다
 */
SW_TEST_CASE( ScenePreloadTest, PrefabListsWhatItsNestedOverridesName )
{
    const test::ScopedScratchDomain domain;
    const string                    shotID  = test::ScopedScratchDomain::makeID( "a_shot.prefab.xml" ).str();
    const string                    wheelID = test::ScopedScratchDomain::makeID( "b_wheel.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "a_shot.prefab.xml" ), kPlainPrefabXML ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "b_wheel.prefab.xml" ), kPlainPrefabXML ).has_value() );
    StringBuilder<constant::buffer::kMax1024> builder;
    builder.appendFormat( "<Prefab formatVersion=\"0\" name=\"Gun\"><GameObject _schemaVersion=\"0\" _name=\"Gun\" _bActive=\"true\"><_listComponent>"
                          "<SceneComponent _localID=\"1\" /></_listComponent></GameObject>"
                          "<PrefabInstance name=\"Wheel\" prefab=\"%#\" localID=\"#0000000000000001\"><PrefabOverrides><Add after=\"#0000000000000001\">"
                          "<PreloadRefTestComponent _localID=\"2\" _prefab=\"%#\" /></Add></PrefabOverrides></PrefabInstance></Prefab>",
                          wheelID, shotID );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "gun.prefab.xml" ), builder.toString() ).has_value() );

    PrefabCache                         cache;
    const shared_ptr<const PrefabAsset> pAsset = cache.loadPrefab( test::ScopedScratchDomain::makeID( "gun.prefab.xml" ).str() );
    SW_REQUIRE_NOT_NULL( pAsset.get() );
    SW_EXPECT_TRUE( ( pAsset->getSpawnAssetPaths() == vector<string>{ shotID, wheelID } ) );
    vector<string> listReferenced;
    pAsset->collectReferencedPrefabPaths( listReferenced );
    SW_EXPECT_TRUE( ( listReferenced == vector<string>{ wheelID, shotID } ) );
}

/**
 * @brief [ScenePreloadTest] 짓기 전의 씬 오브젝트 글에서 프리팹과, 바로 놓은 컴포넌트 · 덮어쓰기가 가리키는 에셋을 모은다. 경로 모양의 문장과 없는 파일은 빠진다.
 *        없으면 소스 실행의 하위 레벨이 배치 데이터 · 프리팹을 등록 프레임에 동기로 읽었다(테마파크)
 */
SW_TEST_CASE( ScenePreloadTest, NodeTextNamesWhatItsBuildReads )
{
    const test::ScopedScratchDomain domain;
    const string                    guestID = test::ScopedScratchDomain::makeID( "a_guest.prefab.xml" ).str();
    const string                    layout  = test::ScopedScratchDomain::makeID( "b_park.layout.xml" ).str();
    const string                    rideID  = test::ScopedScratchDomain::makeID( "c_ride.prefab.xml" ).str();
    for ( const utf8* const pName : { "a_guest.prefab.xml", "b_park.layout.xml", "c_ride.prefab.xml" } )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( pName ), kPlainPrefabXML ).has_value() );
    }
    vector<SceneDocument::GameObjectNode>     listNode( 2 );
    StringBuilder<constant::buffer::kMax1024> builder;
    builder.appendFormat( "<GameObject _name=\"Park\"><_listComponent><PreloadRefTestComponent _localID=\"1\" _prefab=\"%#\" _path=\"%#\" _hint=\"left/right. Then go\" "
                          "_missing=\"%#\" /></_listComponent></GameObject>",
                          guestID, layout, test::ScopedScratchDomain::makeID( "gone.prefab.xml" ).view() );
    listNode[0]._embeddedXML = builder.toString();
    listNode[1]._prefab      = rideID;
    builder.clear();
    builder.appendFormat( "<PrefabOverrides><Override key=\"1\"><PreloadRefTestComponent _prefab=\"%#\" /></Override></PrefabOverrides>", guestID );
    listNode[1]._prefabOverrideXML = builder.toString();

    vector<string> listPath{ "stale" };
    SceneContentPreload::collectNodeAssetPaths( listNode, listPath );
    SW_EXPECT_TRUE( ( listPath == vector<string>{ guestID, layout, rideID } ) );
}

/**
 * @brief [ScenePreloadTest] 셀 · 하위 레벨의 미리 읽기는 씬 오브젝트의 프리팹과 그 프리팹이 가리키는 것까지 캐시에 든 뒤에야 지어도 된다고 답하고, 놓으면 다시 모은다.
 *        없으면 셀을 짓는 프레임이 프리팹 파일을 하나씩 동기로 읽었다
 */
SW_TEST_CASE( ScenePreloadTest, ContentIsReadyOnlyAfterItsPrefabsAreCached )
{
    const test::ScopedScratchDomain domain;
    const string                    shotID   = test::ScopedScratchDomain::makeID( "cell_shot.prefab.xml" ).str();
    const string                    turretID = test::ScopedScratchDomain::makeID( "cell_turret.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "cell_shot.prefab.xml" ), kPlainPrefabXML ).has_value() );
    StringBuilder<constant::buffer::kMax1024> builder;
    builder.appendFormat( "<Prefab formatVersion=\"0\" name=\"Turret\"><GameObject _schemaVersion=\"0\" _name=\"Turret\" _bActive=\"true\"><_listComponent>"
                          "<SceneComponent _localID=\"1\" /><PreloadRefTestComponent _localID=\"2\" _prefab=\"%#\" /></_listComponent></GameObject></Prefab>",
                          shotID );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "cell_turret.prefab.xml" ), builder.toString() ).has_value() );
    const PrefabCache& prefabs = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<PrefabCache>();
    SW_REQUIRE_FALSE( prefabs.isCached( turretID ) );

    SceneDocument::GameObjectNode node;
    node._prefab = turretID;
    const vector<SceneDocument::GameObjectNode> listNode{ node };
    SceneContentPreload                         preload;
    SW_EXPECT_FALSE( preload.isReady() );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
    { return preload.update( listNode, {} ); } ) );
    SW_EXPECT_TRUE( preload.isReady() );
    SW_EXPECT_TRUE( prefabs.isCached( turretID ) );
    SW_EXPECT_TRUE( prefabs.isCached( shotID ) ); // 목록에는 없었다 — 포탑의 컴포넌트가 가리킨다
    preload.release();
    SW_EXPECT_FALSE( preload.isReady() );
    SW_EXPECT_TRUE( preload.update( listNode, {} ) ); // 이미 캐시에 있다 — 읽을 것이 없으면 그 프레임에 짓는다
}

/**
 * @brief [ScenePreloadTest] 메인 씬도 컴포넌트가 가리키는 에셋이 캐시에 든 뒤에야 등록하고 활성화한다.
 *        없으면 미리 읽기를 걸기만 하고 곧바로 등록해, 훅이 읽는 중인 에셋을 게임 스레드에서 다시 기다렸다(허브 미니게임의 표면 채널 표)
 */
SW_TEST_CASE( ScenePreloadTest, SceneRegistersOnlyAfterItsAssetsAreCached )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false }; // 결정적 실행은 요청이 그 자리에서 끝나 기다리지 않는다
    const test::ScopedScratchDomain          domain;
    const string                             partID = test::ScopedScratchDomain::makeID( "scene_part.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "scene_part.prefab.xml" ), kPlainPrefabXML ).has_value() );
    const PrefabCache& prefabs = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<PrefabCache>();
    SW_REQUIRE_FALSE( prefabs.isCached( partID ) );

    SceneSubsystem           sceneManager;
    GameObjectManager* const pAuthored = sceneManager.createEmptyActiveScene( "Held" )->getObjectManager();
    SW_REQUIRE_TRUE( pAuthored->createGameObject( hashed_string( "Held" ) )->addComponent<PreloadRefTestComponent>()->_prefab.assign( partID ) );
    pAuthored->mergePendingAdds();
    SW_REQUIRE_TRUE( sceneManager.saveActiveSceneCopy( domain.makeDiskPath( "held.scene.xml" ) ) );
    SW_REQUIRE_NOT_NULL( sceneManager.createEmptyActiveScene( "Away" ) );

    const TaskFuture<SceneHandle> travel = sceneManager.loadSceneAsync( test::ScopedScratchDomain::makeID( "held.scene.xml" ).str(), SceneLoadType::Travel );
    sceneManager.waitForPendingLoad();
    sceneManager.updateTransitions();
    SW_EXPECT_FALSE( travel.isReady() ); // 요청을 낸 프레임이다
    SW_EXPECT_TRUE( sceneManager.isTransitioning() );
    AssetStreamingQueueSubsystem& queue = engine::EngineScopeUtil::getSubsystem<AssetStreamingQueueSubsystem>();
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
    {
        queue.update();
        sceneManager.updateTransitions();
        return travel.isReady();
    } ) );
    SW_EXPECT_TRUE( sceneManager.readLoadProgress( travel ) == SceneLoadProgress::Active );
    SW_EXPECT_TRUE( prefabs.isCached( partID ) );
}

/**
 * @brief [ScenePreloadTest] 프리로드 목록을 굽지 않은 씬도 꺼진 데이터 레이어의 에셋까지 미리 읽는다(쿠커의 목록과 같은 범위).
 *        없으면 소스 실행에서 레이어를 켜는 프레임이 프리팹을 동기로 읽었다
 */
SW_TEST_CASE( ScenePreloadTest, UncookedSceneAlsoReadsInactiveLayerAssets )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    const test::ScopedScratchDomain          domain;
    const string                             partID = test::ScopedScratchDomain::makeID( "layer_part.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "layer_part.prefab.xml" ), kPlainPrefabXML ).has_value() );

    SceneDocument     doc{};
    SceneDataLayerDef winter{};
    winter._name = "Winter"; // 처음에는 꺼져 있다
    doc._sceneSettings._listDataLayer.push_back( winter );
    SceneDocument::GameObjectNode node{};
    node._fileID = 1;
    node._name   = "Crate";
    node._prefab = partID;
    node._listDataLayer.push_back( "Winter" );
    doc._listGameObjectNode.push_back( node );
    SW_REQUIRE_TRUE( doc.saveToFile( domain.makeDiskPath( "layered.scene.xml" ) ) );
    const PrefabCache& prefabs = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<PrefabCache>();
    SW_REQUIRE_FALSE( prefabs.isCached( partID ) );

    SceneSubsystem                sceneManager;
    AssetStreamingQueueSubsystem& queue  = engine::EngineScopeUtil::getSubsystem<AssetStreamingQueueSubsystem>();
    const TaskFuture<SceneHandle> travel = sceneManager.loadSceneAsync( test::ScopedScratchDomain::makeID( "layered.scene.xml" ).str(), SceneLoadType::Travel );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
    {
        queue.update();
        sceneManager.updateTransitions();
        return travel.isReady();
    } ) );
    SW_EXPECT_TRUE( sceneManager.readLoadProgress( travel ) == SceneLoadProgress::Active );
    SW_EXPECT_TRUE( prefabs.isCached( partID ) );
}

/**
 * @brief [ScenePreloadTest] 이미 열린 씬의 플레이 시작은 그 씬이 쓸 에셋이 캐시에 든 뒤에야 된다고 답하고, 끄면 붙든 것을 놓아 다음 물음이 다시 모은다.
 *        없으면 에디터 Play 의 `onBeginPlay` 가 애니메이션 그래프를 하나씩 동기로 읽었다(하나당 0.8 ~ 1.45 ms)
 */
SW_TEST_CASE( ScenePreloadTest, PlayOfAnOpenSceneWaitsForItsAssets )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    const test::ScopedScratchDomain          domain;
    const string                             partID = test::ScopedScratchDomain::makeID( "play_part.prefab.xml" ).str();
    const string                             nextID = test::ScopedScratchDomain::makeID( "play_next.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "play_part.prefab.xml" ), kPlainPrefabXML ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "play_next.prefab.xml" ), kPlainPrefabXML ).has_value() );
    const PrefabCache&            prefabs = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<PrefabCache>();
    AssetStreamingQueueSubsystem& queue   = engine::EngineScopeUtil::getSubsystem<AssetStreamingQueueSubsystem>();

    SceneSubsystem sceneManager;
    SW_EXPECT_TRUE( sceneManager.prepareScenePlay() ); // 활성 씬이 없으면 읽을 것도 없다
    GameObjectManager* const pObjects = sceneManager.createEmptyActiveScene( "Open" )->getObjectManager();
    SW_REQUIRE_TRUE( PreloadRefTestComponent::addObject( *pObjects, partID ) );
    SW_REQUIRE_FALSE( prefabs.isCached( partID ) );
    const auto isReady = [&]()
    {
        queue.update();
        return sceneManager.prepareScenePlay();
    };
    SW_EXPECT_FALSE( sceneManager.prepareScenePlay() ); // 요청을 낸 프레임이다
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( isReady ) );
    SW_EXPECT_TRUE( prefabs.isCached( partID ) );
    sceneManager.setScenePlaying( true );
    SW_EXPECT_TRUE( pObjects->hasBegunPlay() );

    sceneManager.setScenePlaying( false );
    SW_REQUIRE_TRUE( PreloadRefTestComponent::addObject( *pObjects, nextID ) );
    SW_EXPECT_FALSE( sceneManager.prepareScenePlay() ); // 멈춘 뒤 더한 것도 다음 시작이 읽는다
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( isReady ) );
    SW_EXPECT_TRUE( prefabs.isCached( nextID ) );
}

/** @brief [ScenePreloadTest] 결정적 실행의 플레이 시작은 기다리지 않는다 — 기다리면 시작 프레임이 읽기 속도에 달린다 */
SW_TEST_CASE( ScenePreloadTest, DeterministicPlayDoesNotWait )
{
    const test::ScopedDeterministicRunPolicy fixedFrames{ true };
    const test::ScopedScratchDomain          domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "play_fixed.prefab.xml" ), kPlainPrefabXML ).has_value() );
    SceneSubsystem           sceneManager;
    GameObjectManager* const pObjects = sceneManager.createEmptyActiveScene( "Open" )->getObjectManager();
    SW_REQUIRE_TRUE( PreloadRefTestComponent::addObject( *pObjects, test::ScopedScratchDomain::makeID( "play_fixed.prefab.xml" ).str() ) );
    SW_EXPECT_TRUE( sceneManager.prepareScenePlay() );
}

SW_TEST_FILE_END()

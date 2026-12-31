/**
 * @file TestEditorPlaySessionRestore.cpp
 * @brief Stop 이 편집 씬을 되돌릴 때 플레이가 남긴 것(도는 로드 · 예약된 파괴 · 씬 세대)이 편집 상태로 새지 않는지 봅니다(nogpu, 지역 씬 매니저).
 */
#include "pch.h"

#define SW_TEST_INTERNAL // 엔진 서비스(`AssetManager` · 스트리밍 줄)와 임시 콘텐츠 도메인 픽스처를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"

#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
#include "Unit/Editor/Base/Workspace/Play/EditorPlaySessionSubsystemTestAccess.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Scene/PreloadRefTestComponent.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestEditorPlaySessionRestore )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 스냅샷 저장 함수를 칸으로 갈아 끼웁니다(`PROPERTY( NoSave )` 개발 구성 칸). */
    struct PlaySessionDataTestAccess
    {
        static constexpr const utf8* kSnapshotSaveField = "_pfnSnapshotSaveForTest";

        static void setSnapshotSave( PlaySessionData& data, PlaySessionData::SnapshotSaveFunction pfnSave )
        {
            test::ReflectedFieldRead::edit<PlaySessionData::SnapshotSaveFunction>( data, kSnapshotSaveField ) = pfnSave;
        }
    };

    struct EditorPlaySessionRestoreTestInternal
    {
        static constexpr UndoBufferLimit kUndoLimit{ 128u, 1ull << 20 }; ///< 씬 문서의 스택 한도
        /** @brief 지역 씬 매니저에 오브젝트 하나짜리 편집 씬을 세웁니다. 실패하면 nullptr 입니다. */
        static GameObject* openEditScene( SceneSubsystem& sceneManager )
        {
            Scene* const             pScene   = sceneManager.createEmptyActiveScene( "Edit" );
            GameObjectManager* const pObjects = Scene::findObjectManager( pScene );
            return pObjects != nullptr ? pObjects->createGameObject( hashed_string( "Crate" ) ) : nullptr;
        }

        /** @brief 저장에 지는 스냅샷 저장 함수입니다(처리기 없는 칸 형식의 자리). */
        static bool failSnapshotSave( const GameObject* /*pObject*/, vector<uint8>& /*outBytes*/ ) { return false; }
    };
} // namespace

/** @brief [EditorPlaySessionRestoreTest] 파괴가 예약된 채(일시정지 중 삭제 · onEndPlay) Stop 하면 오브젝트가 원래 id 로 돌아온다 — 새 id 를 받으면 선택 · 되돌리기 기록이 끊긴다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, PendingDestroyKeepsTheOriginalID )
{
    SubsystemCollection scope;
    SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope scopedEditor( scope );
    GameObject* const       pCrate = EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager );
    SW_REQUIRE_NOT_NULL( pCrate );
    const uint64             objectID = pCrate->getObjectID();
    GameObjectManager* const pObjects = sceneManager.findActiveObjectManager();

    EditorPlaySessionSubsystem session;
    SW_REQUIRE_TRUE( EditorPlaySessionSubsystemTestAccess::captureSnapshot( session ) );
    pObjects->destroyGameObject( pCrate ); // 지연 파괴 — 아직 그 id 로 등록돼 있다
    EditorPlaySessionSubsystemTestAccess::restoreSnapshot( session );

    GameObject* const pRestored = pObjects->findGameObjectByID( objectID );
    SW_REQUIRE_NOT_NULL( pRestored );
    SW_EXPECT_TRUE( pRestored->getName() == hashed_string( "Crate" ) );
}

/** @brief [EditorPlaySessionRestoreTest] 플레이가 건 씬 이동이 끝나기 전에 Stop 하면 그 로드는 취소된다 — 남으면 Stop 뒤에 끝나며 편집 씬을 저장 확인 없이 바꿔 끼운다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, StopCancelsTravelInFlight )
{
    const test::ScopedScratchDomain domain;
    SceneSubsystem                  sceneManager;
    SubsystemCollection             scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope scopedEditor( scope );
    SW_REQUIRE_NOT_NULL( EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager ) );
    SW_REQUIRE_TRUE( sceneManager.saveActiveSceneCopy( domain.makeDiskPath( "next.scene.xml" ) ) );

    EditorPlaySessionSubsystem session;
    SW_REQUIRE_TRUE( EditorPlaySessionSubsystemTestAccess::captureSnapshot( session ) );
    const uint64            generation = sceneManager.getSceneGeneration();
    TaskFuture<SceneHandle> travel     = sceneManager.loadSceneAsync( test::ScopedScratchDomain::makeID( "next.scene.xml" ).str(), SceneLoadType::Travel );
    SW_REQUIRE_TRUE( travel.isValid() );
    SW_REQUIRE_TRUE( sceneManager.isTransitioning() );
    EditorPlaySessionSubsystemTestAccess::restoreSnapshot( session );

    SW_EXPECT_FALSE( sceneManager.isTransitioning() );
    sceneManager.updateTransitions(); // 남은 결과가 있으면 여기서 편집 씬이 바뀐다
    SW_EXPECT_EQUAL( generation, sceneManager.getSceneGeneration() );
    SW_EXPECT_TRUE( sceneManager.getActiveScene()->getName() == "Edit" );
}

/** @brief [EditorPlaySessionRestoreTest] 씬 없이 시작한 플레이의 Stop 은 게임이 연 씬을 내린다 — 남으면 플레이 상태가 편집 씬이 되어 저장이 그 레벨 파일을 덮는다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, PlayWithoutSceneEndsWithoutScene )
{
    SubsystemCollection scope;
    SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope scopedEditor( scope );
    SW_REQUIRE_TRUE( sceneManager.getActiveScene() == nullptr );

    EditorPlaySessionSubsystem session;
    SW_REQUIRE_TRUE( EditorPlaySessionSubsystemTestAccess::captureSnapshot( session ) );
    SW_REQUIRE_NOT_NULL( sceneManager.createEmptyActiveScene( "Game" ) );
    EditorPlaySessionSubsystemTestAccess::restoreSnapshot( session );
    SW_EXPECT_TRUE( sceneManager.getActiveScene() == nullptr );

    // 편집 씬을 연 채 다시 시작하면 앞 플레이의 "씬 없음" 이 남아 편집 씬을 내리지 않는다.
    SW_REQUIRE_NOT_NULL( EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager ) );
    SW_REQUIRE_TRUE( EditorPlaySessionSubsystemTestAccess::captureSnapshot( session ) );
    EditorPlaySessionSubsystemTestAccess::restoreSnapshot( session );
    SW_REQUIRE_NOT_NULL( sceneManager.getActiveScene() );
    SW_EXPECT_TRUE( sceneManager.getActiveScene()->getName() == "Edit" );
}

/** @brief [EditorPlaySessionRestoreTest] 오브젝트 하나라도 스냅샷에 저장하지 못하면 Play 를 거절한다 — 시작하면 Stop 이 그 오브젝트를 되돌리지 못한다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, SnapshotSaveFailureRefusesPlay )
{
    SubsystemCollection scope;
    SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope scopedEditor( scope );
    SW_REQUIRE_NOT_NULL( EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager ) );

    EditorPlaySessionSubsystem session;
    PlaySessionData&           data = EditorPlaySessionSubsystemTestAccess::editData( session );
    PlaySessionDataTestAccess::setSnapshotSave( data, &EditorPlaySessionRestoreTestInternal::failSnapshotSave );
    SW_EXPECT_LOG( "EditorPlaySessionSubsystem.PlaySnapshotObjectFailed" );
    SW_EXPECT_FALSE( EditorPlaySessionSubsystemTestAccess::captureSnapshot( session ) );
    SW_EXPECT_TRUE( data._snapshot._bHasSnapshot == SW_FALSE );
    SW_EXPECT_TRUE( data._snapshot._listStartObjectID.empty() );

    EditorPlaySessionSubsystemTestAccess::applyState( session, PlaySessionState::Playing );
    SW_EXPECT_TRUE( data._state == PlaySessionState::Stopped );
    SW_EXPECT_FALSE( sceneManager.isWorldPlaying() );
}

/** @brief [EditorPlaySessionRestoreTest] Stop 은 시작 때 있던 id 집합 밖의 오브젝트만 지운다 — 스냅샷 바이트가 빠진 오브젝트를 "플레이 중 생긴 것" 으로 지우면 편집 씬에서 사라진다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, StopDestroysOnlyObjectsSpawnedDuringPlay )
{
    SubsystemCollection scope;
    SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope scopedEditor( scope );
    GameObject* const       pCrate = EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager );
    SW_REQUIRE_NOT_NULL( pCrate );
    const uint64             crateID  = pCrate->getObjectID();
    GameObjectManager* const pObjects = sceneManager.findActiveObjectManager();

    EditorPlaySessionSubsystem session;
    PlaySessionData&           data = EditorPlaySessionSubsystemTestAccess::editData( session );
    SW_REQUIRE_TRUE( EditorPlaySessionSubsystemTestAccess::captureSnapshot( session ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, data._snapshot._listStartObjectID.size() );
    data._snapshot._listSnapshot.clear(); // 바이트를 잃어도 시작 집합은 남는다
    GameObject* const pSpawned = pObjects->createGameObject( hashed_string( "Spawned" ) );
    SW_REQUIRE_NOT_NULL( pSpawned );
    const uint64 spawnedID = pSpawned->getObjectID();
    EditorPlaySessionSubsystemTestAccess::restoreSnapshot( session );
    pObjects->processDeferredDestruction( ObjectDestructionTestAccess::getKey() );

    SW_EXPECT_NOT_NULL( pObjects->findGameObjectByID( crateID ) );
    SW_EXPECT_NULL( pObjects->findGameObjectByID( spawnedID ) );
}

/** @brief [EditorPlaySessionRestoreTest] 모듈 리로드가 멈춘 씬 로드는 같은 약속으로 다시 떠서 끝난다 — 취소하면 이동 하나가 실패로 사라지고, 새 인스턴스는 그 요청을 다시 받는다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, SuspendedTravelFinishesAfterReload )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy oneCall{ true }; // 전환을 시간으로 나누지 않는다
    SceneSubsystem                           sceneManager;
    SubsystemCollection                      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope scopedEditor( scope );
    SW_REQUIRE_NOT_NULL( EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager ) );
    SW_REQUIRE_TRUE( sceneManager.saveActiveSceneCopy( domain.makeDiskPath( "next.scene.xml" ) ) );
    const string            nextID = test::ScopedScratchDomain::makeID( "next.scene.xml" ).str();
    TaskFuture<SceneHandle> travel = sceneManager.loadSceneAsync( nextID, SceneLoadType::Travel );
    SW_REQUIRE_TRUE( travel.isValid() );

    sceneManager.suspendPendingLoad();
    SW_EXPECT_TRUE( sceneManager.isTransitioning() );
    SW_EXPECT_FALSE( travel.isReady() );
    vector<string> listReplayed;
    sceneManager.replayPendingLoadRequests( SW_DELEGATE_LAMBDA( SceneLoadRequestedHandler, [&listReplayed]( const string& path, SceneLoadType, const TaskFuture<SceneHandle>& )
    { listReplayed.push_back( path ); } ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listReplayed.size() );
    SW_EXPECT_TRUE( listReplayed[0] == nextID );

    sceneManager.updateTransitions(); // 다시 띄운다
    sceneManager.waitForPendingLoad();
    sceneManager.updateTransitions(); // 받는다
    SW_REQUIRE_TRUE( travel.isReady() );
    SW_EXPECT_TRUE( travel.get().isValid() );
    SW_EXPECT_TRUE( sceneManager.resolveScene( travel.get() ) == sceneManager.getActiveScene() );
}

/**
 * @brief [EditorPlaySessionRestoreTest] 씬을 여는 동안(읽은 뒤 활성이 되기 전) 바깥이 쓴 씬 파일은 "밖에서 바뀜" 으로 남고, 맡긴 기준을 받은 다음 에디터 인스턴스도 같은 답을 낸다
 * @details 결함: 활성이 된 뒤에 디스크를 재어 그 사이의 바깥 쓰기가 기준에 들었고, 다음 저장이 알리지 않고 덮었다.
 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, AnOutsideWriteWhileOpeningASceneIsSeen )
{
    const test::ScopedScratchDomain          domain;
    const test::ScopedDeterministicRunPolicy oneCall{ true }; // 전환을 시간으로 나누지 않는다
    test::FakeModuleStateTable               store;
    SceneSubsystem                           sceneManager;
    SubsystemCollection                      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed<IModuleStateTable>( &store ) );
    const ScopedEditorScope scopedEditor( scope );
    SW_REQUIRE_NOT_NULL( EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager ) );
    const AbsolutePath path = domain.makeDiskPath( "next.scene.xml" );
    SW_REQUIRE_TRUE( sceneManager.saveActiveSceneCopy( path ) );

    EditorSelectionSubsystem    selection;
    EditorSceneSessionSubsystem sceneSession{ selection, EditorPlaySessionRestoreTestInternal::kUndoLimit };
    SW_REQUIRE_TRUE( sceneSession.initializeSubsystem() == SubsystemInitResult::Succeeded );
    const TaskFuture<SceneHandle> opened = sceneManager.loadSceneAsync( test::ScopedScratchDomain::makeID( "next.scene.xml" ).str(), SceneLoadType::Tool );
    SW_REQUIRE_TRUE( opened.isValid() );
    sceneManager.waitForPendingLoad();
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "<Scene note=\"outside\"/>" ).has_value() );
    sceneManager.updateTransitions();
    SW_REQUIRE_TRUE( opened.isReady() );
    sceneSession.setObservedSceneGeneration( sceneManager.getSceneGeneration() );
    sceneSession.acceptOpenedScene();
    SW_EXPECT_TRUE( sceneSession.getSceneDocument().getWriter().isChangedOnDisk( path ) );
    sceneSession.storeEditSession();

    EditorSelectionSubsystem    nextSelection;
    EditorSceneSessionSubsystem nextSession{ nextSelection, EditorPlaySessionRestoreTestInternal::kUndoLimit };
    SW_REQUIRE_TRUE( nextSession.restoreEditSession() );
    SW_EXPECT_TRUE( nextSession.getSceneDocument().getWriter().isChangedOnDisk( path ) );
}

/** @brief [EditorPlaySessionRestoreTest] 플레이 중인 씬은 원본 파일에 쓰이지 않는다(사본은 쓴다) — 쓰면 플레이 상태가 레벨 파일을 덮는다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, PlayingSceneIsNotWrittenToItsSource )
{
    const test::ScopedScratchDomain domain;
    SceneSubsystem                  sceneManager;
    SW_REQUIRE_NOT_NULL( EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager ) );
    SW_REQUIRE_TRUE( sceneManager.saveActiveSceneAs( domain.makeDiskPath( "edit.scene.xml" ) ) );

    sceneManager.setScenePlaying( true );
    SW_EXPECT_LOG( "SceneSubsystem.SceneSaveWhilePlaying" );
    SW_EXPECT_FALSE( sceneManager.saveActiveScene() );
    SW_EXPECT_TRUE( sceneManager.saveActiveSceneCopy( domain.makeDiskPath( "copy.scene.xml" ) ) );
    sceneManager.setScenePlaying( false );
    SW_EXPECT_TRUE( sceneManager.saveActiveScene() );
}

/** @brief [EditorPlaySessionRestoreTest] 플레이 중 레벨 이동은 맡긴 편집 씬의 미저장을 지우지 않고, 편집 중 씬 바꾸기는 지운다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, TravelDuringPlayKeepsTheEditSceneDirty )
{
    EditorSelectionSubsystem    selection;
    EditorSceneSessionSubsystem sceneSession{ selection, EditorPlaySessionRestoreTestInternal::kUndoLimit };
    CommandStack&               stack = sceneSession.getSceneDocument().getStack();
    sceneSession.markSceneUnsaved();
    stack.suspendHistory(); // Play 시작
    SW_EXPECT_TRUE( sceneSession.applySceneGeneration( 1 ) );
    SW_EXPECT_TRUE( sceneSession.isSceneUnsaved() );
    stack.resumeHistory(); // Stop
    SW_EXPECT_TRUE( sceneSession.isSceneUnsaved() );
    SW_EXPECT_TRUE( sceneSession.applySceneGeneration( 2 ) );
    SW_EXPECT_FALSE( sceneSession.isSceneUnsaved() );
}

/** @brief [EditorPlaySessionRestoreTest] 되돌린 뒤 여러 선택이 id 로 이어진다 — 예전에는 주 선택 하나를 이름으로 다시 골라 나머지를 잃고, 이름이 같은 다른 오브젝트를 골랐다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, MultiSelectionSurvivesRestore )
{
    SubsystemCollection scope;
    SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope scopedEditor( scope );
    GameObject* const       pFirst = EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager );
    SW_REQUIRE_NOT_NULL( pFirst );
    GameObjectManager* const pObjects = sceneManager.findActiveObjectManager();
    GameObject* const        pSecond  = pObjects->createGameObject( hashed_string( "Barrel" ) );
    GameObject* const        pSpawned = pObjects->createGameObject( hashed_string( "Spawned" ) );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_REQUIRE_NOT_NULL( pSpawned );
    EditorSelectionSubsystem selection;
    selection.selectObjects( { pFirst, pSecond, pSpawned }, SelectionMode::Replace );

    pObjects->destroyGameObject( pSpawned ); // 플레이가 만든 것은 Stop 이 없앤다
    selection.refreshAfterRestore();

    vector<GameObject*> listSelected;
    selection.getSelectedObjects( listSelected );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listSelected.size() );
    SW_EXPECT_TRUE( listSelected[0] == pFirst );
    SW_EXPECT_TRUE( listSelected[1] == pSecond );
}

/** @brief [EditorPlaySessionRestoreTest] 명령 켜짐 검사의 "살아 있는 선택이 있나"(`hasLiveSelectedObject`)는 파괴된 오브젝트의 핸들을 세지 않는다 — 세면 지운 오브젝트에 복제 · 삭제 메뉴가 켜진다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, LiveSelectionIgnoresDestroyedObjects )
{
    SubsystemCollection scope;
    SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope scopedEditor( scope );
    GameObject* const       pCrate = EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager );
    SW_REQUIRE_NOT_NULL( pCrate );
    GameObjectManager* const pObjects = sceneManager.findActiveObjectManager();
    EditorSelectionSubsystem selection;
    SW_EXPECT_FALSE( selection.hasLiveSelectedObject() );
    selection.selectObjects( { pCrate }, SelectionMode::Replace );
    SW_EXPECT_TRUE( selection.hasLiveSelectedObject() );

    pObjects->destroyGameObject( pCrate );
    pObjects->processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    vector<GameObject*> listSelected;
    selection.getSelectedObjects( listSelected );
    SW_EXPECT_TRUE( listSelected.empty() );
    SW_EXPECT_FALSE( selection.hasLiveSelectedObject() );
}

/** @brief [EditorPlaySessionRestoreTest] 놓인 프리팹 인스턴스와 중첩 부품이 나온 판은 Stop 뒤에도 남는다 — 잃으면 밖에서 바뀐 프리팹을 옛 인스턴스가 덮는지 가려낼 수 없다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, PrefabVersionSurvivesRestore )
{
    SubsystemCollection scope;
    SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope scopedEditor( scope );
    GameObject* const       pCrate = EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager );
    SW_REQUIRE_NOT_NULL( pCrate );
    const uint64                     crateID  = pCrate->getObjectID();
    Scene* const                     pScene   = sceneManager.getActiveScene();
    GameObjectManager* const         pObjects = sceneManager.findActiveObjectManager();
    PrefabInstanceRegistrySubsystem& prefabs  = pObjects->getSubsystem<PrefabInstanceRegistrySubsystem>();
    GameObject* const                pLid     = pObjects->createGameObject( hashed_string( "Lid" ) );
    SW_REQUIRE_NOT_NULL( pLid );
    const uint64 lidID = pLid->getObjectID();
    pScene->setGameObjectPrefabPath( crateID, "scratch/crate.prefab.xml", 77 );
    prefabs.registerNestedPart( lidID, crateID, "scratch/lid.prefab.xml", "Lid", 88 );

    EditorPlaySessionSubsystem session;
    SW_REQUIRE_TRUE( EditorPlaySessionSubsystemTestAccess::captureSnapshot( session ) );
    pScene->setGameObjectPrefabPath( crateID, "", 0 );
    prefabs.registerNestedPart( lidID, crateID, "scratch/lid.prefab.xml", "Lid", 0 );
    EditorPlaySessionSubsystemTestAccess::restoreSnapshot( session );

    const Scene::PlacedPrefab* const pPlaced = pScene->findGameObjectPrefab( crateID );
    const PrefabNestedPart* const    pPart   = prefabs.findNestedPart( lidID );
    SW_REQUIRE_NOT_NULL( pPlaced );
    SW_REQUIRE_NOT_NULL( pPart );
    SW_EXPECT_EQUAL( uint64{ 77 }, pPlaced->_sourceHash );
    SW_EXPECT_EQUAL( uint64{ 88 }, pPart->_sourceHash );
}

/**
 * @brief [EditorPlaySessionRestoreTest] Play 는 씬이 쓸 에셋을 다 읽은 프레임에 시작하고, 기다리는 동안은 정지 상태이며, 정지에서 누른 Step 의 수는 시작한 뒤에 남는다.
 *        없으면 Play 를 누른 프레임이 애니메이션 그래프를 하나씩 동기로 읽었다. Step 을 잃으면 한 프레임만 보려던 플레이가 계속 돈다
 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, PlayStartsAfterTheSceneAssetsAreRead )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false }; // 결정적 실행은 기다리지 않는다
    const test::ScopedScratchDomain          domain;
    const string                             partID = test::ScopedScratchDomain::makeID( "session_part.prefab.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "session_part.prefab.xml" ), PreloadRefTestComponent::kPlainPrefabXML ).has_value() );
    SubsystemCollection scope;
    SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope scopedEditor( scope );
    SW_REQUIRE_NOT_NULL( EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager ) );
    SW_REQUIRE_TRUE( PreloadRefTestComponent::addObject( *sceneManager.findActiveObjectManager(), partID ) );

    EditorPlaySessionSubsystem session;
    PlaySessionData&           data = EditorPlaySessionSubsystemTestAccess::editData( session );
    EditorPlaySessionSubsystemTestAccess::applyState( session, PlaySessionState::Playing );
    SW_EXPECT_TRUE( data._bStartQueued == SW_TRUE );
    SW_EXPECT_TRUE( data._state == PlaySessionState::Stopped );
    SW_EXPECT_FALSE( sceneManager.isWorldPlaying() );

    data._pendingStepCount              = 3; // `stepFrames` 가 미룬 시작 뒤에 적는 값
    AssetStreamingQueueSubsystem& queue = engine::EngineScopeUtil::getSubsystem<AssetStreamingQueueSubsystem>();
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
    {
        queue.update();
        EditorPlaySessionSubsystemTestAccess::advanceQueuedStart( session );
        return data._bStartQueued == SW_FALSE;
    } ) );
    SW_EXPECT_TRUE( data._state == PlaySessionState::Playing );
    SW_EXPECT_TRUE( sceneManager.isWorldPlaying() );
    SW_EXPECT_EQUAL( uint32{ 3 }, data._pendingStepCount );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<PrefabCache>().isCached( partID ) );
}

/** @brief [EditorPlaySessionRestoreTest] 읽는 동안 누른 Stop 은 미룬 시작을 거둔다 — 남으면 다 읽은 프레임에 사용자가 멈춘 플레이가 저절로 시작한다 */
SW_TEST_CASE( EditorPlaySessionRestoreTest, StopCancelsAStartThatIsStillReading )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    const test::ScopedScratchDomain          domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "session_stop.prefab.xml" ), PreloadRefTestComponent::kPlainPrefabXML ).has_value() );
    SubsystemCollection scope;
    SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope scopedEditor( scope );
    SW_REQUIRE_NOT_NULL( EditorPlaySessionRestoreTestInternal::openEditScene( sceneManager ) );
    SW_REQUIRE_TRUE( PreloadRefTestComponent::addObject( *sceneManager.findActiveObjectManager(), test::ScopedScratchDomain::makeID( "session_stop.prefab.xml" ).str() ) );

    EditorPlaySessionSubsystem session;
    PlaySessionData&           data = EditorPlaySessionSubsystemTestAccess::editData( session );
    EditorPlaySessionSubsystemTestAccess::applyState( session, PlaySessionState::Playing );
    SW_REQUIRE_TRUE( data._bStartQueued == SW_TRUE );
    data._pendingStepCount = 3;
    EditorPlaySessionSubsystemTestAccess::applyState( session, PlaySessionState::Stopped );
    SW_EXPECT_TRUE( data._bStartQueued == SW_FALSE );
    SW_EXPECT_EQUAL( uint32{ 0 }, data._pendingStepCount );
    engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().waitLoadTasks( "EditorPlaySessionRestoreTest" ); // 거둔 읽기도 워커에서는 끝까지 간다 — 임시 도메인보다 먼저 끝낸다
    EditorPlaySessionSubsystemTestAccess::advanceQueuedStart( session );
    SW_EXPECT_TRUE( data._state == PlaySessionState::Stopped );
    SW_EXPECT_FALSE( sceneManager.isWorldPlaying() );
}

SW_TEST_FILE_END()

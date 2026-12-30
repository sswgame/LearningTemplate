// PrefabEditorViewModelTest: 프리팹 창의 상태: 문서 루트를 다시 스폰해야 하는지, 중첩 요청의 거절과 실패, 씬이 없을 때의 명령, 루트를 잃은 단계의 저장하고 나가기(스폰 · 저장은 시나리오 preview_reopen 이 본다, nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Scene/EditorPrefabIsolation.h"
#include "Editor/Base/Workspace/Asset/EditorAssetType.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Panels/Asset/Prefab/Model/PrefabEditorViewModel.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestPrefabEditorViewModel )

using namespace sw;
using namespace sw::editor;

/** @brief [PrefabEditorViewModelTest] 스폰한 적 없는 문서는 다시 스폰해야 하고, 씬이 없으면 스폰하지 못해 그 요청이 남는다 */
SW_TEST_CASE( PrefabEditorViewModelTest, RebuildWaitsForAScene )
{
    EditorSelectionSubsystem selection;
    PrefabEditorViewModel    model;
    SW_EXPECT_FALSE( PrefabEditorViewModel::getDocumentType().isUnknown() );
    SW_EXPECT_TRUE( model.needsRebuild() );
    SW_EXPECT_FALSE( model.rebuildRoot( nullptr, selection, "game/a/a.prefab.xml" ) );
    SW_EXPECT_TRUE( model.needsRebuild() );
    SW_EXPECT_FALSE( model.isIsolating() );
    SW_EXPECT_TRUE( model.getPrefabPath().empty() );
    model.resetForNewScene();
    SW_EXPECT_FALSE( model.isIsolating() );
}

/** @brief [PrefabEditorViewModelTest] 중첩 요청은 거절하면 까닭을 남기고 버리며, 격리 중이 아니면 들어가지 못했다고 적는다 — 요청이 없으면 상태가 그대로다 */
SW_TEST_CASE( PrefabEditorViewModelTest, NestedRequestIsRefusedOrFails )
{
    EditorSelectionSubsystem selection;
    PrefabEditorViewModel    model;
    model.rejectPendingNested();
    model.enterPendingNested( nullptr, selection );
    SW_EXPECT_TRUE( model.getStatus().empty() );

    model.requestNested( "game/a/part.prefab.xml" );
    model.rejectPendingNested();
    const string refused = model.getStatus();
    SW_EXPECT_FALSE( refused.empty() );
    model.enterPendingNested( nullptr, selection ); // 거절한 요청은 남지 않았다
    SW_EXPECT_EQUAL( refused, model.getStatus() );

    model.requestNested( "game/a/part.prefab.xml" );
    model.enterPendingNested( nullptr, selection );
    SW_EXPECT_FALSE( model.getStatus() == refused );
}

/** @brief [PrefabEditorViewModelTest] 씬이 없으면 나가기 · 고르기는 아무것도 하지 않고, 저장은 실패를 적으며, 모은 값은 비어 있다 */
SW_TEST_CASE( PrefabEditorViewModelTest, WithoutASceneNothingIsGathered )
{
    EditorSelectionSubsystem selection;
    PrefabEditorViewModel    model;
    AssetWriter              writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_TRUE( model.exitPrefabLevel( writer, nullptr, selection, false ) == PrefabExitResult::Failed );
    model.selectObject( nullptr, selection, 1 );
    SW_EXPECT_FALSE( model.savePrefabLevel( writer, nullptr ) );
    SW_EXPECT_FALSE( model.getStatus().empty() );

    PrefabEditorViewState state;
    state._listChildRow.emplace_back();
    state._prefabPath = "old";
    model.gather( nullptr, selection, state );
    SW_EXPECT_TRUE( state._listChildRow.empty() );
    SW_EXPECT_TRUE( state._prefabPath.empty() );
    SW_EXPECT_TRUE( state._bIsolating == SW_FALSE );
    SW_EXPECT_TRUE( state._bNested == SW_FALSE );
    SW_EXPECT_EQUAL( model.getStatus(), state._status );
}

/**
 * @brief [PrefabEditorViewModelTest] 단계 루트를 잃으면 저장하고 나가기가 진다 — 단계는 그대로이고 상태 줄에 까닭이 남는다
 * @details 나가면 편집한 프리팹 내용이 저장 없이 사라진다(`PrefabEditorViewModel::exitPrefabLevel`).
 */
SW_TEST_CASE( PrefabEditorViewModelTest, ExitWithALostRootFails )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "stage.prefab.xml" ),
                                          "<Prefab formatVersion=\"0\" name=\"Stage\"><GameObject _schemaVersion=\"0\" _name=\"Stage\" _bActive=\"true\"><_listComponent>"
                                          "</_listComponent></GameObject></Prefab>" )
                         .has_value() );
    const string prefabPath = test::ScopedScratchDomain::makeID( "stage.prefab.xml" ).str();
    // 프리팹 창처럼 미리보기 씬에 띄운다 — 등록하지 않은 지역 씬이면 스폰한 루트의 프리팹 경로를 기록할 씬을 찾지 못한다(`EditorSceneUtil::setPlacedPrefabPath`)
    SceneSubsystem* const pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    Scene* const pScene = pSceneManager->createPreviewScene( "PrefabStage" );
    SW_REQUIRE_NOT_NULL( pScene );
    {
        EditorSelectionSubsystem selection;
        PrefabEditorViewModel    model;
        SW_REQUIRE_TRUE( model.rebuildRoot( pScene, selection, prefabPath ) );
        SW_REQUIRE_TRUE( model.isIsolating() );
        GameObject* const pRoot = pScene->getObjectManager()->findGameObjectByName( hashed_string( "Stage" ) );
        SW_REQUIRE_NOT_NULL( pRoot );

        pScene->getObjectManager()->destroyGameObject( pRoot );
        AssetWriter writer{ AssetWriteBaseline::Captured };
        SW_EXPECT_LOG( "PrefabEditorPanel.PrefabWindowCouldNot" );
        SW_EXPECT_TRUE( model.exitPrefabLevel( writer, pScene, selection, true ) == PrefabExitResult::Failed );
        SW_EXPECT_TRUE( model.isIsolating() );
        SW_EXPECT_TRUE( model.getPrefabPath() == prefabPath );
        SW_EXPECT_FALSE( model.getStatus().empty() );
    }
    SW_EXPECT_TRUE( pSceneManager->destroyPreviewScene( pScene ) );
}

/** @brief [PrefabEditorViewModelTest] 자식 줄은 단계 루트 · 구조 세대 · 선택이 그대로면 다시 펴지 않고, 이름 · 선택이 바뀌면 다시 편다 */
SW_TEST_CASE( PrefabEditorViewModelTest, RowsRebuildOnlyWhenStructureOrSelectionChanges )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "rows.prefab.xml" ),
                                          "<Prefab formatVersion=\"0\" name=\"Rows\"><GameObject _schemaVersion=\"0\" _name=\"Rows\" _bActive=\"true\"><_listComponent>"
                                          "</_listComponent></GameObject></Prefab>" )
                         .has_value() );
    const string prefabPath = test::ScopedScratchDomain::makeID( "rows.prefab.xml" ).str();
    SceneSubsystem* const pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    Scene* const pScene = pSceneManager->createPreviewScene( "PrefabRows" );
    SW_REQUIRE_NOT_NULL( pScene );
    {
        EditorSelectionSubsystem selection;
        PrefabEditorViewModel    model;
        SW_REQUIRE_TRUE( model.rebuildRoot( pScene, selection, prefabPath ) );
        PrefabEditorViewState state;
        model.gather( pScene, selection, state );
        SW_REQUIRE_EQUAL( state._listChildRow.size(), size_t{ 1 } );
        SW_EXPECT_TRUE( state._listChildRow[0]._bSelected == SW_TRUE );

        state._listChildRow[0]._name = "Stale"; // 다시 펴지 않았으면 이 값이 남는다
        model.gather( pScene, selection, state );
        SW_EXPECT_TRUE( state._listChildRow[0]._name == "Stale" );

        GameObject* const pRoot = pScene->getObjectManager()->findGameObjectByID( state._listChildRow[0]._objectID );
        SW_REQUIRE_NOT_NULL( pRoot );
        pRoot->setName( hashed_string( "Renamed" ) );
        model.gather( pScene, selection, state );
        SW_EXPECT_TRUE( state._listChildRow[0]._name == "Renamed" );

        selection.clearObjectSelection();
        model.gather( pScene, selection, state );
        SW_EXPECT_TRUE( state._listChildRow[0]._bSelected == SW_FALSE );
    }
    SW_EXPECT_TRUE( pSceneManager->destroyPreviewScene( pScene ) );
}

/** @brief [PrefabEditorViewModelTest] 격리 중인 프리팹 파일을 옮기면 그 단계의 저장 자리가 새 자리다 — 옛 자리면 저장이 옛 파일을 되살린다 */
SW_TEST_CASE( PrefabEditorViewModelTest, IsolationFollowsAMovedPrefab )
{
    sw::GameObjectManager manager;
    sw::GameObject* const pRoot = manager.createGameObject( sw::hashed_string( "Root" ) );
    SW_REQUIRE_NOT_NULL( pRoot );
    sw::editor::EditorPrefabIsolation isolation;
    isolation.push( manager, "game/a/inner.prefab.xml", *pRoot, true );
    isolation.remapPath( "game/a/other.prefab.xml", "game/b/other.prefab.xml" );
    SW_EXPECT_TRUE( isolation.getPrefabPath() == "game/a/inner.prefab.xml" );
    isolation.remapPath( "game/a/inner.prefab.xml", "game/b/inner.prefab.xml" );
    SW_EXPECT_TRUE( isolation.getPrefabPath() == "game/b/inner.prefab.xml" );
}

SW_TEST_FILE_END()

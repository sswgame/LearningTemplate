/**
 * @file TestEditorSceneSessionSubsystem.cpp
 * @brief 씬 세션이 UI 가 남긴 씬 파일 요청을 순서대로 한 번만 내는지, 에디터 인스턴스 사이에 맡긴 선택 · 미저장이 이어지는지 봅니다(nogpu).
 * @details 요청의 실행(열기 · 저장)은 게임 단계 `sceneSession` 이 한다 — 이 테스트는 요청 줄만 본다.
 */
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"

SW_TEST_FILE_BEGIN( TestEditorSceneSessionSubsystem )

/**
 * @brief [EditorSceneFileRequestTest] 열기 · 다른 이름 저장 요청은 요청한 순서대로 꺼내지고, 꺼낸 뒤에는 비어 있다(대화상자 결과가 씬을 바로 쓰지 않는다)
 */
SW_TEST_CASE( EditorSceneFileRequestTest, RequestsAreTakenInOrderOnce )
{
    sw::editor::EditorSelectionSubsystem    selection;
    sw::editor::EditorSceneSessionSubsystem sceneSession{
        selection, sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::vector<sw::editor::EditorSceneSessionSubsystem::SceneFileRequest> listRequest;

    SW_EXPECT_FALSE( sceneSession.takeSceneFileRequests( listRequest ) );
    SW_EXPECT_TRUE( listRequest.empty() );

    sceneSession.requestSaveSceneAs( "C:/Out/a.scene.xml" );
    sceneSession.requestLoadScene( "game/maps/hub/b.scene.xml" );

    SW_REQUIRE_TRUE( sceneSession.takeSceneFileRequests( listRequest ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRequest.size() );
    SW_EXPECT_TRUE( listRequest[0]._type == sw::editor::EditorSceneFileRequestType::SaveAs );
    SW_EXPECT_TRUE( listRequest[0]._path == "C:/Out/a.scene.xml" );
    SW_EXPECT_TRUE( listRequest[1]._type == sw::editor::EditorSceneFileRequestType::Open );
    SW_EXPECT_TRUE( listRequest[1]._path == "game/maps/hub/b.scene.xml" );

    SW_EXPECT_FALSE( sceneSession.takeSceneFileRequests( listRequest ) );
    SW_EXPECT_TRUE( listRequest.empty() );
}

/**
 * @brief [EditorSceneFileRequestTest] 미저장 확인 창의 선택은 고른 값을 든 요청으로 줄에 서고(창이 저장 · 버리기를 바로 하지 않는다), 앞의 열기 요청 뒤에 온다
 */
SW_TEST_CASE( EditorSceneFileRequestTest, UnsavedChoiceIsARequest )
{
    sw::editor::EditorSelectionSubsystem    selection;
    sw::editor::EditorSceneSessionSubsystem sceneSession{
        selection, sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::vector<sw::editor::EditorSceneSessionSubsystem::SceneFileRequest> listRequest;

    sceneSession.requestLoadScene( "game/maps/hub/b.scene.xml" );
    sceneSession.requestUnsavedSceneChoice( sw::editor::EditorUnsavedChoice::Discard );

    SW_REQUIRE_TRUE( sceneSession.takeSceneFileRequests( listRequest ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRequest.size() );
    SW_EXPECT_TRUE( listRequest[0]._choice == sw::editor::EditorUnsavedChoice::None );
    SW_EXPECT_TRUE( listRequest[1]._type == sw::editor::EditorSceneFileRequestType::UnsavedChoice );
    SW_EXPECT_TRUE( listRequest[1]._choice == sw::editor::EditorUnsavedChoice::Discard );
    SW_EXPECT_TRUE( listRequest[1]._path.empty() );
}

/** @brief [EditorSceneFileRequestTest] 새로 띄운 에디터로 되돌리면 미룬 동작 · 씬 파일 요청이 남지 않고, 편집 번호는 낮아지지 않는다 */
SW_TEST_CASE( EditorSceneFileRequestTest, ResetForgetsRequests )
{
    sw::editor::EditorSelectionSubsystem    selection;
    sw::editor::EditorSceneSessionSubsystem sceneSession{
        selection, sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sceneSession.requestLoadScene( "game/maps/hub/a.scene.xml" );
    sceneSession.setPendingSceneAction( sw::editor::EditorPendingSceneAction::New );
    sceneSession.markSceneUnsaved();
    const uint32 editSerial = sceneSession.getSceneEditSerial();

    sceneSession.resetToFreshEditor();

    SW_EXPECT_TRUE( sceneSession.getPendingSceneAction() == sw::editor::EditorPendingSceneAction::None );
    SW_EXPECT_FALSE( sceneSession.isSceneUnsaved() );
    SW_EXPECT_EQUAL( editSerial, sceneSession.getSceneEditSerial() );
    sw::vector<sw::editor::EditorSceneSessionSubsystem::SceneFileRequest> listRequest;
    SW_EXPECT_FALSE( sceneSession.takeSceneFileRequests( listRequest ) );
}

/**
 * @brief [EditorEditSessionTest] 앞 인스턴스가 맡긴 선택 · 미저장은 같은 씬이면 다음 인스턴스에 이어지고, 씬이 바뀌었으면 값만 버린다
 * @details 앞 인스턴스가 없으면 false, 있었으면 씬이 바뀌었어도 true 다 — 셸은 이 답으로 시작 씬을 열지 정한다(열면 미저장 편집을 버린다).
 */
SW_TEST_CASE( EditorEditSessionTest, TheNextInstanceContinuesTheSameScene )
{
    sw::test::FakeModuleStateTable store;
    sw::SceneSubsystem             sceneManager;
    sw::SubsystemCollection        scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed<sw::IModuleStateTable>( &store ) );
    const sw::editor::ScopedEditorScope scopedEditor( scope );
    SW_REQUIRE_NOT_NULL( sceneManager.createEmptyActiveScene( "Edit" ) );
    sw::GameObjectManager* const pObjects = sceneManager.findActiveObjectManager();
    SW_REQUIRE_NOT_NULL( pObjects );
    sw::GameObject* const pCrate  = pObjects->createGameObject( sw::hashed_string( "Crate" ) );
    sw::GameObject* const pBarrel = pObjects->createGameObject( sw::hashed_string( "Barrel" ) );
    SW_REQUIRE_NOT_NULL( pCrate );
    SW_REQUIRE_NOT_NULL( pBarrel );

    const sw::UndoBufferLimit               undoLimit{ 128u, 1ull << 20 };
    sw::editor::EditorSelectionSubsystem    selection;
    sw::editor::EditorSceneSessionSubsystem sceneSession{ selection, undoLimit };
    SW_EXPECT_FALSE( sceneSession.restoreEditSession() ); // 맡긴 것이 없다
    selection.selectObjects( { pBarrel, pCrate }, sw::SelectionMode::Replace );
    selection.selectAsset( "game/maps/hub/a.material", sw::SelectionMode::Replace );
    sceneSession.markSceneUnsaved();
    sceneSession.storeEditSession();

    sw::editor::EditorSelectionSubsystem    nextSelection;
    sw::editor::EditorSceneSessionSubsystem nextSession{ nextSelection, undoLimit };
    SW_REQUIRE_TRUE( nextSession.restoreEditSession() );
    SW_EXPECT_TRUE( nextSession.isSceneUnsaved() );
    SW_EXPECT_TRUE( nextSelection.getSelectedHandles() == selection.getSelectedHandles() );
    SW_EXPECT_TRUE( nextSelection.getSelectedAssets() == selection.getSelectedAssets() );
    SW_EXPECT_FALSE( nextSession.applySceneGeneration( sceneManager.getSceneGeneration() ) ); // 이미 본 씬이라 되돌리기 기록을 비우지 않는다

    nextSession.storeEditSession();
    SW_REQUIRE_NOT_NULL( sceneManager.createEmptyActiveScene( "Other" ) );
    sw::editor::EditorSelectionSubsystem    lastSelection;
    sw::editor::EditorSceneSessionSubsystem lastSession{ lastSelection, undoLimit };
    SW_EXPECT_TRUE( lastSession.restoreEditSession() );
    SW_EXPECT_FALSE( lastSession.isSceneUnsaved() );
    SW_EXPECT_TRUE( lastSelection.getSelectedHandles().empty() );
    SW_EXPECT_TRUE( lastSelection.getSelectedAssets().empty() );
}

SW_TEST_FILE_END()

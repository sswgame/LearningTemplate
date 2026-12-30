/**
 * @file TestEditorSceneFileRequest.cpp
 * @brief UI 가 남기는 씬 파일 요청(`EditorWorkspaceSubsystem::requestLoadScene` · `requestSaveSceneAs`)이 값으로 쌓이고, 게임 단계가 요청한 순서대로 한 번만 꺼내는지 봅니다.
 * @details 실행(열기 · 저장)은 게임 단계 `sceneSession` 이 한다 — 이 테스트는 씬 없이 요청 줄만 본다.
 */
#include "pch.h"

#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/EditorWorkspaceSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestEditorSceneFileRequest )

/**
 * @brief [EditorSceneFileRequestTest] 열기 · 다른 이름 저장 요청은 요청한 순서대로 꺼내지고, 꺼낸 뒤에는 비어 있다(대화상자 결과가 씬을 바로 쓰지 않는다)
 */
SW_TEST_CASE( EditorSceneFileRequestTest, RequestsAreTakenInOrderOnce )
{
    sw::editor::EditorSelectionSubsystem selection;
    sw::editor::EditorWorkspaceSubsystem workspace{
        selection, sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::vector<sw::editor::EditorWorkspaceSubsystem::SceneFileRequest> listRequest;

    SW_EXPECT_FALSE( workspace.takeSceneFileRequests( listRequest ) );
    SW_EXPECT_TRUE( listRequest.empty() );

    workspace.requestSaveSceneAs( "C:/Out/a.scene.xml" );
    workspace.requestLoadScene( "game/maps/hub/b.scene.xml" );

    SW_REQUIRE_TRUE( workspace.takeSceneFileRequests( listRequest ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRequest.size() );
    SW_EXPECT_TRUE( listRequest[0]._type == sw::editor::EditorSceneFileRequestType::SaveAs );
    SW_EXPECT_TRUE( listRequest[0]._path == "C:/Out/a.scene.xml" );
    SW_EXPECT_TRUE( listRequest[1]._type == sw::editor::EditorSceneFileRequestType::Open );
    SW_EXPECT_TRUE( listRequest[1]._path == "game/maps/hub/b.scene.xml" );

    SW_EXPECT_FALSE( workspace.takeSceneFileRequests( listRequest ) );
    SW_EXPECT_TRUE( listRequest.empty() );
}

/**
 * @brief [EditorSceneFileRequestTest] 미저장 확인 창의 선택은 고른 값을 든 요청으로 줄에 서고(창이 저장 · 버리기를 바로 하지 않는다), 앞의 열기 요청 뒤에 온다
 */
SW_TEST_CASE( EditorSceneFileRequestTest, UnsavedChoiceIsARequest )
{
    sw::editor::EditorSelectionSubsystem selection;
    sw::editor::EditorWorkspaceSubsystem workspace{
        selection, sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::vector<sw::editor::EditorWorkspaceSubsystem::SceneFileRequest> listRequest;

    workspace.requestLoadScene( "game/maps/hub/b.scene.xml" );
    workspace.requestUnsavedSceneChoice( sw::editor::EditorUnsavedChoice::Discard );

    SW_REQUIRE_TRUE( workspace.takeSceneFileRequests( listRequest ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRequest.size() );
    SW_EXPECT_TRUE( listRequest[0]._choice == sw::editor::EditorUnsavedChoice::None );
    SW_EXPECT_TRUE( listRequest[1]._type == sw::editor::EditorSceneFileRequestType::UnsavedChoice );
    SW_EXPECT_TRUE( listRequest[1]._choice == sw::editor::EditorUnsavedChoice::Discard );
    SW_EXPECT_TRUE( listRequest[1]._path.empty() );
}

/**
 * @brief [EditorPanelOpenRequestTest] 한 프레임에 온 패널 열기 요청은 모두 요청한 순서대로 꺼내진다. 결함이면 한 칸이라 앞 요청이 말없이 사라졌다
 */
SW_TEST_CASE( EditorPanelOpenRequestTest, SameFrameRequestsAreAllKeptInOrder )
{
    sw::editor::EditorSelectionSubsystem selection;
    sw::editor::EditorWorkspaceSubsystem workspace{
        selection, sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    workspace.requestOpenPanelByID( "material" );
    workspace.requestFloatPanelByID( "outputlog" );

    sw::vector<sw::editor::EditorPanelOpenRequest> listRequest;
    SW_REQUIRE_TRUE( workspace.takeOpenPanelRequests( listRequest ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRequest.size() );
    SW_EXPECT_TRUE( listRequest[0]._panelID == "material" );
    SW_EXPECT_FALSE( listRequest[0]._bFloat );
    SW_EXPECT_TRUE( listRequest[1]._panelID == "outputlog" );
    SW_EXPECT_TRUE( listRequest[1]._bFloat );
    SW_EXPECT_FALSE( workspace.takeOpenPanelRequests( listRequest ) );
}

/**
 * @brief [EditorPanelOpenRequestTest] 문서 경로 요청은 경로만 든다 — 패널 id · 종류가 비어 있어 셸이 받는 창을 고른다
 */
SW_TEST_CASE( EditorPanelOpenRequestTest, DocumentRequestCarriesOnlyThePath )
{
    sw::editor::EditorSelectionSubsystem selection;
    sw::editor::EditorWorkspaceSubsystem workspace{
        selection, sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    workspace.requestOpenPanelForDocument( "game/definitions/hub/a.leaderboards.xml" );

    sw::vector<sw::editor::EditorPanelOpenRequest> listRequest;
    SW_REQUIRE_TRUE( workspace.takeOpenPanelRequests( listRequest ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRequest.size() );
    SW_EXPECT_TRUE( listRequest[0]._documentPath == "game/definitions/hub/a.leaderboards.xml" );
    SW_EXPECT_TRUE( listRequest[0]._panelID.empty() );
    SW_EXPECT_TRUE( listRequest[0]._documentType.isUnknown() );
    SW_EXPECT_FALSE( listRequest[0]._bFloat );
}

/**
 * @brief [EditorWorkspaceResetTest] 새로 띄운 에디터로 되돌리면 앞 단계의 기즈모 · 잠금 · 북마크 · 열기 요청 · 씬 파일 요청이 남지 않고, 편집 번호는 낮아지지 않는다
 */
SW_TEST_CASE( EditorWorkspaceResetTest, ForgetsViewStateAndRequests )
{
    sw::editor::EditorSelectionSubsystem selection;
    sw::editor::EditorWorkspaceSubsystem workspace{
        selection, sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    const sw::editor::GizmoOperation freshGizmoOperation = workspace.getGizmoOperation();
    const bool                       bFreshLocalSpace    = workspace.isGizmoLocalSpace();
    workspace.setGizmoOperation( freshGizmoOperation == sw::editor::GizmoOperation::Scale ? sw::editor::GizmoOperation::Rotate : sw::editor::GizmoOperation::Scale );
    sw::editor::EditorWorkspaceSubsystemTestAccess::setGizmoLocalSpace( workspace, bFreshLocalSpace == false );
    workspace.setObjectLocked( 7, true );
    sw::editor::CameraBookmark bookmark;
    bookmark._bValid = true;
    workspace.setCameraBookmark( 0, bookmark );
    workspace.setFocusedAssetPath( "game/definitions/hub/a.xml" );
    workspace.requestOpenPanelByID( "material" );
    workspace.requestLoadScene( "game/maps/hub/a.scene.xml" );
    workspace.setPendingSceneAction( sw::editor::EditorPendingSceneAction::New );
    const uint32 editSerial = workspace.getSceneEditSerial();

    workspace.resetToFreshEditor();

    SW_EXPECT_EQUAL( freshGizmoOperation, workspace.getGizmoOperation() );
    SW_EXPECT_TRUE( workspace.isGizmoLocalSpace() == bFreshLocalSpace );
    SW_EXPECT_FALSE( workspace.isObjectLocked( 7 ) );
    SW_EXPECT_TRUE( workspace.getCameraBookmark( 0 ) == nullptr );
    SW_EXPECT_TRUE( workspace.getFocusedAssetPath().empty() );
    SW_EXPECT_TRUE( workspace.getPendingSceneAction() == sw::editor::EditorPendingSceneAction::None );
    SW_EXPECT_EQUAL( editSerial, workspace.getSceneEditSerial() );
    sw::vector<sw::editor::EditorPanelOpenRequest> listOpenRequest;
    SW_EXPECT_FALSE( workspace.takeOpenPanelRequests( listOpenRequest ) );
    sw::vector<sw::editor::EditorWorkspaceSubsystem::SceneFileRequest> listRequest;
    SW_EXPECT_FALSE( workspace.takeSceneFileRequests( listRequest ) );
}

SW_TEST_FILE_END()

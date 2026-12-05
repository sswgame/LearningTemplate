// 기즈모 명령 순서(`EditorGizmoDragTracker`) — 잡기 → 끌기 → 놓기, 끄는 중 대상이 바뀌면 앞 드래그를 닫고 새 대상을 잡는다, 잡기 없는 끌기 · 끌기 없는 잡기.
// 기록(`EditorGizmoViewModel`)은 그룹 드래그 하나가 되돌리기 하나인지 본다.
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

namespace
{
    using sw::editor::EditorGizmoCommand;
    using sw::editor::EditorDragCommandKind;

    sw::editor::EditorGizmoTarget makeTarget( uint64 objectID )
    {
        return sw::editor::EditorGizmoTarget{ sw::GameObjectHandle::make( objectID, 0 ), sw::float4x4{} };
    }

    bool isKind( const sw::vector<EditorGizmoCommand>& listCommand, size_t index, EditorDragCommandKind kind )
    {
        return index < listCommand.size() && listCommand[index]._kind == kind;
    }
} // namespace

SW_TEST_CASE( EditorGizmoDragTrackerTest, PressDragReleaseIsCaptureDragEnd )
{
    sw::editor::EditorGizmoDragTracker tracker;
    sw::vector<EditorGizmoCommand>     listCommand;
    const sw::float4x4                 moved{};
    tracker.stepSingle( makeTarget( 1 ), true, true, &moved, false, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listCommand.size() );
    SW_EXPECT_TRUE( isKind( listCommand, 0, EditorDragCommandKind::Capture ) );
    SW_EXPECT_TRUE( isKind( listCommand, 1, EditorDragCommandKind::Drag ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, listCommand[1]._listTarget.size() );
    SW_EXPECT_TRUE( tracker.isTracking() );

    listCommand.clear();
    tracker.stepSingle( makeTarget( 1 ), false, false, nullptr, false, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCommand.size() );
    SW_EXPECT_TRUE( isKind( listCommand, 0, EditorDragCommandKind::End ) );
    SW_EXPECT_FALSE( tracker.isTracking() );
}

SW_TEST_CASE( EditorGizmoDragTrackerTest, TargetChangeWhileDraggingEndsAndRecaptures )
{
    sw::editor::EditorGizmoDragTracker tracker;
    sw::vector<EditorGizmoCommand>     listCommand;
    tracker.stepSingle( makeTarget( 1 ), true, true, nullptr, false, listCommand );
    listCommand.clear();

    // 끄는 중에 대상이 2 로 바뀌었다 — 1 의 드래그를 닫고 2 를 잡아 이 끌기도 되돌리기에 남긴다.
    const sw::float4x4 moved{};
    tracker.stepSingle( makeTarget( 2 ), false, true, &moved, false, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listCommand.size() );
    SW_EXPECT_TRUE( isKind( listCommand, 0, EditorDragCommandKind::End ) );
    SW_EXPECT_TRUE( isKind( listCommand, 1, EditorDragCommandKind::Capture ) );
    SW_EXPECT_TRUE( listCommand[1]._listTarget[0]._object == sw::GameObjectHandle::make( 2, 0 ) );
    SW_EXPECT_TRUE( isKind( listCommand, 2, EditorDragCommandKind::Drag ) );
    SW_EXPECT_TRUE( tracker.getTrackedObject() == sw::GameObjectHandle::make( 2, 0 ) );
}

SW_TEST_CASE( EditorGizmoDragTrackerTest, PressWithoutGrabCloses )
{
    sw::editor::EditorGizmoDragTracker tracker;
    sw::vector<EditorGizmoCommand>     listCommand;
    // 기즈모 위를 눌렀지만 ImGuizmo 가 잡지 않았다 — 잡기를 같은 프레임에 닫는다(Model 은 끌기 없는 잡기를 기록하지 않는다).
    tracker.stepSingle( makeTarget( 1 ), true, false, nullptr, false, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listCommand.size() );
    SW_EXPECT_TRUE( isKind( listCommand, 0, EditorDragCommandKind::Capture ) );
    SW_EXPECT_TRUE( isKind( listCommand, 1, EditorDragCommandKind::End ) );

    // 잡기 없이 시작된 끌기는 끌기 · 놓기만 낸다.
    listCommand.clear();
    tracker.stepSingle( makeTarget( 1 ), false, true, nullptr, false, listCommand );
    tracker.stepSingle( makeTarget( 1 ), false, false, nullptr, false, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listCommand.size() );
    SW_EXPECT_TRUE( isKind( listCommand, 0, EditorDragCommandKind::Drag ) );
    SW_EXPECT_TRUE( isKind( listCommand, 1, EditorDragCommandKind::End ) );
}

SW_TEST_CASE( EditorGizmoDragTrackerTest, GroupToSingleClosesGroupDrag )
{
    sw::editor::EditorGizmoDragTracker tracker;
    sw::vector<EditorGizmoCommand>     listCommand;
    tracker.captureGroup( { makeTarget( 1 ), makeTarget( 2 ) }, listCommand );
    tracker.stepGroup( true, {}, listCommand );
    listCommand.clear();
    tracker.stepSingle( makeTarget( 1 ), false, false, nullptr, false, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCommand.size() );
    SW_EXPECT_TRUE( isKind( listCommand, 0, EditorDragCommandKind::End ) );
}

/**
 * @brief [EditorGizmoDragTrackerTest] 두 대상을 함께 끈 드래그 하나는 되돌리기 하나(안쪽 명령 둘)로 남는다. 결함이면 대상 수만큼 Ctrl+Z 를 눌러야 한다
 * @details 메인 스택을 더럽히지 않게 지역 스택을 범위에 건다. 오브젝트는 활성 씬에 만든다(메인 선택은 활성 씬에서 핸들을 찾는다).
 */
SW_TEST_CASE( EditorGizmoDragTrackerTest, GroupDragIsOneUndoStep )
{
    SW_REQUIRE_TRUE( sw::editor::isEditorShellActive() ); // 셸(헤드리스 에디터) 안에서 돈다
    sw::GameObjectManager* pManager = sw::editor::getActiveObjectManager();
    SW_REQUIRE_NOT_NULL( pManager );
    sw::editor::EditorWorkspaceSubsystem& workspace = sw::editor::getSubsystem<sw::editor::EditorWorkspaceSubsystem>();
    const bool                            bWasDirty = workspace.isSceneUnsaved();

    sw::GameObject* pFirst  = pManager->createGameObject( sw::hashed_string( "GizmoGroupFirst" ) );
    sw::GameObject* pSecond = pManager->createGameObject( sw::hashed_string( "GizmoGroupSecond" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    (void)pFirst->addComponent<sw::SceneComponent>();
    (void)pSecond->addComponent<sw::SceneComponent>();

    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &stack ) );
    {
        const sw::editor::ScopedEditorScope scopedEditor( scope );
        sw::editor::EditorSelectionSubsystem selection;
        sw::editor::EditorGizmoViewModel     gizmo;

        sw::float4x4 moved{};
        moved.setTranslation( sw::float3{ 1.0f, 2.0f, 3.0f } );
        EditorGizmoCommand capture{};
        capture._kind       = EditorDragCommandKind::Capture;
        capture._listTarget = { { pFirst->getHandle(), sw::float4x4{} }, { pSecond->getHandle(), sw::float4x4{} } };
        EditorGizmoCommand drag{};
        drag._kind       = EditorDragCommandKind::Drag;
        drag._listTarget = { { pFirst->getHandle(), moved }, { pSecond->getHandle(), moved } };
        EditorGizmoCommand end{};
        end._kind = EditorDragCommandKind::End;
        gizmo.apply( selection, { capture, drag, end } );

        SW_REQUIRE_EQUAL( size_t{ 1 }, stack.getCommandCount() );
        const sw::CommandStack::Command& group = stack.getCommand( 0 );
        SW_EXPECT_TRUE( group._label == "Gizmo Transform" );
        SW_REQUIRE_NOT_NULL( group._listChild.get() );
        SW_EXPECT_EQUAL( size_t{ 2 }, group._listChild->size() );
    }
    pManager->destroyGameObject( pFirst );
    pManager->destroyGameObject( pSecond );
    if ( bWasDirty == false )
        workspace.markSceneSaved();
}

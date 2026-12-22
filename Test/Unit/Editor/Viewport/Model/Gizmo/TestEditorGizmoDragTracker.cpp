// 기즈모 명령 순서(`EditorGizmoDragTracker`) — 잡기 → 끌기 → 놓기, 끄는 중 대상이 바뀌면 앞 드래그를 닫고 새 대상을 잡는다, 잡기 없는 끌기 · 끌기 없는 잡기.
// 기록(`EditorGizmoViewModel`)은 그룹 드래그 하나가 되돌리기 하나인지 본다.
#include "pch.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorGizmoDragTracker )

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
 * @details 헤드리스 셸에는 활성 씬이 없다. 미리보기 씬을 만들어 선택을 그 씬과 지역 스택에 묶는다(미리보기 창과 같은 범위). 기록은 메인 스택 · 메인 씬 dirty 로 새지 않는다.
 */
SW_TEST_CASE( EditorGizmoDragTrackerTest, GroupDragIsOneUndoStep )
{
    SW_REQUIRE_NOT_NULL( sw::editor::findEditorScope() ); // 헤드리스 에디터의 서비스 범위 안에서 돈다
    sw::SceneSubsystem* pSceneManager = sw::editor::findSubsystem<sw::SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    sw::Scene* pScene = pSceneManager->createPreviewScene( "GizmoGroupPreview" );
    SW_REQUIRE_NOT_NULL( pScene );
    sw::GameObjectManager& manager = *pScene->getObjectManager();

    sw::GameObject* pFirst  = manager.createGameObject( sw::hashed_string( "GizmoGroupFirst" ) );
    sw::GameObject* pSecond = manager.createGameObject( sw::hashed_string( "GizmoGroupSecond" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    (void)pFirst->addComponent<sw::SceneComponent>();
    (void)pSecond->addComponent<sw::SceneComponent>();

    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    {
        sw::editor::EditorSelectionSubsystem selection;
        selection.linkPreviewScope( *pScene, stack );
        sw::editor::EditorGizmoViewModel gizmo;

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
    SW_EXPECT_TRUE( pSceneManager->destroyPreviewScene( pScene ) );
}

/**
 * @brief [EditorGizmoDragTrackerTest] 선택 · 구조 · 트랜스폼이 그대로인 프레임은 대상을 다시 모으지 않고, 하나라도 바뀌면 다시 모은다
 * @details 지난 상태에 심은 표시 값이 남아 있으면 다시 모으지 않은 것이다.
 */
SW_TEST_CASE( EditorGizmoDragTrackerTest, GatherRebuildsTargetsOnlyAfterAChange )
{
    SW_REQUIRE_NOT_NULL( sw::editor::findEditorScope() );
    sw::SceneSubsystem* pSceneManager = sw::editor::findSubsystem<sw::SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    sw::Scene* pScene = pSceneManager->createPreviewScene( "GizmoGatherPreview" );
    SW_REQUIRE_NOT_NULL( pScene );
    sw::GameObjectManager& manager = *pScene->getObjectManager();

    sw::GameObject* pFirst  = manager.createGameObject( sw::hashed_string( "GizmoGatherFirst" ) );
    sw::GameObject* pSecond = manager.createGameObject( sw::hashed_string( "GizmoGatherSecond" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    sw::SceneComponent* pFirstScene = pFirst->addComponent<sw::SceneComponent>();
    SW_REQUIRE_NOT_NULL( pFirstScene );
    (void)pSecond->addComponent<sw::SceneComponent>();

    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    {
        sw::editor::EditorSelectionSubsystem selection;
        selection.linkPreviewScope( *pScene, stack );
        selection.selectObjects( { pFirst, pSecond } );
        manager.flushSceneTransforms();

        sw::editor::EditorGizmoViewState state;
        sw::editor::EditorGizmoViewModel::gather( selection, state );
        SW_REQUIRE_EQUAL( size_t{ 2 }, state._listTarget.size() );

        const sw::float3 kSentinel{ 100.0f, 0.0f, 0.0f };
        state._center = kSentinel;
        sw::editor::EditorGizmoViewModel::gather( selection, state );
        SW_EXPECT_EQUAL( 100.0f, state._center._x );

        pFirstScene->setLocalPosition( sw::float3{ 4.0f, 0.0f, 0.0f } );
        manager.flushSceneTransforms();
        sw::editor::EditorGizmoViewModel::gather( selection, state );
        SW_EXPECT_EQUAL( 2.0f, state._center._x );

        selection.selectObject( pSecond );
        sw::editor::EditorGizmoViewModel::gather( selection, state );
        SW_EXPECT_EQUAL( size_t{ 1 }, state._listTarget.size() );
    }
    SW_EXPECT_TRUE( pSceneManager->destroyPreviewScene( pScene ) );
}

SW_TEST_FILE_END()

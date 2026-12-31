#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportClientViewModel.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/IEditorPanelSubsystem.h"
#include "Editor/Base/Workspace/Layout/EditorPanelID.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/View/EditorCamera.h"
#include "Editor/Base/Workspace/View/EditorViewStateSubsystem.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorViewportCamera.h"
#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Physics/Scene/Collider2DSweep.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    namespace
    {
        struct EditorViewportClientViewModelInternal
        {
            /** @brief 씬 뷰 이미지를 그린 카메라(에디터 카메라)입니다. 활성 씬이 없으면 nullptr 입니다. */
            static CameraComponent* findSceneViewCamera() { return EditorCamera::ensure( editor::EditorSceneUtil::getActiveScene() ); }

            /** @brief 카메라의 보기 차원입니다. 직교이고 월드 Z 축이 시선과 나란하면(XY 평면을 정면으로 본다) `Flat2D` 입니다. */
            static ViewDimension computeDimension( bool bOrthographic, const float4x4& view )
            {
                if ( bOrthographic == false )
                    return ViewDimension::Scene3D;
                // 월드 Z 축이 뷰 공간에서 시선(뷰 Z)과 나란하면 XY 평면을 정면으로 보는 2D 뷰다.
                constexpr float32 kAlignedCosine = 0.999f;
                const float3      viewAxisZ      = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, view ).normalized();
                return MathUtil::abs( viewAxisZ._z ) >= kAlignedCosine ? ViewDimension::Flat2D : ViewDimension::Scene3D;
            }
        };
    } // namespace

    bool EditorViewportClientViewModel::gatherFrame( float32 aspect, Frame& outFrame )
    {
        CameraComponent* pCamera = EditorViewportClientViewModelInternal::findSceneViewCamera();
        if ( pCamera == nullptr )
            return false;
        outFrame._view            = pCamera->getViewMatrix();
        outFrame._projection      = pCamera->getProjectionMatrix( aspect );
        outFrame._viewProj        = pCamera->getViewProjectionMatrix( aspect );
        outFrame._cameraObjectID  = pCamera->getOwnerObjectID();
        outFrame._cameraDimension = EditorViewportClientViewModelInternal::computeDimension( pCamera->isOrthographic(), outFrame._view );
        return true;
    }

    void EditorViewportClientViewModel::applyCamera( EditorViewportCamera& camera )
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.sceneView.applyCamera" );
        CameraComponent* const         pCamera          = EditorViewportClientViewModelInternal::findSceneViewCamera();
        const GameObjectManager* const pManager         = editor::EditorSceneUtil::getActiveObjectManager();
        const uint64                   generationBefore = pManager != nullptr ? pManager->getTransformHierarchy().getGeneration() : 0;
        camera.applyToCamera( pCamera );
        // 씬 뷰 카메라가 스스로 쓴 트랜스폼은 선택의 월드 행렬 · 상자를 바꾸지 않는다 — 그 몫을 선택에 알려, 큰 선택을 둔 채 카메라를 날리는 프레임마다 기즈모 대상과 선택 상자를
        // 선택 수만큼 다시 모으지 않게 한다. 카메라 오브젝트가 선택에 들어 있거나(개발 명령으로 고른 경우) 자식이 있으면(`Role` 을 Viewport 로 바꾼 사용자 카메라) 알리지 않는다 —
        // 선택한 그 오브젝트 · 자식의 상자는 카메라를 따라 움직여야 한다.
        if ( pManager == nullptr || pCamera == nullptr )
            return;
        EditorSelectionSubsystem& selection       = editor::EditorFocusUtil::getMainSceneSelection();
        const GameObject&         cameraObject    = pCamera->getOwner();
        const bool                bMovesSelection = selection.hasObject( &cameraObject ) || cameraObject.hasChildren();
        if ( bMovesSelection == false )
            selection.excludeTransformWrites( pManager->getTransformHierarchy().getGeneration() - generationBefore );
    }

    void EditorViewportClientViewModel::fillVisualizerScene( EditorViewportVisualizerArgs& inoutArgs )
    {
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        inoutArgs._pActiveCamera    = EditorViewportClientViewModelInternal::findSceneViewCamera();
        inoutArgs._pCameraRegistry  = pManager != nullptr ? &pManager->getCameraRegistry() : nullptr;
        inoutArgs._pListCollider    = pManager != nullptr ? &pManager->getSubsystem<sw::ScenePhysicsSubsystem>().getCollider2DSweep().getColliders() : nullptr;
        inoutArgs._pDebugDrawQueue  = &editor::EditorSubsystem::getSubsystem<DebugDrawQueueSubsystem>();
        inoutArgs._pObjectManager   = pManager;
    }

    void EditorViewportClientViewModel::flushSceneTransforms()
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.sceneView.flushTransforms" );
        GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pManager != nullptr )
            pManager->flushSceneTransforms();
    }

    void EditorViewportClientViewModel::gatherGizmo( EditorGizmoViewState& outState )
    {
        EditorGizmoViewModel::gather( editor::EditorFocusUtil::getMainSceneSelection(), outState );
    }

    void EditorViewportClientViewModel::applyGizmo( EditorGizmoViewModel& edit, const vector<EditorGizmoCommand>& listCommand )
    {
        edit.apply( editor::EditorFocusUtil::getMainSceneSelection(), listCommand );
    }

    void EditorViewportClientViewModel::focusMainSelection()
    {
        editor::EditorFocusUtil::setFocusedSelection( nullptr );
    }

    GizmoOperation EditorViewportClientViewModel::getGizmoOperation()
    {
        return editor::EditorSubsystem::getSubsystem<EditorViewStateSubsystem>().getGizmoOperation();
    }

    void EditorViewportClientViewModel::setGizmoOperation( GizmoOperation operation )
    {
        editor::EditorSubsystem::getSubsystem<EditorViewStateSubsystem>().setGizmoOperation( operation );
    }

    bool EditorViewportClientViewModel::maximizeSceneView()
    {
        return editor::EditorSubsystem::getSubsystem<IEditorPanelSubsystem>().maximizePanel( editorpanel::kSceneView );
    }

    bool EditorViewportClientViewModel::restoreMaximizedLayout()
    {
        return editor::EditorSubsystem::getSubsystem<IEditorPanelSubsystem>().restoreMaximizedLayout();
    }
} // namespace sw::editor

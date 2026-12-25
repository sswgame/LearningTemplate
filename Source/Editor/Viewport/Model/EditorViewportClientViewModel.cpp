#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportClientViewModel.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/IEditorPanelSubsystem.h"
#include "Editor/Common/Workspace/Layout/EditorPanelID.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/View/EditorCamera.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorViewportCamera.h"
#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    namespace
    {
        struct EditorViewportClientViewModelInternal
        {
            /** @brief 씬 뷰 이미지를 그린 카메라(에디터 카메라)입니다. 활성 씬이 없으면 nullptr 입니다. */
            static CameraComponent* findSceneViewCamera() { return EditorCamera::ensure( editor::getActiveScene() ); }
        };
    } // namespace

    bool EditorViewportClientViewModel::gatherFrame( float32 aspect, EditorViewportFrame& outFrame )
    {
        CameraComponent* pCamera = EditorViewportClientViewModelInternal::findSceneViewCamera();
        if ( pCamera == nullptr )
            return false;
        outFrame._view            = pCamera->getViewMatrix();
        outFrame._projection      = pCamera->getProjectionMatrix( aspect );
        outFrame._viewProj        = pCamera->getViewProjectionMatrix( aspect );
        outFrame._cameraObjectID  = pCamera->getOwnerObjectID();
        outFrame._cameraDimension = SceneViewQuery::computeDimension( pCamera->isOrthographic(), outFrame._view );
        return true;
    }

    void EditorViewportClientViewModel::applyCamera( EditorViewportCamera& camera )
    {
        camera.applyToCamera( EditorViewportClientViewModelInternal::findSceneViewCamera() );
    }

    void EditorViewportClientViewModel::fillVisualizerScene( EditorViewportVisualizerArgs& inoutArgs )
    {
        GameObjectManager* pManager = editor::getActiveObjectManager();
        inoutArgs._pActiveCamera    = EditorViewportClientViewModelInternal::findSceneViewCamera();
        inoutArgs._pCameraRegistry  = pManager != nullptr ? &pManager->getCameraRegistry() : nullptr;
        inoutArgs._pListCollider    = pManager != nullptr ? &pManager->getSubsystem<sw::ScenePhysicsSubsystem>().getColliders2D() : nullptr;
        inoutArgs._pDebugDrawQueue  = &editor::getSubsystem<DebugDrawQueueSubsystem>();
        inoutArgs._pObjectManager   = pManager;
    }

    void EditorViewportClientViewModel::flushSceneTransforms()
    {
        GameObjectManager* pManager = editor::getActiveObjectManager();
        if ( pManager != nullptr )
            pManager->flushSceneTransforms();
    }

    void EditorViewportClientViewModel::gatherGizmo( EditorGizmoViewState& outState )
    {
        EditorGizmoViewModel::gather( editor::getMainSceneSelection(), outState );
    }

    void EditorViewportClientViewModel::applyGizmo( EditorGizmoViewModel& edit, const vector<EditorGizmoCommand>& listCommand )
    {
        edit.apply( editor::getMainSceneSelection(), listCommand );
    }

    void EditorViewportClientViewModel::focusMainSelection()
    {
        editor::setFocusedSelection( nullptr );
    }

    GizmoOperation EditorViewportClientViewModel::getGizmoOperation()
    {
        return editor::getSubsystem<EditorWorkspaceSubsystem>().getGizmoOperation();
    }

    void EditorViewportClientViewModel::setGizmoOperation( GizmoOperation operation )
    {
        editor::getSubsystem<EditorWorkspaceSubsystem>().setGizmoOperation( operation );
    }

    bool EditorViewportClientViewModel::maximizeSceneView()
    {
        return editor::getSubsystem<IEditorPanelSubsystem>().maximizePanel( editorpanel::kSceneView );
    }

    bool EditorViewportClientViewModel::restoreMaximizedLayout()
    {
        return editor::getSubsystem<IEditorPanelSubsystem>().restoreMaximizedLayout();
    }
} // namespace sw::editor

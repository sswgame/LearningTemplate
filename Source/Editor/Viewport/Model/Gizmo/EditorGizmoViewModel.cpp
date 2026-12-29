#include "pch.h"

#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"

#include "Core/Math/Ray.h"

#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"
#include "Editor/Viewport/Model/EditorViewportRayPick.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

namespace sw::editor
{
    /** @brief 드래그 하나의 시작 전 스냅샷(`_listObject` 와 같은 순서)과 드래그 동안 연 상호작용입니다. */
    struct EditorGizmoViewModelUndo
    {
        vector<expected<ObjectSnapshot>> _listBefore{};
        ScopedCommandStackInteraction    _interaction{}; ///< `endDrag` 가 닫고, 객체가 끌기 도중 사라져도 이 핸들이 닫는다
    };

    EditorGizmoViewModel::EditorGizmoViewModel()
        : _pUndo{ make_unique<EditorGizmoViewModelUndo>() }
        , _listObject{}
        , _pTarget{ nullptr }
        , _bDragged{ SW_FALSE }
    {
    }

    EditorGizmoViewModel::~EditorGizmoViewModel() = default;

    void EditorGizmoViewModel::gather( const EditorSelectionSubsystem& selection, EditorGizmoViewState& outState )
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.sceneView.gizmoGather" );
        const EditorWorkspaceSubsystem& workspace = editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>();
        outState._operation                       = workspace.getGizmoOperation();
        outState._bLocalSpace                     = workspace.isGizmoLocalSpace();
        outState._bEditsAllowed                   = EditorPlaySessionSubsystem::allowsSceneEdits();
        outState._bPreviewScope                   = selection.isPreviewScope();
        // 대상의 월드 행렬 모으기는 선택 수에 비례한다 — 선택 · 구조 · 트랜스폼이 그대로면 지난 것이다
        const uint64 sceneDigest = selection.makeSceneDigest();
        if ( sceneDigest != 0 && sceneDigest == outState._sceneDigest )
            return;
        outState._sceneDigest = sceneDigest;
        outState._listTarget.clear();
        float3              positionSum{};
        vector<GameObject*> listSelected;
        selection.getTopLevelObjects( listSelected );
        for ( GameObject* pObject : listSelected )
        {
            SceneComponent* pScene = pObject->getPrimarySceneComponent();
            if ( pScene == nullptr )
                continue;
            outState._listTarget.push_back( EditorGizmoTarget{ pObject->getHandle(), pScene->getWorldMatrix() } );
            positionSum = positionSum + outState._listTarget.back()._world.getTranslation();
        }
        const float32 invCount = outState._listTarget.empty() ? 0.0f : 1.0f / static_cast<float32>( outState._listTarget.size() );
        outState._center       = float3{ positionSum._x * invCount, positionSum._y * invCount, positionSum._z * invCount };
    }

    bool EditorGizmoViewModel::gatherPreview( const EditorSelectionSubsystem& selection, Scene* pScene, EditorGizmoViewState& outState )
    {
        const bool bSceneReady = pScene != nullptr && pScene->getObjectManager() != nullptr;
        if ( selection.isPreviewScope() == false || bSceneReady == false )
            return false;
        pScene->getObjectManager()->flushSceneTransforms(); // 기즈모가 읽는 월드 행렬을 이번 프레임 값으로
        gather( selection, outState );
        return true;
    }

    void EditorGizmoViewModel::pickIntoPreviewSelection( EditorSelectionSubsystem& selection, const Ray& ray, SelectionMode mode )
    {
        Scene* pScene = selection.isPreviewScope() ? selection.getScene() : nullptr;
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
            return;
        GameObjectManager* pManager = pScene->getObjectManager();
        pManager->flushSceneTransforms(); // 레이가 읽는 월드 경계를 이번 프레임 값으로
        EditorViewportRayPick::PickResult result{};
        const bool                        bHit = EditorViewportRayPick::pick( pManager, ray, ViewDimension::Scene3D, result ) && result._pObject != nullptr && result._pObject->isRenderHidden() == false;
        if ( bHit )
            selection.selectObject( result._pObject, mode );
        else if ( mode == SelectionMode::Replace )
            selection.clearObjectSelection();
    }

    void EditorGizmoViewModel::apply( EditorSelectionSubsystem& selection, const vector<EditorGizmoCommand>& listCommand )
    {
        if ( listCommand.empty() )
            return;
        if ( _pTarget != &selection )
        {
            endDrag();
            _pTarget = &selection;
        }
        for ( const EditorGizmoCommand& command : listCommand )
        {
            switch ( command._type )
            {
                case EditorDragCommandType::Capture:
                {
                    endDrag(); // 앞 드래그의 스냅샷을 새 대상에 커밋하지 않는다
                    _pTarget                    = &selection;
                    GameObjectManager* pManager = selection.findObjectManager();
                    for ( const EditorGizmoTarget& target : command._listTarget )
                    {
                        GameObject* pObject = EditorSelectionSubsystem::resolveIn( pManager, target._object );
                        if ( pObject == nullptr )
                            continue;
                        _listObject.push_back( target._object );
                        _pUndo->_listBefore.push_back( EditorTransaction::captureSnapshot( pObject ) );
                    }
                    break;
                }
                case EditorDragCommandType::Drag:
                {
                    _bDragged = SW_TRUE;
                    openStackInteraction();
                    applyWorlds( command );
                    break;
                }
                case EditorDragCommandType::End:
                {
                    endDrag();
                    break;
                }
            }
        }
    }

    void EditorGizmoViewModel::applyWorlds( const EditorGizmoCommand& command ) const
    {
        if ( _pTarget == nullptr || EditorPlaySessionSubsystem::allowsSceneEdits() == false )
            return;
        // 대상 하나는 엔진이 분해한다(엔진의 오일러 규칙 — ImGuizmo 의 XYZ 분해는 여러 축이 섞인 회전을 틀어지게 한다). 표면 붙이기는 월드 위치로 한다.
        if ( command._listTarget.size() == 1 )
        {
            GameObject* pObject = _pTarget->findObject( command._listTarget[0]._object );
            if ( pObject == nullptr )
                return;
            float4x4 world = command._listTarget[0]._world;
            if ( command._bSurfaceSnap )
            {
                float3 translation = world.getTranslation();
                EditorSceneCommands::snapTranslationToSurface( pObject, translation );
                world.setTranslation( translation );
            }
            EditorSceneCommands::applyWorldTransform( pObject, world );
            return;
        }
        GameObjectManager* pManager = _pTarget->findObjectManager();
        for ( const EditorGizmoTarget& target : command._listTarget )
        {
            GameObject*     pObject = EditorSelectionSubsystem::resolveIn( pManager, target._object );
            SceneComponent* pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pScene != nullptr )
                pScene->setWorldTransform( target._world );
        }
    }

    void EditorGizmoViewModel::openStackInteraction()
    {
        if ( _pUndo->_interaction.isOpen() || _pTarget == nullptr )
            return;
        // 기록 범위와 같은 스택이다 — 미리보기 선택은 그 창의 스택, 메인 선택은 메인 스택(스택 없는 호스트는 열지 않는다). 끄는 동안 Ctrl+Z 가 그 스택을 움직이지 못한다(감사 E-2).
        CommandStack* const pStack = _pTarget->isPreviewScope() ? _pTarget->findPreviewCommandStack() : editor::EditorSubsystem::findSubsystem<CommandStack>();
        if ( pStack != nullptr )
            _pUndo->_interaction = pStack->openInteraction();
    }

    void EditorGizmoViewModel::endDrag()
    {
        // 상호작용을 먼저 닫는다 — 다음 Ctrl+Z 는 이 드래그의 단계를 되돌려야 한다.
        _pUndo->_interaction.reset();
        // 끝에서 길을 묻는다. 끄는 중에 베이크가 잠갔으면(`Refused`) 거절 이유가 남고, 플레이가 시작됐으면(`PlayCopy`) 사본에 기록하지 않는다.
        const bool bTargetMoved = _bDragged == SW_TRUE && _pTarget != nullptr;
        if ( bTargetMoved && EditorPlaySessionSubsystem::routeSceneEdit( "Gizmo Transform" ) == EditorSceneEditRoute::Record )
        {
            // 대상이 여럿이어도 거래는 하나다. 다중 선택 이동을 Ctrl+Z 한 번에 되돌린다(언리얼 `FScopedTransaction` 하나 안에서 대상마다 `Modify`).
            EditorTransaction  transaction( "Gizmo Transform" );
            const uint32       count    = static_cast<uint32>( _listObject.size() );
            GameObjectManager* pManager = _pTarget->findObjectManager();
            for ( uint32 objectIndex = 0; objectIndex < count; ++objectIndex )
            {
                GameObject* pObject = EditorSelectionSubsystem::resolveIn( pManager, _listObject[objectIndex] );
                if ( pObject == nullptr )
                    continue; // 끄는 중에 지워졌다
                const expected<ObjectSnapshot>& before = _pUndo->_listBefore[objectIndex];
                if ( _pTarget->isPreviewScope() )
                    transaction.recordModify( pObject, before, EditorTransaction::captureSnapshot( pObject ), "Gizmo Transform" ); // 거래가 오브젝트의 씬으로 창의 스택을 고른다
                else
                    EditorSceneCommands::commitModify( transaction, pObject, before, "Gizmo Transform" );
            }
        }
        _listObject.clear();
        _pUndo->_listBefore.clear();
        _bDragged = SW_FALSE;
    }

    void EditorGizmoDragTracker::stepSingle( const EditorGizmoTarget& target, bool bPressed, bool bUsing, const float4x4* pMovedWorld, bool bSurfaceSnap,
                                             vector<EditorGizmoCommand>& outListCommand )
    {
        const bool bOtherTarget = ( _bTracking || _bCaptured ) && _tracked != target._object;
        if ( bOtherTarget )
        {
            // 끄는 중에 대상이 바뀌었다 — 앞 드래그를 닫고, 아직 끄는 중이면 새 대상을 잡아 이 끌기도 되돌리기에 남긴다.
            const bool bStillUsing = _bTracking && bUsing;
            end( outListCommand );
            bPressed = bPressed || bStillUsing;
        }
        if ( _bTracking == false && bPressed )
        {
            outListCommand.push_back( EditorGizmoCommand{ EditorDragCommandType::Capture, { target }, false } );
            _bCaptured = true;
        }
        _tracked = target._object;
        vector<EditorGizmoTarget> listMoved;
        if ( pMovedWorld != nullptr )
            listMoved.push_back( EditorGizmoTarget{ target._object, *pMovedWorld } );
        updateDrag( bUsing, std::move( listMoved ), bSurfaceSnap, outListCommand );
    }

    void EditorGizmoDragTracker::captureGroup( const vector<EditorGizmoTarget>& listTarget, vector<EditorGizmoCommand>& outListCommand )
    {
        end( outListCommand );
        outListCommand.push_back( EditorGizmoCommand{ EditorDragCommandType::Capture, listTarget, false } );
        _bCaptured = true;
        _tracked   = GameObjectHandle{};
    }

    void EditorGizmoDragTracker::stepGroup( bool bUsing, vector<EditorGizmoTarget>&& listMovedWorld, vector<EditorGizmoCommand>& outListCommand )
    {
        const bool bDragOpen = _bTracking || _bCaptured;
        if ( bDragOpen && _tracked.isValid() )
            end( outListCommand ); // 대상 하나의 드래그였다
        updateDrag( bUsing, std::move( listMovedWorld ), false, outListCommand );
    }

    void EditorGizmoDragTracker::updateDrag( bool bUsing, vector<EditorGizmoTarget>&& listMovedWorld, bool bSurfaceSnap, vector<EditorGizmoCommand>& outListCommand )
    {
        if ( bUsing )
        {
            // 클릭 없이 시작된 드래그(잡기가 없다)는 Model 에 스냅샷이 없어 끝에서 기록하지 않는다.
            _bTracking = true;
            outListCommand.push_back( EditorGizmoCommand{ EditorDragCommandType::Drag, std::move( listMovedWorld ), bSurfaceSnap } );
            return;
        }
        if ( listMovedWorld.empty() == false )
            outListCommand.push_back( EditorGizmoCommand{ EditorDragCommandType::Drag, std::move( listMovedWorld ), bSurfaceSnap } );
        // 놓았거나, 눌렀지만 기즈모가 잡지 않았다 — 닫는다(끌기 없는 잡기는 Model 이 기록하지 않는다).
        if ( _bTracking || _bCaptured )
            end( outListCommand );
    }

    void EditorGizmoDragTracker::end( vector<EditorGizmoCommand>& outListCommand )
    {
        if ( _bTracking || _bCaptured )
            outListCommand.push_back( EditorGizmoCommand{ EditorDragCommandType::End, {}, false } );
        _bTracking = false;
        _bCaptured = false;
        _tracked   = GameObjectHandle{};
    }
} // namespace sw::editor

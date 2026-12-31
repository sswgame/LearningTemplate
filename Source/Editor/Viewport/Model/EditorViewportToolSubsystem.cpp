#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorToolModeRegistration.h"
#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"

namespace sw::editor
{
    EditorViewportToolSubsystem::EditorViewportToolSubsystem()
        : _mouseCapture{}
        , _rigTargetGizmo{}
        , _pTerrainBrush{ make_unique<TerrainBrushViewModel>() }
        , _selectionBounds{}
        , _listDebugLine{}
        , _pGatherScopes{ make_unique<EditorRegistrationScopes<EditorVisualizerRegistration>>() }
        , _activeModeID{ EditorGizmoViewModel::kModeID }
        , _requestedModeID{}
    {
    }

    EditorViewportToolSubsystem::~EditorViewportToolSubsystem() = default;

    void EditorViewportToolSubsystem::resetToFreshEditor()
    {
        // 펼치기 버퍼와 계측 구간은 등록 · 용량일 뿐이라 둔다.
        _mouseCapture    = EditorViewportMouseCapture{};
        _rigTargetGizmo  = RigTargetGizmoViewModel{};
        _pTerrainBrush   = make_unique<TerrainBrushViewModel>();
        _selectionBounds = SelectionBoundsDrawState{};
        _activeModeID    = EditorGizmoViewModel::kModeID;
        _requestedModeID.clear();
    }

    void EditorViewportToolSubsystem::requestMode( string_view modeID )
    {
        _requestedModeID = string{ modeID };
    }

    void EditorViewportToolSubsystem::applyRequestedMode()
    {
        if ( _requestedModeID.empty() == false && NamedEntryRegistry<EditorToolModeRegistration>::find( _requestedModeID ) != nullptr )
            _activeModeID = _requestedModeID;
        _requestedModeID.clear();
        if ( findActiveMode() == nullptr )
            _activeModeID = EditorGizmoViewModel::kModeID;
    }

    const EditorToolModeRegistration* EditorViewportToolSubsystem::findActiveMode() const
    {
        return NamedEntryRegistry<EditorToolModeRegistration>::find( _activeModeID );
    }

    SW_EDITOR_SUBSYSTEM( EditorViewportToolSubsystem );
} // namespace sw::editor

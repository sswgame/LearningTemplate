#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"

namespace sw::editor
{
    EditorViewportToolSubsystem::EditorViewportToolSubsystem()
        : _mouseCapture{}
        , _rigTargetGizmo{}
        , _pTerrainBrush{ make_unique<TerrainBrushViewModel>() }
        , _selectionBounds{}
        , _listDebugLine{}
        , _pGatherScopes{ make_unique<EditorRegistrationScopes<EditorVisualizerRegistration>>() }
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
    }

    SW_EDITOR_SUBSYSTEM( EditorViewportToolSubsystem );
} // namespace sw::editor

/**
 * @file EditorViewportToolSubsystem.h
 * @brief 씬 뷰 도구(리그 대상 기즈모 · 지형 브러시 · 마우스 양보 · 선택 상자)가 프레임 사이에 기억하는 상태의 주인입니다. ImGui 를 모릅니다.
 * @details 도구와 모으기는 시각화 등록 줄의 정적 함수라 상태를 들 수 없다. 뷰포트가 이 서브시스템을 그리기 인자(`EditorViewportVisualizerArgs::_pTools`)로 넘긴다.
 *          언리얼 `FEditorModeTools` 가 뷰포트 클라이언트 밖에서 모드 도구를 들고 그리기에 넘어가는 것과 같다. 감시 값 · 개발 명령 · 다른 패널은 에디터 범위에서 찾는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/EditorSubsystem.h"
#include "Editor/Viewport/Model/EditorViewportMouseCapture.h"
#include "Editor/Viewport/Model/Gizmo/RigTargetGizmoViewModel.h"
#include "Editor/Viewport/Model/Gizmo/TerrainBrushViewModel.h"
#include "Editor/Viewport/Model/Visualizers/SelectionBoundsVisualizer.h"

namespace sw
{
    struct DebugLine;
} // namespace sw

namespace sw::editor
{
    struct EditorVisualizerRegistration;
    template <typename TRegistration>
    struct EditorRegistrationScopes; // ScopedEditorProfile.h — 프로파일러 헤더를 View 로 끌어오지 않는다

    /**
     * @class EditorViewportToolSubsystem
     * @brief 에디터 범위 서브시스템입니다. UI 스레드에서만 쓴다.
     */
    class EditorViewportToolSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EditorViewportToolSubsystem", MemoryTag::Editor );

        EditorViewportToolSubsystem();
        ~EditorViewportToolSubsystem() override;
        EditorViewportToolSubsystem( const EditorViewportToolSubsystem& )            = delete;
        EditorViewportToolSubsystem& operator=( const EditorViewportToolSubsystem& ) = delete;

        void resetToFreshEditor() override;

        EditorViewportMouseCapture&     getMouseCapture() { return _mouseCapture; }
        RigTargetGizmoViewModel&        getRigTargetGizmo() { return _rigTargetGizmo; }
        TerrainBrushViewModel&          getTerrainBrush() { return *_pTerrainBrush; }
        SelectionBoundsDrawState&       getSelectionBounds() { return _selectionBounds; }
        const SelectionBoundsDrawState& getSelectionBounds() const { return _selectionBounds; }
        /** @brief 디버그 도형을 선분으로 펼치는 재사용 버퍼입니다(`DebugDrawVisualizer.cpp`). */
        vector<DebugLine>& getDebugLineScratch() { return _listDebugLine; }
        /** @brief 모으기 등록 줄마다의 계측 구간입니다(`EditorVisualizerDrawList::gatherAll`). */
        EditorRegistrationScopes<EditorVisualizerRegistration>& getGatherScopes() { return *_pGatherScopes; }

    private:
        EditorViewportMouseCapture                                         _mouseCapture;
        RigTargetGizmoViewModel                                            _rigTargetGizmo;
        unique_ptr<TerrainBrushViewModel>                                  _pTerrainBrush; ///< 널이 되지 않는다 — 대입할 수 없는 형식이라 되돌릴 때 새로 만든다
        SelectionBoundsDrawState                                           _selectionBounds;
        vector<DebugLine>                                                  _listDebugLine;
        unique_ptr<EditorRegistrationScopes<EditorVisualizerRegistration>> _pGatherScopes; ///< 널이 되지 않는다
    };
} // namespace sw::editor

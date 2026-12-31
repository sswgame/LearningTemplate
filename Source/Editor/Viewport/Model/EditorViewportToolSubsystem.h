/**
 * @file EditorViewportToolSubsystem.h
 * @brief 씬 뷰의 활성 도구 모드 하나와, 도구(리그 대상 기즈모 · 지형 브러시 · 마우스 양보 · 선택 상자)가 프레임 사이에 기억하는 상태의 주인입니다. ImGui 를 모릅니다.
 * @details 도구와 모으기는 등록 줄(`EditorToolModeRegistration` · `EditorVisualizerRegistration`)의 정적 함수라 상태를 들 수 없다. 뷰포트가 이 서브시스템을 그리기 인자(`EditorViewportVisualizerArgs::_pTools`)로 넘긴다.
 *          언리얼 `FEditorModeTools` 가 뷰포트 클라이언트 밖에서 모드 도구를 들고 그리기에 넘어가는 것과 같다. 감시 값 · 개발 명령 · 다른 패널은 에디터 범위에서 찾는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Viewport/Model/EditorViewportMouseCapture.h"
#include "Editor/Viewport/Model/Gizmo/RigTargetGizmoViewModel.h"
#include "Editor/Viewport/Model/Gizmo/TerrainBrushViewModel.h"
#include "Editor/Viewport/Model/Visualizer/SelectionBoundsVisualizer.h"

namespace sw
{
    struct DebugLine;
} // namespace sw

namespace sw::editor
{
    struct EditorToolModeRegistration;
    struct EditorVisualizerRegistration;
    template <typename TRegistration>
    struct EditorRegistrationScopes; // ScopedEditorProfile.h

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

        // ------------------------------------------------------------------------------
        // 활성 모드 — 한 번에 하나다. 도구마다 켬 · 끔을 따로 들면 붓과 기즈모가 같은 클릭을 함께 받는다
        // ------------------------------------------------------------------------------
        /** @brief 모드 @p modeID 로 바꾸라고 적어 둡니다. 프레임 가운데에서 바꾸지 않는다(`applyRequestedMode`). 나중 것이 앞 것을 덮는다. */
        void requestMode( string_view modeID );
        /**
         * @brief 적어 둔 모드로 바꿉니다. 씬 뷰가 한 프레임을 다 그린 뒤, 끄는 중이 아닐 때 부릅니다 — 도구가 놓은 프레임의 끝 명령을 잃지 않는다.
         * @details 등록되지 않은 id 는 버린다. 활성 모드의 등록이 사라졌으면(확장 모듈을 내렸다) 선택 모드로 돌아간다.
         */
        void applyRequestedMode();
        /** @brief 활성 모드의 id 입니다. */
        const string& getActiveModeID() const { return _activeModeID; }
        /** @brief @p modeID 가 활성 모드면 true 입니다. */
        bool isModeActive( string_view modeID ) const { return modeID == string_view{ _activeModeID }; }
        /** @brief 활성 모드의 등록 항목입니다. 등록이 사라졌으면 nullptr 입니다. 확장 모듈이 내려갈 수 있어 포인터를 프레임 너머로 들지 않는다. */
        const EditorToolModeRegistration* findActiveMode() const;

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
        unique_ptr<EditorRegistrationScopes<EditorVisualizerRegistration>> _pGatherScopes;   ///< 널이 되지 않는다
        string                                                             _activeModeID;    ///< 활성 모드의 id
        string                                                             _requestedModeID; ///< 다음에 바꿀 모드의 id(없으면 빈 글)
    };
} // namespace sw::editor

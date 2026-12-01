/**
 * @file EditorPreviewGizmo.h
 * @brief 미리보기 창(`EditorPreviewPanel`)의 뷰포트 위에 창 선택의 트랜스폼 기즈모를 놓고, 클릭 피킹을 창 선택에 놓습니다.
 */
#pragma once
#include "Editor/Common/EditorExports.h"
#include "Editor/Viewport/EditorViewportGizmo.h"
#include "Editor/Viewport/Model/EditorViewportOverlayBars.h"
#include "Editor/Viewport/Model/Gizmo/EditorGizmoViewModel.h"

#include "Engine/Input/SelectionMode.h"

namespace sw
{
    struct Ray;
} // namespace sw

namespace sw::editor
{
    class EditorPreviewPanel;

    /**
     * @class EditorPreviewGizmo
     * @brief 미리보기 창이 값으로 가진 기즈모입니다. 대상은 창 선택(`EditorPreviewPanel::getPreviewSelection`)이고 조작은 그 창의 스택에 남습니다.
     * @details 창 틀(`Common/GUI`)은 뷰포트 층(`Viewport`)을 include 하지 못하므로 기즈모를 쓰는 창(`Panels/`)이 이것을 가진다. 쓰는 순서:
     *          `drawPreviewViewport( size, gizmo.hasMouse() )` 로 뷰포트를 그린 바로 뒤에 `draw( *this )` 를 부른다 — 기즈모 위 · 드래그 중에는 오빗 입력을 넘기지 않는다.
     */
    class SW_EDITOR_API EditorPreviewGizmo
    {
    public:
        EditorPreviewGizmo();
        ~EditorPreviewGizmo(); ///< .cpp 에 둔다 — 확장 모듈이 인라인으로 기즈모의 되돌리기 상태(내보내지 않은 형식)를 지우지 않게

        /** @brief 지난 프레임에 기즈모가 마우스를 가졌으면(위 · 드래그 중) true 입니다. 뷰포트의 오빗 입력을 막는 데 씁니다. */
        bool hasMouse() const { return _gizmo.isHovered() || _gizmo.isDragging(); }
        /** @brief 기즈모를 끄는 중이면 true 입니다(위에 올리기만 한 것은 빠진다). 편집 모델이 끄는 구간을 쥘지 정하는 데 씁니다. */
        bool isDragging() const { return _gizmo.isDragging(); }
        /**
         * @brief @p panel 의 뷰포트 이미지 위에 창 선택의 기즈모를 그리고 조작합니다. 창 선택이 묶이지 않았거나 이미지가 없으면 하지 않습니다.
         * @details 이미지를 끌지 않고 누른 클릭은 미리보기 씬을 집어 창 선택에 놓는다(수정 키는 `SelectionModeInfo::fromModifiers`, 빈 곳은 비움).
         */
        void draw( EditorPreviewPanel& panel );

    private:
        // Model 쪽(`Model/EditorPreviewGizmoScene.cpp`, ImGui 없음) — 창 선택 · 미리보기 씬을 읽고 고친다.
        /** @brief 창 선택이 미리보기 씬에 묶였으면 씬 변환을 맞추고 기즈모 대상을 `_state` 에 모읍니다. 묶이지 않았거나 씬이 없으면 false 입니다. */
        [[nodiscard]] bool gatherTargets( EditorPreviewPanel& panel );
        /** @brief 기즈모가 낸 명령을 창 선택의 범위에 적용합니다(되돌리기는 창의 스택). */
        void applyCommands( EditorPreviewPanel& panel );
        /** @brief 창 선택의 씬에서 @p ray 가 처음 맞는 오브젝트를 그 선택에 @p mode 로 놓습니다. 빈 곳이면 `Replace` 만 선택을 비운다. */
        static void pick( EditorPreviewPanel& panel, const Ray& ray, SelectionMode mode );

    private:
        EditorViewportGizmo       _gizmo;       ///< View — 스냅샷을 그리고 명령을 낸다
        EditorGizmoViewModel      _edit;        ///< Model — 명령 적용과 되돌리기
        EditorGizmoViewState      _state;       ///< 이번 프레임의 기즈모 대상 스냅샷
        EditorViewportOverlayBars _overlayBars; ///< 스냅 설정. 창에는 툴바가 없어 기본값(스냅 끔)이다
    };
} // namespace sw::editor

/**
 * @file HistoryPanel.h
 * @brief 실행 취소 · 다시 실행 내역을 보여 주고 원하는 시점으로 되돌리는 히스토리 창입니다.
 * @details 스택 값은 `HistoryViewModel::gather` 가 모으고 명령도 그쪽이 받는다. 이 패널은 그리기만 한다(MVVM 계약).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Editor/Panels/Level/Scene/Model/HistoryViewModel.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"

namespace sw::editor
{
    /** @brief 작업 히스토리 스택을 살펴보고 특정 시점으로 이동하는 에디터 도구 창입니다. */
    class HistoryPanel : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "history";

        /** @brief 히스토리 창을 만듭니다. */
        HistoryPanel();
        /** @brief 소멸자. */
        ~HistoryPanel() override = default;

        // ------------------------------------------------------------------------------
        // 1) EditorPanel — 제목/그리기
        // ------------------------------------------------------------------------------
        /** @brief 창 제목을 반환합니다. */
        const utf8* getPanelTitle() const override { return "History"; }
        /** @brief 눌러도 Ctrl+Z 의 스택을 바꾸지 않는다 — 앞에 포커스를 둔 창(문서 패널 · 씬)의 기록을 보여 주고 옮긴다(Godot History 독이 지금 편집 대상의 history 를 보이는 것과 같다). */
        bool shouldKeepFocusedCommandStack() const override { return true; }

    protected:
        /** @brief 히스토리 UI를 그립니다. */
        void drawContent() override;
        bool canDeferRefresh() const override { return true; }

    private:
        HistoryViewModel _viewModel;
        HistoryViewState _viewState; ///< 프레임마다 다시 채운다(`gather` — MVVM 계약)
    };
} // namespace sw::editor

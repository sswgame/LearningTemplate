/**
 * @file DebugStatsPanel.h
 * @brief Debug Stats 창입니다 — 게임 디버거 통계(디버그 HUD 섹션)를 정렬 · 거르기되는 표로 보이고, 오브젝트 줄을 누르면 대상으로 고르고 카메라를 옮깁니다.
 * @details 값은 `DebugStatsViewModel::gather` 가 짓는다. 언리얼 Stats 창 · 유니티 Profiler 의 정렬되는 표에 해당한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Panels/Diagnostics/DebugStats/Model/DebugStatsViewModel.h"

namespace sw::editor
{
    /** @brief 게임 디버거 통계 창입니다. */
    class DebugStatsPanel : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다(`SW_EDITOR_PANEL`, `panel.focus debugStats`). */
        static constexpr const utf8* kPanelID = "debugStats";
        /** @brief 닫힌 채 시작합니다. */
        DebugStatsPanel();

        /** @brief 창 제목입니다. */
        const utf8* getPanelTitle() const override { return "Debug Stats"; }

        /** @brief 마지막으로 낸 표 줄 수입니다(감시 값 `Editor.DebugStatsRows`). */
        uint32 getRowCount() const { return static_cast<uint32>( _viewState._listRow.size() ); }
        /** @brief 그 가운데 예산을 넘은 줄 수입니다(감시 값 `Editor.DebugStatsWarningRows`). */
        uint32 getWarningRowCount() const { return _viewState._warningCount; }
        /** @brief 그래프에 그린 값 수입니다(감시 값 `Editor.DebugStatsGraphPoints`). */
        uint32 getGraphPointCount() const { return static_cast<uint32>( _viewState._listGraph.size() ); }
        /** @brief 끝난 CSV 내보내기 수입니다(감시 값 `Editor.DebugStatsExports`). */
        uint32 getExportCount() const { return _viewModel.getExportCount(); }

    protected:
        /** @brief 섹션 고르기 · 거르기 칸 · CSV 단추 · 그래프 · 표를 그립니다. */
        void drawContent() override;
        void onPanelCollapsed() override { _viewModel.releaseProfiler(); }
        void onPanelClosed() override { _viewModel.releaseProfiler(); }

    private:
        void drawSectionCombo();
        void drawExportButtons();
        void drawGraph();
        void drawMap();
        void drawTable();

    private:
        DebugStatsViewModel                     _viewModel;
        DebugStatsViewState                     _viewState;
        fixed_string<constant::buffer::kMax128> _filter; ///< 거르기 편집 버퍼
    };
} // namespace sw::editor

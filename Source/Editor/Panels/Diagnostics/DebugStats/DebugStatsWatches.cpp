/**
 * @file DebugStatsWatches.cpp
 * @brief Debug Stats 창의 자동화 감시 값입니다(표 줄 · 예산 초과 줄 · 그래프 값 · CSV 내보내기 수).
 */
#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Panels/Diagnostics/DebugStats/DebugStatsPanel.h"

namespace sw::editor
{
    SW_AUTOMATION_PANEL_WATCH( editorDebugStatsRows, "Editor.DebugStatsRows", "Rows of the Debug Stats table (after the filter)", DebugStatsPanel, &DebugStatsPanel::getRowCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorDebugStatsWarningRows, "Editor.DebugStatsWarningRows", "Debug Stats rows over their budget", DebugStatsPanel, &DebugStatsPanel::getWarningRowCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorDebugStatsGraphPoints, "Editor.DebugStatsGraphPoints", "Values in the Debug Stats graph", DebugStatsPanel, &DebugStatsPanel::getGraphPointCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorDebugStatsExports, "Editor.DebugStatsExports", "Finished CSV exports of the Debug Stats window", DebugStatsPanel, &DebugStatsPanel::getExportCount, Simulation );
} // namespace sw::editor

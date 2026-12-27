/**
 * @file MemoryWatches.cpp
 * @brief Memory 창의 자동화 감시 값입니다 — `Editor.Memory*`. 창이 열려 있지 않으면 값을 내지 않습니다.
 */
#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Panels/Diagnostics/Memory/MemoryPanel.h"

namespace sw::editor
{
    SW_AUTOMATION_PANEL_WATCH( editorMemorySnapshotCount, "Editor.MemorySnapshotCount", "Snapshots the Memory panel holds", MemoryPanel, &MemoryPanel::getSnapshotCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorMemoryTableRows, "Editor.MemoryTableRows", "Rows of the Memory panel table drawn last (after filters)", MemoryPanel, &MemoryPanel::getVisibleRowCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorMemoryExportCount, "Editor.MemoryExportCount", "Finished CSV exports of the Memory panel (written or failed)", MemoryPanel, &MemoryPanel::getFinishedExportCount,
                               Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorMemoryCompareMode, "Editor.MemoryCompareMode", "1 while the Memory panel compares two snapshots", MemoryPanel, &MemoryPanel::isCompareMode, Simulation );
} // namespace sw::editor

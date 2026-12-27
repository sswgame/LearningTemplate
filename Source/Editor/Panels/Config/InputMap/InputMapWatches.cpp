/**
 * @file InputMapWatches.cpp
 * @brief Input Map 편집기 패널의 자동화 감시 값입니다 — `Editor.InputMapBindingCount` · `Editor.InputMapSelectedTrigger` · `Editor.InputMapConflict`.
 * @details 감시 값 레지스트리(`Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 합니다.
 *          연 문서의 값이라 닫힌 패널도 읽는다. 선택한 액션이 없으면 값이 없다.
 */
#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Panels/Config/InputMap/InputMapPanel.h"

namespace sw::editor
{
    SW_AUTOMATION_ANY_PANEL_WATCH( editorInputMapBindingCount, "Editor.InputMapBindingCount", "Bindings of the action selected in the Input Map Editor",
                                   InputMapPanel, &InputMapPanel::tryGetSelectedBindingCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorInputMapSelectedTrigger, "Editor.InputMapSelectedTrigger", "ActionTrigger number of binding 0 of the selected Input Map action",
                                   InputMapPanel, &InputMapPanel::tryGetSelectedTrigger, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorInputMapConflicts, "Editor.InputMapConflicts", "Binding conflicts the Input Map Editor found (same key, same layer, two actions)",
                                   InputMapPanel, &InputMapPanel::getConflictCount, Simulation );
} // namespace sw::editor

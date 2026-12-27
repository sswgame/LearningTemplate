/**
 * @file InspectorLayoutWatches.cpp
 * @brief 인스펙터 그리드의 배치 · 메서드 목록 · 호출 결과 · 값 행을 시나리오가 읽는 감시 값입니다(`Editor.InspectorLayoutRebuildCount` · `Editor.InspectorMethodRows` · `Editor.InspectorHiddenMethods` ·
 *        `Editor.InspectorFavoriteMethodRows` · `Editor.InspectorCallTargets` · `Editor.InspectorCallFailures` ·
 *        `Editor.InspectorFilledRows` · `Editor.InspectorSkippedRows`).
 * @details 묶음은 (타입, 확장이 그린 이름, 검색 글, 타입 레지스트리 세대)가 바뀔 때만 짓는다. 같은 선택을 몇 프레임 그려도 이 수가 늘지 않으면 매 프레임 재구성이 없다.
 *          메서드 수는 마지막으로 그린 프레임의 값이다 — 기본 목록은 `CallInEditor` 만이고 나머지는 숨긴 수로 센다.
 */
#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Panels/Level/Inspector/InspectorPanel.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    // 인스펙터 값은 닫힌 창도 마지막 그리기 값을 읽는다.
    SW_AUTOMATION_ANY_PANEL_WATCH( editorInspectorLayoutRebuildCount, "Editor.InspectorLayoutRebuildCount",
                                   "Times the Inspector property grid rebuilt a category layout (grows only when the type, search text or type registry generation change)",
                                   InspectorPanel, &InspectorPanel::getLayoutRebuildCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorInspectorMethodRows, "Editor.InspectorMethodRows",
                                   "FUNCTION rows the Inspector drew in its last frame (CallInEditor only unless the diagnostic view is on)", InspectorPanel, &InspectorPanel::getMethodRowCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorInspectorHiddenMethods, "Editor.InspectorHiddenMethods",
                                   "FUNCTIONs without CallInEditor the Inspector hid in its last frame (0 while the diagnostic view shows all)", InspectorPanel, &InspectorPanel::getHiddenMethodCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorInspectorFavoriteMethodRows, "Editor.InspectorFavoriteMethodRows",
                                   "Starred FUNCTION rows the Inspector drew at the top of the method list in its last frame (the repeat-action list)", InspectorPanel,
                                   &InspectorPanel::getFavoriteMethodRowCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorInspectorCallTargets, "Editor.InspectorCallTargets",
                                         "Objects the Inspector's last FUNCTION call reached (every selected object in a multi-selection)", InspectorPanel,
                                         &InspectorPanel::getLastInvokeResult, &PropertyGridInvokeResult::_targetCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_FIELD_WATCH( editorInspectorCallFailures, "Editor.InspectorCallFailures",
                                         "Objects on which the Inspector's last FUNCTION call failed (missing or unconvertible argument, function gone)", InspectorPanel,
                                         &InspectorPanel::getLastInvokeResult, &PropertyGridInvokeResult::_failureCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorInspectorFilledRows, "Editor.InspectorFilledRows",
                                   "Property rows the Inspector filled with values in its last frame (rows outside the visible area are not filled)", InspectorPanel, &InspectorPanel::getFilledRowCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorInspectorSkippedRows, "Editor.InspectorSkippedRows",
                                   "Top-level property rows the Inspector kept as height only in its last frame because they were outside the visible area", InspectorPanel,
                                   &InspectorPanel::getSkippedRowCount, Simulation );
} // namespace sw::editor

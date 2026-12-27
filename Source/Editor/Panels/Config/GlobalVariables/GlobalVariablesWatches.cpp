/**
 * @file GlobalVariablesWatches.cpp
 * @brief 전역 변수 창의 자동화 감시 값입니다 — `Editor.GlobalVariablesRebuildCount`.
 * @details 감시 값 레지스트리(`Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다.
 */
#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Panels/Config/GlobalVariables/GlobalVariablesPanel.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    // 창은 등록 세대 · 검색 글이 바뀐 프레임에만 목록을 짓는다. 창을 연 채 몇 프레임 지나도 이 수가 늘지 않으면 매 프레임 재구성이 없다.
    SW_AUTOMATION_ANY_PANEL_WATCH( editorGlobalVariablesRebuildCount, "Editor.GlobalVariablesRebuildCount",
                                   "Times the Global Variables panel rebuilt its visible variable list (grows only when registrations or the search text change)",
                                   GlobalVariablesPanel, &GlobalVariablesPanel::getListRebuildCount, Simulation );
} // namespace sw::editor

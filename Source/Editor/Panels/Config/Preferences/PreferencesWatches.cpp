/**
 * @file PreferencesWatches.cpp
 * @brief 환경설정 · 단축키 창의 자동화 감시 값입니다 — `Editor.Preferences*` · `Editor.Shortcut*`.
 * @details 감시 값 레지스트리(`Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchState.h` 에 있습니다.
 */
#include "pch.h"

#include "Core/Path/AbsolutePath.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/Config/EditorPreferencesStore.h"
#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Panels/Config/Preferences/Model/ShortcutsViewModel.h"
#include "Editor/Panels/Config/Preferences/PreferencesPanel.h"
#include "Editor/Panels/Config/Preferences/ShortcutsPanel.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 환경설정 파일에 저장된 키 수입니다. 모든 섹션의 합이며, 기본과 다른 값만 저장됩니다. */
        [[nodiscard]] bool tryGetPreferencesSavedKeyCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( EditorPreferencesStore::countSavedKeys( EditorPreferencesStore::getDefaultFilePath() ) );
            return true;
        }

        /** @brief 사용자 단축키 덮어쓰기 수입니다. 기본과 다른 커맨드의 수입니다. */
        [[nodiscard]] bool tryGetShortcutOverrideCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( ShortcutsViewModel::countModifiedShortcuts() );
            return true;
        }
    } // namespace

    // 닫힌 창도 읽는다(두 창 모두 닫힌 채 시작한다): 지난 그리기의 목록 · 묻는 충돌은 창을 닫아도 남는다.
    SW_AUTOMATION_ANY_PANEL_WATCH( editorPreferencesVisibleSections, "Editor.PreferencesVisibleSections", "Sections the Preferences window listed in the last frame (after its search)",
                                   PreferencesPanel, &PreferencesPanel::getVisibleSectionCount, Simulation );
    SW_AUTOMATION_WATCH( editorPreferencesSavedKeyCount, "Editor.PreferencesSavedKeyCount", "Keys saved in EditorPreferences.json (only values that differ from the defaults)",
                         &tryGetPreferencesSavedKeyCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorShortcutConflictCount, "Editor.ShortcutConflictCount", "Conflicts the Keyboard Shortcuts window is asking about", ShortcutsPanel,
                                   &ShortcutsPanel::getPendingConflictCount, Simulation );
    SW_AUTOMATION_WATCH( editorShortcutOverrideCount, "Editor.ShortcutOverrideCount", "Commands whose shortcut the user changed",
                         &tryGetShortcutOverrideCount, Simulation );
} // namespace sw::editor

/**
 * @file InputMapWatches.cpp
 * @brief Input Map 편집기 패널의 자동화 감시 값입니다 — `Editor.InputMapBindingCount` · `Editor.InputMapSelectedTrigger` · `Editor.InputMapConflict`.
 * @details 감시 값 레지스트리(`Engine/Automation/Watch`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 하며 대상 id 를 정하는 시나리오용 전역 변수는
 *          `EditorWatchState.h` 에 있습니다.
 */
#include "pch.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/Model/EditorWatchState.h"
#include "Editor/Panels/InputMap/InputMapPanel.h"

namespace sw::editor
{
    namespace
    {
        /** @brief Input Map Editor 값 하나를 읽습니다. 0 은 선택한 액션의 바인딩 수, 1 은 그 0번 바인딩의 발화 규칙, 2 는 충돌 수입니다. 패널이 없거나 선택한 액션이 없으면 값을 내지 않습니다. */
        [[nodiscard]] bool tryGetInputMapValue( uint32 which, float64& outValue )
        {
            const EditorPanelRegistrySubsystem* pPanels = getWatchPanelManager( __func__ );
            const InputMapPanel*                pPanel  = pPanels != nullptr ? pPanels->findPanel<InputMapPanel>() : nullptr;
            if ( pPanel == nullptr )
                return false;
            uint32 value{ 0 };
            if ( which == 2 )
                value = pPanel->getConflictCount();
            else if ( ( which == 0 ? pPanel->readSelectedBindingCount( value ) : pPanel->readSelectedTrigger( value ) ) == false )
                return false;
            outValue = static_cast<float64>( value );
            return true;
        }

        [[nodiscard]] bool tryGetInputMapBindingCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetInputMapValue( 0, outValue );
        }

        [[nodiscard]] bool tryGetInputMapSelectedTrigger( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetInputMapValue( 1, outValue );
        }

        [[nodiscard]] bool tryGetInputMapConflicts( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetInputMapValue( 2, outValue );
        }
    } // namespace

    SW_AUTOMATION_WATCH( editorInputMapBindingCount, "Editor.InputMapBindingCount", "Bindings of the action selected in the Input Map Editor",
                         &tryGetInputMapBindingCount, Simulation );
    SW_AUTOMATION_WATCH( editorInputMapSelectedTrigger, "Editor.InputMapSelectedTrigger", "ActionTrigger number of binding 0 of the selected Input Map action",
                         &tryGetInputMapSelectedTrigger, Simulation );
    SW_AUTOMATION_WATCH( editorInputMapConflicts, "Editor.InputMapConflicts", "Binding conflicts the Input Map Editor found (same key, same layer, two actions)",
                         &tryGetInputMapConflicts, Simulation );
} // namespace sw::editor

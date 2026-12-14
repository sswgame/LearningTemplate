#include "pch.h"

#include "Editor/Common/EditorSelfTestCase.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Panels/GlobalVariables/GlobalVariablesPanel.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( GlobalVariablesSelfTests )

    namespace
    {
        struct GlobalVariablesSelfTestsInternal
        {
            // ------------------------------------------------------------------------------
            // globalVariables.groupsStack: 모듈별 그룹 테이블은 자기 행 수만큼만 차지한다. 그룹 테이블이 혼자 스크롤하면 패널 높이를 다 차지해서
            // 다음 모듈이 바깥 스크롤 아래로 밀려난다. 이 프레임에 그려진 변수 테이블(Pin 에서 Reset 까지 다섯 열)이 둘 이상이고, 어느 것도 자기 스크롤 창이 없어야 한다.
            // ------------------------------------------------------------------------------
            static test::TestStep runGlobalVariableGroupsStack( test::TestStepContext& context )
            {
                constexpr const utf8* kPanelID      = GlobalVariablesPanel::kPanelID;
                constexpr uint32      kMaxStepCount = 30;

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                {
                    (void)editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kPanelID, true );
                    return test::TestStep::Continue;
                }

                ImGuiContext& imguiContext = *ImGui::GetCurrentContext();
                uint32        tableCount{ 0 };
                uint32        scrollingTableCount{ 0 };
                for ( int32 tableIndex = 0; tableIndex < imguiContext.Tables.GetMapSize(); ++tableIndex )
                {
                    ImGuiTable* pTable            = imguiContext.Tables.TryGetMapData( tableIndex );
                    const bool  bNotMatchingTable = pTable == nullptr || pTable->LastFrameActive != imguiContext.FrameCount || pTable->ColumnsCount != 5;
                    if ( bNotMatchingTable )
                        continue;
                    const string_view firstName{ ImGui::TableGetColumnName( pTable, 0 ) };
                    const string_view lastName{ ImGui::TableGetColumnName( pTable, 4 ) };
                    if ( firstName != "Pin" || lastName != "Reset" )
                        continue;
                    ++tableCount;
                    if ( pTable->InnerWindow != pTable->OuterWindow )
                        ++scrollingTableCount;
                }
                if ( tableCount < 2 && stepIndex < kMaxStepCount )
                    return test::TestStep::Continue; // 패널이 처음 그려지기를 기다린다
                (void)context.expect( tableCount >= 2, "the global variables panel did not draw two module groups" );
                (void)context.expect( scrollingTableCount == 0, "a module group table scrolls on its own and takes the whole panel height" );
                (void)editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( kPanelID, false );
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_TEST_FILE_END()
} // namespace sw::editor

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( GlobalVariablesSelfTests )

    SW_EDITOR_SELF_TEST( globalVariables, groupsStack, &GlobalVariablesSelfTestsInternal::runGlobalVariableGroupsStack )

    SW_TEST_FILE_END()
} // namespace sw::editor

#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/EditorSelfTestCase.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Panel/Model/EditorPanelTitles.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Panels/Animation/AnimationRewindPanel.h"
#include "Editor/Panels/DataTable/DataTablePanel.h"
#include "Editor/Panels/GlobalVariables/GlobalVariablesPanel.h"
#include "Editor/Panels/InputMap/InputMapPanel.h"
#include "Editor/Panels/RenderTarget/RenderTargetPanel.h"
#include "Editor/Panels/Scene/HistoryPanel.h"
#include "Editor/Panels/UserSettings/UserSettingsPanel.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( PanelToolWindowSelfTests )

    namespace
    {
        struct PanelToolWindowSelfTestsInternal
        {
            // ------------------------------------------------------------------------------
            // panels.toolWindowsOpenAtAUsableSize: 기본 도킹이 없는 도구 창은 닫힌 채 시작하고, 열면 쓸 수 있는 크기로 주 뷰포트 안에 뜬다.
            // 크기를 정하지 않은 도구 창은 내용 크기로 열려서 Data Table 은 높이가 100 px 가 되고, User Settings 는 값 입력란의 폭이 0 이 된다. Input Map Editor 도 시작할 때 닫혀 있어야 한다.
            // 자체 테스트는 레이아웃을 저장하거나 복원하지 않으므로 이 실행에서 처음 만드는 창에 처음 크기가 적용된다.
            // ------------------------------------------------------------------------------
            // UI Preview 는 `.ui.xml` 에셋을 여는 패널이라(종류 `UIDocumentAsset`) 기본 배치가 다른 에셋 패널처럼 가운데 영역에 도킹한다 — 여기 넣지 않는다.
            static constexpr const utf8* kArrFloatingToolPanelID[] = { HistoryPanel::kPanelID, GlobalVariablesPanel::kPanelID, RenderTargetPanel::kPanelID,
                                                                       AnimationRewindPanel::kPanelID, DataTablePanel::kPanelID, InputMapPanel::kPanelID,
                                                                       UserSettingsPanel::kPanelID };

            /** @brief 도구 창 테스트의 진행 상태입니다. */
            struct ToolWindowTestState
            {
                ToolWindowTestState()
                    : _panelIndex{ 0 }
                    , _openStep{ 0 }
                    , _bWasOpen{ SW_FALSE }
                {
                }

                static test::TestStep runToolWindowsOpenAtAUsableSize( test::TestStepContext& context )
                {
                    constexpr uint32  kPanelCount         = static_cast<uint32>( sizeof( kArrFloatingToolPanelID ) / sizeof( kArrFloatingToolPanelID[0] ) );
                    constexpr uint32  kStabilityStepCount = 3; ///< 연 뒤 창이 만들어지고 크기가 자리 잡기까지
                    constexpr float32 kMinUsableWidth     = 400.0f;
                    constexpr float32 kMinUsableHeight    = 300.0f;
                    constexpr float32 kViewportRatio      = 0.9f; ///< `EditorChrome::setNextPanelSize` 가 자르는 비율
                    constexpr float32 kEdgeTolerancePx    = 1.0f;

                    ToolWindowTestState& probe     = context.getTestState<ToolWindowTestState>();
                    const ImGuiViewport* pViewport = ImGui::GetMainViewport();
                    if ( context.expect( pViewport != nullptr, "no main viewport" ) == false )
                        return test::TestStep::Done;
                    EditorPanelRegistrySubsystem& panelManager = editor::getSubsystem<EditorPanelRegistrySubsystem>();
                    const uint32                  stepIndex    = context.getStepIndex();

                    if ( stepIndex == 0 )
                    {
                        // 처음 열림은 레지스트리가 만드는 새 인스턴스로 판단한다. 실행 중인 패널은 앞 테스트나 사용자가 열었을 수 있다.
                        for ( const utf8* pPanelID : kArrFloatingToolPanelID )
                        {
                            const EditorPanelRegistration* pRegistration = NamedEntryRegistry<EditorPanelRegistration>::find( pPanelID );
                            if ( context.expect( pRegistration != nullptr, "a floating tool panel is not registered" ) == false )
                                continue;
                            const unique_ptr<EditorPanel> pFresh = pRegistration->_pCreate();
                            string                        what{ "a floating tool panel starts open: " };
                            what += pPanelID;
                            (void)context.expect( pFresh != nullptr && pFresh->isOpen() == false, what.c_str() );
                        }
                    }

                    if ( probe._panelIndex >= kPanelCount )
                        return test::TestStep::Done;

                    const utf8*  pPanelID = kArrFloatingToolPanelID[probe._panelIndex];
                    EditorPanel* pPanel   = panelManager.findPanelByID( pPanelID );
                    if ( pPanel == nullptr )
                    {
                        ++probe._panelIndex;
                        return test::TestStep::Continue;
                    }
                    if ( probe._openStep == 0 )
                    {
                        probe._bWasOpen = pPanel->isOpen() ? SW_TRUE : SW_FALSE;
                        probe._openStep = stepIndex + 1; // 0 은 "아직 열지 않음" 이다
                        (void)panelManager.setPanelOpen( pPanelID, true );
                        return test::TestStep::Continue;
                    }
                    if ( stepIndex + 1 - probe._openStep < kStabilityStepCount )
                        return test::TestStep::Continue;

                    const float32                           dpiScale  = EditorThemeUtil::getDPIScale();
                    const float32                           minWidth  = MathUtil::min( kMinUsableWidth * dpiScale, pViewport->WorkSize.x * kViewportRatio );
                    const float32                           minHeight = MathUtil::min( kMinUsableHeight * dpiScale, pViewport->WorkSize.y * kViewportRatio );
                    const ImGuiWindow*                      pWindow   = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( pPanel->getPanelTitle() ).c_str() );
                    fixed_string<constant::buffer::kMax256> what;
                    what.assignFormatTruncated( "%#: the tool window was not created", pPanelID );
                    if ( context.expect( pWindow != nullptr, what.c_str() ) )
                    {
                        what.assignFormatTruncated( "%#: the tool window opened too small (%#x%# < %#x%#%#", pPanelID, static_cast<int32>( pWindow->Size.x ),
                                      static_cast<int32>( pWindow->Size.y ), static_cast<int32>( minWidth ), static_cast<int32>( minHeight ), pWindow->DockIsActive ? ", docked)" : ")" );
                        (void)context.expect( pWindow->Size.x >= minWidth && pWindow->Size.y >= minHeight, what.c_str() );
                        const bool bInsideViewport = pViewport->Pos.x - kEdgeTolerancePx <= pWindow->Pos.x && pViewport->Pos.y - kEdgeTolerancePx <= pWindow->Pos.y &&
                                                     pWindow->Pos.x + pWindow->Size.x <= pViewport->Pos.x + pViewport->Size.x + kEdgeTolerancePx &&
                                                     pWindow->Pos.y + pWindow->Size.y <= pViewport->Pos.y + pViewport->Size.y + kEdgeTolerancePx;
                        what.assignFormatTruncated( "%#: the tool window does not fit in the main viewport", pPanelID );
                        (void)context.expect( bInsideViewport, what.c_str() );
                    }
                    (void)panelManager.setPanelOpen( pPanelID, probe._bWasOpen == SW_TRUE );
                    ++probe._panelIndex;
                    probe._openStep = 0;
                    return test::TestStep::Continue;
                }

            private:
                uint32 _panelIndex;
                uint32 _openStep;
                uint8  _bWasOpen : 1;
            };
        };
    } // namespace

    SW_TEST_FILE_END()
} // namespace sw::editor

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( PanelToolWindowSelfTests )

    SW_EDITOR_SELF_TEST( panels, toolWindowsOpenAtAUsableSize, &PanelToolWindowSelfTestsInternal::ToolWindowTestState::runToolWindowsOpenAtAUsableSize )

    SW_TEST_FILE_END()
} // namespace sw::editor

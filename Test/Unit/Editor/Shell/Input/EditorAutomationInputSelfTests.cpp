#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/FormatString.h"

#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Framework/ScopedAllocationCount.h"
#include "Unit/Editor/Shell/Input/EditorAutomationInputTestAccess.h"

#include <imgui.h>
#include <imgui_internal.h>

// 에디터 자체 테스트 중 포인터 호버를 흉내 내는 테스트들이다(툴팁 지연 · 레이블 가림 판정). EditorAutomationInput 이 다음 프레임의 ImGui 입력 큐에 넣는다.
// 플랫폼 백엔드가 프레임마다 실제 커서를 넣을 수 있으므로, 호버는 그 단계마다 레이블 위로 다시 옮긴 뒤 넣는다. 클릭 · 타이핑 케이스는 대상 창의 Tests 에 있다.

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( EditorAutomationInputSelfTests )

    namespace
    {
        struct EditorAutomationInputSelfTestsInternal
        {
            /** @brief 툴팁 지연(ImGuiHoveredFlags_DelayShort)을 기다리는 단계의 상한입니다. 실행기의 테스트당 상한(300)보다 작습니다. */
            static constexpr uint32 kMaxTooltipWaitStep = 240;

            // --------------------------------------------------------------------------------------------------
            // input.tooltipOnHover: 마우스를 버튼 위에 두면 툴팁 창이 뜬다. EditorWidgets::drawTooltip 의 지연도 포함한다
            // --------------------------------------------------------------------------------------------------
            static bool isAnyTooltipShown()
            {
                const ImGuiContext* pImGui = ImGui::GetCurrentContext();
                if ( pImGui == nullptr )
                    return false;
                for ( const ImGuiWindow* pWindow : pImGui->Windows )
                {
                    const bool bActiveTooltipWindow = pWindow != nullptr && ( pWindow->Flags & ImGuiWindowFlags_Tooltip ) != 0 && pWindow->Active;
                    if ( bActiveTooltipWindow )
                        return true;
                }
                return false;
            }

            static test::TestStep runTooltipOnHover( test::TestStepContext& context )
            {
                // 테스트가 그리는 창 하나다. 패널 배치와 무관하게 항상 같은 위치이고 맨 위에 있다.
                // 주 뷰포트 안에 둔다. 데스크톱 좌표 (40, 300) 은 창 밖일 수 있고, 그러면 창이 자기 플랫폼 창(뷰포트)으로 떠서 호버가 실제 커서를 따른다.
                const ImGuiViewport* pMainViewport = ImGui::GetMainViewport();
                ImGui::SetNextWindowViewport( pMainViewport->ID );
                ImGui::SetNextWindowPos( ImVec2( pMainViewport->WorkPos.x + 40.0f, pMainViewport->WorkPos.y + 300.0f ), ImGuiCond_Always );
                ImGui::SetNextWindowSize( ImVec2( 240.0f, 120.0f ), ImGuiCond_Always );
                ImGui::SetNextWindowFocus();
                const bool bVisible = ImGui::Begin( "Self Test Tooltip Probe##EditorSelfTestTooltipProbe", nullptr,
                                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking );
                if ( bVisible )
                {
                    (void)EditorWidgets::drawButton( { EditorButtonType::Text, "Hover me##SelfTestTooltip" } );
                    EditorAutomationTags::record( "selftest.tooltipButton" );
                    // 위젯마다 프레임마다 불린다 — 이미 있는 레이블을 다시 적을 때는 키 글을 새로 만들지 않는다(짧은 글 버퍼를 넘는 이름으로 본다).
                    const test::ScopedAllocationCount allocations;
                    EditorAutomationTags::record( "selftest.tooltipButton.recordedAgainWithoutNewKeyText" );
                    const bool bAllocatedAgain = context.getStepIndex() > 0 && allocations.getCount() != 0;
                    (void)context.expect( bAllocatedAgain == false, "recording an existing mark allocated" );
                    EditorWidgets::drawTooltip( "self-test tooltip" );
                }
                const bool bShown = bVisible && isAnyTooltipShown();

                ImGui::End();

                const uint32 stepIndex = context.getStepIndex();
                if ( stepIndex == 0 )
                    return test::TestStep::Continue; // 레이블이 생기도록 한 번 그린다
                if ( bShown && stepIndex > 1 )
                {
                    sw::editor::EditorAutomationInputTestAccess::moveMouseAway();
                    return test::TestStep::Done;
                }
                if ( stepIndex >= kMaxTooltipWaitStep )
                {
                    (void)context.expect( false, "hovering the button never opened its tooltip" );
                    sw::editor::EditorAutomationInputTestAccess::moveMouseAway();
                    return test::TestStep::Done;
                }
                // 지연 동안 마우스를 버튼 위에 붙잡아 둔다(입구가 그 점에 누가 닿는지도 판정한다 — 가려졌으면 덮은 창의 툴팁을 기다리지 않는다).
                string              coverName;
                const EditorTagHit hit = EditorAutomationInput::hoverMark( "selftest.tooltipButton", float2{ 0.5f, 0.5f }, coverName );
                if ( hit == EditorTagHit::Missing || hit == EditorTagHit::Covered )
                {
                    fixed_string<constant::buffer::kMax256> what;
                    if ( hit == EditorTagHit::Missing )
                        what = "the probe button left no mark";
                    else
                        formatstring( what, "the probe button is covered by window '%#'", coverName );
                    (void)context.expect( false, what.c_str() );
                    sw::editor::EditorAutomationInputTestAccess::moveMouseAway();
                    return test::TestStep::Done;
                }
                return test::TestStep::Continue;
            }

            // --------------------------------------------------------------------------------------------------
            // input.coveredMarkHitTest: 같은 창의 자식 오버레이가 덮은 레이블은 "가려짐", 덮지 않은 레이블 · 레이블이 담은 자식 창은 "닿음" 이다(`EditorAutomationInput::hoverMark`)
            // --------------------------------------------------------------------------------------------------
            /** @brief 지금 조준하는 레이블과 그 판정을 기다린 프레임 수입니다. */
            struct HitTestState
            {
                uint32 _caseIndex{ 0 };
                uint32 _waitSteps{ 0 };
            };

            /** @brief 가림 판정을 기다리는 단계의 상한입니다(포인터 도착 + 그 프레임의 표본 — 보통 두세 프레임). */
            static constexpr uint32 kMaxHitWaitStep = 30;
            /** @brief 프로브 창의 주 뷰포트 작업 영역 안 자리 · 크기와 그 안 위젯 크기입니다(px). 덮개는 덮일 버튼 가운데를 덮되 버튼 밖으로 나간다. */
            static constexpr ImVec2 kHitProbeWindowOffset{ 40.0f, 300.0f };
            static constexpr ImVec2 kHitProbeWindowSize{ 320.0f, 220.0f };
            static constexpr ImVec2 kHitProbeWidgetSize{ 120.0f, 40.0f };
            static constexpr ImVec2 kHitProbeCoverOffset{ 40.0f, 10.0f };
            static constexpr ImVec2 kHitProbeCoverSize{ 200.0f, 30.0f };

            /** @brief 프로브 창 하나를 그립니다: 덮일 버튼 위에 자식 창(씬 뷰 하단 툴바와 같은 오버레이), 덮이지 않은 버튼, 자식 창을 담은 레이블. */
            static void drawHitTestProbeWindow()
            {
                const ImGuiViewport* pMainViewport = ImGui::GetMainViewport();
                ImGui::SetNextWindowViewport( pMainViewport->ID );
                ImGui::SetNextWindowPos( ImVec2( pMainViewport->WorkPos.x + kHitProbeWindowOffset.x, pMainViewport->WorkPos.y + kHitProbeWindowOffset.y ), ImGuiCond_Always );
                ImGui::SetNextWindowSize( kHitProbeWindowSize, ImGuiCond_Always );
                ImGui::SetNextWindowFocus();
                if ( ImGui::Begin( "Self Test Hit Probe##EditorSelfTestHitProbe", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking ) )
                {
                    (void)EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( "Covered##SelfTestHit", EditorSize::measured( kHitProbeWidgetSize ) ) );
                    EditorAutomationTags::record( "selftest.hit.covered" );
                    const ImVec2 coveredMin = ImGui::GetItemRectMin();
                    (void)EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( "Open##SelfTestHit", EditorSize::measured( kHitProbeWidgetSize ) ) );
                    EditorAutomationTags::record( "selftest.hit.open" );
                    {
                        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##SelfTestHitContent", EditorSize::measured( kHitProbeWidgetSize.x, kHitProbeWidgetSize.y ), ImGuiChildFlags_Borders );
                        ImGui::TextUnformatted( "content" );
                    }
                    EditorAutomationTags::record( "selftest.hit.content" );
                    // 덮개는 버튼 뒤에 같은 창의 자식으로 그린다 — 씬 뷰 오버레이 툴바(`EditorViewportClient::Overlays::drawBar`)와 같은 모양이다.
                    // 버튼 가운데를 덮되 버튼 사각형 밖으로 나가게 둔다 — 레이블 안에 든 자식 창은 레이블이 담은 내용으로 치기 때문이다.
                    ImGui::SetCursorScreenPos( ImVec2( coveredMin.x + kHitProbeCoverOffset.x, coveredMin.y + kHitProbeCoverOffset.y ) );
                    const ScopedEditorChild childScope = EditorWidgets::beginChild( "##SelfTestHitCover", EditorSize::measured( kHitProbeCoverSize.x, kHitProbeCoverSize.y ), ImGuiChildFlags_Borders );
                    ImGui::TextUnformatted( "cover" );
                }
                ImGui::End();
            }

            static test::TestStep runCoveredMarkHitTest( test::TestStepContext& context )
            {
                struct HitCase
                {
                    const utf8*   _pMark;
                    EditorTagHit _expected;
                };
                constexpr HitCase kArrCase[] = {
                    {"selftest.hit.covered",   EditorTagHit::Covered},
                    {   "selftest.hit.open", EditorTagHit::Reachable},
                    {"selftest.hit.content", EditorTagHit::Reachable},
                };
                drawHitTestProbeWindow();
                if ( context.getStepIndex() == 0 )
                    return test::TestStep::Continue; // 레이블이 생기도록 한 번 그린다
                HitTestState& testState = context.getTestState<HitTestState>();
                if ( testState._caseIndex >= SW_COUNT_OF( kArrCase ) )
                {
                    sw::editor::EditorAutomationInputTestAccess::moveMouseAway();
                    return test::TestStep::Done;
                }
                const HitCase&      hitCase = kArrCase[testState._caseIndex];
                string              coverName;
                const EditorTagHit hit = EditorAutomationInput::hoverMark( hitCase._pMark, float2{ 0.5f, 0.5f }, coverName );
                if ( context.expect( hit != EditorTagHit::Missing, "the hit probe window left no mark" ) == false )
                {
                    sw::editor::EditorAutomationInputTestAccess::moveMouseAway();
                    return test::TestStep::Done;
                }
                if ( hit == EditorTagHit::Pending && ++testState._waitSteps < kMaxHitWaitStep )
                    return test::TestStep::Continue;
                StringBuilder<constant::buffer::kMax256> whatBuilder;
                whatBuilder.appendFormat( "hover '%#' judged %# (cover '%#'), expected %#", hitCase._pMark, static_cast<uint32>( hit ), coverName.c_str(),
                                          static_cast<uint32>( hitCase._expected ) );
                const string what{ whatBuilder.view() };
                (void)context.expect( hit == hitCase._expected, what.c_str() );
                ++testState._caseIndex;
                testState._waitSteps = 0;
                return test::TestStep::Continue;
            }
        };
    } // namespace

    SW_EDITOR_SELF_TEST( input, tooltipOnHover, &EditorAutomationInputSelfTestsInternal::runTooltipOnHover )
    SW_EDITOR_SELF_TEST( input, coveredMarkHitTest, &EditorAutomationInputSelfTestsInternal::runCoveredMarkHitTest )

    SW_TEST_FILE_END()
} // namespace sw::editor

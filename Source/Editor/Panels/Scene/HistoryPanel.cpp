#include "pch.h"

#include "Editor/Panels/Scene/HistoryPanel.h"

#include "Core/Foundation/Constants.h"
#include "Core/Log/LogOnce.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorVirtualList.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include "Engine/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct HistoryPanelInternal
        {
            /** @brief 지금 위치 표시입니다. 선택과 같은 뜻이라 강조색이다(앱 화면 규칙 — 강조색은 데이터 · 선택에만, 예전 고정 초록은 테마를 따르지 않았다). */
            static Color getCurrentMarker() { return SW_THEME_COLOR( "Base", "Accent" ); }
            /** @brief 되돌린(다시 실행할 수 있는) 항목의 흐린 글입니다. */
            static Color getUndoneText() { return SW_THEME_COLOR( "Base", "TextMuted" ); }

            /** @brief 위쪽 막대(실행 취소 · 다시 실행 · 지우기 · 위치 표시)를 그립니다. */
            static void drawToolbar( const HistoryViewState& state, HistoryViewModel& viewModel )
            {
                const size_t commandCount = state._listLabel.size();
                const size_t currentIndex = state._currentIndex;
                const bool   bCanUndo     = state._bCanUndo;
                const bool   bCanRedo     = state._bCanRedo;

                // 상단 툴바: 실행 취소 · 다시 실행 · 기록 지우기. 글 단추("Undo (Ctrl+Z)")는 좁은 도크에서 잘려 아이콘 + 툴팁으로 둔다(언리얼 Undo History · 유니티 툴바와 같은 모양).
                // 막힌 단추는 왜 막혔는지 툴팁에 쓴다.
                if ( const EditorChromeScope toolbar = EditorChrome::beginToolbar( "##HistoryToolbar" ) )
                {
                    EditorButtonDesc undoButton{ EditorButtonShape::Icon, "##historyUndo", false, SW_EDITOR_ICON( "Undo" ), SW_LOCKEY( "EditorScene", "HistoryUndo" ) };
                    undoButton._pDisabledReason = bCanUndo ? nullptr : SW_LOCKEY( "EditorScene", "HistoryNothingToUndo" );
                    if ( EditorWidgets::drawButton( undoButton ) )
                        viewModel.undo();
                    EditorAutomationMarks::record( "history.undo" );
                    ImGui::SameLine();
                    EditorButtonDesc redoButton{ EditorButtonShape::Icon, "##historyRedo", false, SW_EDITOR_ICON( "Redo" ), SW_LOCKEY( "EditorScene", "HistoryRedo" ) };
                    redoButton._pDisabledReason = bCanRedo ? nullptr : SW_LOCKEY( "EditorScene", "HistoryNothingToRedo" );
                    if ( EditorWidgets::drawButton( redoButton ) )
                        viewModel.redo();
                    EditorAutomationMarks::record( "history.redo" );
                    ImGui::SameLine();
                    EditorButtonDesc clearButton{ EditorButtonShape::Icon, "##historyClear", false, SW_EDITOR_ICON( "Trash" ), SW_LOCKEY( "EditorScene", "HistoryClear" ) };
                    clearButton._pDisabledReason = commandCount > 0 ? nullptr : SW_LOCKEY( "EditorScene", "HistoryNothingToUndo" );
                    if ( EditorWidgets::drawButton( clearButton ) )
                        viewModel.clear();
                    EditorAutomationMarks::record( "history.clear" );

                    ImGui::SameLine();
                    EditorWidgets::drawCountLabel( static_cast<uint32>( currentIndex ), static_cast<uint32>( commandCount ) );
                }
            }

            /** @brief 명령 내역 테이블을 그립니다. 줄을 누르면 그 시점으로 이동합니다. */
            static void drawTable( const HistoryViewState& state, HistoryViewModel& viewModel )
            {
                const size_t commandCount = state._listLabel.size();
                const size_t currentIndex = state._currentIndex;

                // 명령 히스토리 리스트 테이블
                // 줄무늬 바탕은 두지 않는다(앱 화면 규칙 — 행은 간격으로 가른다).
                if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "HistoryTable",
                                                                                     {
                                                                                         EditorTableColumn::fixed( "Step", EditorWidth::px( EditorPx{ 50.0f }
                                                                                            ) ),
                                                                                         EditorTableColumn::fixed( "Status", EditorWidth::px( EditorPx{ 30.0f }
                                                                                            ) ),
                                                                                         { "Action", ImGuiTableColumnFlags_WidthStretch }
                },
                                                                                     ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY ) )
                {

                    // 0번 엔트리: 초기 상태 (Initial State)
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled( "#0" );
                    ImGui::TableNextColumn();
                    if ( currentIndex == 0 )
                        ImGui::TextColored( EditorColorUtil::toImVec4( HistoryPanelInternal::getCurrentMarker() ), ">" );
                    else
                        ImGui::TextUnformatted( "" );
                    ImGui::TableNextColumn();
                    const bool bZeroSelected = ( currentIndex == 0 );
                    if ( EditorWidgets::drawSelectable( { EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EditorScene", "HistoryInitialState" ), "entry0" ), bZeroSelected, EditorSelectableFlags::SpanAllColumns } ) )
                        viewModel.jumpTo( 0 );
                    EditorAutomationMarks::record( "history.step.0" );

                    // 각 명령 엔트리 (1..commandCount)
                    // 줄 수는 되돌리기 한도까지라 묶여 있지만 그 한도가 설정 값이다 — 보이는 줄만 그린다(공용 가상화 위젯)
                    EditorVirtualList virtualList( static_cast<int32>( commandCount ) );
                    while ( virtualList.step() )
                    {
                        for ( size_t commandIndex = static_cast<size_t>( virtualList.getBegin() ); commandIndex < static_cast<size_t>( virtualList.getEnd() ); ++commandIndex )
                        {
                            const size_t stepNum       = commandIndex + 1;
                            const bool   bIsActiveHead = ( stepNum == currentIndex );
                            const bool   bIsUndone     = ( stepNum > currentIndex );

                            ImGui::TableNextRow();
                            ImGui::TableNextColumn();
                            if ( bIsUndone )
                                ImGui::TextDisabled( "#%zu", stepNum );
                            else
                                ImGui::Text( "#%zu", stepNum );

                            ImGui::TableNextColumn();
                            if ( bIsActiveHead )
                                ImGui::TextColored( EditorColorUtil::toImVec4( HistoryPanelInternal::getCurrentMarker() ), ">" );
                            else
                                ImGui::TextUnformatted( "" );

                            ImGui::TableNextColumn();
                            // 명령 이름은 ImGui 라벨로 쓰지 않는다 — "##" 가 포함된 이름은 그 뒤가 숨겨진다. 라벨 없는 줄 위에 글을 따로 그린다.
                            const utf8* pCommandLabel = state._listLabel[commandIndex].c_str(); // 이름이 없는 명령은 ViewModel 이 "Command" 로 채운다

                            EditorStyleScope textColor;
                            if ( bIsUndone )
                                textColor.push( EditorStyleColor{ ImGuiCol_Text, HistoryPanelInternal::getUndoneText() } );

                            const EditorIDScope idScope( static_cast<int32>( stepNum ) );
                            if ( EditorWidgets::drawSelectable( { "##step", bIsActiveHead, EditorSelectableFlags::SpanAllColumns } ) )
                                viewModel.jumpTo( stepNum );
                            EditorAutomationMarks::recordFormat( "history.step.%#", stepNum ); // 시나리오가 그 시점으로 되돌린다
                            ImGui::SameLine( 0.0f, 0.0f );
                            ImGui::TextUnformatted( pCommandLabel );
                        }
                    }
                }
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_PANEL( HistoryPanel, HistoryPanel::kPanelID, EditorPanelCategory::Tool, 700 );

    HistoryPanel::HistoryPanel()
        : EditorPanel( EditorPanelOpenState::Closed ) // 필요할 때 여는 도구라 닫힌 채 시작한다
        , _viewModel{}
        , _viewState{}
    {
    }

    void HistoryPanel::drawContent()
    {
        gatherViewState( _viewModel, _viewState );
        if ( _viewState._bAvailable == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorScene", "CommandStackUnavailable" ) );
            return;
        }

        HistoryPanelInternal::drawToolbar( _viewState, _viewModel );

        ImGui::Separator();

        HistoryPanelInternal::drawTable( _viewState, _viewModel );
    }
} // namespace sw::editor

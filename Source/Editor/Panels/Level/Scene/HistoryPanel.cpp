#include "pch.h"

#include "Editor/Panels/Level/Scene/HistoryPanel.h"

#include "Core/Base/Constants.h"
#include "Core/Log/LogOnce.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Commands/EditorCommandIDs.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct HistoryPanelInternal
        {
            static constexpr float32 kStepColumnWidth   = 50.0f; ///< 논리 px
            static constexpr float32 kStatusColumnWidth = 30.0f;

            /** @brief 지금 위치 표시입니다. 선택과 같은 뜻이라 강조색이다(앱 화면 규칙 — 강조색은 데이터 · 선택에만, 예전 고정 초록은 테마를 따르지 않았다). */
            static Color getCurrentMarkerColor() { return SW_THEME_COLOR( "Base", "Accent" ); }
            /** @brief 되돌린(다시 실행할 수 있는) 항목의 흐린 글입니다. */
            static Color getUndoneTextColor() { return SW_THEME_COLOR( "Base", "TextMuted" ); }

            /** @brief 위쪽 막대(실행 취소 · 다시 실행 · 지우기 · 위치 표시)를 그립니다. */
            static void drawToolbar( const HistoryViewState& state, HistoryViewModel& viewModel )
            {
                const size_t commandCount = state._listLabel.size();
                const size_t currentIndex = state._currentIndex;
                const bool   bCanUndo     = state._bCanUndo;
                const bool   bCanRedo     = state._bCanRedo;

                // 상단 툴바: 실행 취소 · 다시 실행 · 기록 지우기. 글 단추("Undo (Ctrl+Z)")는 좁은 도크에서 잘려 아이콘 + 툴팁으로 둔다(언리얼 Undo History · 유니티 툴바와 같은 모양).
                // 막힌 단추는 왜 막혔는지 툴팁에 쓴다.
                if ( const ScopedEditorChrome toolbar = EditorChrome::beginToolbar() )
                {
                    EditorWidgets::ButtonDesc undoButton{ EditorButtonType::Icon, "##historyUndo", false, SW_EDITOR_ICON( "Undo" ), SW_LOCKEY( "EditorScene", "HistoryUndo" ) };
                    undoButton._pDisabledReason = bCanUndo ? nullptr : SW_LOCKEY( "EditorScene", "HistoryNothingToUndo" );
                    undoButton._shortcut        = EditorButtonShortcut::ofCommand( EditorCommandIDs::kEditUndo );
                    if ( EditorWidgets::drawButton( undoButton ) )
                        viewModel.undo();
                    EditorAutomationTags::record( "history.undo" );
                    ImGui::SameLine();
                    EditorWidgets::ButtonDesc redoButton{ EditorButtonType::Icon, "##historyRedo", false, SW_EDITOR_ICON( "Redo" ), SW_LOCKEY( "EditorScene", "HistoryRedo" ) };
                    redoButton._pDisabledReason = bCanRedo ? nullptr : SW_LOCKEY( "EditorScene", "HistoryNothingToRedo" );
                    redoButton._shortcut        = EditorButtonShortcut::ofCommand( EditorCommandIDs::kEditRedo );
                    if ( EditorWidgets::drawButton( redoButton ) )
                        viewModel.redo();
                    EditorAutomationTags::record( "history.redo" );
                    ImGui::SameLine();
                    EditorWidgets::ButtonDesc clearButton{ EditorButtonType::Icon, "##historyClear", false, SW_EDITOR_ICON( "Trash" ), SW_LOCKEY( "EditorScene", "HistoryClear" ) };
                    clearButton._pDisabledReason = commandCount > 0 ? nullptr : SW_LOCKEY( "EditorScene", "HistoryNothingToUndo" );
                    if ( EditorWidgets::drawButton( clearButton ) )
                        viewModel.clear();
                    EditorAutomationTags::record( "history.clear" );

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
                if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "HistoryTable",
                                                                                      {
                                                                                          EditorWidgets::TableColumn::fixed( "Step", EditorWidth::px( EditorPx{ HistoryPanelInternal::kStepColumnWidth }
                                                                                             ) ),
                                                                                          EditorWidgets::TableColumn::fixed( "Status", EditorWidth::px( EditorPx{ HistoryPanelInternal::kStatusColumnWidth }
                                                                                             ) ),
                                                                                          { "Action", ImGuiTableColumnFlags_WidthStretch }
                },
                                                                                      ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY ) )
                {

                    // 0번 엔트리: 초기 상태 (Initial State)
                    drawStepRow( 0, SW_LOCKEY( "EditorScene", "HistoryInitialState" ), currentIndex, viewModel );

                    // 각 명령 엔트리 (1..commandCount)
                    // 줄 수는 되돌리기 한도까지라 묶여 있지만 그 한도가 설정 값이다 — 보이는 줄만 그린다(공용 가상화 위젯)
                    EditorVirtualList virtualList( static_cast<int32>( commandCount ) );
                    while ( virtualList.step() )
                    {
                        for ( size_t commandIndex = static_cast<size_t>( virtualList.getBegin() ); commandIndex < static_cast<size_t>( virtualList.getEnd() ); ++commandIndex )
                        {
                            // 이름이 없는 명령은 ViewModel 이 "Command" 로 채운다
                            drawStepRow( commandIndex + 1, state._listLabel[commandIndex].c_str(), currentIndex, viewModel );
                        }
                    }
                }
            }

            /** @brief 내역 줄 하나(단계 번호 · 현재 위치 표시 · 이름)입니다. 0 은 초기 상태이고, 현재 위치보다 뒤 단계는 되돌린 항목이라 흐리게 그립니다. */
            static void drawStepRow( size_t stepNumber, const utf8* pLabel, size_t currentIndex, HistoryViewModel& viewModel )
            {
                const bool bIsActiveHead = ( stepNumber == currentIndex );
                const bool bIsUndone     = ( stepNumber > currentIndex );

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if ( bIsUndone || stepNumber == 0 )
                    ImGui::TextDisabled( "#%zu", stepNumber );
                else
                    ImGui::Text( "#%zu", stepNumber );

                ImGui::TableNextColumn();
                if ( bIsActiveHead )
                    ImGui::TextColored( EditorColorUtil::toImVec4( getCurrentMarkerColor() ), ">" );
                else
                    ImGui::TextUnformatted( "" );

                ImGui::TableNextColumn();
                // 이름은 ImGui 라벨로 쓰지 않는다 — "##" 가 포함된 이름은 그 뒤가 숨겨진다. 라벨 없는 줄 위에 글을 따로 그린다.
                ScopedEditorStyle textColor;
                if ( bIsUndone )
                    textColor.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Text, getUndoneTextColor() } );

                const ScopedEditorID idScope( static_cast<int32>( stepNumber ) );
                if ( EditorWidgets::drawSelectable( { "##step", bIsActiveHead, EditorSelectableFlags::SpanAllColumns } ) )
                    viewModel.jumpTo( stepNumber );
                EditorAutomationTags::recordFormat( "history.step.%#", stepNumber ); // 시나리오가 그 시점으로 되돌린다
                ImGui::SameLine( 0.0f, 0.0f );
                ImGui::TextUnformatted( pLabel );
            }
        };
    } // namespace

    SW_EDITOR_PANEL( HistoryPanel, "History", "Lists the undo steps of the focused window and jumps to any of them", EditorPanelCategory::Session, 70, SW_EDITOR_ICON_NAME( "History" ) );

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
            drawEmptyState( SW_LOCKEY( "EditorScene", "CommandStackUnavailable" ) );
            return;
        }

        HistoryPanelInternal::drawToolbar( _viewState, _viewModel );

        ImGui::Separator();

        HistoryPanelInternal::drawTable( _viewState, _viewModel );
    }
} // namespace sw::editor

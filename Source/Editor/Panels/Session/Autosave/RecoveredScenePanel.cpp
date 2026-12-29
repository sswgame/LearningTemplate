/**
 * @file RecoveredScenePanel.cpp
 * @brief 비정상 종료 뒤 남은 자동 저장 사본을 보이고 복원 · 폐기를 받는 창입니다(언리얼의 Restore Packages 대화상자 자리).
 * @details 줄은 `RecoveredSceneViewModel::gather` 가 모으고 명령도 그쪽이 받으며, 이 창은 그리기만 한다(MVVM 계약). 후보가 있으면 기동 첫 프레임에 자동 저장이 이 창을 연다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Workspace/Layout/EditorPanelID.h"
#include "Editor/Panels/Session/Autosave/Model/RecoveredSceneViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    /** @brief 씬마다 가장 새 사본 한 줄 — 씬 · 언제 · 남은 세대 · 복원할 수 없는 이유, 그리고 Restore · Discard 입니다. 그 아래 문서 패널의 사본 줄이 같은 모양으로 온다. */
    class RecoveredScenePanel : public EditorPanel
    {
    private:
        // 두 표(씬 · 문서)가 함께 쓰는 열 크기다 — 같은 열은 같은 폭으로 줄이 맞는다. 고정 폭은 96 DPI 기준 논리 px(`EditorPx`)다.
        static constexpr float32  kNameWeight   = 2.0f;   ///< 씬 · 문서 id 열의 늘어나는 몫
        static constexpr float32  kStatusWeight = 1.6f;   ///< 상태(거절 이유) 열의 늘어나는 몫
        static constexpr EditorPx kSavedWidth{ 90.0f };   ///< "4 min ago" 열
        static constexpr EditorPx kCopiesWidth{ 56.0f };  ///< 세대 수 열(씬만)
        static constexpr EditorPx kActionWidth{ 150.0f }; ///< Restore · Discard 단추 열

        /** @brief 표 하나(씬 · 문서)의 다른 칸입니다 — 머리 · 단추 도움말 · 자동화 표시. */
        struct TableDesc
        {
            const utf8* _pTableID;
            const utf8* _pNameHeader;
            const utf8* _pRestoreTooltip;
            const utf8* _pDiscardTooltip;
            const utf8* _pRestoreMark; ///< `%#` 에 줄 번호가 든다
            const utf8* _pDiscardMark;
        };

        static const string& getRowName( const RecoveredSceneViewModel::Row& row ) { return row._sceneID; }
        static const string& getRowName( const RecoveredSceneViewModel::DocumentRow& row ) { return row._documentPath; }

        /**
         * @brief 후보 표를 그립니다 — 이름 · 언제 · (씬만) 세대 수 · 복원할 수 없는 이유, 그리고 Restore · Discard. 줄은 선과 정렬로만 나누고 수는 오른쪽 정렬이다.
         * @details 표는 내용 높이다(문서 표가 아래에 이어진다). 고른 줄 번호를 돌려주고 명령은 부른 쪽이 그린 뒤에 부른다(명령이 목록을 바꾼다).
         */
        template <typename TRow>
        static void drawTable( const vector<TRow>& listRow, const TableDesc& desc, uint32& outRestoreIndex, uint32& outDiscardIndex )
        {
            constexpr bool            kCopies     = std::is_same_v<TRow, RecoveredSceneViewModel::Row>; // 문서는 가장 새 사본 하나만 둔다
            constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
            const ScopedEditorTable   table       = kCopies ? EditorWidgets::beginHeaderTable( desc._pTableID,
                                                                                               { EditorWidgets::TableColumn::stretch( desc._pNameHeader, kNameWeight ),
                                                                                                 EditorWidgets::TableColumn::fixed( "Saved", EditorWidth::px( kSavedWidth ) ),
                                                                                                 EditorWidgets::TableColumn::fixed( "Copies", EditorWidth::px( kCopiesWidth ) ),
                                                                                                 EditorWidgets::TableColumn::stretch( "Status", kStatusWeight ),
                                                                                                 EditorWidgets::TableColumn::fixed( "", EditorWidth::px( kActionWidth ) ) },
                                                                                               kTableFlags )
                                                            : EditorWidgets::beginHeaderTable( desc._pTableID,
                                                                                               { EditorWidgets::TableColumn::stretch( desc._pNameHeader, kNameWeight ),
                                                                                                 EditorWidgets::TableColumn::fixed( "Saved", EditorWidth::px( kSavedWidth ) ),
                                                                                                 EditorWidgets::TableColumn::stretch( "Status", kStatusWeight ),
                                                                                                 EditorWidgets::TableColumn::fixed( "", EditorWidth::px( kActionWidth ) ) },
                                                                                               kTableFlags );
            if ( table.isOpen() == false )
                return;
            EditorVirtualList virtualList( static_cast<int32>( listRow.size() ) ); // 후보 수는 남은 사본이 정한다 — 보이는 줄만 그린다
            while ( virtualList.step() )
            {
                for ( int32 visibleIndex = virtualList.getBegin(); visibleIndex < virtualList.getEnd(); ++visibleIndex )
                {
                    const uint32         rowIndex = static_cast<uint32>( visibleIndex );
                    const TRow&          row      = listRow[rowIndex];
                    const ScopedEditorID idScope( visibleIndex );
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( getRowName( row ).c_str() );
                    ImGui::TableNextColumn();
                    EditorChrome::alignNextRight( ImGui::CalcTextSize( row._savedAge.c_str() ).x );
                    ImGui::TextUnformatted( row._savedAge.c_str() );
                    if constexpr ( kCopies )
                    {
                        ImGui::TableNextColumn();
                        fixed_string<constant::buffer::kMax32> copies;
                        formatstring( copies, "%#", row._copyCount );
                        EditorChrome::alignNextRight( ImGui::CalcTextSize( copies.c_str() ).x );
                        ImGui::TextUnformatted( copies.c_str() );
                    }
                    ImGui::TableNextColumn();
                    if ( row._refusal.empty() )
                        ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorAutosave", "CanRestore" ) );
                    else
                        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "%s", row._refusal.c_str() ); // 색과 함께 이유를 글로 적는다
                    ImGui::TableNextColumn();
                    {
                        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( row._refusal.empty() == false );
                        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "Restore" ) } ) )
                            outRestoreIndex = rowIndex;
                    }
                    EditorWidgets::drawTooltip( desc._pRestoreTooltip );
                    EditorAutomationTags::recordFormat( desc._pRestoreMark, rowIndex );
                    ImGui::SameLine();
                    if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdButton", "Discard" ) } ) )
                        outDiscardIndex = rowIndex;
                    EditorWidgets::drawTooltip( desc._pDiscardTooltip );
                    EditorAutomationTags::recordFormat( desc._pDiscardMark, rowIndex );
                }
            }
        }

    public:
        /** @brief 패널 id 입니다(`SW_EDITOR_PANEL` — 자동 저장이 같은 상수로 연다). */
        static constexpr const utf8* kPanelID = editorpanel::kRecoveredScene.c_str();

        /** @brief 창을 만듭니다(닫힌 채 시작한다 — 후보가 있을 때 자동 저장이 연다). */
        RecoveredScenePanel();

        /** @brief 창 제목입니다. */
        const utf8* getPanelTitle() const override { return "Recovered Work"; }

    protected:
        /** @brief 후보 표를 그립니다 — 씬 줄, 그 아래 문서 줄(감사 E-1). */
        void drawContent() override;

    private:
        RecoveredSceneViewModel::State _viewState; ///< 프레임마다 다시 채운다
    };

    SW_EDITOR_PANEL( RecoveredScenePanel, RecoveredScenePanel::kPanelID, EditorPanelCategory::Tool, RecoveredScene );

    RecoveredScenePanel::RecoveredScenePanel()
        : EditorPanel( EditorPanelOpenState::Closed ) // 후보가 있을 때 자동 저장이 연다
        , _viewState{}
    {
    }

    void RecoveredScenePanel::drawContent()
    {
        RecoveredSceneViewModel::gather( _viewState );
        if ( _viewState._listRow.empty() && _viewState._listDocumentRow.empty() )
        {
            // 빈 칸은 틀을 두고 왜 비었는지 한 문장으로 말한다
            drawEmptyState( SW_LOCKEY( "EditorAutosave", "NothingToRecover" ) );
            return;
        }
        ImGui::TextWrapped( "%s", SW_LOCKEY( "EditorAutosave", "RecoveryIntro" ) );
        uint32 restoreIndex = MathUtil::kMaxUInt32;
        uint32 discardIndex = MathUtil::kMaxUInt32;
        if ( _viewState._listRow.empty() == false )
        {
            drawTable( _viewState._listRow,
                       { "##recovered_rows", "Scene", SW_LOCKEY( "EditorAutosave", "RestoreTooltip" ), SW_LOCKEY( "EditorAutosave", "DiscardTooltip" ), "recoveredWork.restore.%#", "recoveredWork.discard.%#" },
                       restoreIndex, discardIndex );
            if ( restoreIndex != MathUtil::kMaxUInt32 )
                RecoveredSceneViewModel::restore( restoreIndex );
            else if ( discardIndex != MathUtil::kMaxUInt32 )
                RecoveredSceneViewModel::discard( _viewState._listRow[discardIndex] );
        }
        if ( _viewState._listDocumentRow.empty() == false )
        {
            ImGui::SeparatorText( SW_LOCKEY( "EditorAutosave", "DocumentsHeading" ) );
            restoreIndex = MathUtil::kMaxUInt32;
            discardIndex = MathUtil::kMaxUInt32;
            drawTable( _viewState._listDocumentRow,
                       { "##recovered_documents", "Document", SW_LOCKEY( "EditorAutosave", "RestoreDocumentTooltip" ), SW_LOCKEY( "EditorAutosave", "DiscardDocumentTooltip" ),
                         "recoveredWork.restoreDocument.%#", "recoveredWork.discardDocument.%#" },
                       restoreIndex, discardIndex );
            if ( restoreIndex != MathUtil::kMaxUInt32 )
                RecoveredSceneViewModel::restoreDocument( restoreIndex );
            else if ( discardIndex != MathUtil::kMaxUInt32 )
                RecoveredSceneViewModel::discardDocument( _viewState._listDocumentRow[discardIndex] );
        }
    }
} // namespace sw::editor

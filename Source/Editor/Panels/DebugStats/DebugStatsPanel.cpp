#include "pch.h"

#include "Editor/Panels/DebugStats/DebugStatsPanel.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Widgets/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct DebugStatsPanelInternal
        {
            static constexpr float32 kSectionColumns = 16.0f;
            static constexpr float32 kSearchColumns  = 24.0f;
            static constexpr float32 kLabelWeight    = 1.0f;
            static constexpr float32 kValueWeight    = 1.2f;
        };
    } // namespace

    SW_EDITOR_PANEL( DebugStatsPanel, DebugStatsPanel::kPanelID, EditorPanelCategory::Tool, Profiler );
    SW_EDITOR_PANEL_OPEN_COMMAND( DebugStatsOpen, "window.debugStats", DebugStatsPanel );

    DebugStatsPanel::DebugStatsPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _viewModel{}
        , _viewState{}
        , _filter{}
    {
    }

    void DebugStatsPanel::drawContent()
    {
        gatherViewState( _viewModel, _viewState, ImGui::GetIO().DeltaTime );
        if ( _viewState._listSection.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorDebugStats", "NoRows" ) );
            return;
        }
        EditorChrome::setNextItemWidthColumns( DebugStatsPanelInternal::kSectionColumns );
        const auto getSectionName = [this]( uint32 index )
        { return _viewState._listSection[index].c_str(); };
        uint32 sectionIndex = _viewState._sectionIndex;
        if ( EditorWidgets::comboIndex( "##debugStatsSection", getSectionName( sectionIndex ), static_cast<uint32>( _viewState._listSection.size() ), getSectionName, sectionIndex ) )
            _viewModel.selectSection( sectionIndex );
        ImGui::SameLine();
        if ( EditorWidgets::drawSearchField( "##debugStatsFilter", _filter, SW_LOCKEY( "EditorDebugStats", "FilterHint" ), EditorWidth::columns( DebugStatsPanelInternal::kSearchColumns ), true, "debugStats.filter" ) )
            _viewModel.setFilter( _filter.c_str() );
        drawTable();
    }

    void DebugStatsPanel::drawTable()
    {
        if ( _viewState._listRow.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorDebugStats", "NoRows" ) );
            return;
        }
        constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_Sortable | ImGuiTableFlags_SortTristate | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH |
                                           ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings;
        const EditorTableScope table = EditorWidgets::beginHeaderTable(
            "##debugStatsTable",
            { EditorTableColumn::stretch( SW_LOCKEY( "EditorDebugStats", "Line" ), DebugStatsPanelInternal::kLabelWeight ),
              EditorTableColumn::stretch( SW_LOCKEY( "EditorDebugStats", "Value" ), DebugStatsPanelInternal::kValueWeight ) },
            kFlags, EditorSize::fill() );
        if ( table.isOpen() == false )
            return;
        ImGuiTableSortSpecs* const pSortSpecs = ImGui::TableGetSortSpecs();
        if ( pSortSpecs != nullptr && pSortSpecs->SpecsDirty )
        {
            if ( pSortSpecs->SpecsCount > 0 )
            {
                const SortOrder order = pSortSpecs->Specs[0].SortDirection == ImGuiSortDirection_Descending ? SortOrder::Descending : SortOrder::Ascending;
                _viewModel.setSort( static_cast<uint32>( pSortSpecs->Specs[0].ColumnIndex ), order );
            }
            pSortSpecs->SpecsDirty = false;
        }
        for ( uint32 rowIndex = 0; rowIndex < static_cast<uint32>( _viewState._listRow.size() ); ++rowIndex )
        {
            const DebugStatsTableRow& row = _viewState._listRow[rowIndex];
            const EditorIDScope       idScope( static_cast<int32>( rowIndex ) );
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const bool bClicked = row._bLinked != SW_FALSE && EditorWidgets::drawSelectable( { row._label.c_str(), false, EditorSelectableFlags::SpanAllColumns } );
            if ( row._bLinked == SW_FALSE )
                ImGui::TextUnformatted( row._label.c_str() );
            if ( bClicked )
                (void)_viewModel.selectRow( rowIndex ); // 사라진 오브젝트면 다음 갱신에 줄이 빠진다
            ImGui::TableNextColumn();
            if ( row._bWarning != SW_FALSE )
                EditorThemeUtil::textWarning( row._value.c_str() );
            else
                ImGui::TextUnformatted( row._value.c_str() );
        }
    }
} // namespace sw::editor

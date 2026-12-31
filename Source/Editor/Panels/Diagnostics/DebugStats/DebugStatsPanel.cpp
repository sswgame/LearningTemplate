#include "pch.h"

#include "Editor/Panels/Diagnostics/DebugStats/DebugStatsPanel.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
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
        constexpr float32 kSectionColumns               = 16.0f;
        constexpr float32 kDebugStatsPanelSearchColumns = 24.0f;
        constexpr float32 kLabelWeight                  = 1.0f;
        constexpr float32 kDebugStatsPanelValueWeight   = 1.2f;
        constexpr float32 kMapColumns                   = 24.0f; ///< 지도 한 변(글자 폭 배수)
        constexpr float32 kDotRadius                    = 3.0f;
        constexpr float32 kDebugStatsPanelPickRadius    = 8.0f;
        constexpr float32 kDebugStatsPanelGraphLines    = 4.0f; ///< 그래프 높이(글 줄 수)
    } // namespace

    SW_EDITOR_PANEL( DebugStatsPanel, DebugStatsPanel::kPanelID, EditorPanelCategory::Tool, Profiler );
    SW_EDITOR_REGISTER( EditorCommandRegistration, DebugStatsOpen,
                        EditorCommandRegistration::makeWindowCommand<&EditorPanelCollectionSubsystem::runOpenCommand<DebugStatsPanel>>(
                            "window.debugStats", "Debug Stats", "Opens the debug statistics window (per system counters, search, map)",
                            EditorCommandInfo( "Tools", SW_EDITOR_ICON_NAME( "Settings" ) ).inMenu( EditorMenuType::Window, 2250 ) ) );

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
            drawEmptyState( SW_LOCKEY( "EditorDebugStats", "NoRows" ) );
            return;
        }
        drawSectionCombo();
        ImGui::SameLine();
        if ( EditorWidgets::drawSearchField( "##debugStatsFilter", _filter, SW_LOCKEY( "EditorDebugStats", "FilterHint" ), EditorWidth::columns( kDebugStatsPanelSearchColumns ), true, "debugStats.filter" ) )
            _viewModel.setFilter( _filter.c_str() );
        drawExportButtons();
        drawGraph();
        drawMap();
        drawTable();
    }

    void DebugStatsPanel::drawSectionCombo()
    {
        const uint32 sectionIndex = _viewState._sectionIndex;
        EditorChrome::setNextItemWidthColumns( kSectionColumns );
        // 섹션이 기본 목록 높이(8 줄)보다 많다 — 접힌 줄 없이 고르게 펼친다.
        const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##debugStatsSection", _viewState._listSection[sectionIndex].c_str(), ImGuiComboFlags_HeightLargest );
        EditorAutomationTags::record( "debugStats.section" );
        if ( combo.isOpen() == false )
            return;
        for ( uint32 index = 0; index < static_cast<uint32>( _viewState._listSection.size() ); ++index )
        {
            const ScopedEditorID idScope( static_cast<int32>( index ) );
            if ( EditorWidgets::drawSelectable( { _viewState._listSection[index].c_str(), index == sectionIndex } ) )
                _viewModel.selectSection( index );
            EditorAutomationTags::recordFormat( "debugStats.section.%#", _viewState._listSection[index] );
        }
    }

    void DebugStatsPanel::drawExportButtons()
    {
        if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EditorDebugStats", "Export" ), SW_LOCKEY( "EditorDebugStats", "ExportTooltip" ) ) ) )
            _viewModel.exportCSV();
        EditorAutomationTags::record( "debugStats.export" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EditorDebugStats", "ExportHistory" ), SW_LOCKEY( "EditorDebugStats", "ExportHistoryTooltip" ) ) ) )
            _viewModel.exportHistoryCSV();
        EditorAutomationTags::record( "debugStats.exportHistory" );
        if ( _viewState._exportStatus.empty() == false )
            ImGui::TextUnformatted( _viewState._exportStatus.c_str() );
    }

    void DebugStatsPanel::drawGraph()
    {
        if ( _viewState._listGraph.empty() )
            return;
        fixed_string<constant::buffer::kMax256> overlay;
        formatstring( overlay, "%# min %.2f avg %.2f max %.2f", _viewState._graphTitle.c_str(), _viewState._graphMin, _viewState._graphAverage, _viewState._graphMax );
        const float32    height = EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, kDebugStatsPanelGraphLines ) ).y;
        const float32    top    = _viewState._graphMax > 0.0f ? _viewState._graphMax : 1.0f;
        const EditorSize size{ EditorWidth::fill(), EditorHeight::measured( height ) };
        EditorWidgets::plotLines( "##debugStatsGraph", _viewState._listGraph.data(), static_cast<int32>( _viewState._listGraph.size() ), 0, overlay.c_str(), 0.0f, top, size );
    }

    void DebugStatsPanel::drawMap()
    {
        if ( _viewState._listMapDot.empty() )
            return;
        const float32 side = MathUtil::min( ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * kMapColumns );
        if ( side <= 0.0f )
            return;
        const ImVec2      origin    = ImGui::GetCursorScreenPos();
        const bool        bClicked  = EditorWidgets::invisibleButton( "##debugStatsMap", EditorSize::measured( side, side ) );
        ImDrawList* const pDrawList = ImGui::GetWindowDrawList();
        pDrawList->AddRect( origin, ImVec2( origin.x + side, origin.y + side ), ImGui::GetColorU32( ImGuiCol_Border ) );
        for ( const DebugStatsViewState::MapPoint& dot : _viewState._listMapDot )
        {
            const ImVec2 center( origin.x + dot._position._x * side, origin.y + dot._position._y * side );
            pDrawList->AddCircleFilled( center, kDotRadius, ImGui::GetColorU32( dot._levelIndex == 0 ? ImGuiCol_Text : ImGuiCol_PlotHistogram ) );
        }
        if ( bClicked )
        {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            (void)_viewModel.selectMapPoint( float2{ ( mouse.x - origin.x ) / side, ( mouse.y - origin.y ) / side }, kDebugStatsPanelPickRadius / side );
        }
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
        const ScopedEditorTable   table  = EditorWidgets::beginHeaderTable(
            "##debugStatsTable",
            { EditorWidgets::TableColumn::stretch( SW_LOCKEY( "EditorDebugStats", "Line" ), kLabelWeight ),
              EditorWidgets::TableColumn::stretch( SW_LOCKEY( "EditorDebugStats", "Value" ), kDebugStatsPanelValueWeight ) },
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
            else
            {
                _viewModel.clearSort();
            }
            pSortSpecs->SpecsDirty = false;
        }
        EditorVirtualList virtualList( static_cast<int32>( _viewState._listRow.size() ) );
        while ( virtualList.step() )
        {
            for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
            {
                const DebugStatsViewState::TableRow& row = _viewState._listRow[static_cast<size_t>( rowIndex )];
                const ScopedEditorID                 idScope( rowIndex );
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const bool bClicked = EditorWidgets::drawSelectable( { row._label.c_str(), row._bSelected != SW_FALSE, EditorSelectableFlags::SpanAllColumns } );
                EditorAutomationTags::recordFormat( "debugStats.row.%#", row._label );
                if ( bClicked )
                    (void)_viewModel.selectRow( static_cast<uint32>( rowIndex ) ); // 사라진 오브젝트면 다음 갱신에 줄이 빠진다
                ImGui::TableNextColumn();
                if ( row._bWarning != SW_FALSE )
                    EditorThemeUtil::textWarning( row._value.c_str() );
                else
                    ImGui::TextUnformatted( row._value.c_str() );
            }
        }
    }
} // namespace sw::editor

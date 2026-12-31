/**
 * @file StreamingCellsPanel.cpp
 * @brief 월드 셀 창 — 스트리밍하는 씬을 쿠커처럼 셀로 나눠 셀마다 실릴 씬 오브젝트와 게임 카메라 자리에서의 올림 · 내림을 미리 보고, 쿠킹이 실패할 셀을 넘는 참조를 짚습니다.
 * @details 언리얼 World Partition 창의 셀 보기 · 맵 검사 자리입니다. 나누기는 `StreamingCellPreview::build` 한 길이라
 *          쿠커와 같은 결과다. 씬을 한 번 더 짓는 무거운 일이라 단추로만 다시 계산하고, 활성 씬이 바뀌면 결과를 버린다.
 *          셀의 상태(올림 · 유지 · 내림)는 게임 카메라에서 셀까지의 거리를 격자의 로딩 반경과 반경 + 여유(`SceneSettings::_unloadMargin`)로 비교한 것으로,
 *          `SceneStreamingSubsystem` 의 갱신 규칙과 같다. 쿠킹본으로 지은 씬(스트리밍 중)은 문서로 쓰지 않으므로 나눠 보지 않고 올라 있는 셀 수만 보인다.
 *          격자 선은 디버그 HUD 범주 `worldcells` 가 씬 뷰에 그린다. 상태와 명령은 `StreamingCellsViewModel`(Model/, ImGui 없음)이 들고 값은 `StreamingCellsViewModel::State` 로 받아, 이 패널은 그리기만 한다(MVVM 계약).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Panels/Level/Scene/Model/StreamingCellsViewModel.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kObjectCountColumnWeight = 0.6f;
        constexpr float32 kDistanceColumnWeight    = 0.8f;
    } // namespace

    /** @brief 월드 셀 미리보기 도구 창입니다. */
    class StreamingCellsPanel : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다(`SW_EDITOR_PANEL`, `-gv_editorOpenPanel`). */
        static constexpr const utf8* kPanelID = "world_cells";

        /** @brief 월드 셀 창을 만듭니다(닫힌 채 시작한다). */
        StreamingCellsPanel();

        /** @brief 마지막으로 그린 셀 줄 수입니다(나눠 보기 전에는 0). */
        size_t getCellRowCount() const { return _viewState._listCell.size(); }

    protected:
        void drawContent() override;
        bool canDeferRefresh() const override { return true; }

    private:
        /** @brief 셀을 넘는 참조 표 — 줄을 누르면 가리키는 쪽 오브젝트를 고른다. */
        void drawViolations();
        /** @brief 셀 표 — 좌표 · 씬 오브젝트 수 · 상태. 줄을 누르면 그 셀의 씬 오브젝트를 고른다. */
        void drawCells();

    private:
        StreamingCellsViewModel        _viewModel;
        StreamingCellsViewModel::State _viewState; ///< 프레임마다 `gather` 가 채운다
    };

    SW_EDITOR_PANEL( StreamingCellsPanel, "Streaming Cells", "Shows how the scene splits into streaming cells and which references cross them", EditorPanelCategory::Level, 470, SW_EDITOR_ICON_NAME( "Grid" ) );
    SW_AUTOMATION_PANEL_WATCH( editorWorldCellRows, "Editor.WorldCellRows", "Cell rows the Streaming Cells panel lists (0 before Preview Split; fails while the panel is closed)", StreamingCellsPanel, &StreamingCellsPanel::getCellRowCount,
                               Simulation );

    StreamingCellsPanel::StreamingCellsPanel()
        : EditorPanel( EditorPanelOpenState::Closed ) // 필요할 때 여는 도구라 닫힌 채 시작한다
        , _viewModel{}
        , _viewState{}
    {
    }

    void StreamingCellsPanel::drawContent()
    {
        gatherViewState( _viewModel, _viewState );
        switch ( _viewState._content )
        {
            case StreamingCellsContent::NoActiveScene:
            {
                drawEmptyState( SW_LOCKEY( "EdCommon", "NoActiveScene" ) );
                return;
            }
            case StreamingCellsContent::NotStreaming:
            {
                drawEmptyState( SW_LOCKEY( "EditorStreamingCells", "NotStreaming" ) );
                return;
            }
            case StreamingCellsContent::CookedScene:
            {
                ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "StreamingOfCellsLoaded", TextArgumentList().addInteger( "loadedCellCount", static_cast<int64>( _viewState._loadedCellCount ) ).addInteger( "cellCount", static_cast<int64>( _viewState._cellCount ) ) ).c_str() );
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorStreamingCells", "CookedScene" ) );
                return;
            }
            default: // 나머지는 미리 나누기 단추를 먼저 그린다
            {
                break;
            }
        }

        if ( EditorWidgets::drawButton( { EditorButtonType::Text, EditorThemeUtil::makeIconLabel( SW_EDITOR_ICON( "Refresh" ), SW_LOCKEY( "EdButton", "PreviewSplit" ), "Preview Split" ) } ) )
            (void)_viewModel.refreshPreview(); // 나누지 못한 이유는 쿠커가 로그에 남긴다 — 결과는 다음 프레임 gather 가 모은다
        EditorAutomationTags::record( "streamingCells.preview" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorStreamingCells", "PreviewTip" ) );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "CellMRadiusM", TextArgumentList().addDecimal( "cellSize", static_cast<float64>( _viewState._cellSize ), 1 ).addDecimal( "loadingRadius", static_cast<float64>( _viewState._loadingRadius ), 1 ).addDecimal( "unloadMargin", static_cast<float64>( _viewState._unloadMargin ), 1 ).addInteger( "maxCellLoadsPerFrame", static_cast<int64>( _viewState._maxCellLoadsPerFrame ) ) ).c_str() );

        if ( _viewState._bLastSplitFailed != SW_FALSE )
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", SW_LOCKEY( "EditorStreamingCells", "SplitFailed" ) );
        if ( _viewState._content == StreamingCellsContent::NoPreview )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorStreamingCells", "NoPreview" ) );
            return;
        }
        if ( _viewState._content == StreamingCellsContent::Violations )
        {
            drawViolations();
            return;
        }
        if ( _viewState._content == StreamingCellsContent::Cells )
            drawCells();
    }

    void StreamingCellsPanel::drawViolations()
    {
        ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s %u", SW_LOCKEY( "EditorStreamingCells", "ViolationHeader" ),
                            static_cast<uint32>( _viewState._listViolation.size() ) );
        constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY; // 줄 전체가 고르기다 — 몸의 칸 경계가 누름을 먹지 않게 칸 폭은 머리에서만 끈다
        const ScopedEditorTable   table       = EditorWidgets::beginHeaderTable( "##world_cell_violations", { EditorWidgets::TableColumn::stretch( "Object", 1.0f ), EditorWidgets::TableColumn::stretch( "Refers to (another cell)", 1.0f ) },
                                                                                 kTableFlags, EditorSize::fill() );
        if ( table.isOpen() == false )
            return;
        EditorVirtualList virtualList( static_cast<int32>( _viewState._listViolation.size() ) ); // 큰 월드는 위반이 수천 줄이다 — 보이는 줄만 그린다
        while ( virtualList.step() )
        {
            for ( int32 rowPosition = virtualList.getBegin(); rowPosition < virtualList.getEnd(); ++rowPosition )
            {
                const uint32                                            rowIndex  = static_cast<uint32>( rowPosition );
                const StreamingCellsViewModel::State::CellViolationRow& violation = _viewState._listViolation[rowIndex];
                const ScopedEditorID                                    idScope( rowPosition );
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex( 0 );
                if ( EditorWidgets::drawSelectable( { violation._fromName.c_str(), false, EditorSelectableFlags::SpanAllColumns } ) )
                    _viewModel.selectViolationObjects( rowIndex );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorStreamingCells", "ViolationTip" ) );
                ImGui::TableSetColumnIndex( 1 );
                ImGui::TextUnformatted( violation._toName.c_str() );
            }
        }
    }

    void StreamingCellsPanel::drawCells()
    {
        if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, SW_LOCKEY( "EdText", "AlwaysLoaded" ) } ) )
            _viewModel.selectAlwaysLoadedObjects();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorStreamingCells", "AlwaysLoadedTip" ) );
        ImGui::SameLine();
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "GameObjectsCells", TextArgumentList().addInteger( "alwaysLoadedIDCount", static_cast<int64>( _viewState._alwaysLoadedCount ) ).addInteger( "cellCount", static_cast<int64>( _viewState._listCell.size() ) ) ).c_str() );
        if ( _viewState._bHasGameCamera == SW_FALSE )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorStreamingCells", "NoGameCamera" ) );

        constexpr ImGuiTableFlags kTableFlags =
            ImGuiTableFlags_Borders | ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp; // 줄 전체가 고르기다 — 몸의 칸 경계가 누름을 먹지 않게 칸 폭은 머리에서만 끈다
        const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##world_cells", { EditorWidgets::TableColumn::stretch( "Cell (x, z)", 1.0f ), EditorWidgets::TableColumn::stretch( "Entities", kObjectCountColumnWeight ), EditorWidgets::TableColumn::stretch( "From game camera", kDistanceColumnWeight ) },
                                                                         kTableFlags, EditorSize::fill() );
        if ( table.isOpen() == false )
            return;
        EditorVirtualList virtualList( static_cast<int32>( _viewState._listCell.size() ) ); // 셀은 월드 넓이의 제곱으로 는다 — 보이는 줄만 그린다
        while ( virtualList.step() )
        {
            for ( int32 rowPosition = virtualList.getBegin(); rowPosition < virtualList.getEnd(); ++rowPosition )
            {
                const uint32                                   rowIndex = static_cast<uint32>( rowPosition );
                const StreamingCellsViewModel::State::CellRow& cell     = _viewState._listCell[rowIndex];
                const ScopedEditorID                           idScope( rowPosition );
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex( 0 );
                fixed_string<constant::buffer::kMax64> label;
                formatstring( label, "%#, %#", cell._cellX, cell._cellZ );
                if ( EditorWidgets::drawSelectable( { label.c_str(), false, EditorSelectableFlags::SpanAllColumns } ) )
                    _viewModel.selectCellObjects( rowIndex );
                EditorAutomationTags::recordFormat( "streamingCells.cell.%#", rowIndex );
                ImGui::TableSetColumnIndex( 1 );
                ImGui::Text( "%u", cell._objectCount );
                ImGui::TableSetColumnIndex( 2 );
                const Color stateColor = cell._state == StreamingCellPreviewState::Load ? SW_THEME_COLOR( "Signal", "Success" )
                                       : cell._state == StreamingCellPreviewState::Keep ? SW_THEME_COLOR( "Signal", "Warning" )
                                                                                        : SW_THEME_COLOR( "Base", "TextMuted" );
                ImGui::TextColored( EditorColorUtil::toImVec4( stateColor ), "%s", LocalizedText::findEnum( cell._state ) );
            }
        }
    }
} // namespace sw::editor

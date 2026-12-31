/**
 * @file DataLayersPanel.cpp
 * @brief 데이터 레이어 창 — 활성 씬의 레이어를 보고 전환합니다(언리얼 Data Layers Outliner 자리). 값은 `DataLayersViewModel::gather` 가 모으고 명령도 그쪽이 받으며, 이 패널은 그리기만 합니다(MVVM 계약).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"

#include "Editor/Panels/Level/Scene/Model/DataLayersViewModel.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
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
        constexpr float32 kStateColumnWeight = 0.4f; ///< 이름 열(1) 옆의 좁은 상태 열
    } // namespace

    /** @brief 데이터 레이어 도구 창입니다. */
    class DataLayersPanel : public EditorPanel
    {
    public:
        /** @brief 패널 id 입니다(`SW_EDITOR_PANEL`, `-gv_editorOpenPanel`). */
        static constexpr const utf8* kPanelID = "data_layers";

        /** @brief 창을 만듭니다(닫힌 채 시작한다). */
        DataLayersPanel();

        const utf8* getPanelTitle() const override { return "Data Layers"; }
        /** @brief 마지막으로 그린 레이어 줄 수입니다. */
        size_t getLayerCount() const { return _viewState._listRow.size(); }

    protected:
        void drawContent() override;
        bool canDeferRefresh() const override { return true; }

    private:
        DataLayersViewModel        _viewModel;
        DataLayersViewModel::State _viewState; ///< 프레임마다 다시 채운다(목록 버퍼를 다시 쓴다)
    };

    SW_EDITOR_PANEL( DataLayersPanel, DataLayersPanel::kPanelID, EditorPanelCategory::Tool, DataLayers );
    SW_AUTOMATION_PANEL_WATCH( editorDataLayerCount, "Editor.DataLayerCount", "Data layers the Data Layers panel lists (fails while the panel is closed)", DataLayersPanel, &DataLayersPanel::getLayerCount, Simulation );

    DataLayersPanel::DataLayersPanel()
        : EditorPanel( EditorPanelOpenState::Closed ) // 필요할 때 여는 도구라 닫힌 채 시작한다
        , _viewModel{}
        , _viewState{}
    {
    }

    void DataLayersPanel::drawContent()
    {
        gatherViewState( _viewModel, _viewState );
        if ( _viewState._content == DataLayersContent::NoActiveScene )
        {
            drawEmptyState( SW_LOCKEY( "EdCommon", "NoActiveScene" ) );
            return;
        }
        if ( _viewState._content == DataLayersContent::NoLayers )
        {
            drawEmptyState( SW_LOCKEY( "EditorDataLayers", "NoLayers" ) );
            return;
        }

        constexpr ImGuiTableFlags kTableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
        const ScopedEditorTable   table       = EditorWidgets::beginHeaderTable( "##data_layers",
                                                                                 { EditorWidgets::TableColumn::stretch( "Layer", 1.0f ),
                                                                                   EditorWidgets::TableColumn::stretch( "Shown", kStateColumnWeight ),
                                                                                   EditorWidgets::TableColumn::stretch( "On at load", kStateColumnWeight ),
                                                                                   EditorWidgets::TableColumn::stretch( "Objects", kStateColumnWeight ) },
                                                                                 kTableFlags, EditorSize::fill() );
        if ( table.isOpen() == false )
            return;
        EditorVirtualList virtualList( static_cast<int32>( _viewState._listRow.size() ) ); // 레이어 수는 씬 저작이 정한다 — 보이는 줄만 그린다
        while ( virtualList.step() )
        {
            for ( int32 rowIndex = virtualList.getBegin(); rowIndex < virtualList.getEnd(); ++rowIndex )
            {
                const DataLayerRow&  row = _viewState._listRow[static_cast<size_t>( rowIndex )];
                const ScopedEditorID idScope( row._name.c_str() );
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex( 0 );
                ImGui::TextUnformatted( row._name.c_str() );
                ImGui::TableSetColumnIndex( 1 );
                bool bShown = row._bShown != SW_FALSE;
                if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##shown", &bShown } ) )
                    _viewModel.setLayerShown( row._name, bShown );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataLayers", "ShownTip" ) );
                EditorAutomationTags::recordFormat( "dataLayers.shown.%#", row._name );
                ImGui::TableSetColumnIndex( 2 );
                bool bInitiallyActive = row._bInitiallyActive != SW_FALSE;
                if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##initial", &bInitiallyActive } ) )
                    _viewModel.setLayerInitiallyActive( row._name, bInitiallyActive );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorDataLayers", "InitialTip" ) );
                ImGui::TableSetColumnIndex( 3 );
                ImGui::Text( "%u", row._objectCount );
            }
        }
    }
} // namespace sw::editor

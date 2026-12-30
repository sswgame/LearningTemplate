/**
 * @file RTSMapPanel.cpp
 * @brief RTS Map 패널입니다 — 열린 교전 씬의 지도를 칸 격자로 그리고, 누른 칸에 붓(놓기 · 지우기 · 시작 지점)을 적용합니다.
 */
#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Editor/Model/RTSMapViewModel.h"

#include <imgui.h>

namespace sw
{
    SW_STATIC_REGISTRATION( LocalizationModuleProject, RealTimeStrategyKit, "editor/localization/plugins/real_time_strategy/real_time_strategy.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    namespace
    {
        /**
         * @class RTSMapPanel
         * @brief RealTimeStrategy 키트의 에디터 확장 패널입니다. 판단은 `RTSMapViewModel` 이고 이 패널은 그리기만 합니다.
         */
        class RTSMapPanel final : public EditorPanel
        {
        public:
            static constexpr const utf8* kPanelID    = "rts.map";
            static constexpr const utf8* kPanelTitle = "RTS Map";

            RTSMapPanel();

            const utf8* getPanelTitle() const override { return kPanelTitle; }

        protected:
            void drawContent() override;

        private:
            void drawReload();
            void drawBrush();
            void drawGrid();

        private:
            RTSMapViewModel        _viewModel;
            RTSMapViewModel::State _viewState;
        };

        struct RTSMapPanelInternal
        {
            static ImU32 findCellColor( uint8 cell )
            {
                switch ( static_cast<RTSMapCellType>( cell ) )
                {
                    case RTSMapCellType::Ground:
                    {
                        return ImGui::GetColorU32( ImGuiCol_FrameBg );
                    }
                    case RTSMapCellType::Cliff:
                    {
                        return ImGui::GetColorU32( ImGuiCol_TextDisabled );
                    }
                    case RTSMapCellType::Water:
                    {
                        return ImGui::GetColorU32( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Info" ) ) );
                    }
                    case RTSMapCellType::Resource:
                    {
                        return ImGui::GetColorU32( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ) );
                    }
                    case RTSMapCellType::Player:
                    {
                        return ImGui::GetColorU32( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Success" ) ) );
                    }
                }
                return ImGui::GetColorU32( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ) ); // 둘째부터의 플레이어
            }
        };
    } // namespace

    RTSMapPanel::RTSMapPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _viewModel{}
        , _viewState{}
    {
    }

    void RTSMapPanel::drawContent()
    {
        _viewModel.gather( _viewState );
        if ( _viewState._width <= 0 )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdPluginRTSMap", "NoMapHint" ) );
            drawReload();
            return;
        }
        drawBrush();
        drawGrid();
    }

    void RTSMapPanel::drawReload()
    {
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdPluginRTSMap", "Reload" ) } ) )
            _viewModel.reload();
    }

    void RTSMapPanel::drawBrush()
    {
        drawReload();
        static constexpr auto kArrToolKey  = EnumArray<RTSMapTool, const utf8*>::makeKeyed( {
            { RTSMapTool::Place, SW_LOCKEYREF( "EdPluginRTSMap", "ToolPlace" )},
            {RTSMapTool::Remove, SW_LOCKEYREF( "EdPluginRTSMap", "ToolErase" )},
            { RTSMapTool::Start, SW_LOCKEYREF( "EdPluginRTSMap", "ToolStart" )},
        } );
        const auto            findToolName = []( uint32 index )
        {
            const utf8* const pKey = kArrToolKey[static_cast<RTSMapTool>( index )];
            return LocalizedText::find( pKey, pKey );
        };
        uint32 toolIndex = static_cast<uint32>( _viewState._tool );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginRTSMap", "Tool" ) );
        if ( EditorWidgets::comboIndex( "##RTSMapTool", findToolName( toolIndex ), kEnumCount<RTSMapTool>, findToolName, toolIndex ) )
            _viewModel.setTool( static_cast<RTSMapTool>( toolIndex ) );

        uint32       unitIndex = _viewState._unitIndex;
        const uint32 unitCount = static_cast<uint32>( _viewState._listUnitID.size() );
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginRTSMap", "Unit" ) );
        if ( unitCount != 0 && EditorWidgets::comboIndex( "##RTSMapUnit", _viewState._listUnitID[unitIndex].c_str(), unitCount, [this]( uint32 index )
        { return _viewState._listUnitID[index].c_str(); }, unitIndex ) )
            _viewModel.setUnitID( hashed_string( _viewState._listUnitID[unitIndex].c_str() ) );

        int32 owner = _viewState._owner;
        EditorWidgets::drawPropertyRowLabel( SW_LOCKEY( "EdPluginRTSMap", "Owner" ) );
        if ( EditorWidgets::inputInt( SW_WIDGET_ID( "##RTSMapOwner" ), &owner ) )
            _viewModel.setOwner( MathUtil::clamp( owner, 0, MathUtil::max( 0, static_cast<int32>( _viewState._listStart.size() ) - 1 ) ) );
    }

    void RTSMapPanel::drawGrid()
    {
        const ImVec2  area   = ImGui::GetContentRegionAvail();
        const float32 cell   = MathUtil::max( 1.0f, MathUtil::min( area.x / static_cast<float32>( _viewState._width ), area.y / static_cast<float32>( _viewState._height ) ) );
        const ImVec2  origin = ImGui::GetCursorScreenPos();
        const ImVec2  size{ cell * static_cast<float32>( _viewState._width ), cell * static_cast<float32>( _viewState._height ) };
        EditorWidgets::invisibleButton( "##RTSMapCanvas", EditorSize::measured( size ), ImGuiButtonFlags_MouseButtonLeft );
        const bool bPressed = EditorInputGUI::wasItemClicked();
        EditorAutomationTags::record( "rts.map.canvas" );

        ImDrawList* pDraw = ImGui::GetWindowDrawList();
        // 화면의 아래가 y 0 이다(월드 Z 가 위로 는다)
        const auto computeCorner = [this, origin, cell]( int32 x, int32 y )
        { return ImVec2{ origin.x + static_cast<float32>( x ) * cell, origin.y + static_cast<float32>( _viewState._height - 1 - y ) * cell }; };
        for ( int32 y = 0; y < _viewState._height; ++y )
        {
            for ( int32 x = 0; x < _viewState._width; ++x )
            {
                const ImVec2 corner = computeCorner( x, y );
                pDraw->AddRectFilled( corner, ImVec2{ corner.x + cell, corner.y + cell }, RTSMapPanelInternal::findCellColor( _viewState._listCell[MathUtil::multiplySize( y, _viewState._width ) + static_cast<size_t>( x )] ) );
            }
        }
        for ( const int2& start : _viewState._listStart )
        {
            const ImVec2 corner = computeCorner( start._x, start._y );
            pDraw->AddRect( corner, ImVec2{ corner.x + cell, corner.y + cell }, ImGui::GetColorU32( ImGuiCol_Text ) );
        }

        if ( bPressed )
        {
            const ImVec2 mouse = ImGui::GetMousePos();
            const int32  x     = static_cast<int32>( ( mouse.x - origin.x ) / cell );
            const int32  y     = _viewState._height - 1 - static_cast<int32>( ( mouse.y - origin.y ) / cell );
            _viewModel.paintCell( int2{ x, y } );
        }
    }

    SW_EDITOR_PANEL( RTSMapPanel, RTSMapPanel::kPanelID, EditorPanelCategory::Custom, Extension );
} // namespace sw::editor
